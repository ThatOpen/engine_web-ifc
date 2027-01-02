import {
  IfcAPI,
  LoaderSettings,
  ms,
  FILE_SCHEMA,
  IFCMATERIALDEFINITIONREPRESENTATION,
  IFCPROJECT,
  IFCRELAGGREGATES,
  IFCRELASSOCIATESMATERIAL,
  IFCRELDEFINESBYTYPE,
  IFCRELVOIDSELEMENT,
  IFCSTYLEDITEM,
} from "../../dist/web-ifc-api";
import { isDisplayed, readFromParts } from "./web-ifc-incremental";

// PROTOTYPE. Does what web-ifc-incremental.ts does, with the index in IndexedDB instead of in memory. It is written
// while the file is scanned, and only the records that are needed are read back. So no part of it has to be in memory as
// a whole, and a file that was indexed before is not scanned again.
//
// IncrementalReader cannot do this, as its lookups are synchronous. This uses ScanLines, which is internal to web-ifc.

/** Bytes of the file to scan at a time */
const PART_SIZE = 4 * 1024 * 1024;
/** Lines that are further apart are not read together */
const MAX_GAP = 64 * 1024;
/** Bytes of records to keep in memory, of those that were used last */
const CACHE_SIZE = 32 * 1024 * 1024;
/** Number of records to ask for at a time */
const MAX_READS = 256;
/** A line of the file can only be in one part, so there is one key for each part that has lines of a group */
const MAX_PARTS = 2 ** 20;
const DATABASE_PREFIX = "web-ifc index: ";

/** Where a line is, and what it is. `references` is only valid during the call. */
type VisitLine = (expressID: number, offset: number, length: number, references: Uint32Array) => void;

const result = <T>(request: IDBRequest<T>) =>
  new Promise<T>((resolve, reject) => {
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });

const committed = (transaction: IDBTransaction) =>
  new Promise<void>((resolve, reject) => {
    transaction.oncomplete = () => resolve();
    transaction.onabort = () => reject(transaction.error ?? new Error("The index could not be written"));
  });

/** Waits until no other tab has the database open, which is only while it opens a file */
const deleteDatabase = (name: string) => result(indexedDB.deleteDatabase(name));

interface IndexInfo {
  /** the FILE_SCHEMA line of the file */
  schema: Uint8Array;
  lines: number;
  /** bytes of all records */
  size: number;
  records: number;
}

/** The lines of a group of express IDs */
interface Group {
  /**
   * For each line its express ID, its offset in the file (low and high 32 bits), its length, the number of its references,
   * and these references
   */
  rows: Uint32Array;
  /** where the row of each express ID of the group starts, or -1 */
  starts: Int32Array;
}

/**
 * An index of the lines of a file, in IndexedDB:
 * - "groups" has the lines, `groupSize` express IDs in each record. With 1, each line has its own record. Lines can be
 *   in any order in the file: each part of it writes its own record for a group, and these are put together when read.
 * - "types" has the express IDs of each type, in one record for each part
 * - "info" is written last, so an index without it is not complete
 */
class StoredIndex {
  private readonly cache = new Map<number, Group>();
  private cached = 0;
  /** most bytes that were in the cache */
  peakCacheSize = 0;
  recordsRead = 0;

  private constructor(private readonly database: IDBDatabase, private readonly groupSize: number, readonly info: IndexInfo) {}

  /** Opens the index of a file if there is one, and creates it otherwise. Only the last index is kept. */
  static async open(api: IfcAPI, file: File, groupSize: number): Promise<{ index: StoredIndex; isNew: boolean }> {
    const name = `${DATABASE_PREFIX}${[file.name, file.size, file.lastModified, groupSize].join(", ")}`;
    for (const other of await indexedDB.databases()) {
      if (other.name?.startsWith(DATABASE_PREFIX) && other.name !== name) await deleteDatabase(other.name);
    }
    const connect = () => {
      const request = indexedDB.open(name, 1);
      request.onupgradeneeded = () => {
        for (const store of ["groups", "types", "info"]) request.result.createObjectStore(store);
      };
      return result(request);
    };
    let database = await connect();
    const info: IndexInfo | undefined = await result(database.transaction("info").objectStore("info").get(0));
    if (info) return { index: new StoredIndex(database, groupSize, info), isNew: false };
    // there may be part of an index, if the page was closed while it was written
    database.close();
    await deleteDatabase(name);
    database = await connect();
    try {
      return { index: new StoredIndex(database, groupSize, await writeIndex(api, file, database, groupSize)), isNew: true };
    } catch (error) {
      database.close();
      await deleteDatabase(name);
      throw error;
    }
  }

  close() {
    this.database.close();
  }

  /** All types that the file has */
  async getTypes(): Promise<number[]> {
    const keys = (await result(this.database.transaction("types").objectStore("types").getAllKeys())) as [number, number][];
    return [...new Set(keys.map(([type]) => type))];
  }

  async getLineIDsWithType(type: number): Promise<number[]> {
    const range = IDBKeyRange.bound([type, 0], [type, MAX_PARTS]);
    const parts: Uint32Array[] = await result(this.database.transaction("types").objectStore("types").getAll(range));
    return parts.flatMap((ids) => [...ids]);
  }

  /** Calls `visit` for each of the lines that the file has, in ascending order of their express IDs */
  async visitLines(expressIDs: number[], visit: VisitLine) {
    const sorted = Uint32Array.from(expressIDs).sort();
    for (let i = 0; i < sorted.length; ) {
      // the lines of some groups at a time, so that the cache does not have to hold them all
      const start = i;
      const keys: number[] = [];
      for (; i < sorted.length; i++) {
        const key = Math.floor(sorted[i] / this.groupSize);
        if (key === keys[keys.length - 1]) continue;
        if (keys.length === MAX_READS) break;
        keys.push(key);
      }
      const groups = await this.getGroups(keys);
      for (let j = start; j < i; j++) {
        const expressID = sorted[j];
        const { rows, starts } = groups.get(Math.floor(expressID / this.groupSize))!;
        const row = starts[expressID % this.groupSize];
        if (row === -1) continue;
        const offset = rows[row + 1] + rows[row + 2] * 2 ** 32;
        visit(expressID, offset, rows[row + 3], rows.subarray(row + 5, row + 5 + rows[row + 4]));
      }
    }
  }

  private async getGroups(keys: number[]): Promise<Map<number, Group>> {
    const groups = new Map<number, Group>();
    const missing: number[] = [];
    for (const key of keys) {
      const group = this.cache.get(key);
      if (!group) {
        missing.push(key);
        continue;
      }
      // a Map keeps the order in which entries were set: the first one was used the longest time ago
      this.cache.delete(key);
      this.cache.set(key, group);
      groups.set(key, group);
    }
    if (missing.length > 0) {
      const store = this.database.transaction("groups").objectStore("groups");
      await Promise.all(
        missing.map(async (key) => {
          const range = IDBKeyRange.bound(key * MAX_PARTS, (key + 1) * MAX_PARTS, false, true);
          const group = this.toGroup(await result(store.getAll(range)));
          groups.set(key, group);
          this.cache.set(key, group);
          this.cached += group.rows.byteLength + group.starts.byteLength;
        })
      );
      this.peakCacheSize = Math.max(this.peakCacheSize, this.cached);
      for (const [key, { rows, starts }] of this.cache) {
        if (this.cached <= CACHE_SIZE) break;
        this.cache.delete(key);
        this.cached -= rows.byteLength + starts.byteLength;
      }
    }
    return groups;
  }

  private toGroup(records: Uint32Array[]): Group {
    this.recordsRead += records.length;
    let rows = records[0] ?? new Uint32Array(0);
    if (records.length > 1) {
      rows = new Uint32Array(records.reduce((size, { length }) => size + length, 0));
      let size = 0;
      for (const record of records) {
        rows.set(record, size);
        size += record.length;
      }
    }
    const starts = new Int32Array(this.groupSize).fill(-1);
    // the last line that has an express ID is the one that counts, as in an open model
    for (let row = 0; row < rows.length; row += 5 + rows[row + 4]) starts[rows[row] % this.groupSize] = row;
    return { rows, starts };
  }
}

/** Scans the file, and writes what it finds before going on, so that only a few parts are in memory */
async function writeIndex(api: IfcAPI, file: Blob, database: IDBDatabase, groupSize: number): Promise<IndexInfo> {
  const info: IndexInfo = { schema: new Uint8Array(0), lines: 0, size: 0, records: 0 };
  /** the part before, which may still be being written */
  let writing = Promise.resolve();
  let offset = 0;
  let size = PART_SIZE;
  for (let part = 0, isLast = false; !isLast; part++) {
    const bytes = new Uint8Array(await file.slice(offset, offset + size).arrayBuffer());
    isLast = offset + size >= file.size;
    const groups = new Map<number, number[]>();
    const types = new Map<number, number[]>();
    const used: number = api.wasmModule.ScanLines(
      bytes,
      isLast,
      (ids: Uint32Array, typeCodes: Uint32Array, offsets: Uint32Array, lengths: Uint32Array, counts: Uint32Array, references: Uint32Array) => {
        let key = -1;
        let rows: number[] = [];
        for (let i = 0, next = 0; i < ids.length; next += counts[i++]) {
          if (typeCodes[i] === FILE_SCHEMA) info.schema = bytes.slice(offsets[i], offsets[i] + lengths[i]);
          if (ids[i] === 0) continue;
          if (Math.floor(ids[i] / groupSize) !== key) {
            key = Math.floor(ids[i] / groupSize);
            rows = groups.get(key) ?? [];
            groups.set(key, rows);
          }
          const position = offset + offsets[i];
          rows.push(ids[i], position % 2 ** 32, Math.floor(position / 2 ** 32), lengths[i], counts[i]);
          for (let j = next; j < next + counts[i]; j++) rows.push(references[j]);
          const ofType = types.get(typeCodes[i]);
          if (ofType) ofType.push(ids[i]);
          else types.set(typeCodes[i], [ids[i]]);
          info.lines++;
        }
      }
    );
    if (used < 0) throw new Error("The file is malformed, or has express IDs over 32 bits");

    await writing;
    // it does not have to be safe from a power cut: an index can be created again
    const transaction = database.transaction(["groups", "types"], "readwrite", { durability: "relaxed" });
    const put = (store: string, key: IDBValidKey, values: number[]) => {
      const record = Uint32Array.from(values);
      info.size += record.byteLength;
      info.records++;
      transaction.objectStore(store).put(record, key);
    };
    for (const [key, rows] of groups) put("groups", key * MAX_PARTS + part, rows);
    for (const [type, ids] of types) put("types", [type, part], ids);
    writing = committed(transaction);
    // the next part may fail before this is awaited
    writing.catch(() => {});

    offset += used;
    // a line may be longer than a part
    size = used === 0 ? size * 2 : PART_SIZE;
  }
  await writing;
  const transaction = database.transaction("info", "readwrite");
  transaction.objectStore("info").put(info, 0);
  await committed(transaction);
  return info;
}

/** A set of express IDs, with one bit for each ID near one that it has */
class IDSet {
  private readonly pages = new Map<number, Uint32Array>();

  has(expressID: number): boolean {
    const page = this.pages.get(expressID >>> 15);
    return page !== undefined && (page[(expressID >>> 5) & 1023] & (1 << (expressID & 31))) !== 0;
  }

  /** Returns false if the set has it already */
  add(expressID: number): boolean {
    if (this.has(expressID)) return false;
    let page = this.pages.get(expressID >>> 15);
    if (!page) this.pages.set(expressID >>> 15, (page = new Uint32Array(1024)));
    page[(expressID >>> 5) & 1023] |= 1 << (expressID & 31);
    return true;
  }
}

/** Finds the lines that are needed to display the file, as in web-ifc-incremental.ts. Returns where they are, in order. */
async function findLinesToDisplay(api: IfcAPI, index: StoredIndex) {
  const found = new IDSet();
  const offsets: number[] = [];
  const lengths: number[] = [];
  const add = (offset: number, length: number) => {
    offsets.push(offset);
    lengths.push(length);
  };
  /** Adds lines, and those they refer to, and so on. The lines of a level are read together. */
  const collect = async (expressIDs: number[]) => {
    for (let level = expressIDs.filter((id) => found.add(id)); level.length > 0; ) {
      const next: number[] = [];
      await index.visitLines(level, (_, offset, length, references) => {
        add(offset, length);
        for (let i = 0; i < references.length; i++) if (found.add(references[i])) next.push(references[i]);
      });
      level = next;
    }
  };

  const roots = [
    ...(await index.getLineIDsWithType(IFCPROJECT)),
    ...(await index.getLineIDsWithType(IFCRELVOIDSELEMENT)),
  ];
  for (const type of await index.getTypes()) {
    if (isDisplayed(api, type)) for (const id of await index.getLineIDsWithType(type)) roots.push(id);
  }
  const materialRelations = await index.getLineIDsWithType(IFCRELASSOCIATESMATERIAL);
  await index.visitLines(materialRelations, (_id, _offset, _length, references) => {
    if (references.length > 0) roots.push(references[references.length - 1]);
  });
  await collect(roots);

  const styles: number[] = [];
  await index.visitLines(await index.getLineIDsWithType(IFCSTYLEDITEM), (id, _offset, _length, references) => {
    if (references.length > 0 && found.has(references[0])) styles.push(id);
  });
  await index.visitLines(
    await index.getLineIDsWithType(IFCMATERIALDEFINITIONREPRESENTATION),
    (id, _offset, _length, references) => {
      if (references.length > 0 && found.has(references[references.length - 1])) styles.push(id);
    }
  );
  await collect(styles);

  // only these lines, and not what they refer to
  const relations = [
    ...materialRelations,
    ...(await index.getLineIDsWithType(IFCRELDEFINESBYTYPE)),
    ...(await index.getLineIDsWithType(IFCRELAGGREGATES)),
  ].filter((id) => found.add(id));
  await index.visitLines(relations, (_, offset, length) => add(offset, length));

  const order = Uint32Array.from(offsets, (_, i) => i).sort((a, b) => offsets[a] - offsets[b]);
  return { offsets: Float64Array.from(order, (i) => offsets[i]), lengths: Uint32Array.from(order, (i) => lengths[i]) };
}

/** Reads lines that are in the order of the file */
async function readLines(file: Blob, { offsets, lengths }: { offsets: Float64Array; lengths: Uint32Array }) {
  const parts: Uint8Array[] = [];
  for (let i = 0; i < offsets.length; ) {
    const first = i;
    const start = offsets[i];
    let end = start;
    let size = 0;
    do {
      end = offsets[i] + lengths[i];
      size += lengths[i++];
    } while (i < offsets.length && offsets[i] - end < MAX_GAP && offsets[i] + lengths[i] - start <= PART_SIZE);
    const bytes = new Uint8Array(await file.slice(start, end).arrayBuffer());
    const lines = new Uint8Array(size);
    let position = 0;
    for (let j = first; j < i; j++) {
      lines.set(bytes.subarray(offsets[j] - start, offsets[j] - start + lengths[j]), position);
      position += lengths[j];
    }
    parts.push(lines);
  }
  return parts;
}

/** As `OpenModelToDisplay`, with the index in IndexedDB. `groupSize` is the number of express IDs in each record. */
export async function OpenModelWithStoredIndex(api: IfcAPI, file: File, groupSize: number, settings?: LoaderSettings) {
  const start = ms();
  const { index, isNew } = await StoredIndex.open(api, file, groupSize);
  try {
    const indexed = ms();
    const lines = await findLinesToDisplay(api, index);
    const found = ms();
    const encoder = new TextEncoder();
    const parts = [
      encoder.encode("ISO-10303-21;HEADER;"),
      index.info.schema,
      encoder.encode("ENDSEC;DATA;"),
      ...(await readLines(file, lines)),
      encoder.encode("ENDSEC;END-ISO-10303-21;"),
    ];
    const read = ms();
    const modelID = api.OpenModelFromCallback(readFromParts(parts), settings);
    const opened = ms();
    return {
      modelID,
      isNew,
      size: parts.reduce((size, part) => size + part.byteLength, 0),
      lines: lines.offsets.length,
      allLines: index.info.lines,
      indexSize: index.info.size,
      records: index.info.records,
      recordsRead: index.recordsRead,
      cacheSize: index.peakCacheSize,
      times: { index: indexed - start, find: found - indexed, read: read - found, open: opened - read },
    };
  } finally {
    index.close();
  }
}
