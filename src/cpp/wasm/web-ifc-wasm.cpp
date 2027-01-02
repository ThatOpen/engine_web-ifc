/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

#include <string>
#include <algorithm>
#include <vector>
#include <stack>
#include <cstdint>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <emscripten/bind.h>
#include <spdlog/spdlog.h>
#include <limits>
#include "../web-ifc/modelmanager/ModelManager.h"
#include "../version.h"
#include "../web-ifc/parsing/StepBinary.h"
#include "../web-ifc/geometry/operations/bim-geometry/extrusion.h"
#include "../web-ifc/geometry/operations/bim-geometry/sweep.h"
#include "../web-ifc/geometry/operations/bim-geometry/circularSweep.h"
#include "../web-ifc/geometry/operations/bim-geometry/revolution.h"
#include "../web-ifc/geometry/operations/bim-geometry/cylindricalRevolution.h"
#include "../web-ifc/geometry/operations/bim-geometry/parabola.h"
#include "../web-ifc/geometry/operations/bim-geometry/clothoid.h"
#include "../web-ifc/geometry/operations/bim-geometry/arc.h"
#include "../web-ifc/geometry/operations/bim-geometry/alignment.h"
#include "../web-ifc/geometry/operations/bim-geometry/utils.h"
#include "../web-ifc/geometry/operations/bim-geometry/boolean.h"
#include "../web-ifc/geometry/operations/bim-geometry/profile.h"
#include "../web-ifc/geometry/operations/section.h"

namespace webifc::parsing
{
    void p21encode(std::string_view input, std::ostringstream &output);
    std::string p21decode(std::string_view &str);
}

#ifdef __EMSCRIPTEN_PTHREADS__
constexpr bool MT_ENABLED = true;
#else
constexpr bool MT_ENABLED = false;
#endif

webifc::manager::ModelManager manager = new webifc::manager::ModelManager(MT_ENABLED);

int CreateModel(webifc::manager::LoaderSettings settings)
{
    return manager.CreateModel(settings);
}

void CloseAllModels()
{
    return manager.CloseAllModels();
}

int OpenModel(webifc::manager::LoaderSettings settings, emscripten::val callback)
{
    auto modelID = manager.CreateModel(settings);
    const std::function<uint32_t(char *, size_t, size_t)> loaderFunc = [callback](char *dest, size_t sourceOffset, size_t destSize)
    {
        emscripten::val retVal = callback((uint32_t)dest, sourceOffset, destSize);
        uint32_t len = retVal.as<uint32_t>();
        return len;
    };

    if (!manager.GetIfcLoader(modelID)->LoadFile(loaderFunc))
    {
        manager.CloseModel(modelID);
        return -1;
    }
    return modelID;
}

// Finds the lines in a part of a file, without a model. They are handed over in batches, as columns: express IDs, type
// codes, offsets in the part, lengths and numbers of references. Then follow the references of all of these lines, one line
// after the other. The arrays are views into wasm memory, valid until onLines returns.
// Returns how much of the part was used: the next part has to start there. Returns -1 if the file is malformed, and -2 if
// that is because of an express ID that does not fit 32 bits.
int ScanLines(std::string part, bool isLast, emscripten::val onLines)
{
    constexpr size_t CHUNK_SIZE = 1 << 20;
    constexpr size_t BATCH_SIZE = 1 << 14;
    std::vector<uint32_t> expressIDs, types, offsets, lengths, referenceCounts, references;
    expressIDs.reserve(BATCH_SIZE);
    types.reserve(BATCH_SIZE);
    lengths.reserve(BATCH_SIZE);
    offsets.reserve(BATCH_SIZE);
    referenceCounts.reserve(BATCH_SIZE);
    const auto flush = [&]()
    {
        onLines(emscripten::val(emscripten::typed_memory_view(expressIDs.size(), expressIDs.data())),
                emscripten::val(emscripten::typed_memory_view(types.size(), types.data())),
                emscripten::val(emscripten::typed_memory_view(offsets.size(), offsets.data())),
                emscripten::val(emscripten::typed_memory_view(lengths.size(), lengths.data())),
                emscripten::val(emscripten::typed_memory_view(referenceCounts.size(), referenceCounts.data())),
                emscripten::val(emscripten::typed_memory_view(references.size(), references.data())));
        expressIDs.clear();
        types.clear();
        offsets.clear();
        lengths.clear();
        referenceCounts.clear();
        references.clear();
    };
    const auto &schemaManager = manager.GetSchemaManager();
    const auto scan = webifc::parsing::IfcTokenStream::ScanLines(part, CHUNK_SIZE,
        [&](uint32_t expressID, std::string_view label, size_t offset, size_t length, const std::vector<uint32_t> &lineReferences)
        {
            expressIDs.push_back(expressID);
            types.push_back(schemaManager.IfcTypeToTypeCode(label));
            offsets.push_back(offset);
            lengths.push_back(length);
            referenceCounts.push_back(lineReferences.size());
            references.insert(references.end(), lineReferences.begin(), lineReferences.end());
            if (expressIDs.size() == BATCH_SIZE) flush();
        });
    if (scan.idTooLarge) return -2;
    if (scan.malformed || (isLast && scan.unterminated)) return -1;
    flush();
    return static_cast<int>(scan.consumed);
}

void SaveModel(uint32_t modelID, emscripten::val callback)
{
    if (!manager.IsModelOpen(modelID))
        return;
    manager.GetIfcLoader(modelID)->SaveFile([&](char *src, size_t srcSize)
                                            { emscripten::val retVal = callback((uint32_t)src, srcSize); }, false);
}

int GetModelSize(uint32_t modelID)
{
    return manager.IsModelOpen(modelID) ? manager.GetIfcLoader(modelID)->GetTotalSize() : 0;
}

#ifdef BREP_ENGINE
// The brep kernel as an alternative geometry engine, one per open model.
#include "../brep/ifc_reader.h"
static std::unordered_map<uint32_t, std::unique_ptr<brep::ifc::BrepEngine>> brepEngines;
static brep::ifc::BrepEngine* BrepEngineOf(uint32_t modelID)
{
    auto it = brepEngines.find(modelID);
    if (it != brepEngines.end()) return it->second.get();
    auto engine = std::make_unique<brep::ifc::BrepEngine>(*manager.GetIfcLoader(modelID), manager.GetSchemaManager(), *manager.GetGeometryProcessor(modelID));
    auto* raw = engine.get();
    brepEngines.emplace(modelID, std::move(engine));
    return raw;
}
// The brep engine on booleans only (see BrepEngine::booleansOnly): web-ifc meshes the rest.
void SetBrepBooleansOnly(uint32_t modelID, bool on)
{
    if (!manager.IsModelOpen(modelID)) return;
    BrepEngineOf(modelID)->booleansOnly = on;
}
#endif

void CloseModel(uint32_t modelID)
{
#ifdef BREP_ENGINE
    brepEngines.erase(modelID);
#endif
    return manager.CloseModel(modelID);
}

webifc::geometry::IfcFlatMesh GetFlatMesh(uint32_t modelID, uint32_t expressID, bool applyLinearScalingFactor = true)
{
    if (!manager.IsModelOpen(modelID))
        return {};
    webifc::geometry::IfcFlatMesh mesh = manager.GetGeometryProcessor(modelID)->GetFlatMesh(expressID, applyLinearScalingFactor);
    for (auto &geom : mesh.geometries)
        manager.GetGeometryProcessor(modelID)->GetGeometry(geom.geometryExpressID).GetVertexData();
    return mesh;
}

void StreamMeshes(uint32_t modelID, const std::vector<uint32_t> &expressIds, emscripten::val callback, bool applyLinearScalingFactor = true)
{
    if (!manager.IsModelOpen(modelID))
        return;
    auto geomLoader = manager.GetGeometryProcessor(modelID);
    int index = 0;
    int total = expressIds.size();

    for (const auto &id : expressIds)
    {
        // read the mesh from IFC
        webifc::geometry::IfcFlatMesh mesh = geomLoader->GetFlatMesh(id, applyLinearScalingFactor);

        // prepare the geometry data
        for (auto &geom : mesh.geometries)
        {
            auto &flatGeom = geomLoader->GetGeometry(geom.geometryExpressID);
            flatGeom.GetVertexData();
        }

        if (!mesh.geometries.empty())
        {
            // transfer control to client, geometry data is alive for the time of the callback
            callback(mesh, index, total);
        }

        // clear geometry, freeing memory, client is expected to have consumed the data
        geomLoader->Clear(true);

        index++;
    }
}

void StreamMeshesWithExpressID(uint32_t modelID, emscripten::val expressIdsVal, emscripten::val callback, bool applyLinearScalingFactor = true)
{
    std::vector<uint32_t> expressIds;

    uint32_t size = expressIdsVal["length"].as<uint32_t>();
    for (size_t i = 0; i < size; i++)
    {
        emscripten::val expressIdVal = expressIdsVal[std::to_string(i)];

        uint32_t expressId = expressIdVal.as<uint32_t>();

        expressIds.push_back(expressId);
    }

    StreamMeshes(modelID, expressIds, callback, applyLinearScalingFactor);
}

void StreamAllMeshesWithTypes(uint32_t modelID, const std::vector<uint32_t> &types, emscripten::val callback, bool applyLinearScalingFactor = true)
{
    if (!manager.IsModelOpen(modelID))
        return;
    auto loader = manager.GetIfcLoader(modelID);

    for (auto &type : types)
    {
        auto elements = loader->GetExpressIDsWithType(type);
        StreamMeshes(modelID, elements, callback, applyLinearScalingFactor);
    }
}

void StreamAllMeshesWithTypesVal(uint32_t modelID, emscripten::val typesVal, emscripten::val callback, bool applyLinearScalingFactor = true)
{
    if (!manager.IsModelOpen(modelID))
        return;
    std::vector<uint32_t> types;
    uint32_t size = typesVal["length"].as<uint32_t>();
    uint32_t index = 0;
    while (index < size)
    {
        emscripten::val typeVal = typesVal[std::to_string(index++)];
        uint32_t type = typeVal.as<uint32_t>();
        types.push_back(type);
    }
    StreamAllMeshesWithTypes(modelID, types, callback, applyLinearScalingFactor);
}

void StreamAllMeshes(uint32_t modelID, emscripten::val callback, bool applyLinearScalingFactor = true)
{
    if (!manager.IsModelOpen(modelID))
        return;
    std::vector<uint32_t> types;

    for (auto &type : manager.GetSchemaManager().GetIfcElementList())
    {
        if (type == webifc::schema::IFCOPENINGELEMENT || type == webifc::schema::IFCSPACE || type == webifc::schema::IFCOPENINGSTANDARDCASE)
        {
            continue;
        }

        types.push_back(type);
    }
    StreamAllMeshesWithTypes(modelID, types, callback, applyLinearScalingFactor);
}

#ifdef BREP_ENGINE
// As StreamMeshes, with the brep engine: the callback gets (mesh, shells, index, total). Each shell is
// { id, points: Float64Array, rings: Int32Array } viewing wasm memory, alive for the callback only.
// Geometries of the mesh that have a shell come with no vertices.
void StreamBrepMeshes(uint32_t modelID, const std::vector<uint32_t> &expressIds, emscripten::val callback)
{
    if (!manager.IsModelOpen(modelID))
        return;
    auto geomLoader = manager.GetGeometryProcessor(modelID);
    auto* engine = BrepEngineOf(modelID);
    std::vector<brep::ifc::EngineShell> shells;
    int index = 0;
    int total = expressIds.size();
    for (const auto &id : expressIds)
    {
        webifc::geometry::IfcFlatMesh mesh;
        engine->flatMesh(id, &mesh, shells);
        for (auto &geom : mesh.geometries)
            geomLoader->GetGeometry(geom.geometryExpressID).GetVertexData();
        if (!mesh.geometries.empty())
        {
            emscripten::val list = emscripten::val::array();
            // Copied into arrays JS owns: a view on the heap is detached as soon as passing the mesh
            // to the callback (or anything after) grows the memory.
            static const emscripten::val Float64Array = emscripten::val::global("Float64Array");
            static const emscripten::val Int32Array = emscripten::val::global("Int32Array");
            for (auto &s : shells)
            {
                emscripten::val o = emscripten::val::object();
                o.set("id", s.geometryExpressID);
                o.set("points", Float64Array.new_(emscripten::typed_memory_view(s.points.size(), s.points.data())));
                o.set("rings", Int32Array.new_(emscripten::typed_memory_view(s.rings.size(), s.rings.data())));
                list.call<void>("push", o);
            }
            callback(mesh, list, index, total);
        }
        geomLoader->Clear();
        index++;
    }
}

void StreamBrepMeshesWithExpressID(uint32_t modelID, emscripten::val expressIdsVal, emscripten::val callback)
{
    std::vector<uint32_t> expressIds;
    uint32_t size = expressIdsVal["length"].as<uint32_t>();
    for (size_t i = 0; i < size; i++)
        expressIds.push_back(expressIdsVal[std::to_string(i)].as<uint32_t>());
    StreamBrepMeshes(modelID, expressIds, callback);
}

void StreamAllBrepMeshes(uint32_t modelID, emscripten::val callback)
{
    if (!manager.IsModelOpen(modelID))
        return;
    auto loader = manager.GetIfcLoader(modelID);
    for (auto &type : manager.GetSchemaManager().GetIfcElementList())
    {
        if (type == webifc::schema::IFCOPENINGELEMENT || type == webifc::schema::IFCSPACE || type == webifc::schema::IFCOPENINGSTANDARDCASE)
            continue;
        StreamBrepMeshes(modelID, loader->GetExpressIDsWithType(type), callback);
    }
}
#endif

// The swept disks of a product (reinforcing bars) without meshing them. Per IfcSweptDiskSolid item: its id,
// colour and flatTransformation exactly as GetFlatMesh / StreamMeshes give them, the directrix the sweep
// would follow as points (xyz, in the item's frame like GetSweptDiskSolid().axis) and the radius. The
// items are passed to the geometry processor as skipped, so no tube is built and nothing stays cached.
struct SweptDiskSkip
{
    const webifc::parsing::IfcLoader *loader = nullptr;
    std::unordered_map<uint32_t, glm::dvec3> items;  // id -> first point of the directrix (for coordination)
    bool firstPoints = false;
};
static std::unordered_map<uint32_t, SweptDiskSkip> sweptDiskSkips;

emscripten::val GetSweptDiskAxes(uint32_t modelID, uint32_t productID)
{
    emscripten::val list = emscripten::val::array();
    if (!manager.IsModelOpen(modelID))
        return list;
    auto loader = manager.GetIfcLoader(modelID);
    auto gp = manager.GetGeometryProcessor(modelID);
    SweptDiskSkip &skip = sweptDiskSkips[modelID];
    if (skip.loader != loader)
    {
        // a model id is reused after CloseModel: the list belongs to the loader it was made from
        skip = SweptDiskSkip{};
        skip.loader = loader;
        for (uint32_t id : loader->GetExpressIDsWithType(webifc::schema::IFCSWEPTDISKSOLID))
            skip.items.emplace(id, glm::dvec3(0));
    }
    // Before COORDINATE_TO_ORIGIN has its offset, a skipped item met first gives it from its first point.
    if (!skip.firstPoints && !gp->HasCoordination())
    {
        for (auto &[id, first] : skip.items)
        {
            webifc::geometry::IfcCurve axis;
            double r = 0, ir = 0;
            if (gp->GetSweptDiskAxis(id, axis, r, ir)) first = axis.points.front();
        }
        skip.firstPoints = true;
    }
    gp->SetSkippedItems(&skip.items, false);
    webifc::geometry::IfcFlatMesh mesh = gp->GetFlatMesh(productID, true);
    gp->SetSkippedItems(nullptr, false);
    static const emscripten::val Float64Array = emscripten::val::global("Float64Array");
    for (auto &g : mesh.geometries)
    {
        if (!skip.items.count(g.geometryExpressID))
            continue;
        webifc::geometry::IfcCurve axis;
        double radius = 0, innerRadius = 0;
        if (!gp->GetSweptDiskAxis(g.geometryExpressID, axis, radius, innerRadius))
            continue;
        std::vector<double> points;
        points.reserve(axis.points.size() * 3);
        for (const auto &p : axis.points)
        {
            points.push_back(p.x);
            points.push_back(p.y);
            points.push_back(p.z);
        }
        emscripten::val color = emscripten::val::object();
        color.set("x", g.color.x);
        color.set("y", g.color.y);
        color.set("z", g.color.z);
        color.set("w", g.color.w);
        emscripten::val o = emscripten::val::object();
        o.set("geometryExpressID", g.geometryExpressID);
        o.set("color", color);
        o.set("flatTransformation", Float64Array.new_(emscripten::typed_memory_view(g.flatTransformation.size(), g.flatTransformation.data())));
        o.set("points", Float64Array.new_(emscripten::typed_memory_view(points.size(), points.data())));
        o.set("radius", radius);
        o.set("innerRadius", innerRadius);
        list.call<void>("push", o);
    }
    gp->Clear(true);
    return list;
}

std::vector<webifc::geometry::IfcFlatMesh> LoadAllGeometry(uint32_t modelID, bool applyLinearScalingFactor = true)
{
    if (!manager.IsModelOpen(modelID))
        return std::vector<webifc::geometry::IfcFlatMesh>();
    auto loader = manager.GetIfcLoader(modelID);
    auto geomLoader = manager.GetGeometryProcessor(modelID);
    std::vector<webifc::geometry::IfcFlatMesh> meshes;

    for (auto type : manager.GetSchemaManager().GetIfcElementList())
    {
        auto elements = loader->GetExpressIDsWithType(type);

        if (type == webifc::schema::IFCOPENINGELEMENT || type == webifc::schema::IFCSPACE || type == webifc::schema::IFCOPENINGSTANDARDCASE)
        {
            continue;
        }

        for (uint32_t i = 0; i < elements.size(); i++)
        {
            webifc::geometry::IfcFlatMesh mesh = geomLoader->GetFlatMesh(elements[i], applyLinearScalingFactor);
            for (auto &geom : mesh.geometries)
            {
                auto &flatGeom = geomLoader->GetGeometry(geom.geometryExpressID);
                flatGeom.GetVertexData();
            }
            meshes.push_back(std::move(mesh));
        }
    }

    return meshes;
}

webifc::geometry::IfcGeometry GetGeometry(uint32_t modelID, uint32_t expressID)
{
    return manager.IsModelOpen(modelID) ? manager.GetGeometryProcessor(modelID)->GetGeometry(expressID) : webifc::geometry::IfcGeometry();
}

std::vector<webifc::geometry::IfcCrossSections> GetAllCrossSections(uint32_t modelID, uint8_t dimensions)
{
    if (!manager.IsModelOpen(modelID))
        return std::vector<webifc::geometry::IfcCrossSections>();
    auto geomLoader = manager.GetGeometryProcessor(modelID);

    std::vector<uint32_t> typeList;
    typeList.push_back(webifc::schema::IFCSECTIONEDSOLIDHORIZONTAL);
    typeList.push_back(webifc::schema::IFCSECTIONEDSOLID);
    typeList.push_back(webifc::schema::IFCSECTIONEDSURFACE);

    std::vector<webifc::geometry::IfcCrossSections> crossSections;

    for (auto &type : typeList)
    {
        auto elements = manager.GetIfcLoader(modelID)->GetExpressIDsWithType(type);

        for (size_t i = 0; i < elements.size(); i++)
        {
            webifc::geometry::IfcCrossSections crossSection;
            if (dimensions == 2)
                crossSection = geomLoader->GetLoader().GetCrossSections2D(elements[i]);
            else
                crossSection = geomLoader->GetLoader().GetCrossSections3D(elements[i]);
            crossSections.push_back(crossSection);
        }
    }

    return crossSections;
}

std::vector<webifc::geometry::IfcAlignment> GetAllAlignments(uint32_t modelID)
{
    if (!manager.IsModelOpen(modelID))
        return std::vector<webifc::geometry::IfcAlignment>();
    auto geomLoader = manager.GetGeometryProcessor(modelID);
    auto type = webifc::schema::IFCALIGNMENT;

    auto elements = manager.GetIfcLoader(modelID)->GetExpressIDsWithType(type);

    std::vector<webifc::geometry::IfcAlignment> alignments;

    for (size_t i = 0; i < elements.size(); i++)
    {
        webifc::geometry::IfcAlignment alignment = geomLoader->GetLoader().GetAlignment(elements[i]);
        alignment.transform(geomLoader->GetCoordinationMatrix());
        alignments.push_back(alignment);
    }

    for (size_t i = 0; i < alignments.size(); i++)
    {
        webifc::geometry::IfcAlignment alignment = alignments[i];
        std::vector<glm::dvec3> pointsH;
        std::vector<glm::dvec3> pointsV;
        std::vector<std::vector<glm::dvec3>> segmentsH;
        std::vector<double> lengthsH;
        for (size_t j = 0; j < alignment.Horizontal.curves.size(); j++)
        {
            for (size_t k = 0; k < alignment.Horizontal.curves[j].points.size(); k++)
            {
                pointsH.push_back(alignment.Horizontal.curves[j].points[k]);
            }
            segmentsH.push_back(alignment.Horizontal.curves[j].points);
            lengthsH.push_back(alignment.Horizontal.curves[j].segmentLength);
        }
        for (size_t j = 0; j < alignment.Vertical.curves.size(); j++)
        {
            for (size_t k = 0; k < alignment.Vertical.curves[j].points.size(); k++)
            {
                pointsV.push_back(alignment.Vertical.curves[j].points[k]);
            }
        }
        webifc::geometry::IfcCurve curve;
        curve.points = bimGeometry::Convert2DAlignmentsTo3D(pointsH, pointsV, bimGeometry::GetAlignmentStations(segmentsH, lengthsH));
        alignments[i].Absolute.curves.push_back(curve);
    }

    return alignments;
}

void SetGeometryTransformation(uint32_t modelID, std::array<double, 16> m)
{
    if (manager.IsModelOpen(modelID))
        manager.GetGeometryProcessor(modelID)->SetTransformation(m);
}

std::array<double, 16> GetCoordinationMatrix(uint32_t modelID)
{
    return manager.IsModelOpen(modelID) ? manager.GetGeometryProcessor(modelID)->GetFlatCoordinationMatrix() : std::array<double, 16>();
}
/*
 * @brief Returns the 4x4 world transformation matrix for a given placement Express ID,
 * flattened into a 1D array of 16 doubles in **column-major order**.
 *
 * @param modelID: ID of the IFC model.
 * @param placementExpressId: Express ID of the placement (e.g. IfcLocalPlacement).
 * @return std::array<double,16> containing the flattened matrix.
 */
std::array<double, 16> GetWorldTransformMatrix(uint32_t modelID, uint32_t placementExpressId)
{
    std::array<double, 16> out{};
    if (!manager.IsModelOpen(modelID))
        return out;

    glm::dmat4 m = manager.GetGeometryProcessor(modelID)->GetLoader().GetLocalPlacement(placementExpressId);

    int index = 0;
    for (int col = 0; col < 4; ++col)
    {
        for (int row = 0; row < 4; ++row)
        {
            out[index++] = m[col][row];
        }
    }
    return out;
}
std::vector<uint32_t> GetLineIDsWithType(uint32_t modelID, emscripten::val types)
{
    if (!manager.IsModelOpen(modelID))
        return {};
    auto loader = manager.GetIfcLoader(modelID);
    std::vector<uint32_t> expressIDs;

    uint32_t size = types["length"].as<uint32_t>();
    for (uint32_t i = 0; i < size; i++)
    {

        uint32_t type = types[std::to_string(i)].as<uint32_t>();
        auto ids = loader->GetExpressIDsWithType(type);
        expressIDs.insert(expressIDs.end(), ids.begin(), ids.end());
    }
    return expressIDs;
}

// Calls onReference with each reference in an argument of a line, which is a reference or a set of them.
// Stops when it returns false.
template <typename Callback>
void ForEachReference(const webifc::parsing::IfcLoader &loader, uint32_t expressID, uint32_t position, Callback onReference)
{
    loader.MoveToLineArgument(expressID, position);

    webifc::parsing::IfcTokenType t = loader.GetTokenType();
    if (t == webifc::parsing::IfcTokenType::REF)
    {
        loader.StepBack();
        onReference(loader.GetRefArgument());
    }
    else if (t == webifc::parsing::IfcTokenType::SET_BEGIN)
    {
        while (!loader.IsAtEnd())
        {
            webifc::parsing::IfcTokenType setValueType = loader.GetTokenType();
            if (setValueType == webifc::parsing::IfcTokenType::SET_END)
                break;
            if (setValueType == webifc::parsing::IfcTokenType::REF)
            {
                loader.StepBack();
                if (!onReference(loader.GetRefArgument()))
                    break;
            }
        }
    }
}

std::vector<uint32_t> GetInversePropertyForItem(uint32_t modelID, uint32_t expressID, emscripten::val targetTypes, uint32_t position, bool set)
{
    if (!manager.IsModelOpen(modelID))
        return {};
    auto loader = manager.GetIfcLoader(modelID);
    std::vector<uint32_t> inverseIDs;
    auto expressIDs = GetLineIDsWithType(modelID, targetTypes);
    for (auto foundExpressID : expressIDs)
    {
        ForEachReference(*loader, foundExpressID, position, [&](uint32_t ref)
        {
            if (ref == expressID)
                inverseIDs.push_back(foundExpressID);
            return set || inverseIDs.empty();
        });
        if (!set && !inverseIDs.empty())
            return inverseIDs;
    }
    return inverseIDs;
}

bool ValidateExpressID(uint32_t modelID, uint32_t expressId)
{
    return manager.IsModelOpen(modelID) ? manager.GetIfcLoader(modelID)->IsValidExpressID(expressId) : false;
}

uint32_t GetNextExpressID(uint32_t modelID, uint32_t expressId)
{
    return manager.IsModelOpen(modelID) ? manager.GetIfcLoader(modelID)->GetNextExpressID(expressId) : 0;
}

std::vector<uint32_t> GetAllLines(uint32_t modelID)
{
    return manager.IsModelOpen(modelID) ? manager.GetIfcLoader(modelID)->GetAllLines() : std::vector<uint32_t>();
}

// The tape stores encoded STRING lengths as uint16_t. Validate before changing it.
bool EncodeStringValue(const emscripten::val &value, std::string &text)
{
    if (!value.isString()) return false;
    std::ostringstream encoded;
    webifc::parsing::p21encode(value.as<std::string>(), encoded);
    text = encoded.str();
    return text.size() <= std::numeric_limits<uint16_t>::max();
}

bool ValidateStringArguments(const emscripten::val &value)
{
    if (value.isString())
    {
        std::string encoded;
        return EncodeStringValue(value, encoded);
    }
    if (value.isArray())
    {
        for (uint32_t i = 0; i < value["length"].as<uint32_t>(); ++i)
            if (!ValidateStringArguments(value[std::to_string(i)])) return false;
    }
    else if (!value.isNull() && !value.isUndefined() && value.typeOf().as<std::string>() == "object")
    {
        const auto type = value["type"];
        if (!type.isNumber()) return true;
        const auto token = static_cast<webifc::parsing::IfcTokenType>(type.as<uint32_t>());
        const bool string = token == webifc::parsing::IfcTokenType::STRING ||
            (token == webifc::parsing::IfcTokenType::LABEL && value["valueType"].isNumber() &&
             value["valueType"].as<uint32_t>() == webifc::parsing::IfcTokenType::STRING);
        const auto payload = value["value"];
        if (string)
        {
            std::string encoded;
            if (payload.isArray())
            {
                if (token != webifc::parsing::IfcTokenType::STRING) return false;
                for (uint32_t i = 0; i < payload["length"].as<uint32_t>(); ++i)
                    if (!EncodeStringValue(payload[std::to_string(i)], encoded)) return false;
            }
            else if (!EncodeStringValue(payload, encoded)) return false;
        }
        else if (payload.isArray() && !ValidateStringArguments(payload)) return false;
    }
    return true;
}

bool IsSafeInteger(const emscripten::val &value)
{
    if (!value.isNumber()) return false;
    const double number = value.as<double>();
    return std::isfinite(number) && std::floor(number) == number && std::abs(number) <= 9007199254740991.0;
}

// Validate integer payloads before appending any tokens or replacing a line's tape offset.
bool ValidateIntegerArguments(const emscripten::val &value)
{
    if (value.isArray())
    {
        const uint32_t size = value["length"].as<uint32_t>();
        for (uint32_t i = 0; i < size; ++i)
            if (!ValidateIntegerArguments(value[std::to_string(i)])) return false;
    }
    else if (!value.isNull() && !value.isUndefined() && value.typeOf().as<std::string>() == "object")
    {
        const auto type = value["type"];
        if (!type.isNumber()) return true;
        const auto token = static_cast<webifc::parsing::IfcTokenType>(type.as<uint32_t>());
        const bool integer = token == webifc::parsing::IfcTokenType::INTEGER ||
            (token == webifc::parsing::IfcTokenType::LABEL && value["valueType"].isNumber() &&
             value["valueType"].as<uint32_t>() == webifc::parsing::IfcTokenType::INTEGER);
        const auto payload = value["value"];
        if (integer)
        {
            if (!payload.isArray()) return IsSafeInteger(payload);
            const uint32_t size = payload["length"].as<uint32_t>();
            for (uint32_t i = 0; i < size; ++i)
                if (!IsSafeInteger(payload[std::to_string(i)])) return false;
        }
        else if (payload.isArray()) return ValidateIntegerArguments(payload);
    }
    return true;
}

bool IsBinaryValue(const emscripten::val &value)
{
    return value.isString() && webifc::parsing::IsValidStepBinary(value.as<std::string>());
}

// Validate binary payloads before appending any tokens or replacing a line's tape offset.
bool ValidateBinaryArguments(const emscripten::val &value)
{
    if (value.isArray())
    {
        const uint32_t size = value["length"].as<uint32_t>();
        for (uint32_t i = 0; i < size; ++i)
            if (!ValidateBinaryArguments(value[std::to_string(i)])) return false;
    }
    else if (!value.isNull() && !value.isUndefined() && value.typeOf().as<std::string>() == "object")
    {
        const auto type = value["type"];
        if (!type.isNumber()) return true;
        const auto token = static_cast<webifc::parsing::IfcTokenType>(type.as<uint32_t>());
        const bool binary = token == webifc::parsing::IfcTokenType::BINARY ||
            (token == webifc::parsing::IfcTokenType::LABEL && value["valueType"].isNumber() &&
             value["valueType"].as<uint32_t>() == webifc::parsing::IfcTokenType::BINARY);
        const auto payload = value["value"];
        if (binary)
        {
            if (!payload.isArray()) return IsBinaryValue(payload);
            const uint32_t size = payload["length"].as<uint32_t>();
            for (uint32_t i = 0; i < size; ++i)
                if (!IsBinaryValue(payload[std::to_string(i)])) return false;
        }
        else if (payload.isArray()) return ValidateBinaryArguments(payload);
    }
    return true;
}

bool WriteValue(webifc::parsing::IfcLoader &loader, webifc::parsing::IfcTokenType t, emscripten::val value)
{
    bool responseCode = true;
    switch (t)
    {
    case webifc::parsing::IfcTokenType::BINARY:
    {
        if (!IsBinaryValue(value)) return false;
        std::string text = value.as<std::string>();
        std::transform(text.begin(), text.end(), text.begin(), webifc::parsing::CanonicalBinaryDigit);
        loader.Push<webifc::parsing::BinaryLength>(static_cast<webifc::parsing::BinaryLength>(text.size()));
        loader.Push((void*)text.data(), text.size());
        break;
    }
    case webifc::parsing::IfcTokenType::STRING:
    {
        std::string text;
        if (!EncodeStringValue(value, text)) return false;
        loader.Push<uint16_t>(static_cast<uint16_t>(text.size()));
        loader.Push((void*)text.data(), text.size());
        break;
    }
    case webifc::parsing::IfcTokenType::ENUM:
    {
        std::string copy;
        if (value.isTrue())
            copy = "T";
        else if (value.isFalse())
            copy = "F";
        else if (value.isUndefined() || value.isNull())
            copy = "U";
        else
            copy = value.as<std::string>();
        if (copy == "true")
            copy = "T";
        else if (copy == "false")
            copy = "F";
        uint16_t length = copy.size();
        loader.Push<uint16_t>((uint16_t)length);
        loader.Push((void *)copy.c_str(), copy.size());

        break;
    }
    case webifc::parsing::IfcTokenType::REF:
    {
        uint32_t val = value.as<uint32_t>();
        loader.Push<uint32_t>(val);

        break;
    }
    case webifc::parsing::IfcTokenType::REAL:
    {
        double val = value.as<double>();
        loader.PushDouble(val);
        break;
    }
    case webifc::parsing::IfcTokenType::INTEGER:
    {
        if (!IsSafeInteger(value)) return false;
        loader.PushInt(static_cast<int64_t>(value.as<double>()));
        break;
    }
    default:
        // use undefined to signal val parse issue
        loader.Push<uint8_t>('?');
        responseCode = false;
    }
    return responseCode;
}

bool WriteSet(webifc::parsing::IfcLoader &loader, emscripten::val &val)
{
    bool responseCode = true;
    loader.Push<uint8_t>(webifc::parsing::IfcTokenType::SET_BEGIN);

    uint32_t size = val["length"].as<uint32_t>();
    for (size_t i = 0; i < size; i++)
    {
        emscripten::val child = val[std::to_string(i)];
        if (child.isNull())
            loader.Push<uint8_t>(webifc::parsing::IfcTokenType::EMPTY);
        else if (child.isUndefined())
            loader.Push<uint8_t>(webifc::parsing::IfcTokenType::UNKNOWN);
        else if (child.isArray())
            responseCode = WriteSet(loader, child) && responseCode;
        else if (child["value"].isArray())
        {
            emscripten::val innerVal = child["value"];
            webifc::parsing::IfcTokenType type = static_cast<webifc::parsing::IfcTokenType>(child["type"].as<uint32_t>());
            loader.Push(webifc::parsing::IfcTokenType::SET_BEGIN);
            uint32_t sz = innerVal["length"].as<uint32_t>();
            for (size_t z = 0; z < sz; z++)
            {
                loader.Push<uint8_t>(type);
                if (type == webifc::parsing::IfcTokenType::BINARY || type == webifc::parsing::IfcTokenType::STRING)
                {
                    responseCode = WriteValue(loader, type, innerVal[std::to_string(z)]) && responseCode;
                }
                else if (type == webifc::parsing::IfcTokenType::INTEGER)
                {
                    if (!WriteValue(loader, type, innerVal[std::to_string(z)])) responseCode = false;
                }
                else
                {
                    double value = innerVal[std::to_string(z)].as<double>();
                    loader.PushDouble(value);
                }
            }
            loader.Push(webifc::parsing::IfcTokenType::SET_END);
        }
        else if (child["type"].isNumber())
        {
            webifc::parsing::IfcTokenType type = static_cast<webifc::parsing::IfcTokenType>(child["type"].as<uint32_t>());
            loader.Push(type);
            switch (type)
            {
            case webifc::parsing::IfcTokenType::LINE_END:
            case webifc::parsing::IfcTokenType::EMPTY:
            case webifc::parsing::IfcTokenType::SET_BEGIN:
            case webifc::parsing::IfcTokenType::SET_END:
            {
                // ignore, we should not be seeing this
                break;
            }
            case webifc::parsing::IfcTokenType::UNKNOWN:
            {
                // ignore, already pushed above, no further data
                break;
            }
            case webifc::parsing::IfcTokenType::LABEL:
            {
                auto label = child["label"];
                auto valueType = static_cast<webifc::parsing::IfcTokenType>(child["valueType"].as<uint32_t>());
                auto value = child[valueType == 4 ? "internalValue" : "value"];

                std::string copy = label.as<std::string>();

                uint16_t length = copy.size();
                loader.Push<uint16_t>((uint16_t)length);
                loader.Push((void *)copy.c_str(), copy.size());

                loader.Push<uint8_t>(webifc::parsing::IfcTokenType::SET_BEGIN);

                loader.Push<uint8_t>(valueType);
                responseCode = WriteValue(loader, valueType, value) && responseCode;

                loader.Push<uint8_t>(webifc::parsing::IfcTokenType::SET_END);

                break;
            }
            case webifc::parsing::IfcTokenType::REAL:
            {
                responseCode = WriteValue(loader, type, child["internalValue"]) && responseCode;
                break;
            }
            case webifc::parsing::IfcTokenType::BINARY:
            case webifc::parsing::IfcTokenType::STRING:
            case webifc::parsing::IfcTokenType::ENUM:
            case webifc::parsing::IfcTokenType::REF:
            case webifc::parsing::IfcTokenType::INTEGER:
            {
                responseCode = WriteValue(loader, type, child["value"]) && responseCode;
                break;
            }
            default:
                break;
            }
        }
        else if (child.isNumber() || child.isTrue() || child.isFalse() || child.isString())
        {
            webifc::parsing::IfcTokenType type;
            if (child.isNumber())
                type = webifc::parsing::IfcTokenType::REAL;
            else if (child.isString())
                type = webifc::parsing::IfcTokenType::STRING;
            else
                type = webifc::parsing::IfcTokenType::ENUM;
            loader.Push<uint8_t>(type);
            responseCode = WriteValue(loader, type, child) && responseCode;
        }
        else
        {
            spdlog::error("[WriteSet()] Error in writeline: unknown object received");
            responseCode = false;
        }
    }

    loader.Push<uint8_t>(webifc::parsing::IfcTokenType::SET_END);
    return responseCode;
}

// Whether values can be written, which has to be known before any of their tokens are
bool ValidateArguments(const emscripten::val &parameters)
{
    if (!ValidateBinaryArguments(parameters))
    {
        spdlog::error("Invalid STEP binary value: expected a hex string with valid padding");
        return false;
    }
    if (!ValidateIntegerArguments(parameters))
    {
        spdlog::error("Integer write rejected: expected a number within the JavaScript safe integer range");
        return false;
    }
    if (!ValidateStringArguments(parameters))
    {
        spdlog::error("STRING exceeds the encoded tape limit or is not a string");
        return false;
    }
    return true;
}

std::string GetNameFromTypeCode(uint32_t type)
{
    return std::string(manager.GetSchemaManager().IfcTypeCodeToType(type));
}

uint32_t GetTypeCodeFromName(std::string typeName)
{
    return manager.GetSchemaManager().IfcTypeToTypeCode(typeName);
}

bool IsIfcElement(uint32_t type)
{
    return manager.GetSchemaManager().IsIfcElement(type);
}

bool WriteHeaderLine(uint32_t modelID, uint32_t type, emscripten::val parameters)
{
    if (!manager.IsModelOpen(modelID))
        return false;
    if (!ValidateArguments(parameters))
        return false;
    auto loader = manager.GetIfcLoader(modelID);
    uint32_t start = loader->GetTotalSize();
    std::string ifcName = manager.GetSchemaManager().IfcTypeCodeToType(type);
    std::transform(ifcName.begin(), ifcName.end(), ifcName.begin(), ::toupper);
    loader->Push<uint8_t>(webifc::parsing::IfcTokenType::LABEL);
    loader->Push<uint16_t>((uint16_t)ifcName.size());
    loader->Push((void *)ifcName.data(), ifcName.size());
    bool responseCode = WriteSet(*loader, parameters);
    loader->Push<uint8_t>(webifc::parsing::IfcTokenType::LINE_END);
    if (responseCode) loader->AddHeaderLineTape(type, start);
    return responseCode;
}

void RemoveLine(uint32_t modelID, uint32_t expressID)
{
    if (manager.IsModelOpen(modelID))
        manager.GetIfcLoader(modelID)->RemoveLine(expressID);
}

bool WriteLine(uint32_t modelID, uint32_t expressID, uint32_t type, emscripten::val parameters)
{
    if (!manager.IsModelOpen(modelID))
        return false;
    if (!ValidateArguments(parameters))
        return false;
    auto loader = manager.GetIfcLoader(modelID);
    uint32_t start = loader->GetTotalSize();

    // line ID
    loader->Push<uint8_t>(webifc::parsing::IfcTokenType::REF);
    loader->Push<uint32_t>(expressID);

    // line TYPE
    std::string ifcName = manager.GetSchemaManager().IfcTypeCodeToType(type);
    std::transform(ifcName.begin(), ifcName.end(), ifcName.begin(), ::toupper);
    loader->Push<uint8_t>(webifc::parsing::IfcTokenType::LABEL);
    loader->Push<uint16_t>((uint16_t)ifcName.size());
    loader->Push((void *)ifcName.data(), ifcName.size());
    bool responseCode = WriteSet(*loader, parameters);
    // end line
    loader->Push<uint8_t>(webifc::parsing::IfcTokenType::LINE_END);

    if (responseCode) loader->UpdateLineTape(expressID, type, start);
    return responseCode;
}

emscripten::val ReadValue(const webifc::parsing::IfcLoader &loader, webifc::parsing::IfcTokenType t)
{
    switch (t)
    {
    case webifc::parsing::IfcTokenType::BINARY:
        return emscripten::val(std::string(loader.GetBinaryArgument()));
    case webifc::parsing::IfcTokenType::STRING:
    {
        return emscripten::val(loader.GetDecodedStringArgument());
    }
    case webifc::parsing::IfcTokenType::ENUM:
    {
        std::string_view s = loader.GetStringArgument();
        if (s == "T")
        {
            return emscripten::val(true);
        }
        if (s == "F")
        {
            return emscripten::val(false);
        }
        if (s == "U")
        {
            return emscripten::val::undefined();
        }
        return emscripten::val(std::string(s));
    }
    case webifc::parsing::IfcTokenType::REAL:
    {
        std::string_view s = loader.GetDoubleArgumentAsString();
        return emscripten::val(std::string(s));
    }
    case webifc::parsing::IfcTokenType::INTEGER:
    {
        const int64_t d = loader.GetIntArgument();
        return emscripten::val(static_cast<double>(d));
    }
    case webifc::parsing::IfcTokenType::REF:
    {
        uint32_t ref = loader.GetRefArgument();
        return emscripten::val(ref);
    }
    default:
        // use undefined to signal val parse issue
        return emscripten::val::undefined();
    }
}

emscripten::val GetArgs(const webifc::parsing::IfcLoader &loader, bool inObject = false, bool inList = false)
{
    auto arguments = emscripten::val::array();
    size_t size = 0;
    bool endOfLine = false;
    while (!loader.IsAtEnd() && !endOfLine)
    {
        webifc::parsing::IfcTokenType t = loader.GetTokenType();

        switch (t)
        {
        case webifc::parsing::IfcTokenType::LINE_END:
        {
            endOfLine = true;
            break;
        }
        case webifc::parsing::IfcTokenType::EMPTY:
        {
            arguments.set(size++, emscripten::val::null());
            break;
        }
        case webifc::parsing::IfcTokenType::SET_BEGIN:
        {
            arguments.set(size++, GetArgs(loader, false, true));
            break;
        }
        case webifc::parsing::IfcTokenType::SET_END:
        {
            endOfLine = true;
            break;
        }
        case webifc::parsing::IfcTokenType::LABEL:
        {
            // read label
            auto obj = emscripten::val::object();
            obj.set("type", emscripten::val(static_cast<uint32_t>(webifc::parsing::IfcTokenType::LABEL)));
            loader.StepBack();
            auto s = loader.GetStringArgument();
            auto typeCode = manager.GetSchemaManager().IfcTypeToTypeCode(s);
            obj.set("typecode", emscripten::val(typeCode));
            // read set open
            loader.GetTokenType();
            obj.set("value", GetArgs(loader, true));
            arguments.set(size++, obj);
            break;
        }
        case webifc::parsing::IfcTokenType::BINARY:
        case webifc::parsing::IfcTokenType::STRING:
        case webifc::parsing::IfcTokenType::ENUM:
        case webifc::parsing::IfcTokenType::REAL:
        case webifc::parsing::IfcTokenType::INTEGER:
        case webifc::parsing::IfcTokenType::REF:
        {
            loader.StepBack();
            emscripten::val obj;
            if (inObject)
                obj = ReadValue(loader, t);
            else
            {
                obj = emscripten::val::object();
                obj.set("type", emscripten::val(static_cast<uint32_t>(t)));
                obj.set("value", ReadValue(loader, t));
            }
            arguments.set(size++, obj);
            break;
        }
        default:
            break;
        }
    }
    if (size == 0 && !inList)
        return emscripten::val::null();
    if (size == 1 && inObject)
        return arguments[0];
    return arguments;
}

emscripten::val GetHeaderLine(const webifc::parsing::IfcLoader &loader, uint32_t headerType)
{
    auto lines = loader.GetHeaderLinesWithType(headerType);

    if (lines.size() <= 0)
        return emscripten::val::undefined();
    auto line = lines[0];
    loader.MoveToHeaderLineArgument(line, 0);

    std::string s(manager.GetSchemaManager().IfcTypeCodeToType(headerType));
    auto arguments = GetArgs(loader);
    auto retVal = emscripten::val::object();
    retVal.set("ID", line);
    retVal.set("type", s);
    retVal.set("arguments", arguments);
    return retVal;
}

emscripten::val GetHeaderLine(uint32_t modelID, uint32_t headerType)
{
    if (!manager.IsModelOpen(modelID))
        return emscripten::val::undefined();
    return GetHeaderLine(*manager.GetIfcLoader(modelID), headerType);
}

emscripten::val GetLine(const webifc::parsing::IfcLoader &loader, uint32_t expressID)
{
    if (!loader.IsValidExpressID(expressID))
        return emscripten::val::object();
    uint32_t lineType = loader.GetLineType(expressID);
    if (lineType == 0)
        return emscripten::val::object();

    loader.MoveToArgumentOffset(expressID, 0);

    auto arguments = GetArgs(loader);

    auto retVal = emscripten::val::object();
    retVal.set(emscripten::val("ID"), expressID);
    retVal.set(emscripten::val("type"), lineType);
    retVal.set(emscripten::val("arguments"), arguments);
    return retVal;
}

emscripten::val GetLine(uint32_t modelID, uint32_t expressID)
{
    if (!manager.IsModelOpen(modelID))
        return emscripten::val::object();
    return GetLine(*manager.GetIfcLoader(modelID), expressID);
}

emscripten::val GetLines(uint32_t modelID, emscripten::val expressIDs)
{
    auto result = emscripten::val::array();
    uint32_t size = expressIDs["length"].as<uint32_t>();

    for (size_t x = 0; x < size; x++)
        result.set(x, GetLine(modelID, expressIDs[x].as<uint32_t>()));

    return result;
}

// Loads the text of some lines, which need not be a whole file. Returns false if it is malformed.
bool LoadLines(webifc::parsing::IfcLoader &loader, const std::string &text)
{
    return loader.LoadFile([&text](char *dest, size_t sourceOffset, size_t destSize) -> uint32_t
    {
        if (sourceOffset >= text.size()) return 0;
        return static_cast<uint32_t>(text.copy(dest, destSize, sourceOffset));
    });
}

webifc::parsing::IfcLoader CreateLinesLoader(const std::string &text)
{
    // the tape of a line is about as large as its text: a chunk of this size holds it, and more follow if it does not
    const uint32_t tapeSize = static_cast<uint32_t>(text.size() + text.size() / 4 + 64);
    return webifc::parsing::IfcLoader(tapeSize, 0, 0, manager.GetSchemaManager());
}

// GetLines for lines that are not in a model: text holds the lines with these express IDs.
// Returns undefined if it is malformed.
emscripten::val ParseLines(std::string text, emscripten::val expressIDs)
{
    auto loader = CreateLinesLoader(text);
    if (!LoadLines(loader, text))
        return emscripten::val::undefined();
    auto result = emscripten::val::array();
    const uint32_t size = expressIDs["length"].as<uint32_t>();
    for (uint32_t x = 0; x < size; x++)
        result.set(x, GetLine(loader, expressIDs[x].as<uint32_t>()));
    return result;
}

// The text of a list of arguments, with its parentheses, or nothing if it cannot be written
std::optional<std::string> FormatArguments(emscripten::val arguments)
{
    if (!ValidateArguments(arguments))
        return std::nullopt;
    // as a line that only has the arguments
    webifc::parsing::IfcLoader loader(1 << 16, 0, 0, manager.GetSchemaManager());
    const bool written = WriteSet(loader, arguments);
    loader.Push<uint8_t>(webifc::parsing::IfcTokenType::LINE_END);
    if (!written)
        return std::nullopt;
    loader.UpdateLineTape(1, webifc::schema::FILE_NAME, 0);
    std::string text = loader.GetLineAsText(1);
    text.pop_back();
    return text;
}

// The text of a line with the changes of an edit, or nothing if they cannot be made. See LineEdit in line-resolver.ts.
std::optional<std::string> EditLine(const webifc::parsing::IfcLoader &loader, const emscripten::val &edit)
{
    const uint32_t expressID = edit["expressID"].as<uint32_t>();
    if (!loader.IsValidExpressID(expressID))
        return std::nullopt;

    const auto arguments = edit["arguments"];
    std::map<uint32_t, std::string> replacements;
    if (!arguments.isUndefined())
    {
        const uint32_t count = loader.GetNoLineArguments(expressID);
        const uint32_t size = arguments["length"].as<uint32_t>();
        for (uint32_t i = 0; i < size; i++)
        {
            const uint32_t position = arguments[i]["position"].as<uint32_t>();
            auto value = emscripten::val::array();
            value.set(0, arguments[i]["value"]);
            const auto text = FormatArguments(value);
            if (position >= count || !text)
                return std::nullopt;
            replacements[position] = text->substr(1, text->size() - 2);
        }
    }

    std::string line = loader.GetLineAsText(expressID, replacements);
    if (!edit["newType"].isUndefined())
    {
        std::string name = manager.GetSchemaManager().IfcTypeCodeToType(edit["newType"].as<uint32_t>());
        if (name == manager.GetSchemaManager().IfcTypeCodeToType(0))
            return std::nullopt;
        std::transform(name.begin(), name.end(), name.begin(), ::toupper);
        const size_t start = line.find('=') + 1;
        line.replace(start, line.find('(') - start, name);
    }
    if (!edit["newExpressID"].isUndefined())
        line.replace(0, line.find('='), "#" + std::to_string(edit["newExpressID"].as<uint32_t>()));
    return line;
}

// Writes lines that are not in a model, with changes: text holds the lines that are edited.
// Returns the bytes of each line, with undefined where an edit cannot be made, or undefined if the text is malformed.
emscripten::val EditLines(std::string text, emscripten::val edits)
{
    auto loader = CreateLinesLoader(text);
    if (!LoadLines(loader, text))
        return emscripten::val::undefined();
    auto result = emscripten::val::array();
    const uint32_t size = edits["length"].as<uint32_t>();
    for (uint32_t i = 0; i < size; i++)
    {
        const auto line = EditLine(loader, edits[i]);
        // a copy, as bytes: the encoding of the source is not known
        result.set(i, line ? emscripten::val(emscripten::typed_memory_view(line->size(), reinterpret_cast<const uint8_t *>(line->data()))).call<emscripten::val>("slice")
                           : emscripten::val::undefined());
    }
    return result;
}

// Finds the references in an argument of lines that are not in a model: text holds the lines with these express IDs.
// Returns pairs of the express ID of a line and the one it refers to, or undefined if the text is malformed.
emscripten::val ParseReferences(std::string text, emscripten::val expressIDs, uint32_t position)
{
    auto loader = CreateLinesLoader(text);
    if (!LoadLines(loader, text))
        return emscripten::val::undefined();
    std::vector<uint32_t> references;
    for (uint32_t expressID : emscripten::convertJSArrayToNumberVector<uint32_t>(expressIDs))
    {
        ForEachReference(loader, expressID, position, [&](uint32_t ref)
        {
            references.push_back(expressID);
            references.push_back(ref);
            return true;
        });
    }
    // a copy, as the view does not outlive the vector
    return emscripten::val(emscripten::typed_memory_view(references.size(), references.data())).call<emscripten::val>("slice");
}

// GetHeaderLine for header lines that are not in a model: text holds all of them.
emscripten::val ParseHeaderLine(std::string text, uint32_t headerType)
{
    auto loader = CreateLinesLoader(text);
    if (!LoadLines(loader, text))
        return emscripten::val::undefined();
    return GetHeaderLine(loader, headerType);
}

uint32_t GetLineType(uint32_t modelID, uint32_t expressID)
{
    return manager.IsModelOpen(modelID) ? manager.GetIfcLoader(modelID)->GetLineType(expressID) : 0;
}

std::string GetVersion()
{
    return std::string(WEB_IFC_VERSION_NUMBER);
}

std::string GenerateGuid(uint32_t modelID)
{
    if (!manager.IsModelOpen(modelID))
        return "";
    auto loader = manager.GetIfcLoader(modelID);
    return loader->GenerateUUID();
}

uint32_t GetMaxExpressID(uint32_t modelID)
{
    return manager.IsModelOpen(modelID) ? manager.GetIfcLoader(modelID)->GetMaxExpressId() : 0;
}

bool IsModelOpen(uint32_t modelID)
{
    return manager.IsModelOpen(modelID);
}

void SetLogLevel(uint8_t levelArg)
{
    manager.SetLogLevel(levelArg);
}

std::string EncodeText(std::string text)
{
    const std::string_view strView{text};
    std::ostringstream output;
    webifc::parsing::p21encode(strView, output);
    return output.str();
}

std::string DecodeText(std::string text)
{
    std::string_view strView{text};
    return webifc::parsing::p21decode(strView);
}

void ResetCache(uint32_t modelID)
{
    if (manager.IsModelOpen(modelID))
        manager.GetGeometryProcessor(modelID)->Clear();
}

bimGeometry::AABB CreateAABB()
{
    return bimGeometry::AABB();
}

bimGeometry::Extrusion CreateExtrusion()
{
    return bimGeometry::Extrusion();
}

bimGeometry::Sweep CreateSweep()
{
    return bimGeometry::Sweep();
}

bimGeometry::CircularSweep CreateCircularSweep()
{
    return bimGeometry::CircularSweep();
}

bimGeometry::Revolve CreateRevolution()
{
    return bimGeometry::Revolve();
}

bimGeometry::CylindricalRevolution CreateCylindricalRevolution()
{
    return bimGeometry::CylindricalRevolution();
}

bimGeometry::Parabola CreateParabola()
{
    return bimGeometry::Parabola();
}

bimGeometry::Clothoid CreateClothoid()
{
    return bimGeometry::Clothoid();
}

bimGeometry::Arc CreateArc()
{
    return bimGeometry::Arc();
}

bimGeometry::Alignment CreateAlignment()
{
    return bimGeometry::Alignment();
}

bimGeometry::Boolean CreateBoolean()
{
    return bimGeometry::Boolean();
}

bimGeometry::Profile CreateProfile()
{
    return bimGeometry::Profile();
}

// Section of one mesh by a plane (see section.h). positions: x, y, z per vertex (any array of numbers);
// indices: 3 per triangle; plane: [px, py, pz, nx, ny, nz]. Returns arrays owned by JS.
emscripten::val SectionMesh(emscripten::val positions, emscripten::val indices, emscripten::val plane, double weld, double closeGap)
{
    const std::vector<double> pos = emscripten::convertJSArrayToNumberVector<double>(positions);
    const std::vector<uint32_t> idx = emscripten::convertJSArrayToNumberVector<uint32_t>(indices);
    const std::vector<double> pl = emscripten::convertJSArrayToNumberVector<double>(plane);
    emscripten::val o = emscripten::val::object();
    if (pl.size() < 6)
        return o;
    const webifc::geometry::SectionResult r = webifc::geometry::SectionMesh(pos, idx, glm::dvec3(pl[0], pl[1], pl[2]), glm::dvec3(pl[3], pl[4], pl[5]), weld, closeGap);
    static const emscripten::val Float64Array = emscripten::val::global("Float64Array");
    static const emscripten::val Uint32Array = emscripten::val::global("Uint32Array");
    o.set("capPositions", Float64Array.new_(emscripten::typed_memory_view(r.capPositions.size(), r.capPositions.data())));
    o.set("capIndices", Uint32Array.new_(emscripten::typed_memory_view(r.capIndices.size(), r.capIndices.data())));
    o.set("lines", Float64Array.new_(emscripten::typed_memory_view(r.lines.size(), r.lines.data())));
    o.set("closedLoops", r.closedLoops);
    o.set("closedByGap", r.closedByGap);
    o.set("openChains", r.openChains);
    o.set("earcutFailures", r.earcutFailures);
    return o;
}

EMSCRIPTEN_BINDINGS(my_module)
{

    emscripten::class_<webifc::geometry::IfcGeometry>("IfcGeometry")
        .constructor<>()
        .function("GetVertexData", &webifc::geometry::IfcGeometry::GetVertexData)
        .function("GetVertexDataSize", &webifc::geometry::IfcGeometry::GetVertexDataSize)
        .function("GetIndexData", &webifc::geometry::IfcGeometry::GetIndexData)
        .function("GetIndexDataSize", &webifc::geometry::IfcGeometry::GetIndexDataSize)
        .function("GetSweptDiskSolid", &webifc::geometry::IfcGeometry::GetSweptDiskSolid);

    emscripten::value_object<glm::dvec4>("dvec4")
        .field("x", &glm::dvec4::x)
        .field("y", &glm::dvec4::y)
        .field("z", &glm::dvec4::z)
        .field("w", &glm::dvec4::w);

    emscripten::value_object<webifc::manager::LoaderSettings>("LoaderSettings")
        .field("COORDINATE_TO_ORIGIN", &webifc::manager::LoaderSettings::COORDINATE_TO_ORIGIN)
        .field("CIRCLE_SEGMENTS", &webifc::manager::LoaderSettings::CIRCLE_SEGMENTS)
        .field("TAPE_SIZE", &webifc::manager::LoaderSettings::TAPE_SIZE)
        .field("MEMORY_LIMIT", &webifc::manager::LoaderSettings::MEMORY_LIMIT)
        .field("LINEWRITER_BUFFER", &webifc::manager::LoaderSettings::LINEWRITER_BUFFER)
        .field("TOLERANCE_PLANE_INTERSECTION", &webifc::manager::LoaderSettings::TOLERANCE_PLANE_INTERSECTION)
        .field("TOLERANCE_PLANE_DEVIATION", &webifc::manager::LoaderSettings::TOLERANCE_PLANE_DEVIATION)
        .field("TOLERANCE_BACK_DEVIATION_DISTANCE", &webifc::manager::LoaderSettings::TOLERANCE_BACK_DEVIATION_DISTANCE)
        .field("TOLERANCE_INSIDE_OUTSIDE_PERIMETER", &webifc::manager::LoaderSettings::TOLERANCE_INSIDE_OUTSIDE_PERIMETER)
        .field("TOLERANCE_SCALAR_EQUALITY", &webifc::manager::LoaderSettings::TOLERANCE_SCALAR_EQUALITY)
        .field("PLANE_REFIT_ITERATIONS", &webifc::manager::LoaderSettings::PLANE_REFIT_ITERATIONS)
        .field("BOOLEAN_UNION_THRESHOLD", &webifc::manager::LoaderSettings::BOOLEAN_UNION_THRESHOLD)
        .field("EXPORT_POLYLINES", &webifc::manager::LoaderSettings::EXPORT_POLYLINES);

    emscripten::value_array<std::array<double, 16>>("array_double_16")
        .element(emscripten::index<0>())
        .element(emscripten::index<1>())
        .element(emscripten::index<2>())
        .element(emscripten::index<3>())
        .element(emscripten::index<4>())
        .element(emscripten::index<5>())
        .element(emscripten::index<6>())
        .element(emscripten::index<7>())
        .element(emscripten::index<8>())
        .element(emscripten::index<9>())
        .element(emscripten::index<10>())
        .element(emscripten::index<11>())
        .element(emscripten::index<12>())
        .element(emscripten::index<13>())
        .element(emscripten::index<14>())
        .element(emscripten::index<15>());

    emscripten::value_object<webifc::geometry::IfcPlacedGeometry>("IfcPlacedGeometry")
        .field("color", &webifc::geometry::IfcPlacedGeometry::color)
        .field("hasColor", &webifc::geometry::IfcPlacedGeometry::hasColor)
        .field("geomType", &webifc::geometry::IfcPlacedGeometry::geomType)
        .field("flatTransformation", &webifc::geometry::IfcPlacedGeometry::flatTransformation)
        .field("geometryExpressID", &webifc::geometry::IfcPlacedGeometry::geometryExpressID);

    emscripten::register_vector<std::string>("stringVector");

    emscripten::register_vector<webifc::geometry::IfcPlacedGeometry>("IfcPlacedGeometryVector");

    emscripten::value_object<webifc::geometry::IfcFlatMesh>("IfcFlatMesh")
        .field("geometries", &webifc::geometry::IfcFlatMesh::geometries)
        .field("expressID", &webifc::geometry::IfcFlatMesh::expressID);

    emscripten::register_vector<webifc::geometry::IfcFlatMesh>("IfcFlatMeshVector");
    emscripten::register_vector<uint32_t>("UintVector");

    emscripten::value_object<webifc::geometry::SweptDiskSolid>("SweptDiskSolid")
        .field("profiles", &webifc::geometry::SweptDiskSolid::profiles)
        .field("axis", &webifc::geometry::SweptDiskSolid::axis)
        .field("profileRadius", &webifc::geometry::SweptDiskSolid::profileRadius);

    emscripten::register_vector<webifc::geometry::IfcCrossSections>("IfcCrossSectionsVector");

    emscripten::value_object<webifc::geometry::IfcCrossSections>("IfcCrossSections")
        .field("curves", &webifc::geometry::IfcCrossSections::curves)
        .field("expressID", &webifc::geometry::IfcCrossSections::expressID);

    emscripten::register_vector<webifc::geometry::IfcAlignment>("IfcAlignmentVector");

    emscripten::value_object<webifc::geometry::IfcAlignment>("IfcAlignment")
        .field("Horizontal", &webifc::geometry::IfcAlignment::Horizontal)
        .field("Vertical", &webifc::geometry::IfcAlignment::Vertical)
        .field("Absolute", &webifc::geometry::IfcAlignment::Absolute)
        .field("PlacementExpressId", &webifc::geometry::IfcAlignment::PlacementExpressId);

    emscripten::value_object<glm::dvec3>("glmDvec3")
        .field("x", &glm::dvec3::x)
        .field("y", &glm::dvec3::y)
        .field("z", &glm::dvec3::z);

    emscripten::value_object<webifc::geometry::IfcAlignmentSegment>("IfcAlignmentSegment")
        .field("curves", &webifc::geometry::IfcAlignmentSegment::curves);

    emscripten::register_vector<webifc::geometry::IfcCurve>("IfcCurveVector");

    emscripten::register_vector<webifc::geometry::IfcProfile>("IfcProfileVector");

    emscripten::value_object<webifc::geometry::IfcCurve>("IfcCurve")
        .field("points", &webifc::geometry::IfcCurve::points)
        .field("userData", &webifc::geometry::IfcCurve::userData)
        .field("arcSegments", &webifc::geometry::IfcCurve::arcSegments);

    emscripten::value_object<webifc::geometry::IfcProfile>("IfcProfile")
        .field("curve", &webifc::geometry::IfcProfile::curve)
        .field("holes", &webifc::geometry::IfcProfile::holes)
        .field("profiles", &webifc::geometry::IfcProfile::profiles)
        .field("isConvex", &webifc::geometry::IfcProfile::isConvex)
        .field("isComposite", &webifc::geometry::IfcProfile::isComposite);

    emscripten::register_vector<glm::vec<2, glm::f64>>("vector2doubleVector");

    emscripten::value_object<glm::vec<2, glm::f64>>("vector2double")
        .field("x", &glm::vec<2, glm::f64>::x)
        .field("y", &glm::vec<2, glm::f64>::y);

    emscripten::register_vector<glm::vec<3, double>>("vector3double");

    emscripten::register_vector<double>("DoubleVector");

    // bimGeometry

    emscripten::value_object<bimGeometry::Buffers>("Buffers")
        .field("fvertexData", &bimGeometry::Buffers::fvertexData)
        .field("indexData", &bimGeometry::Buffers::indexData);

    emscripten::register_vector<float>("vector<float>");

    emscripten::class_<bimGeometry::AABB>("AABB")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::AABB::GetBuffers)
        .function("SetValues", &bimGeometry::AABB::SetValues);

    emscripten::class_<bimGeometry::Extrusion>("Extrusion")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Extrusion::GetBuffers)
        .function("SetValues", &bimGeometry::Extrusion::SetValues)
        .function("SetHoles", &bimGeometry::Extrusion::SetHoles)
        .function("ClearHoles", &bimGeometry::Extrusion::ClearHoles);

    emscripten::class_<bimGeometry::Sweep>("Sweep")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Sweep::GetBuffers)
        .function("SetValues", &bimGeometry::Sweep::SetValues);

    emscripten::class_<bimGeometry::CircularSweep>("CircularSweep")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::CircularSweep::GetBuffers)
        .function("SetValues", &bimGeometry::CircularSweep::SetValues);

    emscripten::class_<bimGeometry::Revolve>("Revolution")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Revolve::GetBuffers)
        .function("SetValues", &bimGeometry::Revolve::SetValues);

    emscripten::class_<bimGeometry::CylindricalRevolution>("CylindricalRevolution")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::CylindricalRevolution::GetBuffers)
        .function("SetValues", &bimGeometry::CylindricalRevolution::SetValues);

    emscripten::class_<bimGeometry::Parabola>("Parabola")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Parabola::GetBuffers)
        .function("SetValues", &bimGeometry::Parabola::SetValues);

    emscripten::class_<bimGeometry::Clothoid>("Clothoid")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Clothoid::GetBuffers)
        .function("SetValues", &bimGeometry::Clothoid::SetValues);

    emscripten::class_<bimGeometry::Arc>("Arc")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Arc::GetBuffers)
        .function("SetValues", &bimGeometry::Arc::SetValues);

    emscripten::class_<bimGeometry::Alignment>("Alignment")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Alignment::GetBuffers)
        .function("SetValues", &bimGeometry::Alignment::SetValues);

    emscripten::class_<bimGeometry::Boolean>("BooleanOperator")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Boolean::GetBuffers)
        .function("SetValues", &bimGeometry::Boolean::SetValues)
        .function("SetSecond", &bimGeometry::Boolean::SetSecond)
        .function("clear", &bimGeometry::Boolean::clear);

    emscripten::class_<bimGeometry::Profile>("Profile")
        .constructor<>()
        .function("GetBuffers", &bimGeometry::Profile::GetBuffers)
        .function("SetValues", &bimGeometry::Profile::SetValues);

    emscripten::function("CreateAABB", &CreateAABB);
    emscripten::function("CreateExtrusion", &CreateExtrusion);
    emscripten::function("CreateSweep", &CreateSweep);
    emscripten::function("CreateCircularSweep", &CreateCircularSweep);
    emscripten::function("CreateRevolution", &CreateRevolution);
    emscripten::function("CreateCylindricalRevolution", &CreateCylindricalRevolution);
    emscripten::function("CreateParabola", &CreateParabola);
    emscripten::function("CreateClothoid", &CreateClothoid);
    emscripten::function("CreateArc", &CreateArc);
    emscripten::function("CreateAlignment", &CreateAlignment);
    emscripten::function("CreateBoolean", &CreateBoolean);
    emscripten::function("CreateProfile", &CreateProfile);
    emscripten::function("LoadAllGeometry", &LoadAllGeometry);
    emscripten::function("GetAllCrossSections", &GetAllCrossSections);
    emscripten::function("GetAllAlignments", &GetAllAlignments);
    emscripten::function("OpenModel", &OpenModel);
    emscripten::function("ScanLines", &ScanLines);
    emscripten::function("CreateModel", &CreateModel);
    emscripten::function("GetMaxExpressID", &GetMaxExpressID);
    emscripten::function("CloseModel", &CloseModel);
    emscripten::function("GetModelSize", &GetModelSize);
    emscripten::function("IsModelOpen", &IsModelOpen);
    emscripten::function("GetGeometry", &GetGeometry);
    emscripten::function("ResetCache", &ResetCache);
    emscripten::function("GetFlatMesh", &GetFlatMesh);
    emscripten::function("GetCoordinationMatrix", &GetCoordinationMatrix);
    emscripten::function("GetWorldTransformMatrix", &GetWorldTransformMatrix);
    emscripten::function("StreamMeshes", &StreamMeshesWithExpressID);
    emscripten::function("StreamAllMeshes", &StreamAllMeshes);
#ifdef BREP_ENGINE
    emscripten::function("StreamBrepMeshes", &StreamBrepMeshesWithExpressID);
    emscripten::function("StreamAllBrepMeshes", &StreamAllBrepMeshes);
    emscripten::function("SetBrepBooleansOnly", &SetBrepBooleansOnly);
#endif
    emscripten::function("GetSweptDiskAxes", &GetSweptDiskAxes);
    emscripten::function("StreamAllMeshesWithTypes", &StreamAllMeshesWithTypesVal);
    emscripten::function("GetLine", emscripten::select_overload<emscripten::val(uint32_t, uint32_t)>(&GetLine));
    emscripten::function("GetLines", &GetLines);
    emscripten::function("ParseLines", &ParseLines);
    emscripten::function("ParseHeaderLine", &ParseHeaderLine);
    emscripten::function("ParseReferences", &ParseReferences);
    emscripten::function("EditLines", &EditLines);
    emscripten::function("GetLineType", &GetLineType);
    emscripten::function("GetHeaderLine", emscripten::select_overload<emscripten::val(uint32_t, uint32_t)>(&GetHeaderLine));
    emscripten::function("WriteLine", &WriteLine);
    emscripten::function("RemoveLine", &RemoveLine);
    emscripten::function("WriteHeaderLine", &WriteHeaderLine);
    emscripten::function("SaveModel", &SaveModel);
    emscripten::function("ValidateExpressID", &ValidateExpressID);
    emscripten::function("GetNextExpressID", &GetNextExpressID);
    emscripten::function("GetLineIDsWithType", &GetLineIDsWithType);
    emscripten::function("GetInversePropertyForItem", &GetInversePropertyForItem);
    emscripten::function("GetAllLines", &GetAllLines);
    emscripten::function("SetGeometryTransformation", &SetGeometryTransformation);
    emscripten::function("SetLogLevel", &SetLogLevel);
    emscripten::function("GetNameFromTypeCode", &GetNameFromTypeCode);
    emscripten::function("GetTypeCodeFromName", &GetTypeCodeFromName);
    emscripten::function("IsIfcElement", &IsIfcElement);
    emscripten::function("GetVersion", &GetVersion);
    emscripten::function("CloseAllModels", &CloseAllModels);
    emscripten::function("DecodeText", &DecodeText);
    emscripten::function("EncodeText", &EncodeText);
    emscripten::function("GenerateGuid", &GenerateGuid);
    emscripten::function("SectionMesh", &SectionMesh);
}
