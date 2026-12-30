const { describe, test, beforeAll, afterAll } = require("@jest/globals");
const assert = require("node:assert/strict");
const w = require(process.env.WEB_IFC_API || "../../dist/web-ifc-api-node.js");

// HasPropertySets is optional on every type object. #21 has none, #20 has one.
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
#10=IFCPROPERTYSET('0000000000000000000010',$,'Pset_WallCommon',$,(#11));
#11=IFCPROPERTYSINGLEVALUE('Reference',$,IFCIDENTIFIER('A'),$);
#20=IFCWALLTYPE('0000000000000000000020',$,'With',$,$,(#10),$,$,$,.STANDARD.);
#21=IFCWALLTYPE('0000000000000000000021',$,'Without',$,$,$,$,$,$,.STANDARD.);
#30=IFCRELDEFINESBYTYPE('0000000000000000000030',$,$,$,(#1),#20);
#31=IFCRELDEFINESBYTYPE('0000000000000000000031',$,$,$,(#2),#21);
ENDSEC;
END-ISO-10303-21;
`;
};

describe.each(["IFC2X3", "IFC4", "IFC4X3_ADD2"])("Type property sets in %s", (schema) => {
  let api, model;
  const ids = async (elementID) =>
    (await api.properties.getPropertySets(model, elementID, false, true)).map((pset) => pset.expressID);

  beforeAll(async () => {
    api = new w.IfcAPI();
    await api.Init();
    model = api.OpenModel(new TextEncoder().encode(ifc(schema)));
  });

  afterAll(() => api.CloseModel(model));

  test("returns the property sets of the type", async () => {
    assert.deepEqual(await ids(1), [10]);
  });

  test("returns none for a type without property sets", async () => {
    assert.deepEqual(await ids(2), []);
  });

  test("skips types without property sets when reading the whole model", async () => {
    assert.deepEqual(await ids(undefined), [10]);
  });
});
