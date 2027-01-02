/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

/**
 * Where lines are read from. A `Blob` or `File` is read in place in browsers, workers and Node, where
 * `fs.openAsBlob` opens a file. Anything else that has the bytes can be a callback, with the
 * signature of `ModelLoadCallback`, that may return a promise.
 */
export type LineSource =
  | Blob
  | ((offset: number, size: number) => Uint8Array | Promise<Uint8Array>);

/** A range of bytes in a source */
export interface LineRange {
  offset: number;
  length: number;
}

/**
 * Reads up to `size` bytes at `offset`: fewer only at the end of the source.
 * A callback may return less than it was asked for; only an empty read means the source ended.
 */
export async function readSource(source: LineSource, offset: number, size: number): Promise<Uint8Array> {
  if (typeof source !== "function") {
    return new Uint8Array(await source.slice(offset, offset + size).arrayBuffer());
  }
  const bytes = new Uint8Array(size);
  let length = 0;
  while (length < size) {
    const part = (await source(offset + length, size - length)).subarray(0, size - length);
    if (part.byteLength === 0) break;
    bytes.set(part, length);
    length += part.byteLength;
  }
  return bytes.subarray(0, length);
}

/** Number of pages that are read at the same time */
const MAX_READS = 64;

/**
 * Reads ranges of a source through a cache of the most recently used pages, as lines are much smaller
 * than what is worth reading, and lines that are used together are often close to each other.
 */
export class PagedReader {
  // a Map iterates in insertion order: re-inserting on use keeps the least recently used page first
  private readonly pages = new Map<number, Promise<Uint8Array>>();
  private readonly source: LineSource;
  private readonly pageSize: number;
  private readonly maxPages: number;

  constructor(source: LineSource, pageSize = 64 * 1024, maxPages = 512) {
    this.source = source;
    this.pageSize = pageSize;
    this.maxPages = maxPages;
  }

  /** Reads ranges, one after the other in the result. Only holds some of the pages at a time, however many it needs. */
  async read(ranges: LineRange[]): Promise<Uint8Array> {
    const { pageSize } = this;
    /** what to copy from each page: where it starts in the page, its length, and where it goes in the result */
    const pieces = new Map<number, number[]>();
    let size = 0;
    for (const { offset, length } of ranges) {
      for (let read = 0; read < length; ) {
        const index = Math.floor((offset + read) / pageSize);
        const start = offset + read - index * pageSize;
        const count = Math.min(pageSize - start, length - read);
        const piece = pieces.get(index);
        if (piece) piece.push(start, count, size + read);
        else pieces.set(index, [start, count, size + read]);
        read += count;
      }
      size += length;
    }

    const bytes = new Uint8Array(size);
    // shared, so that each page is read once
    const remaining = pieces.entries();
    const readPages = async () => {
      for (const [index, piece] of remaining) {
        const page = await this.getPage(index);
        for (let i = 0; i < piece.length; i += 3) {
          bytes.set(page.subarray(piece[i], piece[i] + piece[i + 1]), piece[i + 2]);
        }
      }
    };
    await Promise.all(Array.from({ length: Math.min(MAX_READS, pieces.size) }, readPages));
    return bytes;
  }

  private getPage(index: number): Promise<Uint8Array> {
    let page = this.pages.get(index);
    if (page) this.pages.delete(index);
    else {
      page = readSource(this.source, index * this.pageSize, this.pageSize);
      // a read that failed can be tried again
      page.catch(() => this.pages.delete(index));
      if (this.pages.size >= this.maxPages) this.pages.delete(this.pages.keys().next().value!);
    }
    this.pages.set(index, page);
    return page;
  }
}
