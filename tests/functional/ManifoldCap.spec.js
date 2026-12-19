const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// A wall with two openings, taken from ISSUE_098_R8_F1_MAB_AR_M3_XX_XXX_MO_7000.ifc (metres). Simplifying the
// Boolean result leaves a triangle whose third vertex lies on its longest edge. A triangle without area is dropped
// when the mesh is placed, which left a T-junction: three edges of the wall surface with one triangle each.
test("a zero-area triangle in a Boolean result does not open the solid", async () => {
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(fs.readFileSync(path.join(__dirname, "fixtures/manifold-cap/wall-openings.ifc")), {
    COORDINATE_TO_ORIGIN: true,
  });
  const edges = new Map();
  let volume = 0;
  api.StreamMeshes(model, [96], (mesh) => {
    for (let k = 0; k < mesh.geometries.size(); k++) {
      const g = api.GetGeometry(model, mesh.geometries.get(k).geometryExpressID);
      const vertices = api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize());
      const indices = api.GetIndexArray(g.GetIndexData(), g.GetIndexDataSize());
      // Weld positions to 0.1 mm, so that edges are matched by position, not by vertex index
      const key = (i) => [0, 1, 2].map((axis) => Math.round(vertices[i * 6 + axis] * 1e4)).join(",");
      const point = (i) => [0, 1, 2].map((axis) => vertices[i * 6 + axis]);
      for (let i = 0; i < indices.length; i += 3) {
        const corners = [indices[i], indices[i + 1], indices[i + 2]];
        for (let e = 0; e < 3; e++) {
          const a = key(corners[e]), b = key(corners[(e + 1) % 3]);
          const edge = a < b ? `${a}|${b}` : `${b}|${a}`;
          edges.set(edge, (edges.get(edge) || 0) + 1);
        }
        const [a, b, c] = corners.map(point);
        volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6;
      }
      g.delete();
    }
  });
  api.CloseModel(model);
  const open = [...edges.values()].filter((count) => count !== 2).length;
  assert.equal(open, 0);
  assert.ok(Math.abs(volume - 3.68206) < 1e-4, `volume ${volume}`);
});
