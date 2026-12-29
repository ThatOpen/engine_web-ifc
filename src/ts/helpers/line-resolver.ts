/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

import { FromRawLineData, InheritanceDef, InversePropertyDef } from "../ifc-schema";
import type { RawLineData } from "../web-ifc-api";
import { type LineIndex, LineSet } from "./line-index";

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

/** Express ID of a line, or a `Handle` to it */
export type LineReference = number | { value: number };

/** Options for `LineResolver.readAll` */
export interface ReadAllOptions {
  /** Only lines of this type, not including subtypes */
  type?: number;
  /** Give `RawLineData`, which also works for types that are not in the schema of the file */
  raw?: boolean;
  /** Number of lines that are read, and in memory, together. 1000 if left out. */
  batchSize?: number;
}

/** The part of the wasm module that parses lines without a model */
interface LineParser {
  GetNameFromTypeCode(type: number): string;
  GetTypeCodeFromName(name: string): number;
  ParseLines(text: Uint8Array, expressIDs: number[]): RawLineData[] | undefined;
  ParseHeaderLine(text: Uint8Array, headerType: number): any;
  /** Pairs of the express ID of a line and one that its argument at `position` refers to */
  ParseReferences(text: Uint8Array, expressIDs: ArrayLike<number>, position: number): Uint32Array | undefined;
}

/**
 * Reads lines from a `LineIndex`, parsing only those asked for. The lines are the same as those of
 * `IfcAPI.GetLine`, without the need to open a model. Each call reads from the source, so it is much
 * faster to get many lines together than one at a time. Created by `IfcAPI.CreateLineResolver`.
 */
export class LineResolver {
  readonly index: LineIndex;
  /** Name of the schema of the file, as in its header */
  readonly schemaName: string;
  private readonly schema: number;
  private readonly parser: LineParser;
  private readonly typeNames = new Map<number, string>();
  private readonly referrers = new Map<string, Promise<Referrers>>();

  /** @ignore */
  constructor(index: LineIndex, schemaName: string, schema: number, parser: LineParser) {
    this.index = index;
    this.schemaName = schemaName;
    this.schema = schema;
    this.parser = parser;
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
   * Gets lines, as `IfcAPI.GetLine` does. They are not kept: to go through many lines, get some of them at a time.
   * @param references express IDs, or references found in lines, such as `wall.ObjectPlacement`
   * @param flatten replace the references in the lines by the lines they refer to, and so on in those. A line that
   * is referred to more than once is the same object each time, so that lines that refer to each other can be flattened.
   * All these lines are in memory together, which can be a large part of the file for a relation.
   * @param inverse add the inverse properties of the lines, such as `IsDecomposedBy`. The first use of a property
   * reads all the lines of the types it comes from, to find what they refer to. This is kept for the next use.
   * @param inversePropKey only add this inverse property
   * @returns one element per reference, undefined where the file has no such line
   * @throws if the type of a line is not in the schema of the file
   */
  async getLines(
    references: LineReference[],
    flatten = false,
    inverse = false,
    inversePropKey: string | null = null
  ): Promise<any[]> {
    const raw = await this.getRawLinesData(references.map((ref) => (typeof ref === "number" ? ref : ref.value)));
    const lines = raw.map((line) => line && toLineObject(this.schema, line));
    if (flatten) await this.flatten(lines);
    if (inverse) for (const line of lines) if (line) await this.addInverse(line, flatten, inversePropKey);
    return lines;
  }

  /**
   * Gets a line, as `IfcAPI.GetLine` does, or undefined if the file has no such line
   * @param reference see `getLines`
   * @param flatten see `getLines`
   * @param inverse see `getLines`
   * @param inversePropKey see `getLines`
   * @throws if the type of the line is not in the schema of the file
   */
  async getLine(
    reference: LineReference,
    flatten = false,
    inverse = false,
    inversePropKey: string | null = null
  ): Promise<any> {
    return (await this.getLines([reference], flatten, inverse, inversePropKey))[0];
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
   * @throws if the index was created without the `references` option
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
   * Finds the lines of a type that refer to lines, such as the IFCSTYLEDITEM of geometry. The first use for a type and
   * position reads all the lines of that type. What they refer to is kept for the next use.
   * @param expressIDs lines that are referred to
   * @param type type code of the lines that refer to them. Does not include subtypes.
   * @param position index of the argument with the reference, or the list of references
   * @returns express IDs of the lines, each one once
   */
  async getReferrers(expressIDs: Iterable<number>, type: number, position: number): Promise<number[]> {
    const referrers = await this.readReferrers(type, position);
    const found = new Set<number>();
    for (const expressID of expressIDs) for (const referrer of referrers.get(expressID)) found.add(referrer);
    return [...found];
  }

  /** Lets go of what was read to find which lines refer to others */
  clear() {
    this.referrers.clear();
  }

  private async addInverse(line: any, flatten: boolean, inversePropKey: string | null) {
    for (const [name, type, position, isSet] of InversePropertyDef[this.schema][line.type] ?? []) {
      if (inversePropKey && name !== inversePropKey) continue;
      const types: number[] = [type, ...(InheritanceDef[this.schema][type] ?? [])];
      const referrers = await Promise.all(types.map((t) => this.readReferrers(t, position)));
      let expressIDs = referrers.flatMap((r) => r.get(line.expressID));
      if (!isSet) expressIDs = expressIDs.slice(0, 1);
      const values = flatten
        ? await this.getLines(expressIDs)
        : expressIDs.map((value) => ({ type: REF, value }));
      line[name] = isSet ? values : values[0] ?? null;
    }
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
