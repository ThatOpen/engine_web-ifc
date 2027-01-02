/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

import {
  Constructors,
  FromRawLineData,
  InheritanceDef,
  InversePropertyDef,
  ToRawLineData,
  TypeInitialisers,
} from "../ifc-schema";
import type { RawLineData } from "../web-ifc-api";
import { type FileIndex, LineSet } from "./file-index";

const LABEL = 2;
const REAL = 4;
const REF = 5;
/** What the schema gives for a type code it does not know */
const UNKNOWN_TYPE = "<WEB-IFC-TYPE-UNKNOWN>";
/** Number of lines that are read together to find what they refer to */
const BATCH_SIZE = 10000;

/** @ignore */
export function toLineObject(schema: number, raw: RawLineData): any {
  const line = FromRawLineData[schema][raw.type](raw.arguments);
  line.expressID = raw.ID;
  return line;
}

/** Options for `IfcAPI.CreateIncrementalReader` */
export interface IncrementalReaderOptions {
  /**
   * What `IncrementalReader.exportIndex` returned for the same file, to not read the whole file again. It is copied.
   * Otherwise, how to index the file: `references` keeps what each line refers to, for `getReferences` and `collect`.
   * That takes 4 bytes per line and 4 per reference, besides 20 bytes per line.
   */
  index?: Uint8Array | { references?: boolean };
  /**
   * Tells versions of the file apart, for example its modification date, ETag or hash. A new index keeps it. With a
   * saved index it is optional: if given, it has to be the key that the index was created with.
   */
  key?: string;
  /** See `LoaderSettings.ALLOW_INCOMPATIBLE_SCHEMA_ALIASES` */
  ALLOW_INCOMPATIBLE_SCHEMA_ALIASES?: boolean;
}

/** Options for `IncrementalReader.readAll` */
interface ReadAllOptions {
  /** Only lines of this type, not including subtypes */
  type?: number;
  /** Give `RawLineData`, which also works for types that are not in the schema of the file */
  raw?: boolean;
  /** Number of lines that are read, and in memory, together. 1000 if left out. */
  batchSize?: number;
}

/** Options for `IncrementalReader.getLines` and `getLine` */
interface GetLinesOptions {
  /**
   * Replace the references in the lines by the lines they refer to, and so on in those. A line that is referred to more
   * than once is the same object each time, so that lines that refer to each other can be flattened.
   * All these lines are in memory together, which can be a large part of the file for a relation.
   */
  flatten?: boolean;
  /**
   * Add the inverse properties of the lines, such as `IsDecomposedBy`. The first use of a property reads all the lines
   * of the types it comes from, to find what they refer to. This is kept for the next use.
   */
  inverse?: boolean;
  /** With `inverse`, only add this inverse property */
  inversePropKey?: string | null;
}

/** From `InversePropertyDef`: the lines of a type, or a subtype of it, whose argument at `position` refers to a line */
type InverseProperty = [name: string, type: number, position: number, isSet: boolean];
type InverseFinder = (expressID: number) => number[];

/** The part of the wasm module that parses lines without a model */
interface LineParser {
  GetNameFromTypeCode(type: number): string;
  GetTypeCodeFromName(name: string): number;
  ParseLines(text: Uint8Array, expressIDs: number[]): RawLineData[] | undefined;
  /** Bytes of each edited line, undefined where an edit cannot be made */
  EditLines(text: Uint8Array, edits: WritableEdit[]): (Uint8Array | undefined)[] | undefined;
  ParseHeaderLine(text: Uint8Array, headerType: number): any;
  /** Pairs of the express ID of a line and one that its argument at `position` refers to */
  ParseReferences(text: Uint8Array, expressIDs: ArrayLike<number>, position: number): Uint32Array | undefined;
}

/** Changes to make to a line when it is written. What is not given stays as it is in the source. */
export interface LineEdit {
  /** The line in the source */
  expressID: number;
  newExpressID?: number;
  /** Type code, such as `IFCWALL`. It has to have as many arguments as the type of the line. */
  newType?: number;
  /**
   * New values for some or all of the arguments, by their names in the schema, such as `RelatedObjects`. With `newType`
   * the names are those of that type.
   *
   * A value is as in `RawLineData`, or one that `IfcAPI.WriteLine` takes: `new Handle(1)` or `{ type: REF, value: 1 }` for
   * a reference, `{ type: STRING, value: "a" }` for a text, an array for a list, null for `$` and undefined for `*`.
   * A typed value such as `IFCLABEL('a')` is `{ type: LABEL, typecode: IFCLABEL, value: "a" }`.
   */
  arguments?: Record<string, any>;
}

/** A `LineEdit` as the wasm module takes it */
interface WritableEdit {
  expressID: number;
  newExpressID?: number;
  newType?: number;
  arguments: { position: number; value: any }[];
}

/** More than the arguments that any type has */
const MAX_ARGUMENTS = 100;

/**
 * Positions of the arguments of a type by their names, or undefined if the type is not in the schema. The schema does not
 * list them, but its constructors take the arguments in order and keep each under its name.
 */
function getArgumentPositions(schema: number, type: number): Map<string, number> | undefined {
  const create = Constructors[schema][type];
  if (!create) return undefined;
  const values = Array.from({ length: MAX_ARGUMENTS }, () => []);
  const line = create(values);
  const names: string[] = [];
  for (const name of Object.keys(line)) {
    const i = values.indexOf(line[name]);
    if (i !== -1) names[i] = name;
  }
  // the constructors leave out derived arguments, written as `*`, which are undefined here
  const positions = new Map<string, number>();
  ToRawLineData[schema][type](line).forEach((value: unknown, position: number) => {
    if (value !== undefined) positions.set(names[positions.size], position);
  });
  return positions;
}

/**
 * Reads lines from an IFC file without opening a model. Only an index of where each line is stays in memory, and lines
 * are read and parsed when asked for. They are the same as those of `IfcAPI.GetLine`. Methods that return a promise
 * read from the source, so it is much faster to get many lines together than one at a time. The others only use the
 * index. Created by `IfcAPI.CreateIncrementalReader`.
 */
export class IncrementalReader {
  /** Name of the schema of the file, as in its header */
  readonly schemaName: string;
  private readonly index: FileIndex;
  private readonly schema: number;
  private readonly parser: LineParser;
  private readonly typeNames = new Map<number, string>();
  private readonly argumentPositions = new Map<number, Map<string, number> | undefined>();
  private readonly referrers = new Map<string, Promise<Referrers>>();

  /** @ignore */
  constructor(
    index: FileIndex,
    { schemaName, schema, parser }: { schemaName: string; schema: number; parser: LineParser }
  ) {
    this.index = index;
    this.schemaName = schemaName;
    this.schema = schema;
    this.parser = parser;
  }

  /**
   * Gets the index of the file as bytes, to store it or to send it to a worker, and create a reader with it there: see
   * `IncrementalReaderOptions.index`. Does not include the file.
   */
  exportIndex(): Uint8Array {
    return this.index.export();
  }

  /** The key that the index was created with, if any, and whether it has what each line refers to */
  get indexInfo(): { readonly key?: string; readonly references: boolean } {
    return { key: this.index.key, references: this.index.hasReferences };
  }

  /** Number of lines, not counting header lines */
  get size(): number {
    return this.index.size;
  }

  /** Highest express ID, or 0 if there are no lines */
  getMaxExpressID(): number {
    return this.index.getMaxExpressID();
  }

  /** All express IDs, ascending. A view into the index: do not modify it. */
  getAllLines(): Uint32Array {
    return this.index.getAllLines();
  }

  /** Express IDs of the lines of a type, ascending. Does not include subtypes. */
  getLineIDsWithType(type: number): number[] {
    return this.index.getLineIDsWithType(type);
  }

  /**
   * Express IDs of lines, in the order they have in the file
   * @param type only the lines of this type, not including subtypes
   */
  getLineIDsInFileOrder(type?: number): Uint32Array {
    return this.index.getLineIDsInFileOrder(type);
  }

  /** Type code of a line, or 0 if the file has no such line */
  getLineType(expressID: number): number {
    return this.index.getLineType(expressID);
  }

  /**
   * Express IDs that a line refers to, in the order they have in the line. One that it refers to twice is there twice,
   * and the file may not have a line for each. Empty if the file has no such line. A view into the index: do not modify it.
   * @throws if the index was created without references
   */
  getReferences(expressID: number): Uint32Array {
    return this.index.getReferences(expressID);
  }

  /** Byte range of a line in the source, or undefined if the file has no such line */
  getLineRange(expressID: number): { offset: number; length: number } | undefined {
    return this.index.getLineRange(expressID);
  }

  /** Reads the bytes of lines, as they are in the file, one after the other. Leaves out lines the file does not have. */
  readLines(expressIDs: ArrayLike<number>): Promise<Uint8Array> {
    return this.index.readLines(expressIDs);
  }

  /**
   * Gets the raw data of lines
   * @returns one element per express ID, undefined where the file has no such line
   * @throws if the source no longer has the lines that were indexed
   */
  async getRawLinesData(expressIDs: number[]): Promise<(RawLineData | undefined)[]> {
    const found = expressIDs.filter((id) => this.index.getLineType(id) !== 0);
    if (found.length === 0) return expressIDs.map(() => undefined);

    const lines = this.parser.ParseLines(await this.index.readLines(found), found);
    let next = 0;
    return expressIDs.map((id) => {
      if (id !== found[next]) return undefined;
      const line = lines?.[next++];
      if (line?.ID !== id) throw new Error(`Line #${id} is not where it was indexed`);
      return line;
    });
  }

  /**
   * Writes lines of the source with changes, for example to leave some lines out of a relation, to change a value,
   * or to renumber lines. The source itself is not changed.
   * @returns the bytes of each line, up to and including the closing `;`
   * @throws if the file has no such line, if the type of a line has no such argument or is not in the schema of
   * the file, or if a value cannot be written
   */
  async editLines(edits: LineEdit[]): Promise<Uint8Array[]> {
    if (edits.length === 0) return [];
    const writable = edits.map((edit): WritableEdit => {
      const { expressID, newExpressID, newType } = edit;
      const type = this.index.getLineType(expressID);
      if (type === 0) throw new Error(`The file has no line #${expressID}`);
      if (newExpressID !== undefined && !(newExpressID > 0 && newExpressID === newExpressID >>> 0)) {
        throw new Error(`${newExpressID} is not an express ID`);
      }
      const changes = Object.entries(edit.arguments ?? {}).map(([name, value]) => ({
        position: this.getArgumentPosition(newType ?? type, name),
        value: this.toWritable(value),
      }));
      return { expressID, newExpressID, newType, arguments: changes };
    });
    const text = await this.index.readLines([...new Set(edits.map(({ expressID }) => expressID))]);
    const lines = this.parser.EditLines(text, writable);
    return edits.map(({ expressID }, i) => {
      const line = lines?.[i];
      if (!line) throw new Error(`Line #${expressID} cannot be edited like this, or is not where it was indexed`);
      return line;
    });
  }

  private getArgumentPosition(type: number, name: string): number {
    if (!this.argumentPositions.has(type)) this.argumentPositions.set(type, getArgumentPositions(this.schema, type));
    const positions = this.argumentPositions.get(type);
    const position = positions?.get(name);
    if (position === undefined) {
      const typeName = this.parser.GetNameFromTypeCode(type);
      throw new Error(positions ? `${typeName} has no argument ${name}` : `${typeName} is not in the schema of the file`);
    }
    return position;
  }

  /** Raw data leaves out what the writer needs: which kind of value a typed value has, and the number of a real */
  private toWritable(value: any): any {
    if (Array.isArray(value)) return value.map((item) => this.toWritable(item));
    if (value?.type === LABEL && value.label === undefined) {
      const create = TypeInitialisers[this.schema]?.[value.typecode];
      if (!create) throw new Error("The type of a value is not in the schema of the file");
      const { type, name, internalValue, value: content } = create(value.value);
      return { type: LABEL, label: name, valueType: type, internalValue, value: content };
    }
    if (value?.type === REAL && value.internalValue === undefined) return { type: REAL, internalValue: value.value };
    return value;
  }

  /**
   * Gets lines, as `IfcAPI.GetLine` does. They are not kept: to go through many lines, get some of them at a time.
   * @param expressIDs express IDs. That of a reference found in a line is its value, such as `wall.ObjectPlacement.value`.
   * @param options see `GetLinesOptions`
   * @returns one element per express ID, undefined where the file has no such line
   * @throws if the type of a line is not in the schema of the file
   */
  async getLines(
    expressIDs: number[],
    { flatten = false, inverse = false, inversePropKey = null }: GetLinesOptions = {}
  ): Promise<any[]> {
    const raw = await this.getRawLinesData(expressIDs);
    const lines = raw.map((line) => line && toLineObject(this.schema, line));
    if (flatten) await this.flatten(lines);
    if (inverse) for (const line of lines) if (line) await this.addInverse(line, flatten, inversePropKey);
    return lines;
  }

  /**
   * Gets a line, as `IfcAPI.GetLine` does, or undefined if the file has no such line
   * @param expressID see `getLines`
   * @param options see `GetLinesOptions`
   * @throws if the type of the line is not in the schema of the file
   */
  async getLine(expressID: number, options?: GetLinesOptions): Promise<any> {
    return (await this.getLines([expressID], options))[0];
  }

  /**
   * Goes through the lines of the file, in the order they have there. Reads some lines at a time, and only when they
   * are asked for. Header lines are left out.
   * @returns the lines, as those of `getLine` or, with the `raw` option, of `getRawLinesData`
   * @throws when it gets to a line whose type is not in the schema of the file, without the `raw` option
   * @example
   * for await (const line of lines.readAll({ type: IFCWALL })) {
   *   // Only the lines of one batch are in memory, and they can be freed when the next batch is read.
   *   // Besides them there are the index, a list of the express IDs (4 bytes per line), and up to 32 MB of the file.
   *   // Keeping the lines, for example in an array, would bring all of them into memory.
   *   console.log(line.Name?.value);
   * }
   */
  async *readAll({ type, raw = false, batchSize = 1000 }: ReadAllOptions = {}): AsyncIterableIterator<any> {
    if (!(batchSize >= 1)) throw new Error("batchSize has to be at least 1");
    const size = Math.floor(batchSize);
    const expressIDs = this.index.getLineIDsInFileOrder(type);
    for (let i = 0; i < expressIDs.length; i += size) {
      const batch = await this.getRawLinesData(Array.from(expressIDs.subarray(i, i + size)));
      for (const line of batch) yield raw ? line : toLineObject(this.schema, line!);
    }
  }

  /**
   * Gets a header line, as `IfcAPI.GetHeaderLine` does, or undefined if there is none
   * @param headerType FILE_NAME, FILE_DESCRIPTION or FILE_SCHEMA
   */
  getHeaderLine(headerType: number): any {
    return this.parser.ParseHeaderLine(this.index.header, headerType);
  }

  /** Name of the type of a line, such as `IFCWALL`, or undefined if the file has no such line or its type is not known */
  getLineTypeName(expressID: number): string | undefined {
    const type = this.index.getLineType(expressID);
    let name = this.typeNames.get(type);
    if (name === undefined) {
      name = this.parser.GetNameFromTypeCode(type).toUpperCase();
      this.typeNames.set(type, name);
    }
    return name === UNKNOWN_TYPE ? undefined : name;
  }

  /** Type code of a name such as `IFCWALL`, in upper or lower case */
  getTypeCode(name: string): number {
    return this.parser.GetTypeCodeFromName(name.toUpperCase());
  }

  /**
   * Finds the lines that lines need: the lines themselves, those they refer to, and so on. Does not read the source.
   * The lines can be anywhere in the file, before or after those that refer to them.
   * A relation brings in all its members: to leave some out, start from those of its references that are wanted.
   * @param expressIDs lines to start from, in any order
   * @returns the lines, without those that the file does not have
   * @throws if the index was created without references
   */
  collect(expressIDs: Iterable<number>): LineSet {
    const found = new LineSet(this.index);
    const next: number[] = [];
    for (const expressID of expressIDs) if (found.add(expressID)) next.push(expressID);
    while (next.length > 0) {
      for (const reference of this.index.getReferences(next.pop()!)) if (found.add(reference)) next.push(reference);
    }
    return found;
  }

  /**
   * Finds the lines that refer to lines through an inverse property, as `getLines` does with `inverse`, but without
   * reading the lines themselves. The first use of a property reads all the lines of the types it comes from, to find what
   * they refer to. This is kept for the next use.
   * @param expressIDs lines that are referred to. Those of a type that does not have the property are left out.
   * @param inversePropKey name of the property, such as `IsDecomposedBy` for the relations that a line is the whole of,
   * or `StyledByItem` for the styles of geometry
   * @returns express IDs of the lines, each one once
   * @throws if no type in the schema of the file has the property
   */
  async getReferrers(expressIDs: Iterable<number>, inversePropKey: string): Promise<number[]> {
    const properties: Record<number, InverseProperty[]> = InversePropertyDef[this.schema];
    const isProperty = ([name]: InverseProperty) => name === inversePropKey;
    if (!Object.values(properties).some((ofType) => ofType.some(isProperty))) {
      throw new Error(`No type in ${this.schemaName} has the inverse property ${inversePropKey}`);
    }
    const found = new Set<number>();
    /** by the type of the line that is referred to */
    const finders = new Map<number, InverseFinder | undefined>();
    for (const expressID of expressIDs) {
      const type = this.index.getLineType(expressID);
      if (!finders.has(type)) {
        const property = properties[type]?.find(isProperty);
        finders.set(type, property && (await this.readInverse(property)));
      }
      for (const referrer of finders.get(type)?.(expressID) ?? []) found.add(referrer);
    }
    return [...found];
  }

  /** Lets go of what was read to find which lines refer to others */
  clear() {
    this.referrers.clear();
  }

  private async addInverse(line: any, flatten: boolean, inversePropKey: string | null) {
    const properties: InverseProperty[] = InversePropertyDef[this.schema][line.type] ?? [];
    for (const property of properties) {
      const [name, , , isSet] = property;
      if (inversePropKey && name !== inversePropKey) continue;
      const expressIDs = (await this.readInverse(property))(line.expressID);
      const values = flatten
        ? await this.getLines(expressIDs)
        : expressIDs.map((value) => ({ type: REF, value }));
      line[name] = isSet ? values : values[0] ?? null;
    }
  }

  /** Reads what is needed to find the lines that an inverse property of a line consists of */
  private async readInverse([, type, position, isSet]: InverseProperty): Promise<InverseFinder> {
    const types: number[] = [type, ...(InheritanceDef[this.schema][type] ?? [])];
    const referrers = await Promise.all(types.map((t) => this.readReferrers(t, position)));
    return (expressID) => {
      const found = referrers.flatMap((r) => r.get(expressID));
      return isSet ? found : found.slice(0, 1);
    };
  }

  private readReferrers(type: number, position: number): Promise<Referrers> {
    const key = `${type}:${position}`;
    let referrers = this.referrers.get(key);
    if (!referrers) {
      referrers = this.findReferrers(type, position);
      this.referrers.set(key, referrers);
      // a read that failed can be tried again
      referrers.catch(() => this.referrers.delete(key));
    }
    return referrers;
  }

  private async findReferrers(type: number, position: number): Promise<Referrers> {
    const expressIDs = this.index.getLineIDsInFileOrder(type);
    const pairs: Uint32Array[] = [];
    for (let i = 0; i < expressIDs.length; i += BATCH_SIZE) {
      const batch = expressIDs.slice(i, i + BATCH_SIZE);
      const found = this.parser.ParseReferences(await this.index.readLines(batch), batch, position);
      if (!found) throw new Error("Lines are not where they were indexed");
      pairs.push(found);
    }
    return new Referrers(pairs);
  }

  private async flatten(lines: any[]) {
    const flattened = new Map<number, any>();
    // all the lines that are referred to at a level are read together
    for (let level = lines; level.length > 0; ) {
      const references: [holder: any, key: string | number, expressID: number][] = [];
      for (const line of level) forEachReference(line, (...reference) => references.push(reference));
      const expressIDs = new Set(references.map(([, , expressID]) => expressID).filter((id) => !flattened.has(id)));
      const next = await this.getLines([...expressIDs]);
      let i = 0;
      for (const expressID of expressIDs) flattened.set(expressID, next[i++]);
      for (const [holder, key, expressID] of references) holder[key] = flattened.get(expressID);
      level = next;
    }
  }
}

/** Which lines refer to a line, for one argument of the lines of one type. Takes 8 bytes per reference. */
class Referrers {
  /** express IDs of the lines that are referred to, ascending */
  private readonly targets: Uint32Array;
  /** express IDs of the lines that refer to them */
  private readonly sources: Uint32Array;

  /** @param pairs express IDs of a line and one it refers to, in the order in which `get` returns them */
  constructor(pairs: Uint32Array[]) {
    const all = new Uint32Array(pairs.reduce((size, part) => size + part.length, 0));
    let size = 0;
    for (const part of pairs) {
      all.set(part, size);
      size += part.length;
    }
    const order = new Uint32Array(size / 2).map((_, i) => i);
    order.sort((a, b) => all[2 * a + 1] - all[2 * b + 1] || a - b);
    this.sources = order.map((i) => all[2 * i]);
    this.targets = order.map((i) => all[2 * i + 1]);
  }

  get(expressID: number): number[] {
    let low = 0;
    let high = this.targets.length;
    while (low < high) {
      const middle = (low + high) >>> 1;
      if (this.targets[middle] < expressID) low = middle + 1;
      else high = middle;
    }
    const found: number[] = [];
    for (let i = low; this.targets[i] === expressID; i++) found.push(this.sources[i]);
    return found;
  }
}

/**
 * Calls `visit` for each reference in the properties of a line, with the object or array that holds it.
 * A list can also have values, as in `(#1,IFCPARAMETERVALUE(0.5))`.
 */
function forEachReference(line: any, visit: (holder: any, key: string | number, expressID: number) => void) {
  for (const name in line) {
    const property = line[name];
    if (property?.type === REF) {
      if (property.value) visit(line, name, property.value);
    } else if (Array.isArray(property)) {
      property.forEach((item, i) => item?.type === REF && item.value && visit(property, i, item.value));
    }
  }
}
