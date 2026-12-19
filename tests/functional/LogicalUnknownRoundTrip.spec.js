const { test, beforeAll, afterAll } = require("@jest/globals");
const assert = require("node:assert/strict");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// These attributes are declared as LOGICAL, not IfcLogical (most of them in IFC2X3). '.U.' is read as undefined and
// has to be written back as '.U.': written as '*' the argument is dropped when the file is read again and the rest shifts.
const ifc = `ISO-10303-21;
HEADER;
FILE_DESCRIPTION((''),'2;1');
FILE_NAME('','',(''),(''),'','','');
FILE_SCHEMA(('IFC2X3'));
ENDSEC;
DATA;
#1=IFCCARTESIANPOINT((0.,0.));
#2=IFCCARTESIANPOINT((1.,0.));
#3=IFCCARTESIANPOINT((1.,1.));
#4=IFCPOLYLINE((#1,#2));
#5=IFCPOLYLINE((#2,#3));
#6=IFCCOMPOSITECURVESEGMENT(.CONTINUOUS.,.T.,#4);
#7=IFCCOMPOSITECURVESEGMENT(.CONTINUOUS.,.T.,#5);
#8=IFCCOMPOSITECURVE((#6,#7),.U.);
#9=IFCCOMPOSITECURVE((#6,#7),.T.);
#10=IFCCOMPOSITECURVE((#6,#7),.F.);
#11=IFCCOMPOSITECURVE((#6,#7),$);
#12=IFCPRESENTATIONLAYERWITHSTYLE('A-WALL',$,(#8),$,.T.,.F.,.U.,());
#13=IFCCARTESIANPOINT((0.,0.,0.));
#14=IFCAXIS2PLACEMENT3D(#13,$,$);
#15=IFCGEOMETRICREPRESENTATIONCONTEXT($,'Model',3,1.E-05,#14,$);
#16=IFCSHAPEREPRESENTATION(#15,'Axis','Curve2D',(#8));
#17=IFCPRODUCTDEFINITIONSHAPE($,$,(#16));
#18=IFCSHAPEASPECT((#16),'Axis','',.U.,#17);
ENDSEC;
END-ISO-10303-21;
`;
const lines = ifc.split("\n").filter((line) => /^#(8|9|10|11|12|18)=/.test(line));
const interference = "#1=IFCRELINTERFERESELEMENTS('3Dq8VmGnj0L9XyBtHkQ4Ws',$,$,$,#2,#3,$,$,.U.);";
const ifc4 = ifc.replace("IFC2X3", "IFC4").replace(/DATA;[^]*ENDSEC;/, `DATA;\n${interference}\nENDSEC;`);

let api;
let model;
beforeAll(async () => {
  api = new w.IfcAPI();
  await api.Init();
  model = api.OpenModel(new TextEncoder().encode(ifc));
});
afterAll(() => api.CloseModel(model));

test("LOGICAL attributes are read as true, false, undefined or null", () => {
  assert.deepEqual([8, 9, 10, 11].map((id) => api.GetLine(model, id).SelfIntersect), [undefined, true, false, null]);
  const layer = api.GetLine(model, 12);
  assert.deepEqual([layer.LayerOn, layer.LayerFrozen, layer.LayerBlocked], [true, false, undefined]);
  assert.equal(api.GetLine(model, 18).ProductDefinitional, undefined);
});

test("LOGICAL attributes survive a write round trip", () => {
  for (const id of [8, 9, 10, 11, 12, 18]) api.WriteLine(model, api.GetLine(model, id));
  const saved = new TextDecoder().decode(api.SaveModel(model));
  assert.deepEqual(saved.split("\n").filter((line) => /^#(8|9|10|11|12|18)=/.test(line)), lines);

  const reopened = api.OpenModel(new TextEncoder().encode(saved));
  try {
    assert.equal(api.GetLine(reopened, 18).PartOfProductDefinitionShape.value, 17);
    assert.equal(api.GetLine(reopened, 12).LayerStyles.length, 0);
  } finally {
    api.CloseModel(reopened);
  }
});

test("IfcRelInterferesElements keeps an unknown ImpliedOrder in IFC4", () => {
  const model4 = api.OpenModel(new TextEncoder().encode(ifc4));
  try {
    assert.equal(api.GetLine(model4, 1).ImpliedOrder, undefined);
    api.WriteLine(model4, api.GetLine(model4, 1));
    assert.ok(new TextDecoder().decode(api.SaveModel(model4)).split("\n").includes(interference));
  } finally {
    api.CloseModel(model4);
  }
});
