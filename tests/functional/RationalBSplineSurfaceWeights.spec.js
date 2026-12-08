const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// A quarter cylinder of radius 1 around the z axis as an IfcRationalBSplineSurfaceWithKnots: the arc is a
// rational quadratic (weights 1, sqrt(1/2), 1), once along U and once along V. Every mesh vertex lies on the
// surface, so its distance from the axis must be 1; without the weights the arc bulges by 6 %.
test.each(["cylinder-arc-along-u.ifc", "cylinder-arc-along-v.ifc"])("rational B-spline surface uses its weights: %s", async (file) => {
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(fs.readFileSync(path.join(__dirname, "fixtures/rational-bspline-surface", file)));
  let worst = 0, vertices = 0;
  api.StreamAllMeshes(model, (mesh) => {
    for (let k = 0; k < mesh.geometries.size(); k++) {
      const placed = mesh.geometries.get(k), m = placed.flatTransformation;
      const g = api.GetGeometry(model, placed.geometryExpressID);
      const v = api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize());
      for (let i = 0; i < v.length; i += 6) {
        const x = m[0] * v[i] + m[4] * v[i + 1] + m[8] * v[i + 2] + m[12];
        const z = m[2] * v[i] + m[6] * v[i + 1] + m[10] * v[i + 2] + m[14];
        worst = Math.max(worst, Math.abs(Math.hypot(x, z) - 1)); // y-up output: IFC y = -z
        vertices++;
      }
    }
  });
  api.CloseModel(model);
  assert.ok(vertices > 0);
  assert.ok(worst < 1e-6, `max radius error ${worst}`);
});
