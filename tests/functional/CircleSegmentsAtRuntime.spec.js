const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// A cylinder (extruded circle) and a box: only the cylinder depends on the number of circle segments.
const ifc = `ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('ViewDefinition [CoordinationView]'),'2;1');
FILE_NAME('','',(''),(''),'','','');
FILE_SCHEMA(('IFC4'));
ENDSEC;
DATA;
#1=IFCCARTESIANPOINT((0.,0.,0.));
#2=IFCDIRECTION((0.,0.,1.));
#3=IFCDIRECTION((1.,0.,0.));
#4=IFCAXIS2PLACEMENT3D(#1,#2,#3);
#5=IFCGEOMETRICREPRESENTATIONCONTEXT($,'Model',3,1.E-05,#4,$);
#6=IFCSIUNIT(*,.LENGTHUNIT.,$,.METRE.);
#7=IFCUNITASSIGNMENT((#6));
#8=IFCPROJECT('0YvctVUKr0kugbFTf53O9L',$,'Segments',$,$,$,$,(#5),#7);
#9=IFCLOCALPLACEMENT($,#4);
#10=IFCCARTESIANPOINT((0.,0.));
#11=IFCAXIS2PLACEMENT2D(#10,$);
#12=IFCCIRCLEPROFILEDEF(.AREA.,$,#11,0.5);
#13=IFCEXTRUDEDAREASOLID(#12,#4,#2,1.);
#14=IFCSHAPEREPRESENTATION(#5,'Body','SweptSolid',(#13));
#15=IFCPRODUCTDEFINITIONSHAPE($,$,(#14));
#16=IFCBUILDINGELEMENTPROXY('1YvctVUKr0kugbFTf53O9L',$,'cylinder',$,$,#9,#15,$,$);
#20=IFCRECTANGLEPROFILEDEF(.AREA.,$,#11,1.,1.);
#21=IFCEXTRUDEDAREASOLID(#20,#4,#2,1.);
#22=IFCSHAPEREPRESENTATION(#5,'Body','SweptSolid',(#21));
#23=IFCPRODUCTDEFINITIONSHAPE($,$,(#22));
#24=IFCBUILDINGELEMENTPROXY('2YvctVUKr0kugbFTf53O9L',$,'box',$,$,#9,#23,$,$);
ENDSEC;
END-ISO-10303-21;
`;

async function triangles(settings, segments) {
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(new TextEncoder().encode(ifc), settings);
  const counts = {};
  const run = () => api.StreamAllMeshes(model, (mesh) => {
    let n = 0;
    for (let k = 0; k < mesh.geometries.size(); k++) n += api.GetGeometry(model, mesh.geometries.get(k).geometryExpressID).GetIndexDataSize() / 3;
    counts[mesh.expressID] = n;
  });
  run(); // geometry built with the OpenModel setting is cached
  if (segments !== undefined) {
    api.SetCircleSegments(model, segments);
    assert.equal(api.GetCircleSegments(model), segments);
    run();
  }
  api.CloseModel(model);
  return counts;
}

test("SetCircleSegments gives the same meshes as CIRCLE_SEGMENTS at OpenModel", async () => {
  const atOpen = await triangles({ CIRCLE_SEGMENTS: 32 });
  const atRuntime = await triangles({}, 32);
  assert.deepEqual(atRuntime, atOpen);
});

test("SetCircleSegments changes curved geometry only", async () => {
  const coarse = await triangles({}, 8);
  const fine = await triangles({}, 48);
  assert.ok(fine[16] > coarse[16], JSON.stringify({ coarse, fine }));
  assert.equal(fine[24], coarse[24]);
});

test("the default number of circle segments is unchanged", async () => {
  const api = new w.IfcAPI();
  await api.Init();
  const model = api.OpenModel(new TextEncoder().encode(ifc));
  assert.equal(api.GetCircleSegments(model), 12);
  api.CloseModel(model);
});
