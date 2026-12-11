const { test } = require("@jest/globals");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const crypto = require("node:crypto");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// The token tape of a small file is sized to the file instead of a full TAPE_SIZE chunk. Files whose tokens
// outgrow that, and files spread over many chunks, must read exactly as before.

async function meshHash(bytes, settings) {
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(bytes, settings);
  const hash = crypto.createHash("sha256");
  let triangles = 0;
  api.StreamAllMeshes(model, (mesh) => {
    hash.update(String(mesh.expressID));
    for (let k = 0; k < mesh.geometries.size(); k++) {
      const g = api.GetGeometry(model, mesh.geometries.get(k).geometryExpressID);
      const v = api.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize());
      const ix = api.GetIndexArray(g.GetIndexData(), g.GetIndexDataSize());
      triangles += ix.length / 3;
      hash.update(Buffer.from(v.buffer, v.byteOffset, v.byteLength));
      hash.update(Buffer.from(ix.buffer, ix.byteOffset, ix.byteLength));
    }
  });
  api.CloseModel(model);
  return { triangles, hash: hash.digest("hex") };
}

test("a model reads the same with its tape sized to the file and spread over many small chunks", async () => {
  const bytes = fs.readFileSync(path.join(__dirname, "../ifcfiles/public/example.ifc"));
  const fitted = await meshHash(bytes, {});
  const chunked = await meshHash(bytes, { TAPE_SIZE: 64 * 1024 });
  assert.ok(fitted.triangles > 0);
  assert.deepEqual(chunked, fitted);
});

test("a small file whose tokens outgrow its size is read completely", async () => {
  // "#1," is 3 characters but 5 bytes of tokens: 550,000 references are 1.65 MB of text (a 2 MB tape) and
  // 2.75 MB of tokens, so the tape continues in a second chunk.
  const count = 550000;
  const refs = new Array(count).fill("#1").join(",");
  const ifc = `ISO-10303-21;
HEADER;
FILE_DESCRIPTION((''),'2;1');
FILE_NAME('','',(''),(''),'','','');
FILE_SCHEMA(('IFC4'));
ENDSEC;
DATA;
#1=IFCCARTESIANPOINT((0.,0.,0.));
#2=IFCPOLYLINE((${refs}));
#3=IFCCARTESIANPOINT((1.,2.,3.));
ENDSEC;
END-ISO-10303-21;
`;
  const api = new w.IfcAPI();
  await api.Init();
  api.SetLogLevel(w.LogLevel.LOG_LEVEL_OFF);
  const model = api.OpenModel(new TextEncoder().encode(ifc));
  const polyline = api.GetLine(model, 2);
  assert.equal(polyline.Points.length, count);
  assert.ok(polyline.Points.every((p) => p.value === 1));
  assert.deepEqual(api.GetLine(model, 3).Coordinates.map((c) => c.value), [1, 2, 3]);
  api.CloseModel(model);
});
