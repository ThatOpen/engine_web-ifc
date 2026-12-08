const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// A steel beam (about 0.2 m across, metres) cut by two polygonal bounded half-spaces. A plane intersection
// tolerance of 0.1 model units is half the profile; inside a boolean it is limited relative to the operands, so the
// result is the same as with the default and comes quickly.
async function beam(tolerance) {
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(fs.readFileSync(path.join(__dirname, "fixtures/coarse-plane-tolerance/beam-halfspace.ifc")), {
    COORDINATE_TO_ORIGIN: true, TOLERANCE_PLANE_INTERSECTION: tolerance,
    TOLERANCE_PLANE_DEVIATION: 3e-4, TOLERANCE_BACK_DEVIATION_DISTANCE: 3e-4, TOLERANCE_INSIDE_OUTSIDE_PERIMETER: 1e-10,
  });
  const start = Date.now();
  const vertices = [];
  api.StreamMeshes(model, [456323], (mesh) => {
    for (let k = 0; k < mesh.geometries.size(); k++) {
      const g = api.GetGeometry(model, mesh.geometries.get(k).geometryExpressID);
      vertices.push(...api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize()));
    }
  });
  api.CloseModel(model);
  return { ms: Date.now() - start, vertices };
}

test("a coarse plane intersection tolerance gives the default result, quickly", async () => {
  const fine = await beam(1e-4);
  const coarse = await beam(1e-1);
  assert.ok(fine.vertices.length > 0);
  assert.equal(coarse.vertices.length, fine.vertices.length);
  for (let i = 0; i < fine.vertices.length; i++) assert.ok(Math.abs(coarse.vertices[i] - fine.vertices[i]) < 1e-5);
  assert.ok(coarse.ms < 5000, `${coarse.ms} ms`);
}, 60000);
