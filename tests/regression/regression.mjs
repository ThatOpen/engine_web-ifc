import { readFileSync, writeFileSync, readdirSync, readSync, openSync, closeSync } from "fs";
import * as path from "path"
const {createHash} = await import('node:crypto');
import {IfcAPI} from "../../dist/web-ifc-api-node.js";
import AdmZip from 'adm-zip';

const REGRESSION_FILES_DIR = "./tests/ifcfiles/";
const REGRESSION_RESULT_FILE = "./tests/regression/results.json";

// Values are rounded to this many decimals before hashing, so that a difference in the last bits of a
// float does not count as a change while any visible change in a mesh does.
const DECIMALS = 6;

var ifcAPI;
var regressionResults = {};


async function RunRegression()
{
    let update = false;
    if (process.argv.includes("update")) update = true;
    ifcAPI = new IfcAPI();
    await ifcAPI.Init();
    let files = await GetRegressionFiles();
    for (let fileName of files) {
      let properFileName = fileName.replaceAll("\\","/");
      regressionResults[properFileName] = CreateModelResults(fileName);
    }
    if (update) {
      writeFileSync(REGRESSION_RESULT_FILE, JSON.stringify(regressionResults));
      console.log("--------Results Updated-----------");
      return;
    }
    let regressionResultsCurrent = JSON.parse(readFileSync(REGRESSION_RESULT_FILE));
    console.log("--------Regression Results-----------");
    let passTests = true;
    for (let fileName in regressionResults) {
      fileName = fileName.replaceAll("\\","/");
      if (fileName in regressionResultsCurrent) {
        if (regressionResultsCurrent[fileName] == regressionResults[fileName]) console.log(fileName+"- PASS");
        else {
          console.log(fileName+"- FAIL");
          passTests = false;
        }
      } else console.log("Could not find:"+fileName);
    }
    if (!passTests) {
      console.log("One or models failed - please verify the models and if you are happy run npm run regression-update");
      process.exit(1);
    }
}

async function GetRegressionFiles()
{
    let files = readdirSync(REGRESSION_FILES_DIR+"public/").filter((f) => ( f.endsWith(".ifc") || f.endsWith(".ifczip")) ).map((f) => path.join(REGRESSION_FILES_DIR+"public/", f));
    let privateFiles = [];
    try {
      privateFiles = await readdirSync(REGRESSION_FILES_DIR+"private/").filter((f) => ( f.endsWith(".ifc") || f.endsWith(".ifczip")) ).map((f) => path.join(REGRESSION_FILES_DIR+"private/", f));
    } catch (e) {}
    return files.concat(privateFiles);
}

// Hash of the meshes of a model: for every product in streaming order, its express ID and, for each placed
// geometry, the colour, the placement and the vertex (positions and normals) and index data.
function CreateModelResults(filename)
{
  let modelID;
  let file;
  console.log("Parsing:"+filename);
  if (filename.includes(".ifczip"))  {
    let zip = new AdmZip(filename);
    zip.getEntries().forEach(function (zipEntry) {
      modelID = ifcAPI.OpenModel(zipEntry.getData());
    });
  } else {
    file = openSync(filename);
    let retriever = function (offset, size) {
      let data = new Uint8Array(size);
      let bytesRead = readSync(file,data,0,size,offset);
      if (bytesRead <= 0 ) return new Uint8Array(0);
      return data;
    }
    modelID = ifcAPI.OpenModelFromCallback(retriever);
  }

  const hash = createHash('sha256');
  const scale = 10 ** DECIMALS;
  const rounded = (values) => {
    const out = new Float64Array(values.length);
    for (let i = 0; i < values.length; i++) out[i] = Math.round(values[i] * scale) / scale + 0; // + 0 turns -0 into 0
    return Buffer.from(out.buffer);
  };
  let geometries = 0;
  ifcAPI.StreamAllMeshes(modelID, (mesh) => {
    hash.update(Buffer.from(new Uint32Array([mesh.expressID]).buffer));
    const placedGeometries = mesh.geometries;
    for (let i = 0; i < placedGeometries.size(); i++) {
      const placedGeometry = placedGeometries.get(i);
      const geometry = ifcAPI.GetGeometry(modelID, placedGeometry.geometryExpressID);
      const verts = ifcAPI.GetVertexArray(geometry.GetVertexData(), geometry.GetVertexDataSize());
      const indices = ifcAPI.GetIndexArray(geometry.GetIndexData(), geometry.GetIndexDataSize());
      const color = placedGeometry.color;
      hash.update(rounded([color.x, color.y, color.z, color.w]));
      hash.update(rounded(placedGeometry.flatTransformation));
      hash.update(rounded(verts));
      hash.update(Buffer.from(indices.buffer, indices.byteOffset, indices.byteLength));
      geometry.delete();
      geometries++;
    }
  });
  ifcAPI.CloseModel(modelID);
  if (file !== undefined) closeSync(file);

  console.log("Parsed Model:"+filename+" Loading " + geometries +" geometries");
  return hash.digest('hex');
}

RunRegression().then(() => console.log("FINISHED")).catch((e) => {
  console.log(e);
  process.exit(1);
});
