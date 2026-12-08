/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

/**
 * Web-IFC Main API Class
 * @module web-ifc
 */

import {
  Handle,
  IfcLineObject,
  TypeInitialisers,
  FILE_SCHEMA,
  FILE_NAME,
  FILE_DESCRIPTION,
  FromRawLineData,
  Constructors,
  InheritanceDef,
  InversePropertyDef,
  ToRawLineData,
  SchemaNames,
  IFCGLOBALLYUNIQUEID,
} from "./ifc-schema";

declare var __WASM_PATH__: string;

let WebIFCWasm: any;

let currentScriptPath: string;
if (typeof document !== "undefined") {
  const currentScriptData = document.currentScript as HTMLScriptElement;
  if (currentScriptData?.src !== undefined)
    currentScriptPath = currentScriptData.src.substring(
      0,
      currentScriptData.src.lastIndexOf("/") + 1
    );
}

export * from "./ifc-schema";
import { Properties } from "./helpers/properties";
export { Properties };
import { Log, LogLevel } from "./helpers/log";
export { LogLevel };

// geokernel (bundled): exact B-rep boolean engine, used by default as the RESERVE of web-ifc's own booleans
// (see SetBooleanFallback and docs/boolean-fallback.md). UMD file: under the bundler it takes the CommonJS branch.
const geokernel = require("./geokernel/geokernel.js");
const geokernelFallback = (op: 'DIFFERENCE' | 'UNION', a: any, b: any, opts: { unitToMetre: number }) => geokernel.webifcBool(op, a, b, opts);

export const UNKNOWN = 0;
export const STRING = 1;
export const LABEL = 2;
export const ENUM = 3;
export const REAL = 4;
export const REF = 5;
export const EMPTY = 6;
export const SET_BEGIN = 7;
export const SET_END = 8;
export const LINE_END = 9;
export const INTEGER = 10;
/** STEP binary literal contents, including the unused-bit prefix (0-3).
 * Up to 2^32-1 characters; lowercase hex is accepted and saved as uppercase.
 */
export const BINARY = 11;

/**
 * PlacedGeometry.geomType value for a regular triangle mesh.
 */
export const GEOM_TRIANGLES = 0;
/**
 * PlacedGeometry.geomType value for wireframe geometry (IfcPolyline,
 * IfcIndexedPolyCurve, IfcCircle, IfcEdge, ...): the vertices form a connected
 * polyline strip that has to be drawn with line primitives instead of triangles.
 */
export const GEOM_LINE_STRIP = 1;
/**
 * PlacedGeometry.geomType value for independent points (IfcCartesianPoint and
 * IfcCartesianPointList representation items): draw with point primitives.
 */
export const GEOM_POINTS = 2;

/**
 * Settings for the IFCLoader
 * @property {boolean} COORDINATE_TO_ORIGIN - If true, the model will be translated to the origin.
 * @property {number} CIRCLE_SEGMENTS - Number of segments used to approximate circles.
 * @property {number} MEMORY_LIMIT - Maximum memory (in bytes) to be reserved for IFC data in memory.
 * @property {number} TAPE_SIZE - Size of the internal buffer tape for the loader (in bytes or units).
 * @property {number} LINEWRITER_BUFFER - Number of lines to write to memory at a time when writing an IFC file.
 * @property {number} TOLERANCE_PLANE_INTERSECTION - Numerical tolerance when checking plane intersections.
 * @property {number} TOLERANCE_PLANE_DEVIATION - Tolerance to consider a plane on a boundary.
 * @property {number} TOLERANCE_BACK_DEVIATION_DISTANCE - Used to determine if a point lies in front or behind a plane based on normal orientation.
 * @property {number} TOLERANCE_INSIDE_OUTSIDE_PERIMETER - Tolerance for point-in-perimeter calculations.
 * @property {number} TOLERANCE_SCALAR_EQUALITY - Tolerance used to compare scalar values as equal.
 * @property {number} PLANE_REFIT_ITERATIONS - Number of iterations used when adjusting triangles to a plane.
 * @property {number} BOOLEAN_UNION_THRESHOLD - Minimum number of solids before triggering a boolean union operation.
 * @property {boolean} EXPORT_POLYLINES - Export wireframe (curve/point) geometry of products without solid geometry. Defaults to false.
 */
export interface LoaderSettings {
  /** Allow best-effort parsing of older/preview schemas using incompatible generated layouts.
   * Defaults to true for backward compatibility. Set false to reject these aliases.
   * This does not provide full support for the named schema.
   */
  ALLOW_INCOMPATIBLE_SCHEMA_ALIASES?: boolean;
  COORDINATE_TO_ORIGIN?: boolean;
  CIRCLE_SEGMENTS?: number;
  MEMORY_LIMIT?: number;
  TAPE_SIZE?: number;
  LINEWRITER_BUFFER?: number;
  TOLERANCE_PLANE_INTERSECTION?: number;
  TOLERANCE_PLANE_DEVIATION?: number;
  TOLERANCE_BACK_DEVIATION_DISTANCE?: number;
  TOLERANCE_INSIDE_OUTSIDE_PERIMETER?: number;
  TOLERANCE_SCALAR_EQUALITY?: number;
  PLANE_REFIT_ITERATIONS?: number;
  BOOLEAN_UNION_THRESHOLD?: number;
  /**
   * Export wireframe (curve/point) geometry of products that carry no solid
   * geometry at all, e.g. IfcAnnotation Curve3D representations, IfcGrid or
   * IfcGeometricCurveSet (defaults to false). Products that also carry solid
   * geometry keep exporting triangles only. Set to true to also receive
   * wireframe geometry.
   */
  EXPORT_POLYLINES?: boolean;
}

export interface Vector<T> extends Iterable<T> {
  get(index: number): T;
  size(): number;
}

export interface Color {
  x: number;
  y: number;
  z: number;
  w: number;
}

export interface RawLineData {
  ID: number;
  type: number;
  arguments: any[];
}

export interface PlacedGeometry {
  color: Color;
  /** False when neither the element nor any of its sub-items carries an IFC
   * style; color is then a neutral default rather than a material. */
  hasColor: boolean;
  /**
   * GEOM_TRIANGLES (0), GEOM_LINE_STRIP (1) or GEOM_POINTS (2). Non-triangle
   * geometry is only produced for products whose representation contains no
   * solid or face geometry (e.g. IfcAnnotation Curve3D representations).
   */
  geomType: number;
  geometryExpressID: number;
  flatTransformation: Array<number>;
}

export interface FlatMesh {
  geometries: Vector<PlacedGeometry>;
  expressID: number;
  delete(): void;
}

/** A Body item the brep engine built (see IfcAPI.StreamAllBrepMeshes). */
export interface BrepShell {
  id: number;
  points: Float64Array;
  rings: Int32Array;
}

export interface Point {
  x: number;
  y: number;
  z?: number;
}

export interface Curve {
  points: Array<Point>;
  userData: Array<string>;
  arcSegments: Array<number>;
}

export interface SweptDiskSolid {
  profile: Profile;
  axis: Array<Curve>;
  profileRadius: number;
}

/** An IfcSweptDiskSolid read without meshing it (see IfcAPI.GetSweptDiskAxes). */
export interface SweptDiskAxis {
  /** The IfcSweptDiskSolid item, as PlacedGeometry.geometryExpressID. */
  geometryExpressID: number;
  /** As PlacedGeometry.color. */
  color: Color;
  /** As PlacedGeometry.flatTransformation (column-major 4x4). */
  flatTransformation: Float64Array;
  /** The directrix the sweep follows, x y z per point, in the item's frame (as SweptDiskSolid.axis). */
  points: Float64Array;
  radius: number;
  innerRadius: number;
}

export interface Profile {
  curve: Curve;
  holes: Array<Curve>;
  profiles: Array<Profile>;
  isConvex: boolean;
  isComposite: boolean;
}

export interface CrossSection {
  curves: Array<Curve>;
  expressID: Array<number>;
}

export interface AlignmentSegment {
  curves: Array<Curve>;
}

export interface Alignment {
  FlatCoordinationMatrix: Array<number>;
  Horizontal: AlignmentSegment;
  Vertical: AlignmentSegment;
  Absolute: AlignmentSegment;
}

export interface IfcGeometry {
  GetVertexData(): number;
  GetVertexDataSize(): number;
  GetIndexData(): number;
  GetIndexDataSize(): number;
  GetSweptDiskSolid(): SweptDiskSolid;
  delete(): void;
}

export interface Buffers {
  fvertexData: Array<number>;
  indexData: Array<number>;
}

export interface AABB {
  GetBuffers(): Buffers;
  SetValues(
    minX: number,
    minY: number,
    minZ: number,
    maxX: number,
    maxY: number,
    maxZ: number
  ): void;
}

export interface Extrusion {
  GetBuffers(): Buffers;
  SetValues(
    profile_: Array<number>,
    dir_: Array<number>,
    len_: number,
    cuttingPlaneNormal_: Array<number>,
    cuttingPlanePos_: Array<number>,
    cap_: boolean
  ): void;
  SetHoles(profile_: Array<number>): void;
  ClearHoles(): void;
}

export interface Sweep {
  GetBuffers(): Buffers;
  SetValues(
    scaling: number,
    closed: boolean,
    profile: Array<number>,
    directrix: Array<number>,
    initialNormal?: Array<number>,
    rotate90?: boolean,
    optimize?: boolean
  ): void;
}

export interface CircularSweep {
  GetBuffers(): Buffers;
  SetValues(
    scaling: number,
    closed: boolean,
    profile: Array<number>,
    radius: number,
    directrix: Array<number>,
    initialNormal?: Array<number>,
    rotate90?: boolean
  ): void;
}

export interface Revolution {
  GetBuffers(): Buffers;
  SetValues(
    profile_: Array<number>,
    transform_: Array<number>,
    startDegrees_: number,
    endDegrees_: number,
    numRots_: number
  ): void;
}

export interface CylindricalRevolve {
  GetBuffers(): Buffers;
  SetValues(
    transform_: Array<number>,
    startDegrees_: number,
    endDegrees_: number,
    minZ_: number,
    maxZ_: number,
    numRots_: number,
    radius_: number
  ): void;
}

export interface Parabola {
  GetBuffers(): Buffers;
  SetValues(
    segments: number,
    startPointX: number,
    startPointY: number,
    startPointZ: number,
    horizontalLength: number,
    startHeight: number,
    startGradient: number,
    endGradient: number
  ): void;
}

export interface Clothoid {
  GetBuffers(): Buffers;
  SetValues(
    segments: number,
    startPointX: number,
    startPointY: number,
    startPointZ: number,
    ifcStartDirection: number,
    StartRadiusOfCurvature: number,
    EndRadiusOfCurvature: number,
    SegmentLength: number
  ): void;
}

export interface Arc {
  GetBuffers(): Buffers;
  SetValues(
    radiusX: number,
    radiusY: number,
    numSegments: number,
    placement: Array<number>,
    startRad?: number,
    endRad?: number,
    swap?: boolean,
    normalToCenterEnding?: boolean
  ): void;
}

export interface Alignment {
  GetBuffers(): Buffers;
  SetValues(horizontal: Array<number>, vertical: Array<number>): void;
}

export interface BooleanOperator {
  GetBuffers(): Buffers;
  SetValues(triangles_: Array<number>, type_: string): void;
  SetSecond(triangles_: Array<number>): void;
  clear(): void;
}

export interface ProfileSection {
  GetBuffers(): Buffers;
  SetValues(
    pType: number,
    width: number,
    depth: number,
    webThickness: number,
    flangeThickness: number,
    hasFillet: boolean,
    filletRadius: number,
    radius: number,
    slope: number,
    circleSegments: number,
    placement: Array<number>
  ): void;
}

/** A plane through `point` with normal `normal` (see SectionMesh / GetSection). */
export interface SectionPlane {
  point: ArrayLike<number>;
  normal: ArrayLike<number>;
}

export interface SectionOptions {
  /** distance under which two cut points are the same point */
  weld?: number;
  /** largest gap closed between the ends of chains that do not close (0 = never) */
  closeGap?: number;
}

export interface SectionResult {
  /** x, y, z per cap vertex */
  capPositions: Float64Array;
  /** 3 per cap triangle */
  capIndices: Uint32Array;
  /** x1, y1, z1, x2, y2, z2 per cut segment */
  lines: Float64Array;
  closedLoops: number;
  closedByGap: number;
  openChains: number;
  earcutFailures: number;
}

export interface FeatureEdgeOptions {
  /** edges between faces whose normals differ by more than this angle, in degrees, are kept (default 40) */
  angle?: number;
  /** distance under which two vertices are the same vertex (default 1e-6) */
  weld?: number;
  /** keep edges used by a single triangle, i.e. the border of an open mesh (default true) */
  boundary?: boolean;
}

export interface IfcType {
  typeID: number;
  typeName: string;
}

export interface NewIfcModel {
  schema: string;
  name?: string;
  description?: string[];
  authors?: string[];
  organizations?: string[];
  authorization?: string;
}

export type ModelLoadCallback = (offset: number, size: number) => Uint8Array;
export type ModelSaveCallback = (data: Uint8Array) => void;

/** @ignore */
export function ms() {
  return new Date().getTime();
}

export type LocateFileHandlerFn = (path: string, prefix: string) => string;
const MT_INIT_TIMEOUT_MS = 10000;

export class IfcAPI {
  /** @ignore */
  wasmModule: undefined | any = undefined;
  private wasmPath: string = "";
  private isWasmPathAbsolute = false;

  private modelSchemaList: Array<number> = [];
  private modelSchemaNameList: Array<string> = [];

  /** @ignore */
  ifcGuidMap: Map<number, Map<string | number, string | number>> = new Map<
    number,
    Map<string | number, string | number>
  >();

  private deletedLines: Map<number, Set<number>> = new Map<
    number,
    Set<number>
  >();

  /**
   * Contains all the logic and methods regarding properties, psets, qsets, etc.
   */
  properties = new Properties(this);

  /**
   * Initializes the WASM module (WebIFCWasm), required before using any other functionality.
   *
   * @param customLocateFileHandler An optional locateFile function that let's
   * you override the path from which the wasm module is loaded.
   */
  async Init(
    customLocateFileHandler?: LocateFileHandlerFn,
    forceSingleThread: boolean = false
  ) {
    // the bundled geokernel is the default reserve unless the caller chose otherwise (SetBooleanFallback)
    if (!this.booleanFallbackChosen) (globalThis as any).__morphBool = geokernelFallback;
    let shouldRetrySingleThread = false;
    if (!WebIFCWasm) {
      if (
        typeof self !== "undefined" &&
        self.crossOriginIsolated &&
        !forceSingleThread
      ) {
        try {
          WebIFCWasm = require("./web-ifc-mt");
          shouldRetrySingleThread = true;
        } catch (ex) {
          WebIFCWasm = require(__WASM_PATH__);
        }
      } else WebIFCWasm = require(__WASM_PATH__);
    }

    if (WebIFCWasm && this.wasmModule == undefined) {
      let locateFileHandler: LocateFileHandlerFn = (path, prefix) => {
        // when the wasm module requests the wasm file, we redirect to include the user specified path
        if (this.isWasmPathAbsolute) {
          return this.wasmPath + path;
        }

        return (
          (currentScriptPath !== undefined ? currentScriptPath : prefix) +
          this.wasmPath +
          path
        );
      };

      try {
        // @ts-ignore
        const modulePromise = WebIFCWasm({
          noInitialRun: true,
          locateFile: customLocateFileHandler || locateFileHandler,
          // The generated pthread bootstrap falls back to
          // `document.currentScript?.src` to find its own script URL when
          // spawning its worker. That is always `undefined` when this
          // module is loaded as an ES module (which is how `web-ifc` is
          // distributed and how virtually every modern bundler loads it),
          // causing `new Worker(undefined)` and a silent hang. Passing
          // `mainScriptUrlOrBlob` explicitly (which the generated bootstrap
          // already prefers over `document.currentScript` when present)
          // avoids that entirely. `import.meta.url` is correctly populated
          // for ES modules, unlike `document.currentScript`.
          // @ts-ignore
          ...(shouldRetrySingleThread ? { mainScriptUrlOrBlob: import.meta.url } : {}),
        });
        if (shouldRetrySingleThread) {
          this.wasmModule = await Promise.race([
            modulePromise,
            new Promise((_, reject) =>
              setTimeout(
                () =>
                  reject(
                    new Error(
                      `MT WASM init timed out after ${MT_INIT_TIMEOUT_MS}ms`
                    )
                  ),
                MT_INIT_TIMEOUT_MS
              )
            ),
          ]);
        } else {
          this.wasmModule = await modulePromise;
        }
      } catch (error) {
        if (!shouldRetrySingleThread) throw error;
        Log.warn(
          "MT WASM init failed, retrying with single-thread module.",
          error
        );
        WebIFCWasm = require(__WASM_PATH__);
        // @ts-ignore
        this.wasmModule = await WebIFCWasm({
          noInitialRun: true,
          locateFile: customLocateFileHandler || locateFileHandler,
        });
      }
      this.SetLogLevel(LogLevel.LOG_LEVEL_ERROR);
    } else {
      Log.error(
        `Could not find wasm module at './web-ifc' from web-ifc-api.ts`
      );
    }
  }

  /**
   * Opens a set of models and returns model IDs
   * @param dataSets Array of Buffers containing IFC data (bytes)
   * @param settings Settings for loading the model @see LoaderSettings
   * @returns Array of model IDs
   */
  OpenModels(
    dataSets: Array<Uint8Array>,
    settings?: LoaderSettings
  ): Array<number> {
    let s: LoaderSettings = {
      MEMORY_LIMIT: 2147483648,
      ...settings,
    };
    s.MEMORY_LIMIT = s.MEMORY_LIMIT! / dataSets.length;
    let modelIDs: Array<number> = [];

    for (let dataSet of dataSets) modelIDs.push(this.OpenModel(dataSet, s));
    return modelIDs;
  }

  private CreateSettings(settings?: LoaderSettings) {
    let s: LoaderSettings = {
      ALLOW_INCOMPATIBLE_SCHEMA_ALIASES: true,
      COORDINATE_TO_ORIGIN: false,
      CIRCLE_SEGMENTS: 12,
      TAPE_SIZE: 67108864,
      MEMORY_LIMIT: 2147483648,
      LINEWRITER_BUFFER: 10000,
      TOLERANCE_PLANE_INTERSECTION: 1.0e-4,
      TOLERANCE_PLANE_DEVIATION: 1.0e-4,
      TOLERANCE_BACK_DEVIATION_DISTANCE: 1.0e-4,
      TOLERANCE_INSIDE_OUTSIDE_PERIMETER: 1.0e-10,
      TOLERANCE_SCALAR_EQUALITY: 1.0e-4,
      PLANE_REFIT_ITERATIONS: 1,
      BOOLEAN_UNION_THRESHOLD: 150,
      EXPORT_POLYLINES: false,
      ...settings,
    };
    return s;
  }

  private LookupSchemaId(schemaName: string, allowIncompatibleAlias = true) {
    const name = schemaName.toUpperCase();
    for (var i = 0; i < SchemaNames.length; i++) {
      if (typeof SchemaNames[i] !== "undefined") {
        for (var j = 0; j < SchemaNames[i].length; j++) {
          if (SchemaNames[i][j] === name) {
            const canonical = SchemaNames[i][0];
            // IFC4X3 is the generated name of the supported IFC4.3 ADD2 schema.
            const compatible = name === canonical || name === "IFC4X3_ADD2";
            if (!compatible) {
              if (!allowIncompatibleAlias) {
                Log.error(`Schema ${name} requires an incompatible ${canonical} alias. ` +
                  "Set ALLOW_INCOMPATIBLE_SCHEMA_ALIASES to true to allow best-effort parsing.");
                return -1;
              }
              Log.warn(`Parsing ${name} using ${canonical}; entity and attribute layouts may differ.`);
            }
            return i;
          }
        }
      }
    }
    return -1;
  }

  /**
   * Opens a model and returns a modelID number
   * @param data Buffer containing IFC data (bytes)
   * @param settings Settings for loading the model @see LoaderSettings
   * @returns ModelID or -1 if model fails to open
   */
  OpenModel(data: Uint8Array, settings?: LoaderSettings): number {
    let s = this.CreateSettings(settings);
    let result = this.wasmModule.OpenModel(
      s,
      (destPtr: number, offsetInSrc: number, destSize: number) => {
        let srcSize = Math.max(0, Math.min(data.byteLength - offsetInSrc, destSize));
        let dest = this.wasmModule.HEAPU8.subarray(destPtr, destPtr + srcSize);
        let src = data.subarray(offsetInSrc, offsetInSrc + srcSize);
        dest.set(src);
        return srcSize;
      }
    );
    if (result < 0) return -1;
    this.deletedLines.set(result, new Set());
    var schemaName = this.GetHeaderLine(result, FILE_SCHEMA).arguments[0][0].value;
    if (typeof schemaName !== "string") {
      Log.error("Missing or invalid FILE_SCHEMA header");
      this.CloseModel(result);
      return -1;
    }
    let id = this.LookupSchemaId(schemaName, s.ALLOW_INCOMPATIBLE_SCHEMA_ALIASES);
    if (id == -1) {
      Log.error("Unsupported Schema:" + schemaName);
      this.CloseModel(result);
      return -1;
    }
    this.modelSchemaList[result] = id;
    this.modelSchemaNameList[result] = schemaName;
    Log.debug("Parsing Model using " + schemaName + " Schema");
    return result;
  }

  /**
   * Opens a model and returns a modelID number
   * @param callback a function of signature (offset:number, size: number) => Uint8Array that will retrieve the IFC data
   * @param settings Settings for loading the model @see LoaderSettings
   * @returns ModelID or -1 if model fails to open
   */
  OpenModelFromCallback(
    callback: ModelLoadCallback,
    settings?: LoaderSettings
  ): number {
    let s = this.CreateSettings(settings);
    let result = this.wasmModule.OpenModel(
      s,
      (destPtr: number, offsetInSrc: number, destSize: number) => {
        let data = callback(offsetInSrc, destSize);
        let srcSize = Math.min(data.byteLength, destSize);
        let dest = this.wasmModule.HEAPU8.subarray(destPtr, destPtr + srcSize);
        dest.set(data);
        return srcSize;
      }
    );
    if (result < 0) return -1;
    this.deletedLines.set(result, new Set());
    var schemaName = this.GetHeaderLine(result, FILE_SCHEMA).arguments[0][0].value;
    if (typeof schemaName !== "string") {
      Log.error("Missing or invalid FILE_SCHEMA header");
      this.CloseModel(result);
      return -1;
    }
    this.modelSchemaList[result] = this.LookupSchemaId(schemaName, s.ALLOW_INCOMPATIBLE_SCHEMA_ALIASES);
    this.modelSchemaNameList[result] = schemaName;
    if (this.modelSchemaList[result] == -1) {
      Log.error("Unsupported Schema:" + schemaName);
      this.CloseModel(result);
      return -1;
    }
    Log.debug("Parsing Model using " + schemaName + " Schema");
    return result;
  }

  /**
   * Fetches the ifc schema version of a given model
   * @param modelID Model ID
   * @returns IFC Schema version
   */
  GetModelSchema(modelID: number) {
    return this.modelSchemaNameList[modelID];
  }

  /**
   * Creates a new model and returns a modelID number
   * @param schema ifc schema version
   * @returns ModelID
   */
  CreateModel(model: NewIfcModel, settings?: LoaderSettings): number {
    let s = this.CreateSettings(settings);
    let result = this.wasmModule.CreateModel(s);
    let id = this.LookupSchemaId(model.schema, s.ALLOW_INCOMPATIBLE_SCHEMA_ALIASES);
    if (id == -1) {
      Log.error("Unsupported Schema:" + model.schema);
      this.CloseModel(result);
      return -1;
    }
    this.modelSchemaList[result] = id;
    this.modelSchemaNameList[result] = model.schema;
    this.deletedLines.set(result, new Set());
    const modelName = model.name || "web-ifc-model-" + result + ".ifc";
    const timestamp = new Date().toISOString().slice(0, 19);
    const description = model.description?.map((d) => ({
      type: STRING,
      value: d,
    })) || [{ type: STRING, value: "ViewDefinition [CoordinationView]" }];
    const authors = model.authors?.map((a) => ({ type: STRING, value: a })) || [
      null,
    ];
    const orgs = model.organizations?.map((o) => ({
      type: STRING,
      value: o,
    })) || [null];
    const auth = model.authorization
      ? { type: STRING, value: model.authorization }
      : null;

    this.wasmModule.WriteHeaderLine(result, FILE_DESCRIPTION, [
      description,
      { type: STRING, value: "2;1" },
    ]);
    this.wasmModule.WriteHeaderLine(result, FILE_NAME, [
      { type: STRING, value: modelName },
      { type: STRING, value: timestamp },
      authors,
      orgs,
      { type: STRING, value: "thatopen/web-ifc-api" },
      { type: STRING, value: "thatopen/web-ifc-api" },
      auth,
    ]);
    this.wasmModule.WriteHeaderLine(result, FILE_SCHEMA, [
      [{ type: STRING, value: model.schema }],
    ]);

    return result;
  }

  /**
   * Saves a model to a Buffer
   * @param modelID Model ID
   * @returns Buffer containing the model data
   */
  SaveModel(modelID: number): Uint8Array {
    let dataBuffer: Uint8Array = new Uint8Array(0);
    this.wasmModule.SaveModel(modelID, (srcPtr: number, srcSize: number) => {
      let origSize: number = dataBuffer.byteLength;
      let src = this.wasmModule.HEAPU8.subarray(srcPtr, srcPtr + srcSize);
      let newBuffer = new Uint8Array(origSize + srcSize);
      newBuffer.set(dataBuffer);
      newBuffer.set(src, origSize);
      dataBuffer = newBuffer;
    });
    return dataBuffer;
  }

  /**
   * Saves a model to a Buffer
   * @param modelID Model ID
   * @returns Buffer containing the model data
   */
  SaveModelToCallback(modelID: number, callback: ModelSaveCallback) {
    this.wasmModule.SaveModel(modelID, (srcPtr: number, srcSize: number) => {
      let src = this.wasmModule.HEAPU8.subarray(srcPtr, srcPtr + srcSize);
      let newBuffer = new Uint8Array(srcSize);
      newBuffer.set(src);
      callback(newBuffer);
    });
  }

  /**
   * Retrieves the geometry of an element
   * @param modelID Model handle retrieved by OpenModel
   * @param geometryExpressID express ID of the element
   * @returns Geometry of the element as a list of vertices and indices
   */
  GetGeometry(modelID: number, geometryExpressID: number): IfcGeometry {
    return this.wasmModule.GetGeometry(modelID, geometryExpressID);
  }

  CreateAABB() {
    return this.wasmModule.CreateAABB();
  }

  CreateExtrusion() {
    return this.wasmModule.CreateExtrusion();
  }

  CreateSweep() {
    return this.wasmModule.CreateSweep();
  }

  CreateCircularSweep() {
    return this.wasmModule.CreateCircularSweep();
  }

  CreateRevolution() {
    return this.wasmModule.CreateRevolution();
  }

  CreateCylindricalRevolution() {
    return this.wasmModule.CreateCylindricalRevolution();
  }

  CreateParabola() {
    return this.wasmModule.CreateParabola();
  }

  CreateClothoid() {
    return this.wasmModule.CreateClothoid();
  }

  CreateArc() {
    return this.wasmModule.CreateArc();
  }

  CreateAlignment() {
    return this.wasmModule.CreateAlignment();
  }

  CreateBooleanOperator() {
    return this.wasmModule.CreateBoolean();
  }

  CreateProfile() {
    return this.wasmModule.CreateProfile();
  }

  /**
   * Gets the header information required by the user
   * @param modelID Model handle retrieved by OpenModel
   * @param headerType Type of header data you want to retrieve
   * ifc.FILE_NAME, ifc.FILE_DESCRIPTION or ifc.FILE_SCHEMA
   * @returns An object with parameters ID, type and arguments
   */
  GetHeaderLine(modelID: number, headerType: number) {
    return this.wasmModule.GetHeaderLine(modelID, headerType);
  }

  /**
   * Gets the list of all ifcTypes contained in the model
   * @param modelID Model handle retrieved by OpenModel
   * @returns Array of objects containing typeID and typeName
   */
  GetAllTypesOfModel(modelID: number): IfcType[] {
    let typesNames: IfcType[] = [];
    const elements = Object.keys(
      FromRawLineData[this.modelSchemaList[modelID]]
    ).map((e) => parseInt(e));
    for (let i = 0; i < elements.length; i++) {
      const lines = this.GetLineIDsWithType(modelID, elements[i]);
      if (lines.size() > 0)
        typesNames.push({
          typeID: elements[i],
          typeName: this.wasmModule.GetNameFromTypeCode(elements[i]),
        });
    }
    return typesNames;
  }

  /**
   * Gets the ifc line data for a given express ID
   * @param modelID Model handle retrieved by OpenModel
   * @param expressID express ID of the line
   * @param flatten recursively flatten the line, default false
   * @param inverse get the inverse properties of the line, default false
   * @param inversePropKey filters out all other properties from a inverse search, for a increase in performance. Default null
   * @returns lineObject
   */
  GetLine(
    modelID: number,
    expressID: number,
    flatten = false,
    inverse = false,
    inversePropKey: string | null | undefined = null
  ) {
    return this.GetLines(
      modelID,
      [expressID],
      flatten,
      inverse,
      inversePropKey
    )[0];
  }

  /**
   * Gets the ifc line data for a given express ID
   * @param modelID Model handle retrieved by OpenModel
   * @param a list of expressID express ID of the line
   * @param flatten recursively flatten the line, default false
   * @param inverse get the inverse properties of the line, default false
   * @param inversePropKey filters out all other properties from a inverse search, for a increase in performance. Default null
   * @returns lineObject
   */
  GetLines(
    modelID: number,
    expressIDs: Array<number>,
    flatten = false,
    inverse = false,
    inversePropKey: string | null | undefined = null
  ) {
    let outputLineData = [];
    let rawLineDatas = this.GetRawLinesData(modelID, expressIDs);
    let i = 0;
    for (const rawLineData of rawLineDatas) {
      let lineData;
      try {
        lineData = FromRawLineData[this.modelSchemaList[modelID]][
          rawLineData.type
        ](rawLineData.arguments);
        lineData.expressID = rawLineData.ID;
      } catch (e) {
        Log.error("Invalid IFC Line:" + expressIDs[i]);
        // throw an error when the line is defined
        if (rawLineData.ID) {
          throw e;
        } else {
          continue;
        }
      }

      if (flatten) {
        this.FlattenLine(modelID, lineData);
      }

      let inverseData =
        InversePropertyDef[this.modelSchemaList[modelID]][rawLineData.type];
      if (inverse && inverseData != null) {
        for (let inverseProp of inverseData) {
          if (inversePropKey && inverseProp[0] !== inversePropKey) continue;

          if (!inverseProp[3]) lineData[inverseProp[0]] = null;
          else lineData[inverseProp[0]] = [];

          let targetTypes = [inverseProp[1]];
          if (
            typeof InheritanceDef[this.modelSchemaList[modelID]][
              inverseProp[1]
            ] != "undefined"
          ) {
            targetTypes = targetTypes.concat(
              InheritanceDef[this.modelSchemaList[modelID]][inverseProp[1]]
            );
          }
          let inverseIDs = this.wasmModule.GetInversePropertyForItem(
            modelID,
            rawLineData.ID,
            targetTypes,
            inverseProp[2],
            inverseProp[3]
          );
          if (!inverseProp[3] && inverseIDs.size() > 0) {
            if (!flatten)
              lineData[inverseProp[0]] = { type: 5, value: inverseIDs.get(0) };
            else
              lineData[inverseProp[0]] = this.GetLine(
                modelID,
                inverseIDs.get(0)
              );
          } else {
            for (let x = 0; x < inverseIDs.size(); x++) {
              if (!flatten)
                lineData[inverseProp[0]].push({
                  type: 5,
                  value: inverseIDs.get(x),
                });
              else
                lineData[inverseProp[0]].push(
                  this.GetLine(modelID, inverseIDs.get(x))
                );
            }
          }
        }
      }
      outputLineData.push(lineData);
      i++;
    }
    return outputLineData;
  }

  /**
   * Gets the next unused expressID
   * @param modelID Model handle retrieved by OpenModel
   * @param expressID Starting expressID value
   * @returns The next unused expressID starting from the value provided
   */
  GetNextExpressID(modelID: number, expressID: number): number {
    return this.wasmModule.GetNextExpressID(modelID, expressID);
  }

  /**
   * Creates a new ifc entity
   * @param modelID Model handle retrieved by OpenModel
   * @param type Type code
   * @param args Arguments required by the entity
   * @returns An object contining the parameters of the new entity
   */
  CreateIfcEntity(
    modelID: number,
    type: number,
    ...args: any[]
  ): IfcLineObject {
    return Constructors[this.modelSchemaList[modelID]][type](args);
  }

  /**
   * Creates a new ifc globally unqiue ID
   * @param modelID Model handle retrieved by OpenModel
   * @returns An randomly generated globally unique ID
   */
  CreateIFCGloballyUniqueId(modelID: number) {
    const guid = this.wasmModule.GenerateGuid(modelID);
    return TypeInitialisers[this.modelSchemaList[modelID]][IFCGLOBALLYUNIQUEID](
      guid
    );
  }

  /**
   * Creates a new ifc type i.e. IfcLabel, IfcReal, ...
   * @param modelID Model handle retrieved by OpenModel
   * @param type Type code
   * @param value Type value
   * @returns An object with the parameters of the type
   */
  CreateIfcType(modelID: number, type: number, value: any) {
    return TypeInitialisers[this.modelSchemaList[modelID]][type](value);
  }

  /**
   * Gets the name from a type code
   * @param type Code
   * @returns Name
   */
  GetNameFromTypeCode(type: number): string {
    return this.wasmModule.GetNameFromTypeCode(type);
  }

  /**
   * Gets the type code  from a name code
   * @param name
   * @returns type code
   */
  GetTypeCodeFromName(typeName: string): number {
    return this.wasmModule.GetTypeCodeFromName(typeName);
  }

  /**
   * Evaluates if a type is subtype of IfcElement
   * @param type Type code
   * @returns True if subtype of Ifcelement, False if it is not subtype
   */
  IsIfcElement(type: number): boolean {
    return this.wasmModule.IsIfcElement(type);
  }

  /**
   * Returns a list with all entity types that are present in the current schema
   * @param modelID Model handle retrieved by OpenModel
   * @returns Array of type codes
   */
  GetIfcEntityList(modelID: number): Array<number> {
    return Object.keys(FromRawLineData[this.modelSchemaList[modelID]]).map(
      (x) => parseInt(x)
    );
  }

  /**
   * Deletes an IFC line from the model
   * @param modelID Model handle retrieved by OpenModel
   * @param expressID express ID of the line to remove
   */
  DeleteLine(modelID: number, expressID: number) {
    this.wasmModule.RemoveLine(modelID, expressID);
    this.deletedLines.get(modelID)!.add(expressID);
  }

  /**
   * Writes a line to the model, can be used to write new lines or to update existing lines
   * @param modelID Model handle retrieved by OpenModel
   * @param lineObject array of line object to write
   */
  WriteLines<Type extends IfcLineObject>(
    modelID: number,
    lineObjects: Array<Type>
  ) {
    for (let lineObject of lineObjects) this.WriteLine(modelID, lineObject);
  }

  /**
   * Writes a set of line to the model, can be used to write new lines or to update existing lines
   * @param modelID Model handle retrieved by OpenModel
   * @param lineObject line object to write
   */
  WriteLine<Type extends IfcLineObject>(modelID: number, lineObject: Type) {
    if (
      lineObject.expressID != -1 &&
      this.deletedLines.get(modelID)!.has(lineObject.expressID)
    ) {
      Log.error(`Cannot re-use deleted express ID`);
      return;
    }
    if (
      lineObject.expressID != -1 &&
      lineObject.expressID <= this.GetMaxExpressID(modelID) &&
      this.GetLineType(modelID, lineObject.expressID) != lineObject.type &&
      this.GetLineType(modelID, lineObject.expressID) != 0
    ) {
      Log.error(`Cannot change type of existing IFC Line`);
      return;
    }

    let property: keyof Type;
    for (property in lineObject) {
      const lineProperty: any = lineObject[property];
      if (
        lineProperty &&
        (lineProperty as IfcLineObject).expressID !== undefined
      ) {
        // this is a real object, we have to write it as well and convert to a handle
        // TODO: detect if the object needs to be written at all, or if it's unchanged
        this.WriteLine(modelID, lineProperty as IfcLineObject);

        // overwrite the reference
        // NOTE: this modifies the parameter
        (lineObject[property] as any) = new Handle(
          (lineProperty as IfcLineObject).expressID
        );
      } else if (Array.isArray(lineProperty) && lineProperty.length > 0) {
        for (let i = 0; i < lineProperty.length; i++) {
          if ((lineProperty[i] as IfcLineObject).expressID !== undefined) {
            // this is a real object, we have to write it as well and convert to a handle
            // TODO: detect if the object needs to be written at all, or if it's unchanged
            this.WriteLine(modelID, lineProperty[i] as IfcLineObject);

            // overwrite the reference
            // NOTE: this modifies the parameter
            ((lineObject[property] as any)[i] as any) = new Handle(
              (lineProperty[i] as IfcLineObject).expressID
            );
          }
        }
      }
    }

    if (lineObject.expressID === undefined || lineObject.expressID < 0) {
      lineObject.expressID = this.GetMaxExpressID(modelID) + 1;
    }

    let rawLineData: RawLineData = {
      ID: lineObject.expressID,
      type: lineObject.type,
      arguments: ToRawLineData[this.modelSchemaList[modelID]][lineObject.type](
        lineObject
      ) as any[],
    };
    this.WriteRawLineData(modelID, rawLineData);
  }

  /** @ignore */
  FlattenLine(modelID: number, line: any) {
    Object.keys(line).forEach((propertyName) => {
      let property = line[propertyName];
      if (property && property.type === 5) {
        if (property.value)
          line[propertyName] = this.GetLine(modelID, property.value, true);
      } else if (
        Array.isArray(property) &&
        property.length > 0 &&
        property[0] &&
        property[0].type === 5
      ) {
        for (let i = 0; i < property.length; i++) {
          if (property[i].value)
            line[propertyName][i] = this.GetLine(
              modelID,
              property[i].value,
              true
            );
        }
      }
    });
  }

  /** @ignore */
  GetRawLinesData(
    modelID: number,
    expressIDs: Array<number>
  ): Array<RawLineData> {
    return this.wasmModule.GetLines(modelID, expressIDs) as Array<RawLineData>;
  }

  /** @ignore */
  GetRawLineData(modelID: number, expressID: number): RawLineData {
    return this.GetRawLinesData(modelID, [expressID])[0] as RawLineData;
  }

  /** @ignore */
  WriteRawLineData(modelID: number, data: RawLineData) {
    this.wasmModule.WriteLine(modelID, data.ID, data.type, data.arguments);
  }

  /** @ignore */
  WriteRawLinesData(modelID: number, data: Array<RawLineData>) {
    for (let rawLine of data)
      this.wasmModule.WriteLine(
        modelID,
        rawLine.ID,
        rawLine.type,
        rawLine.arguments
      );
  }

  /**
   * Get all line IDs of a specific ifc type
   * @param modelID model ID
   * @param type ifc type, @see IfcEntities
   * @param includeInherited if true, also returns all inherited types
   * @returns vector of line IDs
   */
  GetLineIDsWithType(
    modelID: number,
    type: number,
    includeInherited: boolean = false
  ): Vector<number> {
    let types: Array<number> = [];
    types.push(type);
    if (
      includeInherited &&
      typeof InheritanceDef[this.modelSchemaList[modelID]][type] != "undefined"
    ) {
      types = types.concat(InheritanceDef[this.modelSchemaList[modelID]][type]);
    }
    let lineIds = this.wasmModule.GetLineIDsWithType(modelID, types);
    lineIds[Symbol.iterator] = function* () {
      for (let i = 0; i < lineIds.size(); i++) yield lineIds.get(i);
    };
    return lineIds;
  }

  /**
   * Get all line IDs of a model
   * @param modelID model ID
   * @returns vector of all line IDs
   */
  GetAllLines(modelID: number): Vector<number> {
    let lineIds = this.wasmModule.GetAllLines(modelID);
    lineIds[Symbol.iterator] = function* () {
      for (let i = 0; i < lineIds.size(); i++) yield lineIds.get(i);
    };
    return lineIds;
  }

  /**
   * Returns all crossSections in 2D contained in IFCSECTIONEDSOLID, IFCSECTIONEDSURFACE, IFCSECTIONEDSOLIDHORIZONTAL (IFC4x3 or superior)
   * @param modelID model ID
   * @returns Lists with the cross sections curves as sets of points
   */
  GetAllCrossSections2D(modelID: number): Array<CrossSection> {
    const crossSections = this.wasmModule.GetAllCrossSections(modelID, 2);
    const crossSectionList = [];
    for (let i = 0; i < crossSections.size(); i++) {
      const alignment = crossSections.get(i);
      const curveList = [];
      const expressList = [];
      for (let j = 0; j < alignment.curves.size(); j++) {
        const curve = alignment.curves.get(j);
        const ptList: Array<Point> = [];
        for (let p = 0; p < curve.points.size(); p++) {
          const pt = curve.points.get(p);
          const newPoint: Point = { x: pt.x, y: pt.y, z: pt.z };
          ptList.push(newPoint);
        }
        const newCurve: Curve = {
          points: ptList,
          userData: [],
          arcSegments: [],
        };
        curveList.push(newCurve);
        expressList.push(alignment.expressID.get(j));
      }
      const align = {
        FlatCoordinationMatrix: this.GetCoordinationMatrix(modelID),
        curves: curveList,
        expressID: expressList,
      };
      crossSectionList.push(align);
    }
    return crossSectionList;
  }

  /**
   * Returns all crossSections in 3D contained in IFCSECTIONEDSOLID, IFCSECTIONEDSURFACE, IFCSECTIONEDSOLIDHORIZONTAL (IFC4x3 or superior)
   * @param modelID model ID
   * @returns Lists with the cross sections curves as sets of points
   */
  GetAllCrossSections3D(modelID: number): Array<CrossSection> {
    const crossSections = this.wasmModule.GetAllCrossSections(modelID, 3);
    const crossSectionList = [];
    for (let i = 0; i < crossSections.size(); i++) {
      const alignment = crossSections.get(i);
      const curveList: Array<Curve> = [];
      const expressList: Array<number> = [];
      for (let j = 0; j < alignment.curves.size(); j++) {
        const curve = alignment.curves.get(j);
        const ptList = [];
        for (let p = 0; p < curve.points.size(); p++) {
          const pt = curve.points.get(p);
          const newPoint = { x: pt.x, y: pt.y, z: pt.z };
          ptList.push(newPoint);
        }
        const newCurve: Curve = {
          points: ptList,
          userData: [],
          arcSegments: [],
        };
        curveList.push(newCurve);
        expressList.push(alignment.expressID.get(j));
      }
      const align = {
        FlatCoordinationMatrix: this.GetCoordinationMatrix(modelID),
        curves: curveList,
        expressID: expressList,
      };
      crossSectionList.push(align);
    }
    return crossSectionList;
  }

  /**
   * Returns all alignments contained in the IFC model (IFC4x3 or superior)
   * @param modelID model ID
   * @returns Lists with horizontal and vertical curves as sets of points
   */
  GetAllAlignments(modelID: number): any {
    const alignments = this.wasmModule.GetAllAlignments(modelID);
    const alignmentList = [];
    for (let i = 0; i < alignments.size(); i++) {
      const alignment = alignments.get(i);

      const horList = [];
      for (let j = 0; j < alignment.Horizontal.curves.size(); j++) {
        const curve = alignment.Horizontal.curves.get(j);
        const ptList: Array<Point> = [];
        for (let p = 0; p < curve.points.size(); p++) {
          const pt = curve.points.get(p);
          const newPoint = { x: pt.x, y: pt.y };
          ptList.push(newPoint);
        }
        const dtList = [];
        for (let p = 0; p < curve.userData.size(); p++) {
          const dt = curve.userData.get(p);
          dtList.push(dt);
        }
        const newCurve = { points: ptList, data: dtList };
        horList.push(newCurve);
      }

      const verList = [];
      for (let j = 0; j < alignment.Vertical.curves.size(); j++) {
        const curve = alignment.Vertical.curves.get(j);
        const ptList = [];
        for (let p = 0; p < curve.points.size(); p++) {
          const pt = curve.points.get(p);
          const newPoint = { x: pt.x, y: pt.y };
          ptList.push(newPoint);
        }
        const dtList = [];
        for (let p = 0; p < curve.userData.size(); p++) {
          const dt = curve.userData.get(p);
          dtList.push(dt);
        }
        const newCurve = { points: ptList, data: dtList };
        verList.push(newCurve);
      }

      const curve3DList = [];
      for (let j = 0; j < alignment.Absolute.curves.size(); j++) {
        const curve = alignment.Absolute.curves.get(j);
        const ptList = [];
        for (let p = 0; p < curve.points.size(); p++) {
          const pt = curve.points.get(p);
          const newPoint = { x: pt.x, y: pt.y, z: pt.z };
          ptList.push(newPoint);
        }
        const dtList = [];
        for (let p = 0; p < curve.userData.size(); p++) {
          const dt = curve.userData.get(p);
          dtList.push(dt);
        }
        const newCurve = { points: ptList, data: dtList };
        curve3DList.push(newCurve);
      }

      const align = {
        FlatCoordinationMatrix: this.GetCoordinationMatrix(modelID),
        horizontal: horList,
        vertical: verList,
        curve3D: curve3DList,
        FlattenedWorldTransformMatrix: this.GetWorldTransformMatrix(
          modelID,
          alignment.PlacementExpressId
        ),
      };
      alignmentList.push(align);
    }
    return alignmentList;
  }

  /**
   * Set the transformation matrix
   * @param modelID model ID
   * @param transformationMatrix transformation matrix, flat 4x4 matrix as array[16]
   */
  SetGeometryTransformation(
    modelID: number,
    transformationMatrix: Array<number>
  ) {
    if (transformationMatrix.length != 16) {
      throw new Error(`invalid matrix size: ${transformationMatrix.length}`);
    }
    this.wasmModule.SetGeometryTransformation(modelID, transformationMatrix);
  }

  /**
   * Get the coordination matrix
   * @param modelID model ID
   * @returns flat 4x4 matrix as array[16]
   */
  GetCoordinationMatrix(modelID: number): Array<number> {
    return this.wasmModule.GetCoordinationMatrix(modelID) as Array<number>;
  }
  GetWorldTransformMatrix(
    modelID: number,
    placementExpressId: number
  ): Array<number> {
    return this.wasmModule.GetWorldTransformMatrix(
      modelID,
      placementExpressId
    ) as Array<number>;
  }
  GetVertexArray(ptr: number, size: number): Float32Array {
    return this.getSubArray(this.wasmModule.HEAPF32, ptr, size);
  }

  GetIndexArray(ptr: number, size: number): Uint32Array {
    return this.getSubArray(this.wasmModule.HEAPU32, ptr, size);
  }

  getSubArray(heap: any, startPtr: number, sizeBytes: number) {
    return heap.subarray(startPtr / 4, startPtr / 4 + sizeBytes).slice(0);
  }

  /**
   * Closes a model and frees all related memory
   * @param modelID Model handle retrieved by OpenModel, model must be closed after use
   */
  CloseModel(modelID: number) {
    this.ifcGuidMap.delete(modelID);
    this.wasmModule.CloseModel(modelID);
  }

  /**
   * Closes all models and frees all related memory. Please note that after calling this you must call Init() again to ensure web-ifc is in a working state.
   */
  Dispose() {
    this.ifcGuidMap.clear();
    this.wasmModule.CloseAllModels();
    this.wasmModule = undefined;
  }

  /**
   * Streams meshes of a model with specific express id
   * @param modelID Model handle retrieved by OpenModel
   * @param expressIDs expressIDs of elements to stream
   * @param meshCallback callback function that is called for each mesh
   * @param applyLinearScalingFactor Whether to apply the model's linear scaling factor to the geometry (default: true)
   */
  StreamMeshes(
    modelID: number,
    expressIDs: Array<number>,
    meshCallback: (mesh: FlatMesh, index: number, total: number) => void,
    applyLinearScalingFactor: boolean = true
  ) {
    this.wasmModule.StreamMeshes(modelID, expressIDs, meshCallback, applyLinearScalingFactor);
  }

  /**
   * Streams all meshes of a model
   * @param modelID Model handle retrieved by OpenModel
   * @param meshCallback callback function that is called for each mesh
   * @param applyLinearScalingFactor Whether to apply the model's linear scaling factor to the geometry (default: true)
   */
  StreamAllMeshes(
    modelID: number,
    meshCallback: (mesh: FlatMesh, index: number, total: number) => void,
    applyLinearScalingFactor: boolean = true
  ) {
    this.wasmModule.StreamAllMeshes(modelID, meshCallback, applyLinearScalingFactor);
  }

  /**
   * As StreamAllMeshes, with the brep kernel as the geometry engine (builds with BREP_ENGINE only).
   * Each Body item the kernel builds comes as a shell instead of a mesh: its geometry in `mesh` has no
   * vertices, and `shells` holds `{ id, points, rings }` for it -- points in file units, in the frame
   * the geometry's flatTransformation places; `rings` per face: ring count, then each ring's length
   * and point indices, the first ring the outer one. The arrays view wasm memory and are valid
   * during the callback only. Anything the kernel does not build comes as an ordinary mesh.
   */
  StreamAllBrepMeshes(
    modelID: number,
    meshCallback: (mesh: FlatMesh, shells: BrepShell[], index: number, total: number) => void
  ) {
    if (!this.wasmModule.StreamAllBrepMeshes) throw new Error("web-ifc: this build has no brep engine");
    this.wasmModule.StreamAllBrepMeshes(modelID, meshCallback);
  }

  /** As StreamMeshes, with the brep kernel as the geometry engine. See StreamAllBrepMeshes. */
  StreamBrepMeshes(
    modelID: number,
    expressIDs: Array<number>,
    meshCallback: (mesh: FlatMesh, shells: BrepShell[], index: number, total: number) => void
  ) {
    if (!this.wasmModule.StreamBrepMeshes) throw new Error("web-ifc: this build has no brep engine");
    this.wasmModule.StreamBrepMeshes(modelID, expressIDs, meshCallback);
  }

  /**
   * The swept disks of a product (e.g. reinforcing bars) without meshing them: per IfcSweptDiskSolid item,
   * its placement and colour as StreamMeshes would give them, the directrix it is swept along (any curve:
   * arcs and trims evaluated as for the mesh) and its radius. No tube is built and nothing stays cached.
   * Other items of the product are not returned.
   */
  GetSweptDiskAxes(modelID: number, productID: number): SweptDiskAxis[] {
    return this.wasmModule.GetSweptDiskAxes(modelID, productID);
  }

  /** Whether this build carries the brep geometry engine. */
  HasBrepEngine(): boolean {
    return !!this.wasmModule?.StreamAllBrepMeshes;
  }

  /**
   * The brep engine on booleans only: Body items that are IfcBooleanResult / IfcBooleanClippingResult
   * (or belong to a product with openings) go to the brep kernel, everything else is meshed by
   * web-ifc as with StreamMeshes, keeping its shared geometries.
   */
  SetBrepBooleansOnly(modelID: number, on: boolean) {
    if (!this.wasmModule.SetBrepBooleansOnly) throw new Error("web-ifc: this build has no brep engine");
    this.wasmModule.SetBrepBooleansOnly(modelID, on);
  }

  /**
   * Streams all meshes of a model with a specific ifc type
   * @param modelID Model handle retrieved by OpenModel
   * @param types types of elements to stream
   * @param meshCallback callback function that is called for each mesh
   * @param applyLinearScalingFactor Whether to apply the model's linear scaling factor to the geometry (default: true)
   */
  StreamAllMeshesWithTypes(
    modelID: number,
    types: Array<number>,
    meshCallback: (mesh: FlatMesh, index: number, total: number) => void,
    applyLinearScalingFactor: boolean = true
  ) {
    this.wasmModule.StreamAllMeshesWithTypes(modelID, types, meshCallback, applyLinearScalingFactor);
  }

  /**
   * Checks if a specific model ID is open or closed
   * @param modelID Model handle retrieved by OpenModel
   * @returns true if model is open, false if model is closed
   */
  IsModelOpen(modelID: number): boolean {
    return this.wasmModule.IsModelOpen(modelID);
  }

  /**
   * Load all geometry in a model
   * @param modelID Model handle retrieved by OpenModel
   * @param applyLinearScalingFactor Whether to apply the model's linear scaling factor to the geometry (default: true)
   * @returns Vector of FlatMesh objects
   */
  LoadAllGeometry(modelID: number, applyLinearScalingFactor: boolean = true): Vector<FlatMesh> {
    let flatMeshes = this.wasmModule.LoadAllGeometry(modelID, applyLinearScalingFactor);
    flatMeshes[Symbol.iterator] = function* () {
      for (let i = 0; i < flatMeshes.size(); i++) yield flatMeshes.get(i);
    };
    return flatMeshes;
  }

  /**
   * Load geometry for a single element
   * @param modelID Model handle retrieved by OpenModel
   * @param expressID ExpressID of the element
   * @param applyLinearScalingFactor Whether to apply the model's linear scaling factor to the geometry (default: true)
   * @returns FlatMesh object
   */
  GetFlatMesh(modelID: number, expressID: number, applyLinearScalingFactor: boolean = true): FlatMesh {
    return this.wasmModule.GetFlatMesh(modelID, expressID, applyLinearScalingFactor);
  }

  /**
   * Returns the maximum ExpressID value in the IFC file, ex.- #9999999
   * @param modelID Model handle retrieved by OpenModel
   * @returns Express numerical value
   */
  GetMaxExpressID(modelID: number) {
    return this.wasmModule.GetMaxExpressID(modelID) as number;
  }

  /**
   * Returns the type of a given ifc entity in the fiule.
   * @param modelID Model handle retrieved by OpenModel
   * @param expressID Line Number
   * @returns IFC Type Code
   */
  GetLineType(modelID: number, expressID: number) {
    return this.wasmModule.GetLineType(modelID, expressID);
  }

  /**
   * Returns the version number of web-ifc
   * @returns The current version number as a string
   */
  GetVersion() {
    return this.wasmModule.GetVersion();
  }

  /**
   * Looks up an entities express ID from its GlobalID.
   * @param modelID Model handle retrieved by OpenModel
   * @param guid GobalID to be looked up
   * @returns expressID numerical value
   */
  GetExpressIdFromGuid(modelID: number, guid: string) {
    if (!this.ifcGuidMap.has(modelID))
      this.CreateIfcGuidToExpressIdMapping(modelID);
    return this.ifcGuidMap.get(modelID)?.get(guid);
  }

  /**
   * Looks up an entities GlobalID from its ExpressID.
   * @param modelID Model handle retrieved by OpenModel
   * @param expressID express ID to be looked up
   * @returns globalID string value
   */
  GetGuidFromExpressId(modelID: number, expressID: number) {
    if (!this.ifcGuidMap.has(modelID))
      this.CreateIfcGuidToExpressIdMapping(modelID);
    return this.ifcGuidMap.get(modelID)?.get(expressID);
  }

  /** @ignore */
  CreateIfcGuidToExpressIdMapping(modelID: number): void {
    const map = new Map<string | number, string | number>();
    let entities = this.GetIfcEntityList(modelID);
    for (const typeId of entities) {
      if (!this.IsIfcElement(typeId)) continue;
      const lines = this.GetLineIDsWithType(modelID, typeId) as Vector<number> & {
        delete(): void;
      };
      try {
        const size = lines.size();
        for (let y = 0; y < size; y++) {
          const expressID = lines.get(y);
          const info = this.GetLine(modelID, expressID);
          try {
            if ("GlobalId" in info) {
              const globalID = info.GlobalId.value;
              map.set(expressID, globalID);
              map.set(globalID, expressID);
            }
          } catch (e) {
            continue;
          }
        }
      } finally {
        lines.delete();
      }
    }
    this.ifcGuidMap.set(modelID, map);
  }

  /**
   * Sets the path to the wasm file
   * @param path path to the wasm file
   * @param absolute if true, path is absolute, otherwise it is relative to executing script
   */
  SetWasmPath(path: string, absolute = false) {
    this.wasmPath = path;
    this.isWasmPathAbsolute = absolute;
  }

  /**
   * Sets the log level
   * @param level Log level to set
   */
  SetLogLevel(level: LogLevel): void {
    Log.setLogLevel(level);
    this.wasmModule.SetLogLevel(level);
  }

  /**
   * Registers an external boolean engine used as a RESERVE: web-ifc always runs its own boolean chain first; only when
   * the result of a chain has open (naked) edges is the whole chain redone with this function, and the result with
   * fewer naked edges is kept (tie → web-ifc). If the function throws or returns an invalid mesh, web-ifc's result
   * is kept. Pass null to unregister.
   * The function is called synchronously as fn(op, A, B, { unitToMetre }) with op 'DIFFERENCE' | 'UNION' and
   * A/B = { positions: Float64Array (x,y,z in model units), indices: Uint32Array }; it must return { positions, indices }.
   * Counters: globalThis.__morphBoolStats (chainsChecked, chainsOpen, chainsRedone, chainsKeptGeokernel,
   * chainsKeptWebifc, geokernelFails, calls, ok, fallback, ms).
   * BY DEFAULT the bundled geokernel is registered by Init(); call SetBooleanFallback(null) to disable it (pure
   * web-ifc), or pass another function to replace it.
   * @param fn the external boolean function, or null
   */
  SetBooleanFallback(fn: ((op: 'DIFFERENCE' | 'UNION', a: { positions: Float64Array, indices: Uint32Array }, b: { positions: Float64Array, indices: Uint32Array }, opts: { unitToMetre: number }) => { positions: Float64Array | number[], indices: Uint32Array | number[] }) | null): void {
    this.booleanFallbackChosen = true;
    (globalThis as any).__morphBool = fn || undefined;
  }
  private booleanFallbackChosen = false;

  /**
   * Feature edges of one triangle mesh, for drawing outlines: the edges where the surface folds by more than
   * `angle` (so the outline of a box, but not the diagonals of its faces nor the facets of a finely tessellated
   * cylinder), plus, unless `boundary` is false, the edges used by a single triangle. Vertices closer than `weld`
   * are merged first, since meshes usually repeat a vertex for each face normal. Edges used by more than two
   * triangles are always kept. The mesh is not modified.
   * @param positions x, y, z per vertex (any frame, any units), or the interleaved vertex data of GetVertexArray
   * when `stride` is 6
   * @param indices 3 per triangle
   * @param options see FeatureEdgeOptions
   * @param stride numbers per vertex in `positions` (3, or 6 for GetVertexArray's position + normal)
   * @returns x1, y1, z1, x2, y2, z2 per edge, in the frame of `positions`
   */
  GetFeatureEdges(positions: ArrayLike<number>, indices: ArrayLike<number>, options: FeatureEdgeOptions = {}, stride: number = 3): Float64Array {
    const weld = options.weld ?? 1e-6;
    const cosLimit = Math.cos(((options.angle ?? 40) * Math.PI) / 180);
    const keepBoundary = options.boundary ?? true;
    const vertexCount = Math.floor(positions.length / stride);
    // weld vertices on a grid of size `weld`
    const ids = new Map<string, number>();
    const welded = new Uint32Array(vertexCount);
    const points: number[] = [];
    for (let i = 0; i < vertexCount; i++) {
      const x = positions[i * stride], y = positions[i * stride + 1], z = positions[i * stride + 2];
      const key = Math.round(x / weld) + "," + Math.round(y / weld) + "," + Math.round(z / weld);
      let id = ids.get(key);
      if (id === undefined) {
        id = ids.size;
        ids.set(key, id);
        points.push(x, y, z);
      }
      welded[i] = id;
    }
    // triangle normals, and the triangles of every edge
    const normals: number[] = [];
    const edges = new Map<string, number[]>();
    for (let t = 0; t + 2 < indices.length; t += 3) {
      const a = welded[indices[t]], b = welded[indices[t + 1]], c = welded[indices[t + 2]];
      if (a === b || b === c || a === c) continue;
      const ux = points[b * 3] - points[a * 3], uy = points[b * 3 + 1] - points[a * 3 + 1], uz = points[b * 3 + 2] - points[a * 3 + 2];
      const vx = points[c * 3] - points[a * 3], vy = points[c * 3 + 1] - points[a * 3 + 1], vz = points[c * 3 + 2] - points[a * 3 + 2];
      let nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
      const len = Math.hypot(nx, ny, nz);
      if (len === 0) continue;
      const face = normals.length / 3;
      normals.push(nx / len, ny / len, nz / len);
      for (const [p, q] of [[a, b], [b, c], [c, a]]) {
        const key = p < q ? p + "_" + q : q + "_" + p;
        const list = edges.get(key);
        if (list) list.push(face);
        else edges.set(key, [face]);
      }
    }
    const out: number[] = [];
    for (const [key, faces] of edges) {
      let keep = faces.length > 2 || (faces.length === 1 && keepBoundary);
      if (faces.length === 2) {
        const f = faces[0] * 3, g = faces[1] * 3;
        // assumes consistently oriented triangles: a flipped triangle shows up as a fold
        keep = normals[f] * normals[g] + normals[f + 1] * normals[g + 1] + normals[f + 2] * normals[g + 2] < cosLimit;
      }
      if (!keep) continue;
      const sep = key.indexOf("_");
      const p = Number(key.slice(0, sep)), q = Number(key.slice(sep + 1));
      out.push(points[p * 3], points[p * 3 + 1], points[p * 3 + 2], points[q * 3], points[q * 3 + 1], points[q * 3 + 2]);
    }
    return new Float64Array(out);
  }

  /**
   * Section of one triangle mesh by a plane: the cut lines and the cut area (cap), triangulated. The mesh is not
   * modified (hiding the part in front of the plane is up to the viewer, e.g. a clipping plane).
   * Tolerant of real-world meshes: flipped triangles do not matter, loops are nested by containment (holes are
   * kept), chains that do not close are closed when their ends are nearer than `closeGap`, and whatever stays
   * open is returned as lines only (counted in `openChains`).
   * @param positions x, y, z per vertex (any frame, any units)
   * @param indices 3 per triangle
   * @param plane the plane, through `point` with normal `normal`, in the same frame as the positions
   * @param options weld: distance under which two cut points are the same (default 1e-6); closeGap: largest gap
   * closed between the ends of open chains (default 0 = never)
   * @returns capPositions (x, y, z) + capIndices, lines (x1, y1, z1, x2, y2, z2 per segment) and counters
   */
  SectionMesh(positions: ArrayLike<number>, indices: ArrayLike<number>, plane: SectionPlane, options: SectionOptions = {}): SectionResult {
    const p = [plane.point[0], plane.point[1], plane.point[2], plane.normal[0], plane.normal[1], plane.normal[2]];
    return this.wasmModule.SectionMesh(positions, indices, p, options.weld ?? 1e-6, options.closeGap ?? 0) as SectionResult;
  }

  /**
   * Section (or floor plan, with a horizontal plane) of a whole model: every element whose geometry the plane
   * crosses, cut as one mesh (all its pieces, placed). Coordinates are web-ifc's model frame (Y up, metres when
   * applyLinearScalingFactor is true, the same frame as StreamAllMeshes + flatTransformation).
   * @param modelID Model handle retrieved by OpenModel
   * @param plane the plane, in the model frame
   * @param options see SectionMesh (default weld 1e-5, closeGap 1e-3 here: model units after scaling)
   * @returns one entry per element crossed, with its expressID and the colour of its first piece
   */
  GetSection(modelID: number, plane: SectionPlane, options: SectionOptions = {}): Array<SectionResult & { expressID: number, color: Color }> {
    const opts = { weld: options.weld ?? 1e-5, closeGap: options.closeGap ?? 1e-3 };
    const n = plane.normal, len = Math.hypot(n[0], n[1], n[2]) || 1;
    const nn = [n[0] / len, n[1] / len, n[2] / len];
    const out: Array<SectionResult & { expressID: number, color: Color }> = [];
    this.StreamAllMeshes(modelID, (mesh: FlatMesh) => {
      const pos: number[] = [], idx: number[] = [];
      let below = false, above = false, color: Color | null = null;
      for (let i = 0; i < mesh.geometries.size(); i++) {
        const pg = mesh.geometries.get(i);
        const g = this.GetGeometry(modelID, pg.geometryExpressID);
        const v = this.GetVertexArray(g.GetVertexData(), g.GetVertexDataSize());
        const ix = this.GetIndexArray(g.GetIndexData(), g.GetIndexDataSize());
        g.delete();
        const m = pg.flatTransformation, base = pos.length / 3;
        if (!color) color = pg.color;
        for (let k = 0; k < v.length; k += 6) {
          const x = v[k], y = v[k + 1], z = v[k + 2];
          const X = m[0] * x + m[4] * y + m[8] * z + m[12], Y = m[1] * x + m[5] * y + m[9] * z + m[13], Z = m[2] * x + m[6] * y + m[10] * z + m[14];
          const d = (X - plane.point[0]) * nn[0] + (Y - plane.point[1]) * nn[1] + (Z - plane.point[2]) * nn[2];
          if (d < 0) below = true; else if (d > 0) above = true;
          pos.push(X, Y, Z);
        }
        for (let k = 0; k < ix.length; k++) idx.push(ix[k] + base);
      }
      if (!below || !above) return;                       // the plane does not cross this element
      const r = this.SectionMesh(pos, idx, plane, opts);
      if (r.lines.length) out.push(Object.assign(r, { expressID: mesh.expressID, color: color as Color }));
    });
    return out;
  }

  /**
   * Encodes test using IFC Encoding
   * @text the text to encode
   * @returns the text encoded
   */

  EncodeText(text: string) {
    return this.wasmModule.EncodeText(text);
  }

  /**
   * Decodes test using IFC Encoding
   * @text the text to decode
   * @returns the text decoded
   */

  DecodeText(text: string) {
    return this.wasmModule.DecodeText(text);
  }

  /**
   * Resets the Cached IFC Data - useful when changing the geometry of a model
   * @param modelID Model handle retrieved by OpenModel
   */

  ResetCache(modelID: number) {
    return this.wasmModule.ResetCache(modelID);
  }
}
