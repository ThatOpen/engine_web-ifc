const { test, beforeAll, afterAll } = require("@jest/globals");
const assert = require("node:assert/strict");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// Attributes redeclared as DERIVE in a subtype are written as '*'. Files that write '$' or a value there instead
// must still map the remaining attributes to the right fields.
const ifc = `ISO-10303-21;
HEADER;
FILE_DESCRIPTION((''),'2;1');
FILE_NAME('','',(''),(''),'','','');
FILE_SCHEMA(('IFC4'));
ENDSEC;
DATA;
#1=IFCSIUNIT(*,.LENGTHUNIT.,.MILLI.,.METRE.);
#2=IFCSIUNIT($,.LENGTHUNIT.,.MILLI.,.METRE.);
#3=IFCSIUNIT(#4,.LENGTHUNIT.,.MILLI.,.METRE.);
#4=IFCDIMENSIONALEXPONENTS(1,0,0,0,0,0,0);
#5=IFCCARTESIANPOINT((0.,0.,0.));
#6=IFCAXIS2PLACEMENT3D(#5,$,$);
#7=IFCGEOMETRICREPRESENTATIONCONTEXT($,'Model',3,1.E-05,#6,$);
#8=IFCGEOMETRICREPRESENTATIONSUBCONTEXT('Body','Model',*,*,*,*,#7,$,.MODEL_VIEW.,$);
#9=IFCGEOMETRICREPRESENTATIONSUBCONTEXT('Body','Model',$,$,$,$,#7,$,.MODEL_VIEW.,$);
ENDSEC;
END-ISO-10303-21;
`;

let api;
let model;
beforeAll(async () => {
  api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  model = api.OpenModel(new TextEncoder().encode(ifc));
});
afterAll(() => api.CloseModel(model));

test.each([1, 2, 3])("IfcSIUnit #%i keeps UnitType, Prefix and Name", (id) => {
  const unit = api.GetLine(model, id);
  assert.equal(unit.UnitType.value, "LENGTHUNIT");
  assert.equal(unit.Prefix.value, "MILLI");
  assert.equal(unit.Name.value, "METRE");
});

test.each([8, 9])("IfcGeometricRepresentationSubContext #%i keeps its explicit attributes", (id) => {
  const context = api.GetLine(model, id);
  assert.equal(context.ContextIdentifier.value, "Body");
  assert.equal(context.ContextType.value, "Model");
  assert.equal(context.ParentContext.value, 7);
  assert.equal(context.TargetView.value, "MODEL_VIEW");
});
