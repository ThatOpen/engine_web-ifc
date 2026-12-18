/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <spdlog/sinks/base_sink.h>
#include <spdlog/spdlog.h>

#include "../web-ifc/cache/IfcCache.h"
#include "../web-ifc/geometry/IfcGeometryProcessor.h"
#include "../web-ifc/parsing/IfcLoader.h"
#include "../web-ifc/schema/IfcSchemaManager.h"

#include "TinyCppTest.hpp"

namespace {

// Collects error-level log messages emitted through the default spdlog logger.
class ProfileErrorCollectingSink : public spdlog::sinks::base_sink<std::mutex>
{
public:
    std::vector<std::string> errors;

protected:
    void sink_it_(const spdlog::details::log_msg &msg) override
    {
        if (msg.level >= spdlog::level::err)
        {
            errors.emplace_back(msg.payload.data(), msg.payload.size());
        }
    }

    void flush_() override {}
};

bool ProfileMeshHasGeometry(const webifc::geometry::IfcComposedMesh &mesh)
{
    if (mesh.hasGeometry)
    {
        return true;
    }
    return std::any_of(mesh.children.begin(), mesh.children.end(), [](const webifc::geometry::IfcComposedMesh &child)
                       { return ProfileMeshHasGeometry(child); });
}

// One extruded proxy per IfcParameterizedProfileDef subtype, each with the OPTIONAL
// Position attribute omitted ("$"), as IFC4 allows.
const char *const PROFILE_OMITTED_POSITION_IFC = R"IFC(ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('parameterized profiles without Position'),'2;1');
FILE_NAME('profile_omitted_position.ifc','2026-12-18T00:00:00',(''),(''),'','','');
FILE_SCHEMA(('IFC4'));
ENDSEC;
DATA;
#1=IFCCARTESIANPOINT((0.,0.,0.));
#2=IFCDIRECTION((0.,0.,1.));
#3=IFCAXIS2PLACEMENT3D(#1,$,$);
#4=IFCGEOMETRICREPRESENTATIONCONTEXT($,'Model',3,1.E-05,#3,$);
#5=IFCSIUNIT(*,.LENGTHUNIT.,$,.METRE.);
#6=IFCUNITASSIGNMENT((#5));
#7=IFCPROJECT('0YvctVUKr0kugbFTf53O9M',$,'Omitted profile position',$,$,$,$,(#4),#6);
#8=IFCLOCALPLACEMENT($,#3);
#10=IFCRECTANGLEPROFILEDEF(.AREA.,$,$,1.,1.);
#11=IFCEXTRUDEDAREASOLID(#10,#3,#2,1.);
#12=IFCSHAPEREPRESENTATION(#4,'Body','SweptSolid',(#11));
#13=IFCPRODUCTDEFINITIONSHAPE($,$,(#12));
#14=IFCBUILDINGELEMENTPROXY('1kTvXnbbzCWw8lcMd1dR40',$,'Rectangle',$,$,#8,#13,$,$);
#20=IFCROUNDEDRECTANGLEPROFILEDEF(.AREA.,$,$,1.,1.,0.1);
#21=IFCEXTRUDEDAREASOLID(#20,#3,#2,1.);
#22=IFCSHAPEREPRESENTATION(#4,'Body','SweptSolid',(#21));
#23=IFCPRODUCTDEFINITIONSHAPE($,$,(#22));
#24=IFCBUILDINGELEMENTPROXY('1kTvXnbbzCWw8lcMd1dR41',$,'Rounded rectangle',$,$,#8,#23,$,$);
#30=IFCRECTANGLEHOLLOWPROFILEDEF(.AREA.,$,$,1.,1.,0.1,$,$);
#31=IFCEXTRUDEDAREASOLID(#30,#3,#2,1.);
#32=IFCSHAPEREPRESENTATION(#4,'Body','SweptSolid',(#31));
#33=IFCPRODUCTDEFINITIONSHAPE($,$,(#32));
#34=IFCBUILDINGELEMENTPROXY('1kTvXnbbzCWw8lcMd1dR42',$,'Rectangle hollow',$,$,#8,#33,$,$);
#40=IFCELLIPSEPROFILEDEF(.AREA.,$,$,1.,0.5);
#41=IFCEXTRUDEDAREASOLID(#40,#3,#2,1.);
#42=IFCSHAPEREPRESENTATION(#4,'Body','SweptSolid',(#41));
#43=IFCPRODUCTDEFINITIONSHAPE($,$,(#42));
#44=IFCBUILDINGELEMENTPROXY('1kTvXnbbzCWw8lcMd1dR43',$,'Ellipse',$,$,#8,#43,$,$);
#50=IFCTRAPEZIUMPROFILEDEF(.AREA.,$,$,1.,0.6,1.,0.2);
#51=IFCEXTRUDEDAREASOLID(#50,#3,#2,1.);
#52=IFCSHAPEREPRESENTATION(#4,'Body','SweptSolid',(#51));
#53=IFCPRODUCTDEFINITIONSHAPE($,$,(#52));
#54=IFCBUILDINGELEMENTPROXY('1kTvXnbbzCWw8lcMd1dR44',$,'Trapezium',$,$,#8,#53,$,$);
ENDSEC;
END-ISO-10303-21;
)IFC";

} // namespace

TEST(ParameterizedProfileOmittedPositionHasNoTokenErrors)
{
    webifc::schema::IfcSchemaManager schemaManager;
    webifc::parsing::IfcLoader loader(67108864, 2147483648, 10000, schemaManager);
    const std::string content = PROFILE_OMITTED_POSITION_IFC;
    loader.LoadFile([&](char *dest, size_t sourceOffset, size_t destSize)
                    {
                        uint32_t length = (std::min)(content.size() - sourceOffset, destSize);
                        std::memcpy(dest, &content[sourceOffset], length);
                        return length; });

    webifc::cache::IfcCache cache(loader);
    webifc::geometry::IfcGeometryProcessor geometryLoader(loader, schemaManager, 12, true, 1.0E-01, 3.0E-04, 3.0E-04, 1.0E-10, 1.0E-04, 10, 150);

    for (uint32_t productID : {14u, 24u, 34u, 44u, 54u})
    {
        auto sink = std::make_shared<ProfileErrorCollectingSink>();
        auto logger = spdlog::default_logger();
        logger->sinks().push_back(sink);
        auto mesh = geometryLoader.GetMesh(productID);
        logger->sinks().pop_back();

        ASSERT_EQ(sink->errors.empty(), true);
        ASSERT_EQ(ProfileMeshHasGeometry(mesh), true);
    }
}
