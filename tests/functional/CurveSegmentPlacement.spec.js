const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { IfcAPI, LogLevel, IFCBUILDINGELEMENTPROXY } = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

const fixtures = path.join(__dirname, "fixtures", "curve-segment-placement");

async function bounds(file) {
  const api = new IfcAPI();
  await api.Init();
  api.SetLogLevel(LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(new Uint8Array(fs.readFileSync(path.join(fixtures, file))), { CIRCLE_SEGMENTS: 24 });
  try {
    const ids = api.GetLineIDsWithType(model, IFCBUILDINGELEMENTPROXY);
    const mesh = api.GetFlatMesh(model, ids.get(0));
    const min = [Infinity, Infinity, Infinity];
    const max = [-Infinity, -Infinity, -Infinity];
    for (let k = 0; k < mesh.geometries.size(); k++) {
      const placed = mesh.geometries.get(k);
      const t = placed.flatTransformation;
      const g = api.GetGeometry(model, placed.geometryExpressID);
      const v = api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize());
      for (let j = 0; j < v.length; j += 6) {
        const [x, y, z] = [v[j], v[j + 1], v[j + 2]];
        const yUp = [t[0] * x + t[4] * y + t[8] * z + t[12], t[1] * x + t[5] * y + t[9] * z + t[13], t[2] * x + t[6] * y + t[10] * z + t[14]];
        // flatTransformation maps IFC Z-up to Y-up; compare in IFC coordinates
        const p = [yUp[0], -yUp[2], yUp[1]];
        for (let i = 0; i < 3; i++) {
          min[i] = Math.min(min[i], p[i]);
          max[i] = Math.max(max[i], p[i]);
        }
      }
      g.delete();
    }
    return { min, max };
  } finally {
    api.CloseModel(model);
  }
}

// The tolerance covers the tessellation of the disk and of arcs.
function assertBounds(actual, expected) {
  for (const key of ["min", "max"]) {
    for (let i = 0; i < 3; i++) {
      assert.ok(Math.abs(actual[key][i] - expected[key][i]) < 0.01, `${key} ${actual[key]}, expected ${expected[key]}`);
    }
  }
}

// A 0.1 m swept disk along an IfcCompositeCurve with one 2 m IfcLine segment. The segment's
// IfcAxis2Placement3D puts its start at (10, 20, 5) with RefDirection +Z, so the disk runs upwards.
test("composite curve segment with IfcAxis2Placement3D", async () => {
  assertBounds(await bounds("composite-3d-placement.ifc"), { min: [9.9, 19.9, 5], max: [10.1, 20.1, 7] });
});

// The 1 m IfcLine ends at (1, 0). The unit IfcCircle also starts at (1, 0) before placement.
// Keep that point to align the arc along +X and end at (2, 1).
test("composite curve segments start at their Placement", async () => {
  assertBounds(await bounds("composite-line-arc.ifc"), { min: [0, -0.1, -0.1], max: [2.1, 1, 0.1] });
});

// Same line and arc joined by CONTINUOUS, closed off by a zero-length DISCONTINUOUS segment. The unit
// IfcCircle starts along +Y, so connecting it to the line end without its Placement would turn the
// arc back towards (0, 1).
test("composite curve segment joined by CONTINUOUS follows its Placement", async () => {
  assertBounds(await bounds("composite-continuous.ifc"), { min: [0, -0.1, -0.1], max: [2.1, 1, 0.1] });
});

// A vertical 1 m IfcLine followed by a unit IfcCircle joined by CONTSAMEGRADIENT. The arc's
// IfcAxis2Placement3D starts it upwards at (0, 0, 1) and bends it towards -Y, ending at (0, -1, 2).
test("composite curve segment joined by CONTSAMEGRADIENT keeps a vertical tangent", async () => {
  assertBounds(await bounds("composite-vertical-tangent.ifc"), { min: [-0.1, -1, 0], max: [0.1, 0.1, 2.1] });
});

// A 0.1 m swept disk along one IfcCurveSegment on an IfcLine whose IfcVector has magnitude 2 along +X.
// A SegmentLength of IfcParameterValue(3) spans 3 * 2 = 6 m; IfcLengthMeasure(3) spans 3 m.
test("composite curve segment on IfcLine scales IfcParameterValue by the IfcVector magnitude", async () => {
  assertBounds(await bounds("composite-line-vector-parameter.ifc"), { min: [0, -0.1, -0.1], max: [6, 0.1, 0.1] });
});

test("composite curve segment on IfcLine keeps IfcLengthMeasure unscaled", async () => {
  assertBounds(await bounds("composite-line-vector-length.ifc"), { min: [0, -0.1, -0.1], max: [3, 0.1, 0.1] });
});
