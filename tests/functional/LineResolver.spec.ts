import * as fs from 'fs';
import * as path from 'path';
import { FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA, IfcAPI, LineResolver, LogLevel, ModelLoadCallback } from '../../dist/web-ifc-api-node.js';

const file = (lines: string[], schema = "FILE_SCHEMA(('IFC4'));") => new TextEncoder().encode(
	`ISO-10303-21;HEADER;FILE_DESCRIPTION(('a;b'),'2;1');FILE_NAME('caf\\X2\\00E9\\X0\\','',(''),(''),'','','');${schema}ENDSEC;DATA;${lines.join("\n")}ENDSEC;END-ISO-10303-21;`);

const callback = (bytes: Uint8Array): ModelLoadCallback => (offset, size) => bytes.subarray(offset, offset + size);

let ifcApi: IfcAPI;
const resolver = async (bytes: Uint8Array) => ifcApi.CreateLineResolver(await ifcApi.CreateLineIndex(callback(bytes)));

beforeAll(async () => {
	ifcApi = new IfcAPI();
	await ifcApi.Init();
	ifcApi.SetLogLevel(LogLevel.LOG_LEVEL_OFF);
});

/** The model decides what a line is: the resolver has to give the same objects. */
async function expectSameAsModel(lines: LineResolver, bytes: Uint8Array) {
	const modelID = ifcApi.OpenModel(bytes);
	const ids = Array.from(lines.index.getAllLines());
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

describe('LineResolver', () => {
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
		const lines = await resolver(bytes);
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
		const lines = await resolver(file(values));
		expect(await lines.getLine(99)).toBeUndefined();
		expect((await lines.getLines([99, 2, 98, 1, 2])).map((line) => line?.expressID)).toEqual([undefined, 2, undefined, 1, 2]);
		expect(await lines.getLines([])).toEqual([]);
	});

	test('reads the last of the lines that share an ID, and an ID that precedes another statement', async () => {
		const bytes = file(["#1=IFCLABEL('first');", "#1=IFCPERSON('last',$,$,$,$,$,$,$);", "#5;", "#6=IFCPERSON('b',$,$,$,$,$,$,$);"]);
		ifcApi.CloseModel(await expectSameAsModel(await resolver(bytes), bytes));
	});

	test('throws for a type that is not in the schema, as GetLine does', async () => {
		const lines = await resolver(file(["#1=IFCNOTATYPE($);"]));
		await expect(lines.getLine(1)).rejects.toThrow();
	});

	test('throws if the source changed since it was indexed', async () => {
		const bytes = file(values);
		const lines = await resolver(bytes);
		bytes.fill(32);
		await expect(lines.getLine(1)).rejects.toThrow("#1 is not where it was indexed");
	});

	test.each([["no schema", ""], ["an unknown schema", "FILE_SCHEMA(('AP214'));"]])('rejects a file with %s', async (_name, schema) => {
		await expect(resolver(file(values, schema))).rejects.toThrow(/schema/i);
	});

	test('follows references', async () => {
		const lines = await resolver(file([
			"#1=IFCAXIS2PLACEMENT3D(#2,$,#99);",
			"#2=IFCCARTESIANPOINT((1.,2.,3.));",
			"#4=IFCLOCALPLACEMENT(#4,#1);",
		]));
		const placement = await lines.getLine(1);
		const location = await lines.getLine(placement.Location);
		expect(location.Coordinates.map((c: any) => c.value)).toEqual([1, 2, 3]);
		expect(await lines.getLine(placement.RefDirection)).toBeUndefined(); // the file has no #99
		expect(await lines.getLines([placement.Location, 1, placement.RefDirection, { value: 4 }])).toEqual([location, placement, undefined, await lines.getLine(4)]);

		// lines are not kept
		expect(await lines.getLine(placement.Location)).not.toBe(location);
	});

	test('keeps what refers to lines until it is cleared', async () => {
		const bytes = file(["#1=IFCWALL($);", "#2=IFCRELAGGREGATES($,$,$,$,#1,(#3));", "#3=IFCSLAB($);"]);
		const lines = await resolver(bytes);
		const readLines = jest.spyOn(lines.index, "readLines");
		const count = async () => {
			readLines.mockClear();
			expect((await lines.getLine(1, false, true, "IsDecomposedBy")).IsDecomposedBy).toEqual([{ type: 5, value: 2 }]);
			return readLines.mock.calls.length;
		};
		expect(await count()).toBe(2);
		expect(await count()).toBe(1); // only the line itself
		lines.clear();
		expect(await count()).toBe(2);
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
		const lines = await resolver(bytes);
		const modelID = ifcApi.OpenModel(bytes);
		const ids = [1, 2, 3, 4, 5, 6, 7, 8];
		expect(await lines.getLines([...ids, 97], true)).toEqual([...ids.map((id) => ifcApi.GetLine(modelID, id, true)), undefined]);
		ifcApi.CloseModel(modelID);

		// one object per line, however often it is referred to
		const placement = await lines.getLine(4, true);
		expect(placement.RelativePlacement).toBe(placement.PlacementRelTo.RelativePlacement);
	});

	test('flattens lines that refer to each other', async () => {
		const lines = await resolver(file(["#1=IFCLOCALPLACEMENT(#2,$);", "#2=IFCLOCALPLACEMENT(#1,$);"]));
		const second = (await lines.getLine(1, true)).PlacementRelTo;
		expect(second.expressID).toBe(2);
		expect(second.PlacementRelTo.PlacementRelTo).toBe(second);
	});

	test('stops at lines that refer to themselves, directly or through others', async () => {
		const lines = await resolver(file([
			"#1=IFCLOCALPLACEMENT(#1,$);",
			"#2=IFCLOCALPLACEMENT(#3,$);", "#3=IFCLOCALPLACEMENT(#4,$);", "#4=IFCLOCALPLACEMENT(#2,$);",
			"#5=IFCLOCALPLACEMENT(#2,$);",
			"#6=IFCPOLYLINE((#7,#6,#7));", "#7=IFCPOLYLINE((#6,#7));",
		]));
		const readLines = jest.spyOn(lines.index, "readLines");
		for (const id of [1, 2, 5, 6]) {
			readLines.mockClear();
			await lines.getLine(id, true);
			// each line once, and the first one again if others refer to it
			const read = readLines.mock.calls.flatMap(([ids]) => Array.from(ids));
			expect(read.slice(1)).toEqual([...new Set(read.slice(1))]);
			await lines.getLine(id, true, true);
		}
		const self = (await lines.getLine(1, true)).PlacementRelTo;
		expect(self.PlacementRelTo).toBe(self);
		const third = (await lines.getLine(5, true)).PlacementRelTo;
		expect(third.PlacementRelTo.PlacementRelTo.PlacementRelTo).toBe(third);
		const list = (await lines.getLine(6, true)).Points[0];
		expect(list.Points[1]).toBe(list);
	});

	test('keeps the values in a list that also has references', async () => {
		const lines = await resolver(file([
			"#1=IFCTRIMMEDCURVE(#2,(#3,IFCPARAMETERVALUE(3.5)),(IFCPARAMETERVALUE(2.),#3),.T.,.CARTESIAN.);",
			"#2=IFCLINE(#3,$);",
			"#3=IFCCARTESIANPOINT((1.,2.));",
		]));
		const curve = await lines.getLine(1, true);
		expect(curve.Trim1.map((t: any) => t.expressID ?? t.value)).toEqual([3, 3.5]);
		expect(curve.Trim2.map((t: any) => t.expressID ?? t.value)).toEqual([2, 3]);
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
			const lines = await resolver(bytes);
			const modelID = ifcApi.OpenModel(bytes);
			const expected = ids.map((id) => ifcApi.GetLine(modelID, id, flatten, true, key));
			expect(await lines.getLines(ids, flatten, true, key)).toEqual(expected);
			expect(await lines.getLine(3, flatten, true, key)).toEqual(expected[2]);
			ifcApi.CloseModel(modelID);
		});

		test('read the lines they come from once', async () => {
			let reads = 0;
			const index = await ifcApi.CreateLineIndex(callback(bytes));
			const readLines = index.readLines.bind(index);
			index.readLines = (expressIDs) => { reads++; return readLines(expressIDs); };
			const lines = ifcApi.CreateLineResolver(index);
			await lines.getLines([1, 2, 3], false, true);
			reads = 0;
			expect((await lines.getLine(3, false, true)).IsDecomposedBy.map((r: any) => r.value)).toEqual([9, 5]);
			expect(reads).toBe(1); // line 3 itself
		});
	});

	test.each(["dental_clinic.ifc", "ISSUE_034_HouseZ.ifc", "KIT-Simple-Road-Test-Web-IFC4x3_RC2.ifc"])('matches the model on every line of %s', async (name) => {
		const bytes = fs.readFileSync(path.join(__dirname, '../ifcfiles/public', name));
		ifcApi.CloseModel(await expectSameAsModel(await resolver(bytes), bytes));
	});
});
