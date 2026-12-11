const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// A planar face bounded by an elliptical arc (semi-axes 4 and 1) from parameter 30 to 150 degrees and the chord
// back. The arc is written once along the ellipse (SameSense .T.) and once against it (SameSense .F., with the
// vertices swapped): both are the same upper segment of the ellipse.
async function faceExtent(file) {
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(fs.readFileSync(path.join(__dirname, "fixtures/elliptical-edge", file)));
  const min = [Infinity, Infinity, Infinity], max = [-Infinity, -Infinity, -Infinity];
  let area = 0;
  api.StreamAllMeshes(model, (mesh) => {
    for (let k = 0; k < mesh.geometries.size(); k++) {
      const placed = mesh.geometries.get(k), m = placed.flatTransformation;
      const g = api.GetGeometry(model, placed.geometryExpressID);
      const v = api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize());
      const ix = api.GetIndexArray(g.GetIndexData(), g.GetIndexDataSize());
      const p = (i) => [0, 1, 2].map((r) => m[r] * v[i * 6] + m[4 + r] * v[i * 6 + 1] + m[8 + r] * v[i * 6 + 2] + m[12 + r]);
      for (let t = 0; t < ix.length; t += 3) {
        const [a, b, c] = [p(ix[t]), p(ix[t + 1]), p(ix[t + 2])];
        const u = [0, 1, 2].map((r) => b[r] - a[r]), q = [0, 1, 2].map((r) => c[r] - a[r]);
        area += Math.hypot(u[1] * q[2] - u[2] * q[1], u[2] * q[0] - u[0] * q[2], u[0] * q[1] - u[1] * q[0]) / 2;
        for (const pt of [a, b, c]) for (let r = 0; r < 3; r++) { min[r] = Math.min(min[r], pt[r]); max[r] = Math.max(max[r], pt[r]); }
      }
    }
  });
  api.CloseModel(model);
  // y-up output: IFC y = -z
  return { area, minX: min[0], maxX: max[0], minY: -max[2], maxY: -min[2] };
}

test.each(["elliptical-edge-same-sense.ifc", "elliptical-edge-reverse-sense.ifc"])("elliptical edge trimmed by its vertices: %s", async (file) => {
  const e = await faceExtent(file);
  const halfChord = 4 * Math.cos(Math.PI / 6);
  assert.ok(Math.abs(e.minX + halfChord) < 1e-6 && Math.abs(e.maxX - halfChord) < 1e-6, JSON.stringify(e));
  assert.ok(Math.abs(e.minY - 0.5) < 1e-6 && e.maxY > 0.99 && e.maxY <= 1 + 1e-9, JSON.stringify(e));
  // exact segment area 2.4567; the 12-segment polygon is slightly smaller
  assert.ok(e.area > 2.40 && e.area < 2.4568, JSON.stringify(e));
});
