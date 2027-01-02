import { IfcApplication } from "./../../src/ifc-schema";
import {
  IfcAPI,
  LogLevel,
  ms,
  Schemas,
  IFCUNITASSIGNMENT,
  IFCAXIS2PLACEMENT3D,
  IFCLENGTHMEASURE,
  IFCCARTESIANPOINT,
  IFCAXIS2PLACEMENT2D,
  IFCCIRCLEPROFILEDEF,
  IFCDIRECTION,
  IFCREAL,
  IFCPOSITIVELENGTHMEASURE,
  IFCCOLUMN,
  IFCEXTRUDEDAREASOLID,
  IFCGLOBALLYUNIQUEID,
  IFCLABEL,
  IFCIDENTIFIER,
} from "../../dist/web-ifc-api";
import { IfcThree } from "./web-ifc-three";
import { Init3DView, InitBasicScene, ClearScene, scene, camera, controls, renderer } from "./web-ifc-scene";
import { SectionTool } from "./web-ifc-section";
import { OpenModelToDisplay } from "./web-ifc-incremental";
import { OpenModelWithStoredIndex } from "./web-ifc-indexed-db";
import * as Monaco from "monaco-editor";
import * as ts_decl from "./ts_src";
import * as ts from "typescript";
import { exampleCode } from "./example";

let ifcAPI = new IfcAPI();
ifcAPI.SetWasmPath("./");
let ifcThree = new IfcThree(ifcAPI);

const LOADER_SETTINGS = {
  COORDINATE_TO_ORIGIN: true,
  CIRCLE_SEGMENTS: 6,
  TOLERANCE_PLANE_INTERSECTION: 1.0e-04,
  TOLERANCE_PLANE_DEVIATION: 1.0e-04,
  TOLERANCE_BACK_DEVIATION_DISTANCE: 1.0e-04,
  TOLERANCE_INSIDE_OUTSIDE_PERIMETER: 1.0e-10,
  TOLERANCE_SCALAR_EQUALITY: 1.0e-04,
  PLANE_REFIT_ITERATIONS: 10,
  BOOLEAN_UNION_THRESHOLD: 150,
};

let timeout = undefined;
let sectionTool: SectionTool | undefined = undefined;

function Edited(monacoEditor: Monaco.editor.IStandaloneCodeEditor) {
  let code = monacoEditor.getValue();

  window.localStorage.setItem("code", code);
  console.log("Saved code...");
}

if (typeof window != "undefined") {
  //@ts-ignore
  window.InitMonaco = (monaco: any) => {
    console.log(ts_decl.ifc_schema);
    // validation settings
    monaco.languages.typescript.typescriptDefaults.setDiagnosticsOptions({
      noSemanticValidation: true,
      noSyntaxValidation: true,
    });

    // compiler options
    monaco.languages.typescript.typescriptDefaults.setCompilerOptions({
      target: monaco.languages.typescript.ScriptTarget.ES6,
      allowNonTsExtensions: true,
    });
    //@ts-ignore
    console.log(
      monaco.languages.typescript.typescriptDefaults.addExtraLib(
        ts_decl.ifc_schema
      )
    );
    console.log(
      monaco.languages.typescript.typescriptDefaults.addExtraLib(
        ts_decl.wifcapi
      )
    );
  };
}

function initMonacoEditor(monacoEditor: Monaco.editor.IStandaloneCodeEditor) {
  let item = window.localStorage.getItem("code");
  if (item) {
    monacoEditor.setValue(item);
  } else {
    monacoEditor.setValue(exampleCode);
  }

  monacoEditor.onDidChangeModelContent((e) => {
    if (timeout) {
      clearTimeout(timeout);
    }
    timeout = setTimeout(() => Edited(monacoEditor), 1000);
  });

  setTimeout(() => {
    Edited(monacoEditor);
  }, 1000);
}

if (typeof window != "undefined") {
  //@ts-ignore
  window.InitWebIfcViewer = async (
    monacoEditor: Monaco.editor.IStandaloneCodeEditor
  ) => {
    await ifcAPI.Init();
    initMonacoEditor(monacoEditor);
    const fileInput = document.getElementById("finput");
    fileInput.addEventListener("change", fileInputChanged);
    const codereset = document.getElementById("rcode");
    codereset.addEventListener("click", resetCode);
    const coderun = document.getElementById("runcode");
    coderun.addEventListener("click", runCode);
    const clearmem = document.getElementById("cmem");
    clearmem.addEventListener("click", clearMem);
    const changeLogLevelSelect = document.getElementById("logLevel");
    changeLogLevelSelect.addEventListener("change", changeLogLevel);
    openOnClick("incremental", "Incremental", LoadModelIncrementally);
    openOnClick("storedIndex", "IndexedDB", LoadModelWithStoredIndex);
    const gitRevEl = document.getElementById("gitrev");
    if (gitRevEl) gitRevEl.textContent = ts_decl.git_rev;
    Init3DView();
    sectionTool = new SectionTool(ifcAPI, ifcThree, scene, renderer, camera, controls);
    const status = document.getElementById("cutStatus");
    sectionTool.onStatus = (text) => { if (status) status.textContent = text; };
    document.getElementById("cutSection").addEventListener("click", () => sectionTool.Section());
    document.getElementById("cutRotate").addEventListener("click", () => sectionTool.Rotate());
    document.getElementById("cutPlan").addEventListener("click", () => sectionTool.Plan());
    document.getElementById("cutOff").addEventListener("click", () => sectionTool.Off());
  };
}

async function changeLogLevel() {
  let fileInput = <HTMLInputElement>document.getElementById("logLevel");
  ifcAPI.SetLogLevel(fileInput.value);
  console.log("Log Level Set to:" + fileInput.value);
}

async function runCode() {
  let model = ifcAPI.CreateModel({ schema: Schemas.IFC4 });

  scene.clear();
  InitBasicScene();
  ifcThree.ClearSectionElements();
  sectionTool?.Reset();

  let code = window.localStorage.getItem("code");
  let compiled = ts.transpileModule(code, {
    compilerOptions: { module: ts.ModuleKind.CommonJS },
  });

  // this is where we do evil stuff
  {
    console.log(` --- Starting EVAL!`);
    eval(
      "(function (ifcAPI,IFCAXIS2PLACEMENT3D,IFCLENGTHMEASURE,IFCCARTESIANPOINT,IFCAXIS2PLACEMENT2D,IFCCIRCLEPROFILEDEF,IFCDIRECTION,IFCREAL,IFCPOSITIVELENGTHMEASURE,IFCCOLUMN,IFCEXTRUDEDAREASOLID,IFCGLOBALLYUNIQUEID,IFCLABEL,IFCIDENTIFIER) {" +
        compiled.outputText +
        "})"
    )(
      ifcAPI,
      IFCAXIS2PLACEMENT3D,
      IFCLENGTHMEASURE,
      IFCCARTESIANPOINT,
      IFCAXIS2PLACEMENT2D,
      IFCCIRCLEPROFILEDEF,
      IFCDIRECTION,
      IFCREAL,
      IFCPOSITIVELENGTHMEASURE,
      IFCCOLUMN,
      IFCEXTRUDEDAREASOLID,
      IFCGLOBALLYUNIQUEID,
      IFCLABEL,
      IFCIDENTIFIER
    );
    console.log(` --- Ending EVAL!`);
  }

  let ifcData = ifcAPI.SaveModel(model);
  let ifcDataString = new TextDecoder("ascii").decode(ifcData);

  ifcAPI.CloseModel(model);

  let m2 = ifcAPI.OpenModel(ifcData);
  ifcThree.LoadAllGeometry(scene, m2);
}

async function resetCode() {
  window.localStorage.setItem("code", exampleCode);
  location.reload();
}

async function clearMem() {
  ClearScene();
  ifcThree.ClearSectionElements();
  sectionTool?.Reset();
  ifcAPI.Dispose();
  await ifcAPI.Init();
}

async function fileInputChanged() {
  let fileInput = <HTMLInputElement>document.getElementById("finput");
  if (fileInput.files.length == 0) return console.log("No files selected!");
  const file = fileInput.files[0];
  await resetWasmMemory();
  const reader = getFileReader(fileInput, file);
  reader.readAsArrayBuffer(file);
}

/** Lets a button choose a file and open it. The file input has the ID of the button, followed by "Input". */
function openOnClick(buttonID: string, name: string, open: (file: File) => Promise<void>) {
  const button = <HTMLInputElement>document.getElementById(buttonID);
  const fileInput = <HTMLInputElement>document.getElementById(`${buttonID}Input`);
  button.addEventListener("click", () => fileInput.click());
  fileInput.addEventListener("change", async () => {
    if (fileInput.files.length == 0) return;
    const file = fileInput.files[0];
    fileInput.value = "";
    button.disabled = true;
    try {
      await open(file);
    } catch (error) {
      console.error(error);
      showMetrics(name, file, [`failed: ${error instanceof Error ? error.message : error}`]);
    }
    button.disabled = false;
  });
}

const MB = (bytes: number) => `${(bytes / 1024 / 1024).toFixed(1)} MB`;
const metrics = new Map<string, string>();

/** Shows the metrics of the last file that was opened in each way, to compare them */
function showMetrics(name: string, file: File, lines: string[]) {
  metrics.set(name, [`${name}: ${file.name}, ${MB(file.size)}`, ...lines].join("\n  "));
  const element = document.getElementById("metrics");
  element.textContent = [...metrics.values()].join("\n\n");
  element.hidden = false;
}

/** Starts with new wasm memory: it only grows, so its size would include what earlier models needed */
async function resetWasmMemory() {
  ifcAPI.Dispose();
  await ifcAPI.Init();
}

/** Adds a model to the scene. Returns what was added and how long it took. */
function displayModel(modelID: number): string[] {
  const start = ms();
  const before = ifcThree.sectionElements.length;
  ifcThree.LoadAllGeometry(scene, modelID);
  const time = ms() - start;
  const elements = ifcThree.sectionElements.slice(before);
  const triangles = elements.reduce((count, { indices }) => count + indices.length / 3, 0);
  sectionTool?.Off();   // a new model: start uncut (its materials have no clipping plane yet)
  return [
    `geometry:    ${time.toFixed(0)} ms (${elements.length} elements, ${triangles} triangles)`,
    `wasm memory: ${MB(ifcAPI.wasmModule.HEAPU8.byteLength)}`,
  ];
}

async function LoadModelIncrementally(file: File) {
  await resetWasmMemory();
  const { modelID, size, lines, allLines, indexSize, times } = await OpenModelToDisplay(ifcAPI, file, LOADER_SETTINGS);
  if (modelID === -1) throw new Error("the model could not be opened");
  const total = times.index + times.find + times.read + times.open;
  showMetrics("Incremental", file, [
    `open:        ${total.toFixed(0)} ms (index ${times.index.toFixed(0)}, find lines ${times.find.toFixed(0)}, ` +
      `read ${times.read.toFixed(0)}, open ${times.open.toFixed(0)})`,
    ...displayModel(modelID),
    `JS memory:   ${MB(size + indexSize)} (lines ${MB(size)}, index ${MB(indexSize)})`,
    `lines used:  ${lines} of ${allLines}`,
  ]);
  ifcAPI.CloseModel(modelID);
}

async function LoadModelWithStoredIndex(file: File) {
  const groupSize = Number((<HTMLSelectElement>document.getElementById("groupSize")).value);
  await resetWasmMemory();
  const opened = await OpenModelWithStoredIndex(ifcAPI, file, groupSize, LOADER_SETTINGS);
  const { modelID, isNew, size, cacheSize, times } = opened;
  if (modelID === -1) throw new Error("the model could not be opened");
  const total = times.index + times.find + times.read + times.open;
  showMetrics("IndexedDB", file, [
    `index:       ${isNew ? "CREATED, as there was none for this file and record size" : "REUSED from the last time"}`,
    `open:        ${total.toFixed(0)} ms (${isNew ? "create index" : "open index"} ${times.index.toFixed(0)}, ` +
      `find lines ${times.find.toFixed(0)}, read ${times.read.toFixed(0)}, open ${times.open.toFixed(0)})`,
    ...displayModel(modelID),
    `JS memory:   ${MB(size + cacheSize)} (lines ${MB(size)}, records ${MB(cacheSize)})`,
    `lines used:  ${opened.lines} of ${opened.allLines}`,
    `index size:  ${MB(opened.indexSize)} in ${opened.records} records, ${opened.recordsRead} read (${groupSize} per record)`,
  ]);
  ifcAPI.CloseModel(modelID);
}

function getFileReader(fileInput: HTMLInputElement, file: File) {
  const start = ms();
  var reader = new FileReader();
  reader.onload = () => {
    const data = getData(reader);
    fileInput.value = "";
    LoadModel(data, file, start).catch((error) => {
      console.error(error);
      showMetrics("Standard", file, [`failed: ${error instanceof Error ? error.message : error}`]);
    });
  };
  reader.onerror = () => {
    fileInput.value = "";
    showMetrics("Standard", file, [`failed: ${reader.error?.message}`]);
  };
  return reader;
}

function getData(reader: FileReader) {
  const startRead = ms();
  //@ts-ignore
  const data = new Uint8Array(reader.result);
  const readTime = ms() - startRead;
  console.log(`Reading took ${readTime} ms`);
  return data;
}

/** @param startRead when reading the file started */
async function LoadModel(data: Uint8Array, file: File, startRead: number) {
  const start = ms();
  //  const modelID = ifcAPI.OpenModel(data, { COORDINATE_TO_ORIGIN: true, CIRCLE_SEGMENTS: 24, TOLERANCE_PLANE_INTERSECTION: 1.0E-04, TOLERANCE_PLANE_DEVIATION: 1.0E-04, TOLERANCE_BACK_DEVIATION_DISTANCE: 1.0E-04, TOLERANCE_INSIDE_OUTSIDE_PERIMETER: 1.0E-10, TOLERANCE_SCALAR_EQUALITY: 1.0E-04, PLANE_REFIT_ITERATIONS: 1, BOOLEAN_UNION_THRESHOLD: 150});
  const modelID = ifcAPI.OpenModel(data, LOADER_SETTINGS);
  // #1092 -> TOLERANCE_PLANE_INTERSECTION: 5.0E-02
  // #1092 A -> TOLERANCE_PLANE_INTERSECTION: 1.0E-01, TOLERANCE_PLANE_DEVIATION: 3.0e-04, TOLERANCE_BACK_DEVIATION_DISTANCE: 3.0e-04, PLANE_REFIT_ITERATIONS: 10
  // #1256 -> TOLERANCE_PLANE_INTERSECTION: 1.0E-02, TOLERANCE_PLANE_DEVIATION: 1.0E-01, TOLERANCE_BACK_DEVIATION_DISTANCE: 1.0E-01
  // #1023 -> TOLERANCE_PLANE_DEVIATION: 1.0E-01, TOLERANCE_BACK_DEVIATION_DISTANCE: 1.0E-01
  // #540 -> TOLERANCE_PLANE_INTERSECTION: 1.0E-03, TOLERANCE_SCALAR_EQUALITY: 1.0E-01, PLANE_REFIT_ITERATIONS: 3
  // #1225 -> TOLERANCE_PLANE_DEVIATION: 1.0E-02, TOLERANCE_BACK_DEVIATION_DISTANCE: 1.0E-02, TOLERANCE_INSIDE_OUTSIDE_PERIMETER: 1.0E-02
  // #1506 -> TOLERANCE_PLANE_INTERSECTION = 1.0E-02, TOLERANCE_PLANE_DEVIATION = 1.0E-02, TOLERANCE_BACK_DEVIATION_DISTANCE = 1.0E-02;
  // #604 -> BOOLEAN_UNION_THRESHOLD: 50
  // https://github.com/ThatOpen/engine_fragment/issues/97 -> CIRCLE_SEGMENTS: 4, PLANE_REFIT_ITERATIONS: 0, BOOLEAN_UNION_THRESHOLD: 1000
  // Ferroflex, samMateo -> CIRCLE_SEGMENTS: 6
  const time = ms() - start;
  console.log(`Opening model took ${time} ms`);
  if (modelID === -1) throw new Error("the model could not be opened");
  showMetrics("Standard", file, [
    `open:        ${(ms() - startRead).toFixed(0)} ms (read ${(start - startRead).toFixed(0)}, open ${time.toFixed(0)})`,
    ...displayModel(modelID),
    `JS memory:   ${MB(data.byteLength)} (the file)`,
  ]);

  if (
    ifcAPI.GetModelSchema(modelID) == "IFC2X3" ||
    ifcAPI.GetModelSchema(modelID) == "IFC4" ||
    ifcAPI.GetModelSchema(modelID) == "IFC4X3_RC4"
  ) {
    //Example to get all types used in the model
    let types = await ifcAPI.GetAllTypesOfModel(modelID);
    if (types) {
      for (let i = 0; i < types.length; i++) {
        let type = types[i];
        //console.log(type);
        //console.log(type.typeID);
        //console.log(type.typeName);
      }
    }
  }

  try {
    // This function should activate only if we are in IFC4X3
    let alignments = await ifcAPI.GetAllAlignments(modelID);
    console.log("Alignments: ", alignments);
  } catch (error) {
    // Code to handle the error
    console.error("An error occurred:", error);
  }

  let lines = ifcAPI.GetLineIDsWithType(modelID, IFCUNITASSIGNMENT);
  //console.log(lines.size());
  for (let l = 0; l < lines.size(); l++) {
    //console.log(lines.get(l));
    let unitList = ifcAPI.GetLine(modelID, lines.get(l));
    //console.log(unitList);
    //console.log(unitList.Units);
    //console.log(unitList.Units.length);
    for (let u = 0; u < unitList.Units.length; u++) {
      //console.log(ifcAPI.GetLine(modelID, unitList.Units[u].value));
    }
  }
  ifcAPI.CloseModel(modelID);
}
