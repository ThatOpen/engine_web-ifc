/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

import { FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA } from "../ifc-schema";
import { type LineRange, type LineSource, PagedReader, readSource } from "./line-reader";

const PART_SIZE = 4 * 1024 * 1024;

/** Starts what `save` returns: "IFCLIDX" and the version of the format, to increase when it changes */
const SIGNATURE = new Uint8Array([0x49, 0x46, 0x43, 0x4c, 0x49, 0x44, 0x58, 1]);
/** The signature, and the numbers that say how long the parts after them are */
const PRELUDE_SIZE = 40;

const OTHER_SOURCE = "The source is not the file that was indexed";

/** The part of the wasm module that finds lines */
interface LineScanner {
  /**
   * Finds the lines in a part of a file, and hands them over as columns that are only valid during the call.
   * Returns how much of the part was used, -1 if the file is malformed, or -2 if an express ID exceeds 32 bits.
   */
  ScanLines(
    part: Uint8Array,
    isLast: boolean,
    onLines: (expressIDs: Uint32Array, types: Uint32Array, offsets: Uint32Array, lengths: Uint32Array) => void
  ): number;
}

/** Positions of lines, one per slot, in columns that grow together. */
class LineColumns {
  count = 0;
  expressIDs: Uint32Array;
  types: Uint32Array;
  /** doubles, as offsets exceed 32 bits in files over 4 GB */
  offsets: Float64Array;
  lengths: Uint32Array;

  constructor(capacity: number) {
    this.expressIDs = new Uint32Array(capacity);
    this.types = new Uint32Array(capacity);
    this.offsets = new Float64Array(capacity);
    this.lengths = new Uint32Array(capacity);
  }

  push(expressID: number, type: number, offset: number, length: number) {
    if (this.count === this.expressIDs.length) this.resize(Math.ceil(this.count * 1.5));
    this.expressIDs[this.count] = expressID;
    this.types[this.count] = type;
    this.offsets[this.count] = offset;
    this.lengths[this.count++] = length;
  }

  resize(capacity: number) {
    const resized = new LineColumns(capacity);
    resized.expressIDs.set(this.expressIDs.subarray(0, this.count));
    resized.types.set(this.types.subarray(0, this.count));
    resized.offsets.set(this.offsets.subarray(0, this.count));
    resized.lengths.set(this.lengths.subarray(0, this.count));
    resized.count = this.count;
    Object.assign(this, resized);
  }
}

function concat(a: Uint8Array, b: Uint8Array) {
  const result = new Uint8Array(a.byteLength + b.byteLength);
  result.set(a);
  result.set(b, a.byteLength);
  return result;
}

/** Sorts lines by express ID, keeping the last of those that share one, as the loader does. */
function sortLines(lines: LineColumns): LineColumns {
  const ids = lines.expressIDs;
  let sorted = true;
  for (let i = 1; i < lines.count && sorted; i++) sorted = ids[i - 1] < ids[i];
  if (sorted) {
    lines.resize(lines.count);
    return lines;
  }
  const order = new Uint32Array(lines.count);
  for (let i = 0; i < order.length; i++) order[i] = i;
  order.sort((a, b) => ids[a] - ids[b] || a - b);
  const result = new LineColumns(lines.count);
  for (let i = 0; i < order.length; i++) {
    const line = order[i];
    if (i + 1 < order.length && ids[order[i + 1]] === ids[line]) continue;
    result.push(ids[line], lines.types[line], lines.offsets[line], lines.lengths[line]);
  }
  if (result.count < lines.count) result.resize(result.count);
  return result;
}

/**
 * Where each line of an IFC file is, so that lines can be read when needed instead of holding the
 * file in memory. Takes 20 bytes per line. Created by `IfcAPI.CreateLineIndex`, or from a saved index by `load`.
 */
export class LineIndex {
  /** The header lines of the file: FILE_DESCRIPTION, FILE_NAME and FILE_SCHEMA, one after the other */
  readonly header: Uint8Array;
  private readonly headerRanges: LineRange[];
  /** bytes in the source */
  private readonly sourceSize: number;
  private readonly lines: LineColumns;
  private readonly reader: PagedReader;

  private constructor(
    source: LineSource,
    sourceSize: number,
    lines: LineColumns,
    header: Uint8Array,
    headerRanges: LineRange[]
  ) {
    this.header = header;
    this.headerRanges = headerRanges;
    this.sourceSize = sourceSize;
    this.lines = lines;
    this.reader = new PagedReader(source);
  }

  /** @ignore */
  static async create(source: LineSource, scanner: LineScanner, partSize = PART_SIZE): Promise<LineIndex> {
    const lines = new LineColumns(4096);
    let header = new Uint8Array(0);
    const headerRanges: LineRange[] = [];
    /** what was read but not used yet, which starts at `offset` */
    let part = new Uint8Array(0);
    let offset = 0;
    // A line may be longer than a part. It is not scanned again until there is twice as much of it.
    let size = partSize;
    for (let isLast = false; !isLast; ) {
      const bytes = await readSource(source, offset + part.byteLength, size);
      isLast = bytes.byteLength < size;
      part = concat(part, bytes);
      const used = scanner.ScanLines(part, isLast, (expressIDs, types, offsets, lengths) => {
        for (let i = 0; i < expressIDs.length; i++) {
          const type = types[i];
          if (type === FILE_DESCRIPTION || type === FILE_NAME || type === FILE_SCHEMA) {
            header = concat(header, part.subarray(offsets[i], offsets[i] + lengths[i]));
            headerRanges.push({ offset: offset + offsets[i], length: lengths[i] });
          } else if (expressIDs[i] !== 0) lines.push(expressIDs[i], type, offset + offsets[i], lengths[i]);
        }
      });
      if (used === -2) throw new Error(`Express IDs over ${0xffffffff} are not supported`);
      if (used < 0) throw new Error("Malformed IFC file");
      offset += used;
      part = part.slice(used);
      size = Math.max(partSize, part.byteLength);
    }
    return new LineIndex(source, offset + part.byteLength, sortLines(lines), header, headerRanges);
  }

  /**
   * Creates an index from what `save` returned, without reading the whole file again. Does not need
   * `IfcAPI.Init`.
   *
   * Checks that the source has the size and the header lines, which include the time stamp of the file, that it
   * had when it was indexed. This does not find every change: use a key for a source that may be edited in place.
   * @param source the file that was indexed, see `IfcAPI.CreateLineIndex`
   * @param data what `save` returned. It is copied.
   * @param key has to be the key that was given to `save`, if any
   * @throws if the data is damaged or of another version, or if the source is not the file that was indexed.
   * Use `IfcAPI.CreateLineIndex` then.
   */
  static async load(source: LineSource, data: Uint8Array, key = ""): Promise<LineIndex> {
    // a copy is aligned, as the columns have to be
    const bytes = new Uint8Array(data);
    if (bytes.byteLength < PRELUDE_SIZE || SIGNATURE.some((byte, i) => bytes[i] !== byte)) {
      throw new Error("Not a line index, or one of another version");
    }
    const [sourceSize, count, headerCount, keySize] = new Float64Array(bytes.buffer, 8, 4);
    const offsetsStart = PRELUDE_SIZE + headerCount * 16;
    const idsStart = offsetsStart + count * 8;
    const headerStart = idsStart + count * 12;
    if (!(headerStart <= bytes.byteLength)) throw new Error("Damaged line index");
    const ranges = new Float64Array(bytes.buffer, PRELUDE_SIZE, headerCount * 2);
    const headerRanges = Array.from({ length: headerCount }, (_, i) => ({
      offset: ranges[2 * i],
      length: ranges[2 * i + 1],
    }));
    const keyStart = headerRanges.reduce((position, { length }) => position + length, headerStart);
    if (keyStart + keySize !== bytes.byteLength) throw new Error("Damaged line index");
    if (new TextDecoder().decode(bytes.subarray(keyStart)) !== key) throw new Error(OTHER_SOURCE);

    const lines = new LineColumns(0);
    lines.count = count;
    lines.offsets = new Float64Array(bytes.buffer, offsetsStart, count);
    lines.expressIDs = new Uint32Array(bytes.buffer, idsStart, count);
    lines.types = new Uint32Array(bytes.buffer, idsStart + count * 4, count);
    lines.lengths = new Uint32Array(bytes.buffer, idsStart + count * 8, count);
    const index = new LineIndex(source, sourceSize, lines, bytes.subarray(headerStart, keyStart), headerRanges);
    await index.checkSource(source);
    return index;
  }

  /**
   * Gets the index as bytes, to store it or to send it to a worker, and create it again with `load`.
   * Takes 20 bytes per line. Does not include the source.
   * @param key tells versions of the source apart, for example its modification date, ETag or hash. `load` fails
   * if it is given another one.
   */
  save(key = ""): Uint8Array {
    const keyBytes = new TextEncoder().encode(key);
    const { count, offsets, expressIDs, types, lengths } = this.lines;
    const ranges = this.headerRanges.flatMap(({ offset, length }) => [offset, length]);
    const columns = [
      SIGNATURE,
      new Float64Array([this.sourceSize, count, this.headerRanges.length, keyBytes.byteLength, ...ranges]),
      offsets,
      expressIDs,
      types,
      lengths,
      this.header,
      keyBytes,
    ];
    const result = new Uint8Array(columns.reduce((size, column) => size + column.byteLength, 0));
    let position = 0;
    for (const column of columns) {
      result.set(new Uint8Array(column.buffer, column.byteOffset, column.byteLength), position);
      position += column.byteLength;
    }
    return result;
  }

  /** Number of lines, not counting header lines */
  get size(): number {
    return this.lines.count;
  }

  /** Highest express ID, or 0 if there are no lines */
  getMaxExpressID(): number {
    return this.size === 0 ? 0 : this.lines.expressIDs[this.size - 1];
  }

  /** All express IDs, ascending. A view into the index: do not modify it. */
  getAllLines(): Uint32Array {
    return this.lines.expressIDs;
  }

  /** Type code of a line, or 0 if the file has no such line */
  getLineType(expressID: number): number {
    const i = this.find(expressID);
    return i === -1 ? 0 : this.lines.types[i];
  }

  /** Express IDs of the lines of a type, ascending. Does not include subtypes. */
  getLineIDsWithType(type: number): number[] {
    const { expressIDs, types } = this.lines;
    const result: number[] = [];
    for (let i = 0; i < this.size; i++) if (types[i] === type) result.push(expressIDs[i]);
    return result;
  }

  /** Express IDs of the lines of a type, in the order they have in the file */
  getLineIDsInFileOrder(type: number): number[] {
    const { expressIDs, types, offsets } = this.lines;
    const found: number[] = [];
    for (let i = 0; i < this.size; i++) if (types[i] === type) found.push(i);
    return found.sort((a, b) => offsets[a] - offsets[b]).map((i) => expressIDs[i]);
  }

  /** Byte range of a line in the source, or undefined if the file has no such line */
  getLineRange(expressID: number): LineRange | undefined {
    const i = this.find(expressID);
    return i === -1 ? undefined : { offset: this.lines.offsets[i], length: this.lines.lengths[i] };
  }

  /** Reads the bytes of a line from the source, or undefined if the file has no such line */
  async readLine(expressID: number): Promise<Uint8Array | undefined> {
    const range = this.getLineRange(expressID);
    return range && this.reader.read([range]);
  }

  /** Reads the bytes of lines from the source, one after the other. Leaves out lines the file does not have. */
  readLines(expressIDs: number[]): Promise<Uint8Array> {
    const ranges = expressIDs.map((id) => this.getLineRange(id));
    return this.reader.read(ranges.filter((range): range is LineRange => range !== undefined));
  }

  private async checkSource(source: LineSource) {
    // the last byte has to be there, and none after it
    const start = Math.max(this.sourceSize - 1, 0);
    const end = await readSource(source, start, 2);
    let same = start + end.byteLength === this.sourceSize;
    if (same) {
      const header = await this.reader.read(this.headerRanges);
      same = header.every((byte, i) => byte === this.header[i]);
    }
    if (!same) throw new Error(OTHER_SOURCE);
  }

  private find(expressID: number): number {
    const ids = this.lines.expressIDs;
    let low = 0;
    let high = this.size - 1;
    while (low <= high) {
      const middle = (low + high) >>> 1;
      if (ids[middle] === expressID) return middle;
      if (ids[middle] < expressID) low = middle + 1;
      else high = middle - 1;
    }
    return -1;
  }
}
