import * as WebIFC from "../../../dist/web-ifc-api-node.js";
import { Equals } from "./utils";
import fs from "fs";

const FILE_NAME = "../example.ifc";

// Reads lines from an IFC file without opening a model, so without holding the file in memory
export default async function() {
    const ifcapi = new WebIFC.IfcAPI();
    await ifcapi.Init();

    // in a browser, this can be any File or Blob
    const file = await fs.openAsBlob(FILE_NAME);

    // goes through the file once, to index where each line is
    // `references` also keeps what each line refers to, which `collect` needs
    const reader = await ifcapi.CreateIncrementalReader(file, { index: { references: true } });

    // get lines by type: these are the same objects as from GetLine
    const wallIDs = reader.getLineIDsWithType(WebIFC.IFCWALLSTANDARDCASE);
    const walls = await reader.getLines(wallIDs);
    Equals("num walls", walls.length, 17);
    Equals("wall name", walls[0].Name.value, "Basic Wall:150 Concrete:677248");

    // follow a reference
    const placement = await reader.getLine(walls[0].ObjectPlacement.value);
    Equals("placement type", placement.type, WebIFC.IFCLOCALPLACEMENT);

    // replace references by the lines they refer to
    const propertySet = await reader.getLine(244, { flatten: true });
    Equals("property name", propertySet.HasProperties[0].Name.value, "Reference");

    // go through all lines of a type: they are read in batches, so they are not all in memory
    let numProps = 0;
    for await (const set of reader.readAll({ type: WebIFC.IFCPROPERTYSET })) {
        numProps += set.HasProperties.length;
    }
    Equals("num props", numProps, 1061);

    // find a wall and all the lines it needs, for example to split a file
    const needed = reader.collect([wallIDs[0]]);
    Equals("num lines needed", needed.size, 35);

    // save the index, to not go through the whole file again, for example in another process
    // it can be stored in a file: fs.writeFileSync("index.bin", index)
    const index = reader.exportIndex();
    const reader2 = await ifcapi.CreateIncrementalReader(file, { index });
    const wall = await reader2.getLine(wallIDs[0]);
    Equals("same wall", wall.GlobalId.value, walls[0].GlobalId.value);
}
