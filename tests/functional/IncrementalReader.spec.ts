import * as fs from 'fs';
import * as path from 'path';
import { FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA, Handle, IFC4, IFCBOOLEAN, IFCLABEL, IFCRELAGGREGATES, IFCSTYLEDITEM, IFCWALL, IfcAPI, IncrementalReader, IncrementalReaderOptions, LogLevel, ModelLoadCallback, RawLineData } from '../../dist/web-ifc-api-node.js';

const file = (lines: string[], schema = "FILE_SCHEMA(('IFC4'));") => new TextEncoder().encode(
	`ISO-10303-21;HEADER;FILE_DESCRIPTION(('a;b'),'2;1');FILE_NAME('caf\\X2\\00E9\\X0\\','',(''),(''),'','','');${schema}ENDSEC;DATA;${lines.join("\n")}ENDSEC;END-ISO-10303-21;`);

const callback = (bytes: Uint8Array): ModelLoadCallback => (offset, size) => bytes.subarray(offset, offset + size);

let ifcApi: IfcAPI;
const createReader = (bytes: Uint8Array, options?: IncrementalReaderOptions) => ifcApi.CreateIncrementalReader(callback(bytes), options);

beforeAll(async () => {
	ifcApi = new IfcAPI();
	await ifcApi.Init();
	ifcApi.SetLogLevel(LogLevel.LOG_LEVEL_OFF);
});

/** The model decides what a line is: the reader has to give the same objects. */
async function expectSameAsModel(lines: IncrementalReader, bytes: Uint8Array) {
	const modelID = ifcApi.OpenModel(bytes);
	const ids = Array.from(lines.getAllLines());
	const different: number[] = [];
	// in groups, as the raw data of a whole model does not fit in memory comfortably
	for (let i = 0; i < ids.length; i += 1000) {
		const group = ids.slice(i, i + 1000);
		const expected = ifcApi.GetRawLinesData(modelID, group);
		const actual = await lines.getRawLinesData(group);
		group.forEach((id, j) => {
			if (JSON.stringify(actual[j]) !== JSON.stringify(expected[j])) different.push(id);
		});
	}
	expect(different).toEqual([]);
	for (const type of [FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA]) {
		expect(lines.getHeaderLine(type)).toEqual(ifcApi.GetHeaderLine(modelID, type));
	}
	expect(lines.schemaName).toBe(ifcApi.GetModelSchema(modelID));
	return modelID;
}

describe('IncrementalReader', () => {
	const values = [
		"#1=IFCPROPERTYSINGLEVALUE('it''s;\\X2\\00E9\\X0\\ \\S\\'',$,IFCLABEL('a'),$);",
		"#2=IFCPROPERTYSINGLEVALUE('n',$,IFCREAL(-1.5E-3),#9);",
		"#3=IFCPROPERTYENUMERATEDVALUE('e',$,(IFCLABEL(''),IFCBOOLEAN(.T.),IFCLOGICAL(.U.),IFCINTEGER(4)),$);",
		"#4=IFCSIUNIT(*,.LENGTHUNIT.,.MILLI.,.METRE.);",
		"#5=IFCCARTESIANPOINTLIST3D(((0.,1.,2.),\n (3.,4.,5.)));",
		"#6=IFCPIXELTEXTURE(.T.,.F.,$,$,$,1,1,3,(\"0FF\"));",
		"#7=IFCRELAGGREGATES('0YvctVUKr0kugbFTf53O9L',$,$,$,#8,(#1,#2));",
	];

	test('gives the lines GetLine gives', async () => {
		const bytes = file(values);
		const lines = await createReader(bytes);
		const modelID = await expectSameAsModel(lines, bytes);
		const ids = [1, 2, 3, 4, 5, 6, 7];
		expect(await lines.getLines(ids)).toEqual(ids.map((id) => ifcApi.GetLine(modelID, id)));
		for (const id of ids) {
			const line = await lines.getLine(id);
			expect(line).toEqual(ifcApi.GetLine(modelID, id));
			expect(line.constructor).toBe(ifcApi.GetLine(modelID, id).constructor);
		}
		ifcApi.CloseModel(modelID);
	});

	test('gives undefined in place of lines the file does not have', async () => {
		const lines = await createReader(file(values));
		expect(await lines.getLine(99)).toBeUndefined();
		expect((await lines.getLines([99, 2, 98, 1, 2])).map((line) => line?.expressID)).toEqual([undefined, 2, undefined, 1, 2]);
		expect(await lines.getLines([])).toEqual([]);
	});

	test('reads the last of the lines that share an ID, and an ID that precedes another statement', async () => {
		const bytes = file(["#1=IFCLABEL('first');", "#1=IFCPERSON('last',$,$,$,$,$,$,$);", "#5;", "#6=IFCPERSON('b',$,$,$,$,$,$,$);"]);
		ifcApi.CloseModel(await expectSameAsModel(await createReader(bytes), bytes));
	});

	test('throws for a type that is not in the schema, as GetLine does', async () => {
		const lines = await createReader(file(["#1=IFCNOTATYPE($);"]));
		await expect(lines.getLine(1)).rejects.toThrow();
	});

	test('throws if the source changed since it was indexed', async () => {
		const bytes = file(values);
		const lines = await createReader(bytes);
		bytes.fill(32);
		await expect(lines.getLine(1)).rejects.toThrow("#1 is not where it was indexed");
	});

	test.each([["no schema", ""], ["an unknown schema", "FILE_SCHEMA(('AP214'));"]])('rejects a file with %s', async (_name, schema) => {
		await expect(createReader(file(values, schema))).rejects.toThrow(/schema/i);
	});

	test('gives the names of types', async () => {
		const lines = await createReader(file(["#1=IFCWALL($);", "#2=IFCSLAB($);", "#3=IFCNOTATYPE($);"]));
		expect([1, 2, 3, 4, 1].map((id) => lines.getLineTypeName(id))).toEqual(["IFCWALL", "IFCSLAB", undefined, undefined, "IFCWALL"]);
		expect(lines.getTypeCode("IFCRELAGGREGATES")).toBe(IFCRELAGGREGATES);
		expect(lines.getTypeCode("IfcRelAggregates")).toBe(IFCRELAGGREGATES);
	});

	test('follows references', async () => {
		const lines = await createReader(file([
			"#1=IFCAXIS2PLACEMENT3D(#2,$,#99);",
			"#2=IFCCARTESIANPOINT((1.,2.,3.));",
			"#4=IFCLOCALPLACEMENT(#4,#1);",
		]));
		const placement = await lines.getLine(1);
		const location = await lines.getLine(placement.Location.value);
		expect(location.Coordinates.map((c: any) => c.value)).toEqual([1, 2, 3]);
		expect(await lines.getLine(placement.RefDirection.value)).toBeUndefined(); // the file has no #99
		expect(await lines.getLines([placement.Location.value, 1, placement.RefDirection.value])).toEqual([location, placement, undefined]);

		// lines are not kept
		expect(await lines.getLine(placement.Location.value)).not.toBe(location);
	});

	test('keeps what refers to lines until it is cleared', async () => {
		const bytes = file(["#1=IFCWALL($);", "#2=IFCRELAGGREGATES($,$,$,$,#1,(#3));", "#3=IFCSLAB($);"]);
		const lines = await createReader(bytes);
		const readLines = jest.spyOn(lines["index"], "readLines");
		const count = async () => {
			readLines.mockClear();
			expect((await lines.getLine(1, { inverse: true, inversePropKey: "IsDecomposedBy" })).IsDecomposedBy).toEqual([{ type: 5, value: 2 }]);
			return readLines.mock.calls.length;
		};
		expect(await count()).toBe(2);
		expect(await count()).toBe(1); // only the line itself
		lines.clear();
		expect(await count()).toBe(2);
	});

	test('answers from the index without reading the file', async () => {
		const bytes = file(["#9=IFCWALL(#1,#1);", "#1=IFCSLAB($);", "#5=IFCWALL(#7);"]);
		let reads = 0;
		const lines = await ifcApi.CreateIncrementalReader((offset, size) => { reads++; return callback(bytes)(offset, size); }, { index: { references: true } });
		reads = 0;
		expect(lines.size).toBe(3);
		expect(lines.getMaxExpressID()).toBe(9);
		expect(Array.from(lines.getAllLines())).toEqual([1, 5, 9]);
		expect(lines.getLineIDsWithType(IFCWALL)).toEqual([5, 9]);
		expect(Array.from(lines.getLineIDsInFileOrder())).toEqual([9, 1, 5]);
		expect(Array.from(lines.getLineIDsInFileOrder(IFCWALL))).toEqual([9, 5]);
		expect([9, 2].map((id) => lines.getLineType(id))).toEqual([IFCWALL, 0]);
		expect(Array.from(lines.getReferences(9))).toEqual([1, 1]);
		expect([...lines.collect([9])]).toEqual([1, 9]);
		const { offset, length } = lines.getLineRange(1)!;
		expect(Buffer.from(bytes.subarray(offset, offset + length)).toString()).toBe("#1=IFCSLAB($);");
		expect(lines.getLineRange(2)).toBeUndefined();
		expect(reads).toBe(0);
		expect(Buffer.from(await lines.readLines([5, 2, 9])).toString()).toBe("#5=IFCWALL(#7);#9=IFCWALL(#1,#1);");
	});

	describe('a saved index', () => {
		const bytes = file(values);
		const ids = [1, 2, 3, 4, 5, 6, 7];

		test('gives the same lines, without reading the whole file', async () => {
			const long = file([...values, `#10=IFCPERSON('${"a".repeat(1000000)}',$,$,$,$,$,$,$);`]);
			const first = await createReader(long, { index: { references: true } });
			let read = 0;
			const source: ModelLoadCallback = (offset, size) => { const part = callback(long)(offset, size); read += part.length; return part; };
			const second = await ifcApi.CreateIncrementalReader(source, { index: first.exportIndex() });
			expect(await second.getLines(ids, { flatten: true, inverse: true })).toEqual(await first.getLines(ids, { flatten: true, inverse: true }));
			expect([...second.collect([7])]).toEqual([...first.collect([7])]);
			expect(read).toBeLessThan(long.length / 4);
			expect(Buffer.compare(second.exportIndex(), first.exportIndex())).toBe(0);
		});

		test('tells how it was created', async () => {
			for (const key of [undefined, "etag"]) for (const references of [false, true]) {
				const { indexInfo, exportIndex } = await createReader(bytes, { index: { references }, key }).then((lines) => ({ indexInfo: lines.indexInfo, exportIndex: () => lines.exportIndex() }));
				expect(indexInfo).toEqual({ key, references });
				expect((await createReader(bytes, { index: exportIndex() })).indexInfo).toEqual(indexInfo);
			}
			expect((await createReader(bytes)).indexInfo).toEqual({ key: undefined, references: false });
		});

		test('is refused for another file, or another key if one is given', async () => {
			const index = (await createReader(bytes, { key: "a" })).exportIndex();
			await expect(createReader(file(values.slice(1)), { index })).rejects.toThrow("not the file that was indexed");
			await expect(createReader(bytes, { index, key: "b" })).rejects.toThrow("not the file that was indexed");
			expect((await createReader(bytes, { index, key: "a" })).size).toBe(7);
			expect((await createReader(bytes, { index })).size).toBe(7);
			await expect(createReader(bytes, { index: new Uint8Array(0) })).rejects.toThrow("Not a file index");
		});
	});

	test('can refuse schemas that are read as another one', async () => {
		const bytes = file(values, "FILE_SCHEMA(('IFC4X3_RC4'));");
		expect((await createReader(bytes)).schemaName).toBe("IFC4X3_RC4");
		await expect(createReader(bytes, { ALLOW_INCOMPATIBLE_SCHEMA_ALIASES: false })).rejects.toThrow("Unsupported Schema");
	});

	describe('readAll', () => {
		const content = ["#3=IFCWALL('c',$,$,$,$,#1,$,$,$);", "#1=IFCLOCALPLACEMENT($,$);", "#7=IFCNOTATYPE($);", "#2=IFCWALL('b',$,$,$,$,#1,$,$,$);", "#9=IFCSLAB('d',$,$,$,$,#1,$,$,$);"];
		const read = async (lines: AsyncIterable<any>) => {
			const result: any[] = [];
			for await (const line of lines) result.push(line);
			return result;
		};

		test('gives all lines in the order of the file, whatever the size of a batch', async () => {
			const lines = await createReader(file(content.filter((line) => !line.includes("NOTATYPE"))));
			const expected = await lines.getLines([3, 1, 2, 9]);
			for (const batchSize of [undefined, 1, 2.5, 4, 100, Infinity]) expect(await read(lines.readAll({ batchSize }))).toEqual(expected);
			expect(await read((await createReader(file([]))).readAll())).toEqual([]);
			for (const batchSize of [0, -1, NaN]) await expect(read(lines.readAll({ batchSize }))).rejects.toThrow("batchSize");
		});

		test('gives the lines of a type, and raw data', async () => {
			const lines = await createReader(file(content));
			const [wall] = await lines.getLines([3]);
			expect(await read(lines.readAll({ type: wall.type }))).toEqual(await lines.getLines([3, 2]));
			expect(await read(lines.readAll({ raw: true }))).toEqual(await lines.getRawLinesData([3, 1, 7, 2, 9]));
		});

		test('gives the lines before one that is not in the schema', async () => {
			const lines = await createReader(file(content));
			const found: number[] = [];
			await expect((async () => { for await (const line of lines.readAll()) found.push(line.expressID); })()).rejects.toThrow();
			expect(found).toEqual([3, 1]);
		});

		test('only reads the lines that are asked for', async () => {
			const lines = await createReader(file(content));
			const readLines = jest.spyOn(lines["index"], "readLines");
			const all = lines.readAll({ batchSize: 2 });
			expect(readLines).not.toHaveBeenCalled();
			for await (const line of all) if (line.expressID === 1) break;
			expect(readLines).toHaveBeenCalledTimes(1);
		});
	});

	test('flattens lines as GetLine does', async () => {
		const bytes = file([
			"#1=IFCAXIS2PLACEMENT3D(#2,#3,#99);",
			"#2=IFCCARTESIANPOINT((1.,2.,3.));",
			"#3=IFCDIRECTION((0.,0.,1.));",
			"#4=IFCLOCALPLACEMENT(#5,#1);",
			"#5=IFCLOCALPLACEMENT($,#1);",
			"#6=IFCPOLYLINE((#2,#2,#98));",
			"#7=IFCPROPERTYSINGLEVALUE('n',$,IFCLABEL('a'),$);",
			"#8=IFCBSPLINESURFACE(1,1,((#2,#2),(#2,#2)),.UNSPECIFIED.,.F.,.F.,.F.);",
		]);
		const lines = await createReader(bytes);
		const modelID = ifcApi.OpenModel(bytes);
		const ids = [1, 2, 3, 4, 5, 6, 7, 8];
		expect(await lines.getLines([...ids, 97], { flatten: true })).toEqual([...ids.map((id) => ifcApi.GetLine(modelID, id, true)), undefined]);
		ifcApi.CloseModel(modelID);

		// one object per line, however often it is referred to
		const placement = await lines.getLine(4, { flatten: true });
		expect(placement.RelativePlacement).toBe(placement.PlacementRelTo.RelativePlacement);
	});

	test('flattens lines that refer to each other', async () => {
		const lines = await createReader(file(["#1=IFCLOCALPLACEMENT(#2,$);", "#2=IFCLOCALPLACEMENT(#1,$);"]));
		const second = (await lines.getLine(1, { flatten: true })).PlacementRelTo;
		expect(second.expressID).toBe(2);
		expect(second.PlacementRelTo.PlacementRelTo).toBe(second);
	});

	test('stops at lines that refer to themselves, directly or through others', async () => {
		const lines = await createReader(file([
			"#1=IFCLOCALPLACEMENT(#1,$);",
			"#2=IFCLOCALPLACEMENT(#3,$);", "#3=IFCLOCALPLACEMENT(#4,$);", "#4=IFCLOCALPLACEMENT(#2,$);",
			"#5=IFCLOCALPLACEMENT(#2,$);",
			"#6=IFCPOLYLINE((#7,#6,#7));", "#7=IFCPOLYLINE((#6,#7));",
		]));
		const readLines = jest.spyOn(lines["index"], "readLines");
		for (const id of [1, 2, 5, 6]) {
			readLines.mockClear();
			await lines.getLine(id, { flatten: true });
			// each line once, and the first one again if others refer to it
			const read = readLines.mock.calls.flatMap(([ids]) => Array.from(ids));
			expect(read.slice(1)).toEqual([...new Set(read.slice(1))]);
			await lines.getLine(id, { flatten: true, inverse: true });
		}
		const self = (await lines.getLine(1, { flatten: true })).PlacementRelTo;
		expect(self.PlacementRelTo).toBe(self);
		const third = (await lines.getLine(5, { flatten: true })).PlacementRelTo;
		expect(third.PlacementRelTo.PlacementRelTo.PlacementRelTo).toBe(third);
		const list = (await lines.getLine(6, { flatten: true })).Points[0];
		expect(list.Points[1]).toBe(list);
	});

	test('keeps the values in a list that also has references', async () => {
		const lines = await createReader(file([
			"#1=IFCTRIMMEDCURVE(#2,(#3,IFCPARAMETERVALUE(3.5)),(IFCPARAMETERVALUE(2.),#3),.T.,.CARTESIAN.);",
			"#2=IFCLINE(#3,$);",
			"#3=IFCCARTESIANPOINT((1.,2.));",
		]));
		const curve = await lines.getLine(1, { flatten: true });
		expect(curve.Trim1.map((t: any) => t.expressID ?? t.value)).toEqual([3, 3.5]);
		expect(curve.Trim2.map((t: any) => t.expressID ?? t.value)).toEqual([2, 3]);
	});

	describe('editLines', () => {
		const text = (bytes: Uint8Array) => Buffer.from(bytes).toString('latin1');
		const ref = (value: number) => ({ type: 5, value });
		const refs = (...ids: number[]) => ids.map(ref);
		const relation = "#1=IFCRELAGGREGATES('0YvctVUKr0kugbFTf53O9L',$,$,$,#8,(#1,#2));";
		const everything = "#2=IFCBUILDINGSTOREY('it''s \\X2\\00E9\\X0\\ \\S\\',(#5)',*,IFCREAL(-1.50E-3),((1.,2),(#3)),(),.T.,\"0FF\",IFCX((#4,IFCY(.U.))),#5,$);";
		const names = ["GlobalId", "OwnerHistory", "Name", "Description", "ObjectType", "ObjectPlacement", "Representation", "LongName", "CompositionType", "Elevation"];

		test('writes lines with other references', async () => {
			const lines = await createReader(file([relation, everything, "#3=IFCNOTATYPE($,1.50);"]));
			expect((await lines.editLines([
				{ expressID: 1, arguments: { RelatedObjects: refs(2) } },
				{ expressID: 1, arguments: { RelatedObjects: refs(7, 8, 9), RelatingObject: null } },
				{ expressID: 1, arguments: { GlobalId: ref(3), RelatedObjects: [] } },
				{ expressID: 2, arguments: {} },
				{ expressID: 3 },
			])).map(text)).toEqual([
				relation.replace("(#1,#2)", "(#2)"),
				relation.replace("#8,(#1,#2)", "$,(#7,#8,#9)"),
				relation.replace("'0YvctVUKr0kugbFTf53O9L'", "#3").replace("(#1,#2)", "()"),
				everything,
				"#3=IFCNOTATYPE($,1.50);",
			]);
			expect(await lines.editLines([])).toEqual([]);
		});

		test('replaces any argument, and only that one', async () => {
			const lines = await createReader(file([everything]));
			const args = ["'it''s \\X2\\00E9\\X0\\ \\S\\',(#5)'", "*", "IFCREAL(-1.50E-3)", "((1.,2),(#3))", "()", ".T.", '"0FF"', "IFCX((#4,IFCY(.U.)))", "#5", "$"];
			for (let i = 0; i < args.length; i++) {
				const [line] = await lines.editLines([{ expressID: 2, arguments: { [names[i]]: refs(6, 7) } }]);
				expect(text(line)).toBe(`#2=IFCBUILDINGSTOREY(${args.map((arg, j) => i === j ? "(#6,#7)" : arg).join()});`);
			}
		});

		test('counts the derived arguments, which have no name', async () => {
			const lines = await createReader(file(["#1=IFCSIUNIT(*,.LENGTHUNIT.,.MILLI.,.METRE.);", "#2=IFCORIENTEDEDGE(*,*,#3,.T.);", "#3=IFCGEOMETRICREPRESENTATIONSUBCONTEXT('a','b',*,*,*,*,#4,$,.MODEL_VIEW.,$);"]));
			expect((await lines.editLines([
				{ expressID: 1, arguments: { Prefix: null } },
				{ expressID: 2, arguments: { EdgeElement: ref(5) } },
				{ expressID: 3, arguments: { ContextType: null, ParentContext: ref(6) } },
			])).map(text)).toEqual(["#1=IFCSIUNIT(*,.LENGTHUNIT.,$,.METRE.);", "#2=IFCORIENTEDEDGE(*,*,#5,.T.);", "#3=IFCGEOMETRICREPRESENTATIONSUBCONTEXT('a',$,*,*,*,*,#6,$,.MODEL_VIEW.,$);"]);
			await expect(lines.editLines([{ expressID: 1, arguments: { Dimensions: null } }])).rejects.toThrow("has no argument Dimensions");
		});

		test('keeps the bytes of a text whatever its encoding', async () => {
			const bytes = Buffer.from(Buffer.from(file(["#1=IFCWALL('caf?',#2);"])).toString('latin1').replace('caf?', 'caf\xe9'), 'latin1');
			expect(text((await (await createReader(bytes)).editLines([{ expressID: 1, arguments: { OwnerHistory: null } }]))[0])).toBe("#1=IFCWALL('caf\xe9',$);");
		});

		test('takes any kind of value', async () => {
			const lines = await createReader(file([everything]));
			const write = async (value: any) => text((await lines.editLines([{ expressID: 2, arguments: { Elevation: value } }]))[0]).slice(everything.length - 3, -2);
			expect(await write(new Handle(3))).toBe("#3");
			expect(await write({ type: 1, value: "it's caf\u00e9, (#1);" })).toBe("'it''s caf\\X2\\00E9\\X0\\, (#1);'");
			expect(await write(new IFC4.IfcLabel("a"))).toBe("'a'");
			expect(await write(new IFC4.IfcReal(-0.25))).toBe("-0.25");
			expect(Number(await write({ type: 4, value: "0.12345678901234567" }))).toBe(0.12345678901234567);
			expect(await write({ type: 10, value: 7 })).toBe("7");
			expect(await write({ type: 3, value: "ELEMENT" })).toBe(".ELEMENT.");
			expect(await write({ type: 3, value: false })).toBe(".F.");
			expect(await write({ type: 11, value: "0FF" })).toBe('"0FF"');
			expect(await write(undefined)).toBe("*");
			expect(await write([[ref(1), null], []])).toBe("((#1,$),())");
			expect(await write({ type: 2, typecode: IFCLABEL, value: "a" })).toBe("IFCLABEL('a')");
			expect(await write([{ type: 2, typecode: IFCBOOLEAN, value: true }, { type: 2, label: "IFCINTEGER", valueType: 10, value: 4 }])).toBe("(IFCBOOLEAN(.T.),IFCINTEGER(4))");
		});

		test('takes the values of raw data', async () => {
			const lines = await createReader(file(values));
			// a number may be written in another way
			const numbers = (raw: any) => JSON.parse(JSON.stringify(raw), (_, value) => typeof value === "string" && /^-?\d+\.\d*(E-?\d+)?$/.test(value) ? Number(value) : value);
			for (const id of [1, 2, 3, 4, 5, 6, 7]) {
				const [raw] = await lines.getRawLinesData([id]) as RawLineData[];
				const names = Object.keys(await lines.getLine(id)).filter((name) => !["expressID", "type", "Dimensions"].includes(name)); // the last one is derived
				expect(names).toHaveLength(raw.arguments.length);
				const [line] = await lines.editLines([{ expressID: id, arguments: Object.fromEntries(names.map((name, i) => [name, raw.arguments[i]])) }]);
				expect(numbers(await (await createReader(file([text(line)]))).getRawLinesData([id]))).toEqual(numbers([raw]));
			}
		});

		test('changes the ID, and the type, whose names the arguments have then', async () => {
			const lines = await createReader(file([relation]));
			expect((await lines.editLines([
				{ expressID: 1, newExpressID: 4294967295 },
				{ expressID: 1, newType: IFCSTYLEDITEM, arguments: { Item: ref(2), Styles: refs(3), Name: null } },
				{ expressID: 1, newExpressID: 7, newType: IFCSTYLEDITEM },
				{ expressID: 1 },
			])).map(text)).toEqual([
				relation.replace("#1=", "#4294967295="),
				"#1=IFCSTYLEDITEM(#2,(#3),$,$,#8,(#1,#2));",
				relation.replace("#1=IFCRELAGGREGATES", "#7=IFCSTYLEDITEM"),
				relation,
			]);
		});

		test('rejects what it cannot edit', async () => {
			const lines = await createReader(file([relation, "#2=IFCNOTATYPE($);"]));
			await expect(lines.editLines([{ expressID: 9 }])).rejects.toThrow("no line #9");
			await expect(lines.editLines([{ expressID: 1, arguments: { RelatedObject: null } }])).rejects.toThrow(/IfcRelAggregates has no argument RelatedObject$/i);
			await expect(lines.editLines([{ expressID: 1, arguments: [null] as any }])).rejects.toThrow("has no argument 0");
			await expect(lines.editLines([{ expressID: 1, newType: IFCSTYLEDITEM, arguments: { RelatedObjects: null } }])).rejects.toThrow(/IfcStyledItem has no argument RelatedObjects/i);
			await expect(lines.editLines([{ expressID: 2, arguments: { Name: null } }])).rejects.toThrow("not in the schema");
			await expect(lines.editLines([{ expressID: 1, newType: IFCWALL, arguments: { Tag: null } }])).rejects.toThrow("#1 cannot be edited"); // it has fewer
			await expect(lines.editLines([{ expressID: 1, newType: 5 }])).rejects.toThrow("#1 cannot be edited");
			await expect(lines.editLines([{ expressID: 1, arguments: { Name: { type: 1, value: "a".repeat(70000) } } }])).rejects.toThrow("#1 cannot be edited");
			await expect(lines.editLines([{ expressID: 1, arguments: { Name: { type: 2, typecode: 5, value: 1 } } }])).rejects.toThrow("not in the schema");
			for (const newExpressID of [0, -1, 1.5, 2 ** 32]) await expect(lines.editLines([{ expressID: 1, newExpressID }])).rejects.toThrow("not an express ID");
		});

		test.each(["dental_clinic.ifc", "Sample_entities.ifc"])('writes lines of %s so that they are read the same', async (name) => {
			const lines = await createReader(fs.readFileSync(path.join(__dirname, '../ifcfiles/public', name)));
			const ids = Array.from(lines.getAllLines().subarray(0, 20000));
			const edited = await createReader(file((await lines.editLines(ids.map((expressID) => ({ expressID, arguments: {} })))).map(text)));
			expect(await edited.getRawLinesData(ids)).toEqual(await lines.getRawLinesData(ids));
		});
	});

	describe('relations between lines', () => {
		const bytes = file([
			"#1=IFCWALL($,#9,$,$,$,#2,#4,$,$);",
			"#2=IFCLOCALPLACEMENT($,#3);",
			"#3=IFCAXIS2PLACEMENT3D(#99,$,$);",
			"#4=IFCSHAPEREPRESENTATION(#5,'#6','',(#7,#8));",
			"#5=IFCLOCALPLACEMENT(#5,#4);", // refers to itself, and back
			"#6=IFCWALL($,$,$,$,$,#2,$,$,$);",
			"#7=IFCDIRECTION((0.));",
			"#8=IFCDIRECTION((1.));",
			"#10=IFCSTYLEDITEM(#8,(#12),$);",
			"#11=IFCSTYLEDITEM(#7,(#12,#8),$);",
			"#12=IFCRELAGGREGATES('',$,$,$,#1,(#6,#7,#6));",
		]);
		const sorted = (ids: Iterable<number>) => [...ids].sort((a, b) => a - b);
		const withReferences = () => createReader(bytes, { index: { references: true } });

		test('collects the lines that lines need', async () => {
			const lines = await withReferences();
			expect(sorted(lines.collect([1]))).toEqual([1, 2, 3, 4, 5, 7, 8]);
			expect(sorted(lines.collect([6, 99]))).toEqual([2, 3, 6]);
		});

		test('collects the same lines whatever their order in the file and in the call', async () => {
			const content = ["#1=IFCWALL(#5,#3);", "#2=IFCWALL(#3);", "#3=IFCWALL(#4);", "#4=IFCWALL($);", "#5=IFCWALL(#2);", "#6=IFCWALL(#1);"];
			for (const order of [content, [...content].reverse(), [3, 0, 5, 2, 4, 1].map((i) => content[i])]) {
				const lines = await createReader(file(order), { index: { references: true } });
				for (const ids of [[1, 2], [2, 1], new Set([4, 1])]) expect(sorted(lines.collect(ids))).toEqual([1, 2, 3, 4, 5]);
			}
		});

		test('collects a set of lines', async () => {
			const lines = await withReferences();
			const found = lines.collect([1, 1, 99]);
			expect(found.size).toBe(7);
			expect([...found]).toEqual([1, 2, 3, 4, 5, 7, 8]);
			expect([2, 6, 99].map((id) => found.has(id))).toEqual([true, false, false]);
			expect([2, 6, 99, 6].map((id) => found.add(id))).toEqual([false, true, false, false]);
			expect([...found]).toEqual([1, 2, 3, 4, 5, 6, 7, 8]);
			expect([...lines.collect([])]).toEqual([]);
		});

		test('collects many lines, also when they refer to each other', async () => {
			const content = Array.from({ length: 100 }, (_, i) => `#${3 * i + 1}=IFCWALL(#${3 * ((i + 7) % 100) + 1});`);
			const lines = await createReader(file(content), { index: { references: true } });
			expect([...lines.collect([1])]).toEqual(Array.from({ length: 100 }, (_, i) => 3 * i + 1));
		});

		test('collects only with references in the index', async () => {
			const lines = await createReader(bytes);
			expect(() => lines.collect([1])).toThrow("references: true");
		});

		test('finds the lines that refer to lines', async () => {
			const lines = await createReader(bytes);
			expect(await lines.getReferrers([7, 8, 1], "StyledByItem")).toEqual([11, 10]); // a wall does not have it
			expect(await lines.getReferrers([1, 1, 99], "IsDecomposedBy")).toEqual([12]);
			expect(await lines.getReferrers([1, 6], "Decomposes")).toEqual([12]);
			expect(await lines.getReferrers([6], "IsDecomposedBy")).toEqual([]);
			expect(await lines.getReferrers([], "IsDecomposedBy")).toEqual([]);
			await expect(lines.getReferrers([1], "RelatingObject")).rejects.toThrow("No type in IFC4 has the inverse property RelatingObject");
		});

		test.each(["IFC2X3", "IFC4", "IFC4X3"])('finds what the inverse properties of lines have in %s', async (schema) => {
			const lines = await createReader(file([
				"#1=IFCWALL($,$,$,$,$,$,$,$,$);",
				"#2=IFCRELAGGREGATES($,$,$,$,#1,(#3));",
				"#3=IFCWALL($,$,$,$,$,$,$,$,$);",
				"#4=IFCRELNESTS($,$,$,$,#1,(#3));", // also a decomposition in IFC2X3
				"#5=IFCRELVOIDSELEMENT($,$,$,$,#1,#6);",
				"#6=IFCOPENINGELEMENT($,$,$,$,$,$,$,$,$);",
				"#7=IFCRELVOIDSELEMENT($,$,$,$,#3,#6);", // an opening only voids one element
			], `FILE_SCHEMA(('${schema}'));`));
			for (const [id, name, expected] of [[1, "IsDecomposedBy", schema === "IFC2X3" ? [2, 4] : [2]], [1, "HasOpenings", [5]], [6, "VoidsElements", [5]]] as const) {
				const line = await lines.getLine(id, { inverse: true, inversePropKey: name });
				const found = await lines.getReferrers([id], name);
				expect([...found].sort()).toEqual(expected);
				expect([line[name]].flat().map((r: any) => r.value)).toEqual(found);
			}
		});
	});

	describe('inverse properties', () => {
		const bytes = file([
			"#1=IFCWALL('0YvctVUKr0kugbFTf53O9L',$,$,$,$,$,$,$,$);",
			"#2=IFCWALL('1YvctVUKr0kugbFTf53O9L',$,$,$,$,$,$,$,$);",
			"#3=IFCSPACE('2YvctVUKr0kugbFTf53O9L',$,$,$,$,$,$,$,$,$,$);",
			"#9=IFCRELAGGREGATES('3YvctVUKr0kugbFTf53O9L',$,$,$,#3,(#1,#2));",
			"#5=IFCRELAGGREGATES('4YvctVUKr0kugbFTf53O9L',$,$,$,#3,(#1));", // out of order: the file decides
			"#6=IFCRELDEFINESBYPROPERTIES('5YvctVUKr0kugbFTf53O9L',$,$,$,(#1,#2,#3),#7);",
			"#7=IFCPROPERTYSET('6YvctVUKr0kugbFTf53O9L',$,$,$,(#8));",
			"#8=IFCPROPERTYSINGLEVALUE('n',$,IFCLABEL('a'),$);",
			"#10=IFCRELASSOCIATESMATERIAL('7YvctVUKr0kugbFTf53O9L',$,$,$,(#2),#11);", // of a subtype
			"#11=IFCMATERIAL('m',$,$);",
		]);
		const ids = [1, 2, 3, 5, 6, 7, 8, 9, 10, 11];

		test.each([[false, null], [true, null], [false, 'IsDecomposedBy'], [true, 'HasAssociations']])('are those of GetLine: flatten %s, only %s', async (flatten, key) => {
			const lines = await createReader(bytes);
			const modelID = ifcApi.OpenModel(bytes);
			const expected = ids.map((id) => ifcApi.GetLine(modelID, id, flatten, true, key));
			expect(await lines.getLines(ids, { flatten, inverse: true, inversePropKey: key })).toEqual(expected);
			expect(await lines.getLine(3, { flatten, inverse: true, inversePropKey: key })).toEqual(expected[2]);
			ifcApi.CloseModel(modelID);
		});

		test('read the lines they come from once', async () => {
			const lines = await createReader(bytes);
			const readLines = jest.spyOn(lines["index"], "readLines");
			await lines.getLines([1, 2, 3], { inverse: true });
			readLines.mockClear();
			expect((await lines.getLine(3, { inverse: true })).IsDecomposedBy.map((r: any) => r.value)).toEqual([9, 5]);
			expect(readLines).toHaveBeenCalledTimes(1); // line 3 itself
		});
	});

	test.each(["dental_clinic.ifc", "ISSUE_034_HouseZ.ifc", "KIT-Simple-Road-Test-Web-IFC4x3_RC2.ifc"])('matches the model on every line of %s', async (name) => {
		const bytes = fs.readFileSync(path.join(__dirname, '../ifcfiles/public', name));
		ifcApi.CloseModel(await expectSameAsModel(await createReader(bytes), bytes));
	});
});
