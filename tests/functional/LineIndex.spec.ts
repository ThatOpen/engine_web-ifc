import * as fs from 'fs';
import * as os from 'os';
import * as path from 'path';
import { IFCSLAB, IFCWALL, IfcAPI, LineIndex, LogLevel, ModelLoadCallback } from '../../dist/web-ifc-api-node.js';

const header = "ISO-10303-21;HEADER;FILE_DESCRIPTION((''),'2;1');FILE_NAME('','',(''),(''),'','','');FILE_SCHEMA(('IFC4'));ENDSEC;DATA;";
const footer = "ENDSEC;END-ISO-10303-21;";
const file = (...lines: string[]) => new TextEncoder().encode(header + lines.join("\n") + footer);
const text = (bytes?: Uint8Array) => bytes && Buffer.from(bytes).toString();

/** serves at most `size` bytes per read, as a callback is allowed to */
const callback = (bytes: Uint8Array, size = Infinity): ModelLoadCallback =>
	(offset, length) => bytes.subarray(offset, offset + Math.min(length, size));

let ifcApi: IfcAPI;

beforeAll(async () => {
	ifcApi = new IfcAPI();
	await ifcApi.Init();
	ifcApi.SetLogLevel(LogLevel.LOG_LEVEL_OFF);
});

/** The loader decides what is a line: the index has to find the same IDs and types. */
function expectSameAsLoader(index: LineIndex, bytes: Uint8Array) {
	const modelID = ifcApi.OpenModel(bytes);
	expect(modelID).toBeGreaterThanOrEqual(0);
	const lines = Array.from(ifcApi.GetAllLines(modelID)).sort((a, b) => a - b);
	expect(Array.from(index.getAllLines())).toEqual(lines);
	expect(index.getMaxExpressID()).toBe(ifcApi.GetMaxExpressID(modelID));
	expect(lines.filter((id) => index.getLineType(id) !== ifcApi.GetLineType(modelID, id))).toEqual([]);
	ifcApi.CloseModel(modelID);
}

describe('LineIndex', () => {
	const lines: [string, string[]][] = [
		["plain lines", ["#1=IFCWALL($);", "#22=IFCSLAB(1.5);"]],
		["blanks around the id and the equals sign", ["#1 = IFCWALL($);", "#2\t=\r\n\tIFCSLAB($);"]],
		["lines over several physical lines", ["#1=IFCWALL('a',\n 'b');", "#2=IFCSLAB($);"]],
		["delimiters in strings", ["#1=IFCWALL('a;b/*c*/#9=IFCSLAB();');", "#2=IFCSLAB($);"]],
		["delimiters in comments", ["/* ; #9=IFCSLAB($); ' */#1=IFCWALL(/* ; ' */$);", "#2=/**/IFCSLAB($);"]],
		["a doubled quote", ["#1=IFCWALL('it''s;fine','''');", "#2=IFCSLAB('');"]],
		["an escaped quote", ["#1=IFCWALL('a\\S\\';b');", "#2=IFCWALL('\\S\\'');", "#3=IFCWALL('\\S\\S\\';');", "#4=IFCSLAB('S\\');"]],
		["multi-byte characters", ["#1=IFCWALL('café ☃');", "#2=IFCSLAB($);"]],
		["a type name in lower case", ["#1=ifcwall($);", "#2=IfcSlab($);"]],
		["an unknown type", ["#1=IFCNOTATYPE($);", "#2=IFCSLAB($);"]],
		["IDs out of order", ["#9=IFCWALL($);", "#1=IFCSLAB($);", "#5=IFCWALL(#9);"]],
		["a repeated ID", ["#3=IFCWALL('first');", "#1=IFCSLAB($);", "#3=IFCSLAB('last');"]],
		["the largest ID", ["#1=IFCWALL(#4294967295);", "#4294967295=IFCSLAB($);"]],
		["a comment closed by its opening star", ["/*/#1=IFCWALL($);", "#2=IFCSLAB($);"]],
		["an ID without a type", ["#5;", "#6=IFCWALL($);", "#7=IFCSLAB($);"]],
		["binary and enumeration values", ["#1=IFCWALL(\"0FF\",.T.,.ELEMENT.,-1.5E-3);", "#2=IFCSLAB($);"]],
		["no lines", []],
	];

	test.each(lines)('finds the lines the loader finds: %s', async (_name, content) => {
		const bytes = file(...content);
		const index = await ifcApi.CreateLineIndex(callback(bytes));
		expectSameAsLoader(index, bytes);

		// the same, however the source is cut into parts and reads
		const ranges = Array.from(index.getAllLines(), (id) => [index.getLineType(id), index.getLineRange(id)]);
		for (const size of [1, 2, 3, 7, 64]) {
			const chunked = await LineIndex.create(callback(bytes, 5), ifcApi.wasmModule, {}, size);
			expect(Array.from(chunked.getAllLines(), (id) => [chunked.getLineType(id), chunked.getLineRange(id)])).toEqual(ranges);
		}
	});

	test('reads lines back from the source', async () => {
		const lines = ["#1=IFCWALL('café');", "#7=IFCSLAB(/* ; */$,\n#1);"];
		const bytes = file(lines[0], "/* between */ " + lines[1]);
		for (const size of [Infinity, 5]) {
			const index = await ifcApi.CreateLineIndex(callback(bytes, size));
			expect(text(await index.readLine(1))).toBe(lines[0]);
			expect(text(await index.readLine(7))).toBe(lines[1]);
			expect(text(index.header)).toBe("FILE_DESCRIPTION((''),'2;1');FILE_NAME('','',(''),(''),'','','');FILE_SCHEMA(('IFC4'));");
		}
	});

	test('reads the last line that has a repeated ID', async () => {
		const index = await ifcApi.CreateLineIndex(callback(file("#3=IFCWALL('first');", "#3=IFCSLAB('last');")));
		expect(text(await index.readLine(3))).toBe("#3=IFCSLAB('last');");
		expect(index.getLineIDsWithType(IFCWALL)).toEqual([]);
		expect(index.getLineIDsWithType(IFCSLAB)).toEqual([3]);
	});

	test('reports IDs the file does not have', async () => {
		const index = await ifcApi.CreateLineIndex(callback(file("#1=IFCWALL($);", "#9=IFCWALL($);")));
		for (const id of [0, 5, 10]) {
			expect(index.getLineType(id)).toBe(0);
			expect(index.getLineRange(id)).toBeUndefined();
			expect(await index.readLine(id)).toBeUndefined();
		}
	});

	test('skips a byte order mark', async () => {
		const bytes = Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), file("#1=IFCWALL($);")]);
		expect(text(await (await ifcApi.CreateLineIndex(callback(bytes))).readLine(1))).toBe("#1=IFCWALL($);");
	});

	test.each(["#2=IFCSLAB('unfinished", "/* unfinished"])('rejects what the loader rejects: %s', async (tail) => {
		const bytes = new TextEncoder().encode(header + "#1=IFCWALL($);" + tail);
		expect(ifcApi.OpenModel(bytes)).toBe(-1);
		await expect(ifcApi.CreateLineIndex(callback(bytes))).rejects.toThrow("Malformed");
		await expect(LineIndex.create(callback(bytes), ifcApi.wasmModule, {}, 16)).rejects.toThrow("Malformed");
	});

	test.each(["#4294967296=IFCSLAB($);", "#1000000000000=IFCSLAB($);", "#2=IFCSLAB(#4294967297);", "#99999999999999999999999=IFCSLAB($);"])('rejects an ID over 32 bits: %s', async (line) => {
		const bytes = file("#1=IFCWALL($);", line);
		await expect(ifcApi.CreateLineIndex(callback(bytes))).rejects.toThrow("Express IDs over 4294967295");
		await expect(LineIndex.create(callback(bytes), ifcApi.wasmModule, {}, 7)).rejects.toThrow("Express IDs over 4294967295");
	});

	test('ignores a last line without a semicolon, as the loader does', async () => {
		const bytes = new TextEncoder().encode(header + "#1=IFCWALL($);#2=IFCSLAB($)");
		expectSameAsLoader(await ifcApi.CreateLineIndex(callback(bytes)), bytes);
	});

	test.each(["C20-Institute-Var-2.ifc", "dental_clinic.ifc", "ISSUE_034_HouseZ.ifc"])('matches the loader on %s', async (name) => {
		const bytes = fs.readFileSync(path.join(__dirname, '../ifcfiles/public', name));
		const index = await ifcApi.CreateLineIndex(callback(bytes));
		expectSameAsLoader(index, bytes);

		const wrong: number[] = [];
		for (const id of index.getAllLines()) {
			const line = text(await index.readLine(id))!;
			if (!line.startsWith("#" + id) || !line.endsWith(";")) wrong.push(id);
		}
		expect(wrong).toEqual([]);
	});
});

describe('references', () => {
	const references = (index: LineIndex) => Object.fromEntries(Array.from(index.getAllLines(), (id) => [id, Array.from(index.getReferences(id))]));
	const lines = ["#9=IFCWALL(#1,'#7',(#5,IFCLABEL('#8')),#1);", "/* #6 */#1=IFCSLAB($);", "#3=IFCWALL(#9);", "#5=IFCSLAB((((#99,#1),(#5))));", "#3=IFCWALL(#5,#9);"];
	const expected = { 1: [], 3: [5, 9], 5: [99, 1, 5], 9: [1, 5, 1] };

	test('are those in the arguments of each line, however the source is cut', async () => {
		const index = await ifcApi.CreateLineIndex(callback(file(...lines)), { references: true });
		expect(index.hasReferences).toBe(true);
		expect(references(index)).toEqual(expected);
		expect(index.getReferences(4)).toHaveLength(0);
		for (const size of [1, 3, 64]) {
			expect(references(await LineIndex.create(callback(file(...lines)), ifcApi.wasmModule, { references: true }, size))).toEqual(expected);
		}
	});

	test('are saved and loaded', async () => {
		const source = callback(file(...lines));
		const data = (await ifcApi.CreateLineIndex(source, { references: true, key: "key" })).save();
		const loaded = await LineIndex.load(source, data, "key");
		expect(references(loaded)).toEqual(expected);
		expect(Buffer.compare(loaded.save(), data)).toBe(0);
		await expect(LineIndex.load(source, data.subarray(0, -4), "key")).rejects.toThrow("Damaged");
	});

	test('are only there if asked for', async () => {
		const source = callback(file(...lines));
		const index = await ifcApi.CreateLineIndex(source);
		for (const each of [index, await LineIndex.load(source, index.save())]) {
			expect(each.hasReferences).toBe(false);
			expect(() => each.getReferences(1)).toThrow("references: true");
		}
	});

	test.each(["dental_clinic.ifc", "ISSUE_034_HouseZ.ifc"])('are those of the parsed lines of %s', async (name) => {
		const bytes = fs.readFileSync(path.join(__dirname, '../ifcfiles/public', name));
		const index = await ifcApi.CreateLineIndex(callback(bytes), { references: true });
		const modelID = ifcApi.OpenModel(bytes);
		const find = (value: any): number[] => Array.isArray(value) ? value.flatMap(find) : value?.type === 5 ? [value.value] : Array.isArray(value?.value) ? find(value.value) : [];
		const wrong = Array.from(index.getAllLines()).filter((id) => index.getReferences(id).join() !== find(ifcApi.GetRawLineData(modelID, id).arguments).join());
		expect(wrong).toEqual([]);
		ifcApi.CloseModel(modelID);
	});
});

describe('LineSource', () => {
	const lines = ["#1=IFCWALL('a');", "#2=IFCSLAB('" + "b".repeat(200000) + "');", "#3=IFCWALL('c');"];

	test('can be a Blob, a file, or a function with or without a promise', async () => {
		const bytes = file(...lines);
		const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'web-ifc-'));
		const name = path.join(directory, 'lines.ifc');
		fs.writeFileSync(name, bytes);
		try {
			for (const source of [new Blob([bytes]), await fs.openAsBlob(name), callback(bytes), callback(bytes, 1000), async (offset: number, size: number) => callback(bytes)(offset, size)]) {
				const index = await ifcApi.CreateLineIndex(source);
				expect(Array.from(index.getAllLines())).toEqual([1, 2, 3]);
				expect(text(await index.readLine(2))).toBe(lines[1]); // over several pages
				expect(text(await index.readLines([3, 9, 1, 3]))).toBe(lines[2] + lines[0] + lines[2]);
				expect(text(await index.readLines([]))).toBe("");
			}
		} finally {
			fs.rmSync(directory, { recursive: true });
		}
	});

	test('is read once for lines that are close to each other', async () => {
		const bytes = file("#1=IFCWALL('a');", "#2=IFCSLAB('b');");
		let reads = 0;
		const index = await ifcApi.CreateLineIndex((offset, size) => { reads++; return callback(bytes)(offset, size); });
		reads = 0;
		await Promise.all([index.readLine(1), index.readLine(2)]);
		await index.readLine(1);
		expect(reads).toBe(2); // the page, and the empty read that ends it
	});

	test('reads a limited number of parts at the same time', async () => {
		const lines = Array.from({ length: 200 }, (_, i) => `#${i + 1}=IFCWALL('${i}');`);
		const bytes = file(...lines.map((line) => line + " ".repeat(70000))); // each in another part
		let reads = 0;
		let most = 0;
		const index = await ifcApi.CreateLineIndex(async (offset, size) => {
			most = Math.max(most, ++reads);
			await new Promise((resolve) => setImmediate(resolve));
			reads--;
			return callback(bytes)(offset, size);
		});
		const ids = Array.from(index.getAllLines()).reverse();
		expect(text(await index.readLines(ids))).toBe([...lines].reverse().join(""));
		expect(most).toBeLessThanOrEqual(64);
		expect(most).toBeGreaterThan(1);
	});

	test('can fail and be read again', async () => {
		const bytes = file("#1=IFCWALL('a');");
		let fail = false;
		const index = await ifcApi.CreateLineIndex(async (offset, size) => {
			if (fail) throw new Error("offline");
			return callback(bytes)(offset, size);
		});
		fail = true;
		await expect(index.readLine(1)).rejects.toThrow("offline");
		fail = false;
		expect(text(await index.readLine(1))).toBe("#1=IFCWALL('a');");
	});
});

describe('save and load', () => {
	const lines = ["#9=IFCWALL('a');", "#1=IFCSLAB('b');", "#5=IFCWALL(#9);"];
	const bytes = file(...lines);
	const save = async (source: Uint8Array) => (await ifcApi.CreateLineIndex(callback(source))).save();
	const contents = (index: LineIndex) =>
		Array.from(index.getAllLines(), (id) => [id, index.getLineType(id), index.getLineRange(id)]);

	test.each(["C20-Institute-Var-2.ifc", "dental_clinic.ifc"])('gives the same index back for %s', async (name) => {
		const source = new Blob([fs.readFileSync(path.join(__dirname, '../ifcfiles/public', name))]);
		const index = await ifcApi.CreateLineIndex(source);
		const data = index.save();
		const loaded = await LineIndex.load(source, data);
		expect(contents(loaded)).toEqual(contents(index));
		expect(loaded.header).toEqual(index.header);
		expect(Buffer.compare(loaded.save(), data)).toBe(0);

		const ids = Array.from(index.getAllLines().subarray(0, 1000));
		expect(await ifcApi.CreateLineResolver(loaded).getLines(ids)).toEqual(await ifcApi.CreateLineResolver(index).getLines(ids));
	});

	test('reads lines, whatever the alignment of the data, which is copied', async () => {
		const data = await save(bytes);
		for (const shift of [0, 1, 4]) {
			const shifted = Buffer.alloc(data.length + shift);
			shifted.set(data, shift);
			const index = await LineIndex.load(callback(bytes, 5), shifted.subarray(shift));
			shifted.fill(0);
			expect(text(await index.readLines([9, 1, 5]))).toBe(lines.join(""));
			expect(Array.from(index.getLineIDsInFileOrder(IFCWALL))).toEqual([9, 5]);
			expect(Array.from(index.getLineIDsInFileOrder())).toEqual([9, 1, 5]);
		}
	});

	test('works without lines or a header', async () => {
		for (const source of [file(), new Uint8Array(0)]) {
			expect((await LineIndex.load(callback(source), await save(source))).size).toBe(0);
		}
	});

	test('keeps offsets over 32 bits', async () => {
		const gap = 5 * 2 ** 32;
		const data = await save(bytes);
		const view = new DataView(data.buffer);
		view.setFloat64(8, view.getFloat64(8, true) + gap, true);
		const offsets = 48 + 3 * 16;
		for (let i = 0; i < 3; i++) view.setFloat64(offsets + i * 8, view.getFloat64(offsets + i * 8, true) + gap, true);
		// the header where it was, and the lines after the gap
		const source: ModelLoadCallback = (offset, size) =>
			offset < bytes.length ? callback(bytes)(offset, size) : callback(bytes)(Math.max(offset - gap, 0), size);
		const index = await LineIndex.load(source, data);
		expect(index.getLineRange(9)!.offset).toBeGreaterThan(gap);
		expect((await LineIndex.load(source, index.save())).getLineRange(9)).toEqual(index.getLineRange(9));
	});

	test('rejects a source that is not the one that was indexed', async () => {
		const data = await save(bytes);
		const stamped = Buffer.from(Buffer.from(bytes).toString().replace("2;1", "2;2"));
		for (const other of [file(...lines, "#6=IFCWALL($);"), file(lines[0]), new Uint8Array(0), stamped]) {
			await expect(LineIndex.load(callback(other), data)).rejects.toThrow("not the file that was indexed");
			await expect(LineIndex.load(new Blob([other]), data)).rejects.toThrow("not the file that was indexed");
		}
	});

	test('keeps the key, and only checks it if it is given', async () => {
		const source = callback(bytes);
		for (const key of ["", '"é☃-1"']) {
			const index = await ifcApi.CreateLineIndex(source, { key });
			for (const given of [undefined, key]) {
				const loaded = await LineIndex.load(source, index.save(), given);
				expect(loaded.key).toBe(key);
				expect(text(await loaded.readLine(1))).toBe(lines[1]);
				expect(loaded.header).toEqual(index.header);
			}
			await expect(LineIndex.load(source, index.save(), key + "2")).rejects.toThrow("not the file that was indexed");
		}
		const data = await save(bytes);
		expect((await LineIndex.load(source, data)).key).toBeUndefined();
		for (const key of ["", "1"]) await expect(LineIndex.load(source, data, key)).rejects.toThrow("no key to check");
	});

	test('rejects data that is not an index', async () => {
		const data = await save(bytes);
		const otherVersion = data.slice();
		otherVersion[7]++;
		for (const wrong of [new Uint8Array(0), bytes, data.subarray(0, 6)]) {
			await expect(LineIndex.load(callback(bytes), wrong)).rejects.toThrow("Not a line index");
		}
		await expect(LineIndex.load(callback(bytes), otherVersion)).rejects.toThrow("format version 2, but this version of web-ifc reads version 1");
		for (const wrong of [data.subarray(0, 7), data.subarray(0, 8), data.subarray(0, 48), data.subarray(0, -1), Buffer.concat([data, Buffer.alloc(1)])]) {
			await expect(LineIndex.load(callback(bytes), wrong)).rejects.toThrow("Damaged");
		}
	});
});
