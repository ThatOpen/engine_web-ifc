const { test, beforeAll, afterAll } = require("@jest/globals");
const assert = require("node:assert/strict");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// In STEP an empty string is a value, also inside an aggregate, where '$' cannot appear.
const ifc = `ISO-10303-21;
HEADER;
FILE_DESCRIPTION((''),'2;1');
FILE_NAME('','',(''),(''),'','','');
FILE_SCHEMA(('IFC4'));
ENDSEC;
DATA;
#1=IFCPROPERTYENUMERATEDVALUE('Status',$,(IFCLABEL('')),$);
#2=IFCPROPERTYENUMERATEDVALUE('Status',$,(IFCLABEL('A'),IFCLABEL(''),IFCLABEL('B')),$);
#3=IFCPOSTALADDRESS($,$,$,$,(''),$,'',$,'','Unknown');
ENDSEC;
END-ISO-10303-21;
`;

let api;
let model;
beforeAll(async () => {
  api = new w.IfcAPI();
  await api.Init();
  model = api.OpenModel(new TextEncoder().encode(ifc));
});
afterAll(() => api.CloseModel(model));

test("empty string in a select list is read as a value", () => {
  assert.deepEqual(api.GetLine(model, 1).EnumerationValues.map((v) => v.value), [""]);
  assert.deepEqual(api.GetLine(model, 2).EnumerationValues.map((v) => v.value), ["A", "", "B"]);
});

test("empty string in a typed list is read as a value", () => {
  assert.deepEqual(api.GetLine(model, 3).AddressLines.map((v) => v.value), [""]);
});

test("empty strings in lists survive a write round trip", () => {
  for (const id of [1, 2, 3]) api.WriteLine(model, api.GetLine(model, id));
  const saved = new TextDecoder().decode(api.SaveModel(model));
  assert.match(saved, /#1=IFCPROPERTYENUMERATEDVALUE\('Status',\$,\(IFCLABEL\(''\)\),\$\);/);
  assert.match(saved, /#2=IFCPROPERTYENUMERATEDVALUE\('Status',\$,\(IFCLABEL\('A'\),IFCLABEL\(''\),IFCLABEL\('B'\)\),\$\);/);
  assert.match(saved, /#3=IFCPOSTALADDRESS\(\$,\$,\$,\$,\(''\),\$,'',\$,'','Unknown'\);/);
});
