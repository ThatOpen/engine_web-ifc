/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

import { FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA } from "../ifc-schema";
import { type LineRange, type LineSource, PagedReader, readSource } from "./line-reader";

const PART_SIZE = 4 * 1024 * 1024;

/** Starts what `export` returns: "IFCLIDX" */
const SIGNATURE = new Uint8Array([0x49, 0x46, 0x43, 0x4c, 0x49, 0x44, 0x58]);
/**
 * Follows the signature, in one byte. Increase it when the format changes, and when a fix of the parser changes what an
 * index has, so that old ones are refused.
 */
const FORMAT_VERSION = 1;
/** The signature, the version, and the numbers that say how long the parts after them are */
const PRELUDE_SIZE = 48;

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
    onLines: (
      expressIDs: Uint32Array,
      types: Uint32Array,
      offsets: Uint32Array,
      lengths: Uint32Array,
      referenceCounts: Uint32Array,
      references: Uint32Array
    ) => void
  ): number;
}

/** Where a line is, and what it is */
interface LinePosition {
  expressID: number;
  type: number;
  offset: number;
  length: number;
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

  push({ expressID, type, offset, length }: LinePosition) {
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

/** What each line refers to: the references of slot `i` are those from `starts[i]` to `starts[i + 1]` */
class LineReferences {
  starts: Uint32Array;
  ids: Uint32Array;

  constructor(lineCapacity: number, idCapacity: number) {
    this.starts = new Uint32Array(lineCapacity + 1);
    this.ids = new Uint32Array(idCapacity);
  }

  get(slot: number): Uint32Array {
    return this.ids.subarray(this.starts[slot], this.starts[slot + 1]);
  }

  /** Sets the references of a slot. Slots have to be set in order. */
  set(slot: number, ids: Uint32Array) {
    const start = this.starts[slot];
    const end = start + ids.length;
    if (slot + 1 >= this.starts.length) this.starts = grow(this.starts, Math.ceil(slot * 1.5) + 2);
    if (end > this.ids.length) this.ids = grow(this.ids, Math.max(end, Math.ceil(start * 1.5)));
    this.ids.set(ids, start);
    this.starts[slot + 1] = end;
  }
}

function grow(array: Uint32Array, length: number) {
  const result = new Uint32Array(length);
  result.set(array);
  return result;
}

function concat(a: Uint8Array, b: Uint8Array) {
  const result = new Uint8Array(a.byteLength + b.byteLength);
  result.set(a);
  result.set(b, a.byteLength);
  return result;
}

/**
 * Sorts lines by express ID, keeping the last of those that share one, as the loader does.
 * The result takes no more memory than it needs.
 */
function sortLines(
  lines: LineColumns,
  references?: LineReferences
): { lines: LineColumns; references?: LineReferences } {
  const ids = lines.expressIDs;
  let sorted = true;
  for (let i = 1; i < lines.count && sorted; i++) sorted = ids[i - 1] < ids[i];
  if (sorted) {
    lines.resize(lines.count);
    if (references) {
      references.starts = references.starts.slice(0, lines.count + 1);
      references.ids = references.ids.slice(0, references.starts[lines.count]);
    }
    return { lines, references };
  }
  const order = sortSlots(new Uint32Array(lines.count).map((_, i) => i), ids);
  const kept = order.filter((line, i) => i + 1 === order.length || ids[order[i + 1]] !== ids[line]);

  const result = new LineColumns(kept.length);
  let size = 0;
  for (const line of kept) {
    result.push({
      expressID: ids[line],
      type: lines.types[line],
      offset: lines.offsets[line],
      length: lines.lengths[line],
    });
    if (references) size += references.get(line).length;
  }
  if (!references) return { lines: result };
  const sortedReferences = new LineReferences(kept.length, size);
  kept.forEach((line, i) => sortedReferences.set(i, references.get(line)));
  return { lines: result, references: sortedReferences };
}

/**
 * Sorts slots by their key, a whole number. Slots with the same key stay in the order they were in. A radix sort, as
 * sorting a million slots with a comparator takes several times as long.
 * @param slots may be modified
 */
function sortSlots(slots: Uint32Array, keys: Uint32Array | Float64Array): Uint32Array {
  const RADIX = 2048;
  let max = 0;
  for (let i = 0; i < slots.length; i++) max = Math.max(max, keys[slots[i]]);
  let sorted = slots;
  let next: Uint32Array = new Uint32Array(slots.length);
  /** where the slots with each digit go */
  const positions = new Uint32Array(RADIX + 1);
  // a division and not a shift, as offsets can exceed 32 bits
  for (let unit = 1; unit <= max; unit *= RADIX) {
    positions.fill(0);
    for (let i = 0; i < sorted.length; i++) positions[(Math.floor(keys[sorted[i]] / unit) % RADIX) + 1]++;
    for (let digit = 1; digit < RADIX; digit++) positions[digit] += positions[digit - 1];
    for (let i = 0; i < sorted.length; i++) {
      next[positions[Math.floor(keys[sorted[i]] / unit) % RADIX]++] = sorted[i];
    }
    [sorted, next] = [next, sorted];
  }
  return sorted;
}

/** Position of an express ID in ascending ones, or -1 */
function findExpressID(ids: Uint32Array, expressID: number): number {
  let low = 0;
  let high = ids.length - 1;
  while (low <= high) {
    const middle = (low + high) >>> 1;
    if (ids[middle] === expressID) return middle;
    if (ids[middle] < expressID) low = middle + 1;
    else high = middle - 1;
  }
  return -1;
}

/**
 * Some of the lines of an index. Takes one bit for each line of the index, where a `Set` takes about 20 bytes for each
 * line that it has, and cannot have more than 16.7 million.
 */
export class LineSet implements Iterable<number> {
  private readonly expressIDs: Uint32Array;
  private readonly bits: Uint32Array;
  private count = 0;

  /** @ignore */
  constructor(index: FileIndex) {
    this.expressIDs = index.getAllLines();
    this.bits = new Uint32Array(Math.ceil(this.expressIDs.length / 32));
  }

  /** Number of lines in the set */
  get size(): number {
    return this.count;
  }

  has(expressID: number): boolean {
    const i = findExpressID(this.expressIDs, expressID);
    return i !== -1 && (this.bits[i >>> 5] & (1 << (i & 31))) !== 0;
  }

  /** Adds a line. Returns false if the set has it already, or if the file has no such line. */
  add(expressID: number): boolean {
    return this.addSlot(findExpressID(this.expressIDs, expressID));
  }

  /**
   * Adds the line at a position in the index, or none if it is -1
   * @ignore
   */
  addSlot(slot: number): boolean {
    if (slot === -1 || this.bits[slot >>> 5] & (1 << (slot & 31))) return false;
    this.bits[slot >>> 5] |= 1 << (slot & 31);
    this.count++;
    return true;
  }

  /** Express IDs, ascending */
  *[Symbol.iterator](): IterableIterator<number> {
    for (let word = 0; word < this.bits.length; word++) {
      // takes the lowest bit until there is none
      for (let bits = this.bits[word]; bits !== 0; bits &= bits - 1) {
        yield this.expressIDs[word * 32 + 31 - Math.clz32(bits & -bits)];
      }
    }
  }
}

interface CreateOptions {
  /** Keep what each line refers to, for `FileIndex.getReferences`. Takes 4 bytes per line and 4 per reference. */
  references?: boolean;
  /** Tells versions of the source apart, for example its modification date, ETag or hash. Kept in the index. */
  key?: string;
  /** Bytes to read at a time while indexing. More are read if a line is longer than that. */
  partSize?: number;
}

/** What an index is made of */
interface FileIndexParts {
  source: LineSource;
  /** bytes in the source */
  sourceSize: number;
  lines: LineColumns;
  header: Uint8Array;
  headerRanges: LineRange[];
  key?: string;
  references?: LineReferences;
}

/**
 * Where each line of an IFC file is, so that lines can be read when needed instead of holding the
 * file in memory. Takes 20 bytes per line, without references. Created by `create`, or from a saved index by `load`.
 * Not part of the public API: `IncrementalReader` gives what users need of it.
 */
export class FileIndex {
  /** The header lines of the file: FILE_DESCRIPTION, FILE_NAME and FILE_SCHEMA, one after the other */
  readonly header: Uint8Array;
  private readonly headerRanges: LineRange[];
  /** The key that the index was created with, if any */
  readonly key?: string;
  /** bytes in the source */
  private readonly sourceSize: number;
  private readonly lines: LineColumns;
  private readonly references?: LineReferences;
  private readonly reader: PagedReader;

  private constructor({ source, sourceSize, lines, header, headerRanges, key, references }: FileIndexParts) {
    this.key = key;
    this.header = header;
    this.headerRanges = headerRanges;
    this.sourceSize = sourceSize;
    this.lines = lines;
    this.references = references;
    this.reader = new PagedReader(source);
  }

  /** Creates an index by reading the whole file once, in parts */
  static async create(
    source: LineSource,
    scanner: LineScanner,
    { key, references: keepReferences = false, partSize = PART_SIZE }: CreateOptions = {}
  ): Promise<FileIndex> {
    const lines = new LineColumns(4096);
    const references = keepReferences ? new LineReferences(4096, 4096) : undefined;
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
      const used = scanner.ScanLines(part, isLast, (expressIDs, types, offsets, lengths, counts, ids) => {
        let start = 0;
        for (let i = 0; i < expressIDs.length; start += counts[i++]) {
          const type = types[i];
          if (type === FILE_DESCRIPTION || type === FILE_NAME || type === FILE_SCHEMA) {
            header = concat(header, part.subarray(offsets[i], offsets[i] + lengths[i]));
            headerRanges.push({ offset: offset + offsets[i], length: lengths[i] });
          } else if (expressIDs[i] !== 0) {
            references?.set(lines.count, ids.subarray(start, start + counts[i]));
            lines.push({ expressID: expressIDs[i], type, offset: offset + offsets[i], length: lengths[i] });
          }
        }
      });
      if (used === -2) throw new Error(`Express IDs over ${0xffffffff} are not supported`);
      if (used < 0) throw new Error("Malformed IFC file");
      offset += used;
      part = part.slice(used);
      size = Math.max(partSize, part.byteLength);
    }
    const result = sortLines(lines, references);
    return new FileIndex({
      ...result,
      source,
      sourceSize: offset + part.byteLength,
      header,
      headerRanges,
      key,
    });
  }

  /**
   * Creates an index from what `export` returned, without reading the whole file again.
   *
   * Checks that the source has the size and the header lines, which include the time stamp of the file, that it
   * had when it was indexed. This does not find every change: use a key for a source that may be edited in place.
   * @param source the file that was indexed, a Blob or a callback
   * @param data what `export` returned. It is copied.
   * @param options.key has to be the key that the index was created with. Not checked if left out.
   * @throws if the data is damaged or in the format of another version, or if the source is not the file that was indexed.
   * Use `create` then.
   */
  static async load(source: LineSource, data: Uint8Array, { key }: { key?: string } = {}): Promise<FileIndex> {
    // a copy is aligned, as the columns have to be
    const bytes = new Uint8Array(data);
    if (SIGNATURE.some((byte, i) => bytes[i] !== byte)) throw new Error("Not a file index");
    const version = bytes[SIGNATURE.length];
    if (version !== undefined && version !== FORMAT_VERSION) {
      throw new Error(
        `The file index has format version ${version}, but this version of web-ifc reads version ${FORMAT_VERSION}`
      );
    }
    if (bytes.byteLength < PRELUDE_SIZE) throw new Error("Damaged file index");
    // the size of the key and the number of references are -1 if the index does not have them
    const [sourceSize, count, headerCount, keySize, referenceCount] = new Float64Array(bytes.buffer, 8, 5);
    const offsetsStart = PRELUDE_SIZE + headerCount * 16;
    const idsStart = offsetsStart + count * 8;
    const startsStart = idsStart + count * 12;
    const headerStart = startsStart + (referenceCount < 0 ? 0 : (count + 1 + referenceCount) * 4);
    if (!(headerStart <= bytes.byteLength)) throw new Error("Damaged file index");
    const ranges = new Float64Array(bytes.buffer, PRELUDE_SIZE, headerCount * 2);
    const headerRanges = Array.from({ length: headerCount }, (_, i) => ({
      offset: ranges[2 * i],
      length: ranges[2 * i + 1],
    }));
    const keyStart = headerRanges.reduce((position, { length }) => position + length, headerStart);
    if (keyStart + Math.max(keySize, 0) !== bytes.byteLength) throw new Error("Damaged file index");
    const savedKey = keySize < 0 ? undefined : new TextDecoder().decode(bytes.subarray(keyStart));
    if (key !== undefined && key !== savedKey) {
      throw new Error(savedKey === undefined ? "The file index has no key to check" : OTHER_SOURCE);
    }

    const lines = new LineColumns(0);
    lines.count = count;
    lines.offsets = new Float64Array(bytes.buffer, offsetsStart, count);
    lines.expressIDs = new Uint32Array(bytes.buffer, idsStart, count);
    lines.types = new Uint32Array(bytes.buffer, idsStart + count * 4, count);
    lines.lengths = new Uint32Array(bytes.buffer, idsStart + count * 8, count);
    let references: LineReferences | undefined;
    if (referenceCount >= 0) {
      references = new LineReferences(0, 0);
      references.starts = new Uint32Array(bytes.buffer, startsStart, count + 1);
      references.ids = new Uint32Array(bytes.buffer, startsStart + (count + 1) * 4, referenceCount);
    }
    const header = bytes.subarray(headerStart, keyStart);
    const index = new FileIndex({ source, sourceSize, lines, header, headerRanges, key: savedKey, references });
    await index.checkSource(source);
    return index;
  }

  /**
   * Gets the index as bytes, to store it or to send it to a worker, and create it again with `load`.
   * Takes 20 bytes per line, without references. Does not include the source.
   */
  export(): Uint8Array {
    const keyBytes = new TextEncoder().encode(this.key);
    const { count, offsets, expressIDs, types, lengths } = this.lines;
    const ranges = this.headerRanges.flatMap(({ offset, length }) => [offset, length]);
    const { references } = this;
    const columns = [
      SIGNATURE,
      new Uint8Array([FORMAT_VERSION]),
      new Float64Array([
        this.sourceSize,
        count,
        this.headerRanges.length,
        this.key === undefined ? -1 : keyBytes.byteLength,
        references ? references.ids.length : -1,
        ...ranges,
      ]),
      offsets,
      expressIDs,
      types,
      lengths,
      ...(references ? [references.starts, references.ids] : []),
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

  /** Whether the index has the references of the lines */
  get hasReferences(): boolean {
    return this.references !== undefined;
  }

  /**
   * Express IDs that a line refers to, in the order they have in the line. One that it refers to twice is there twice,
   * and the file may not have a line for each. Empty if the file has no such line. A view into the index: do not modify it.
   * @throws if the index was created without the `references` option
   */
  getReferences(expressID: number): Uint32Array {
    const references = this.requireReferences();
    const i = this.find(expressID);
    return i === -1 ? new Uint32Array(0) : references.get(i);
  }

  /**
   * Finds lines, those they refer to, and so on. Does not read the source.
   * @param expressIDs lines to start from, in any order
   * @throws if the index was created without the `references` option
   */
  collect(expressIDs: Iterable<number>): LineSet {
    const { starts, ids } = this.requireReferences();
    const found = new LineSet(this);
    // slots and not express IDs, so that each line is looked up once
    const next: number[] = [];
    const add = (expressID: number) => {
      const slot = this.find(expressID);
      if (found.addSlot(slot)) next.push(slot);
    };
    for (const expressID of expressIDs) add(expressID);
    while (next.length > 0) {
      const slot = next.pop()!;
      for (let i = starts[slot]; i < starts[slot + 1]; i++) add(ids[i]);
    }
    return found;
  }

  private requireReferences(): LineReferences {
    if (!this.references) throw new Error("The file index has no references: create the reader with { index: { references: true } }");
    return this.references;
  }

  /** Express IDs of the lines of a type, ascending. Does not include subtypes. */
  getLineIDsWithType(type: number): number[] {
    const { expressIDs, types } = this.lines;
    const result: number[] = [];
    for (let i = 0; i < this.size; i++) if (types[i] === type) result.push(expressIDs[i]);
    return result;
  }

  /**
   * Express IDs of lines, in the order they have in the file
   * @param type only the lines of this type, not including subtypes
   */
  getLineIDsInFileOrder(type?: number): Uint32Array {
    const { expressIDs, types, offsets } = this.lines;
    const found = new Uint32Array(this.size);
    let count = 0;
    let sorted = true;
    for (let i = 0; i < this.size; i++) {
      if (type !== undefined && types[i] !== type) continue;
      if (count > 0 && offsets[found[count - 1]] > offsets[i]) sorted = false;
      found[count++] = i;
    }
    const slots = found.slice(0, count);
    return (sorted ? slots : sortSlots(slots, offsets)).map((i) => expressIDs[i]);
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
  readLines(expressIDs: ArrayLike<number>): Promise<Uint8Array> {
    const { offsets, lengths } = this.lines;
    const ranges: LineRange[] = [];
    let last: LineRange | undefined;
    for (let i = 0; i < expressIDs.length; i++) {
      const slot = this.find(expressIDs[i]);
      if (slot === -1) continue;
      // lines that follow each other without anything between them are one range
      if (last && last.offset + last.length === offsets[slot]) last.length += lengths[slot];
      else ranges.push((last = { offset: offsets[slot], length: lengths[slot] }));
    }
    return this.reader.read(ranges);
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
    return findExpressID(this.lines.expressIDs, expressID);
  }
}
