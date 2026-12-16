const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// A 0.2 m slab whose outline is four cubic Bezier spans (IfcBSplineCurveWithKnots), less a 1 m square and a
// 0.5 m radius circular opening. Exact area of the outline: 32.0925 m2.
test("cubic B-spline profile is sampled finely enough for the slab volume", async () => {
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(fs.readFileSync(path.join(__dirname, "fixtures/bspline-slab/spline-slab.ifc")), { COORDINATE_TO_ORIGIN: false, CIRCLE_SEGMENTS: 96 });
  let volume = 0;
  api.StreamAllMeshes(model, (mesh) => {
    for (let k = 0; k < mesh.geometries.size(); k++) {
      const placed = mesh.geometries.get(k), m = placed.flatTransformation;
      const g = api.GetGeometry(model, placed.geometryExpressID);
      const v = api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize());
      const ix = api.GetIndexArray(g.GetIndexData(), g.GetIndexDataSize());
      const p = (i) => [0, 1, 2].map((r) => m[r] * v[i * 6] + m[4 + r] * v[i * 6 + 1] + m[8 + r] * v[i * 6 + 2] + m[12 + r]);
      for (let t = 0; t < ix.length; t += 3) {
        const [a, b, c] = [p(ix[t]), p(ix[t + 1]), p(ix[t + 2])];
        volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6;
      }
    }
  });
  api.CloseModel(model);
  const expected = (32.0925 - 1 - Math.PI * 0.25) * 0.2;
  const relativeError = Math.abs(Math.abs(volume) - expected) / expected;
  assert.ok(relativeError < 0.002, `volume ${Math.abs(volume)} vs ${expected}`);
});
