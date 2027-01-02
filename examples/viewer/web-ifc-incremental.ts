import {
  IfcAPI,
  LoaderSettings,
  ms,
  IFCMATERIALDEFINITIONREPRESENTATION,
  IFCOPENINGELEMENT,
  IFCOPENINGSTANDARDCASE,
  IFCPROJECT,
  IFCRELAGGREGATES,
  IFCRELASSOCIATESMATERIAL,
  IFCRELDEFINESBYTYPE,
  IFCRELVOIDSELEMENT,
  IFCSPACE,
  IFCSTYLEDITEM,
} from "../../dist/web-ifc-api";

// Opens a model with only the lines that are needed to display it. The others, such as property sets, are never in
// memory. The model is for geometry only: do not save it as IFC.

type IncrementalReader = Awaited<ReturnType<IfcAPI["CreateIncrementalReader"]>>;

/** Number of lines that are read together */
const BATCH_SIZE = 50000;
/** StreamAllMeshes leaves these out */
const NOT_DISPLAYED = [IFCOPENINGELEMENT, IFCOPENINGSTANDARDCASE, IFCSPACE];

/** Whether lines of a type are elements that are displayed */
export function isDisplayed(api: IfcAPI, type: number): boolean {
  return api.IsIfcElement(type) && !NOT_DISPLAYED.includes(type);
}

/** Finds the lines that the geometry of all elements needs, in the order they have in the file */
function findLinesToDisplay(api: IfcAPI, reader: IncrementalReader): Uint32Array {
  const last = (expressID: number) => reader.getReferences(expressID).at(-1)!;

  // the elements, with their placement and representation. The project has the units.
  const roots = reader.getLineIDsWithType(IFCPROJECT);
  const displayedTypes = new Map<number, boolean>();
  for (const expressID of reader.getAllLines()) {
    const type = reader.getLineType(expressID);
    if (!displayedTypes.has(type)) displayedTypes.set(type, isDisplayed(api, type));
    if (displayedTypes.get(type)) roots.push(expressID);
  }

  // What refers to those lines has to be added: collect only finds what they refer to.
  // openings, which are cut out of the elements
  for (const expressID of reader.getLineIDsWithType(IFCRELVOIDSELEMENT)) roots.push(expressID);
  // materials of elements and of their types
  const materialRelations = reader.getLineIDsWithType(IFCRELASSOCIATESMATERIAL);
  for (const expressID of materialRelations) roots.push(last(expressID));

  const needed = reader.collect(roots);

  // colours of geometry and of materials
  const styles = [
    ...reader.getLineIDsWithType(IFCSTYLEDITEM).filter((expressID) => needed.has(reader.getReferences(expressID)[0])),
    ...reader.getLineIDsWithType(IFCMATERIALDEFINITIONREPRESENTATION).filter((expressID) => needed.has(last(expressID))),
  ];
  // without the geometry that they refer to, which was found already
  const references = styles.flatMap((expressID) => [...reader.getReferences(expressID)]);
  for (const expressID of styles) needed.add(expressID);
  for (const expressID of reader.collect(references.filter((expressID) => !needed.has(expressID)))) needed.add(expressID);

  // only these lines, and not all that they refer to: a type, for example, would bring in its property sets
  for (const expressID of materialRelations) needed.add(expressID);
  for (const expressID of reader.getLineIDsWithType(IFCRELDEFINESBYTYPE)) needed.add(expressID);
  for (const expressID of reader.getLineIDsWithType(IFCRELAGGREGATES)) needed.add(expressID);

  return reader.getLineIDsInFileOrder().filter((expressID) => needed.has(expressID));
}

/** Gives the bytes of `parts` as if they were one file */
export function readFromParts(parts: Uint8Array[]) {
  return (offset: number, size: number): Uint8Array => {
    const result = new Uint8Array(size);
    let filled = 0;
    let start = 0;
    for (const part of parts) {
      const end = start + part.byteLength;
      if (offset + filled < end) {
        const from = offset + filled - start;
        const bytes = part.subarray(from, from + size - filled);
        result.set(bytes, filled);
        filled += bytes.byteLength;
        if (filled === size) break;
      }
      start = end;
    }
    return result.subarray(0, filled);
  };
}

/**
 * Opens a file with only the lines that are needed to display it
 * @returns the model ID, or -1 if the model fails to open, the size of what was given to web-ifc and of the index, and
 * how long each step took
 */
export async function OpenModelToDisplay(api: IfcAPI, file: Blob, settings?: LoaderSettings) {
  const start = ms();
  const reader = await api.CreateIncrementalReader(file, { index: { references: true } });
  const indexed = ms();

  const expressIDs = findLinesToDisplay(api, reader);
  const found = ms();

  // OpenModelFromCallback cannot wait for a promise, and asks for the same bytes more than once. So the lines are read
  // before it is called, and stay in memory until the model is open.
  const encoder = new TextEncoder();
  const parts: Uint8Array[] = [encoder.encode(`ISO-10303-21;HEADER;FILE_SCHEMA(('${reader.schemaName}'));ENDSEC;DATA;`)];
  for (let i = 0; i < expressIDs.length; i += BATCH_SIZE) {
    parts.push(await reader.readLines(expressIDs.subarray(i, i + BATCH_SIZE)));
  }
  parts.push(encoder.encode("ENDSEC;END-ISO-10303-21;"));
  const read = ms();

  const modelID = api.OpenModelFromCallback(readFromParts(parts), settings);
  const opened = ms();

  return {
    modelID,
    size: parts.reduce((size, part) => size + part.byteLength, 0),
    lines: expressIDs.length,
    allLines: reader.size,
    indexSize: reader.exportIndex().byteLength,
    times: { index: indexed - start, find: found - indexed, read: read - found, open: opened - read },
  };
}
