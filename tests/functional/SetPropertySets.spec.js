const { describe, test, beforeEach, afterEach } = require("@jest/globals");
const assert = require("node:assert/strict");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// #10 is assigned by two relations, #11 by one that comes after them. #4 has no property set.
const ifc = (schema) => {
  const wallEnd = schema === "IFC2X3" ? "$" : "$,$";
  return `ISO-10303-21;
HEADER;
FILE_DESCRIPTION((''),'2;1');
FILE_NAME('','',(''),(''),'','','');
FILE_SCHEMA(('${schema}'));
ENDSEC;
DATA;
#1=IFCWALL('0000000000000000000001',$,'Wall 1',$,$,$,$,${wallEnd});
#2=IFCWALL('0000000000000000000002',$,'Wall 2',$,$,$,$,${wallEnd});
#3=IFCWALL('0000000000000000000003',$,'Wall 3',$,$,$,$,${wallEnd});
#4=IFCWALL('0000000000000000000004',$,'Wall 4',$,$,$,$,${wallEnd});
#10=IFCPROPERTYSET('0000000000000000000010',$,'Pset_WallCommon',$,(#12));
#11=IFCPROPERTYSET('0000000000000000000011',$,'Pset_Custom',$,(#12));
#12=IFCPROPERTYSINGLEVALUE('Reference',$,IFCIDENTIFIER('A'),$);
#30=IFCRELDEFINESBYPROPERTIES('0000000000000000000030',$,$,$,(#1),#10);
#31=IFCRELDEFINESBYPROPERTIES('0000000000000000000031',$,$,$,(#2),#10);
#32=IFCRELDEFINESBYPROPERTIES('0000000000000000000032',$,$,$,(#3),#11);
ENDSEC;
END-ISO-10303-21;
`;
};

describe.each(["IFC2X3", "IFC4", "IFC4X3_ADD2"])("Setting property sets in %s", (schema) => {
  let api, model;
  const ids = async (elementID) =>
    (await api.properties.getPropertySets(model, elementID)).map((pset) => pset.expressID).sort();

  beforeEach(async () => {
    api = new w.IfcAPI();
    await api.Init();
    model = api.OpenModel(new TextEncoder().encode(ifc(schema)));
  });

  afterEach(() => api.CloseModel(model));

  test("assigns every property set when one has several relations", async () => {
    assert.equal(await api.properties.setPropertySets(model, 4, [10, 11]), true);
    assert.deepEqual(await ids(4), [10, 11]);
  });

  test("does not assign a property set the element already has", async () => {
    await api.properties.setPropertySets(model, 2, 10);
    assert.deepEqual(await ids(2), [10]);
  });

  test("leaves the other elements as they were", async () => {
    await api.properties.setPropertySets(model, [2, 4], [10, 11]);
    assert.deepEqual(await ids(1), [10]);
    assert.deepEqual(await ids(2), [10, 11]);
    assert.deepEqual(await ids(3), [11]);
    assert.deepEqual(await ids(4), [10, 11]);
  });
});
