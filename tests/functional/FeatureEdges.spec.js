const { test, beforeAll, afterAll } = require("@jest/globals");
const assert = require("node:assert/strict");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// A 1 m box and a cylinder (radius 0.5 m, 1 m high, 12 circle segments).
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
#8=IFCPROJECT('0YvctVUKr0kugbFTf53O9L',$,'Edges',$,$,$,$,(#5),#7);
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

let api, model;
const meshes = {};
beforeAll(async () => {
  api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  model = api.OpenModel(new TextEncoder().encode(ifc), { CIRCLE_SEGMENTS: 12 });
  api.StreamAllMeshes(model, (mesh) => {
    const g = api.GetGeometry(model, mesh.geometries.get(0).geometryExpressID);
    meshes[mesh.expressID] = {
      v: Array.from(api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize())),
      ix: Array.from(api.GetIndexArray(g.GetIndexData(), g.GetIndexDataSize())),
    };
  });
});
afterAll(() => api.CloseModel(model));

const totalLength = (lines) => {
  let sum = 0;
  for (let i = 0; i < lines.length; i += 6) sum += Math.hypot(lines[i + 3] - lines[i], lines[i + 4] - lines[i + 1], lines[i + 5] - lines[i + 2]);
  return sum;
};

test("a box has its 12 edges as feature edges", () => {
  const box = meshes[24];
  const lines = api.GetFeatureEdges(box.v, box.ix, {}, 6);
  assert.equal(lines.length / 6, 12);
  assert.ok(Math.abs(totalLength(lines) - 12) < 1e-9);
});

test("a cylinder keeps its two rims but not the facets of its side", () => {
  const cylinder = meshes[16];
  const lines = api.GetFeatureEdges(cylinder.v, cylinder.ix, {}, 6);
  // 12 segments per rim, at a 30 degree fold between side facets, below the default 40 degrees
  assert.equal(lines.length / 6, 24);
  const facets = api.GetFeatureEdges(cylinder.v, cylinder.ix, { angle: 20 }, 6);
  assert.equal(facets.length / 6, 36);
});

test("the border of an open mesh is optional", () => {
  // one square made of two triangles
  const positions = [0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0];
  const indices = [0, 1, 2, 0, 2, 3];
  assert.equal(api.GetFeatureEdges(positions, indices).length / 6, 4);
  assert.equal(api.GetFeatureEdges(positions, indices, { boundary: false }).length / 6, 0);
});
