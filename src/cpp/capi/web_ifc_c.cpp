/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// web-ifc C API: a thin layer over ModelManager, following the wasm binding (src/cpp/wasm/web-ifc-wasm.cpp)
// so that both give the same results. No C++ exception crosses this boundary.

#include "web_ifc_c.h"

#include <cstring>
#include <new>
#include <vector>
#include "../web-ifc/modelmanager/ModelManager.h"
#include "../web-ifc/geometry/IfcGeometryProcessor.h"
#include "../web-ifc/parsing/IfcLoader.h"
#include "../web-ifc/schema/IfcSchemaManager.h"

struct wifc_api
{
    webifc::manager::ModelManager manager{false};
};

namespace
{
    template <typename F> wifc_status Guard(F &&f)
    {
        try
        {
            return f();
        }
        catch (const std::bad_alloc &)
        {
            return WIFC_ERROR_OUT_OF_MEMORY;
        }
        catch (...)
        {
            return WIFC_ERROR_INTERNAL;
        }
    }
}

extern "C" {

uint32_t wifc_abi_version(void)
{
    return WIFC_ABI_VERSION;
}

void wifc_settings_default(wifc_settings *settings)
{
    if (settings == nullptr) return;
    const webifc::manager::LoaderSettings defaults;
    settings->struct_size = sizeof(wifc_settings);
    settings->coordinate_to_origin = defaults.COORDINATE_TO_ORIGIN ? 1 : 0;
    settings->circle_segments = defaults.CIRCLE_SEGMENTS;
}

wifc_status wifc_api_create(wifc_api **out_api)
{
    if (out_api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard([&] {
        *out_api = new wifc_api();
        return WIFC_OK;
    });
}

wifc_status wifc_api_destroy(wifc_api *api)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard([&] {
        api->manager.CloseAllModels();
        delete api;
        return WIFC_OK;
    });
}

wifc_status wifc_model_open_buffer(wifc_api *api, const uint8_t *data, size_t size, const wifc_settings *settings, uint32_t *out_model_id)
{
    if (api == nullptr || out_model_id == nullptr || (data == nullptr && size > 0)) return WIFC_ERROR_INVALID_ARGUMENT;
    // Fields are read only if the caller's struct is large enough to hold them.
    if (settings != nullptr && settings->struct_size < offsetof(wifc_settings, coordinate_to_origin)) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard([&] {
        webifc::manager::LoaderSettings loaderSettings;
        if (settings != nullptr)
        {
            if (settings->struct_size >= offsetof(wifc_settings, coordinate_to_origin) + sizeof(int32_t))
                loaderSettings.COORDINATE_TO_ORIGIN = settings->coordinate_to_origin != 0;
            if (settings->struct_size >= offsetof(wifc_settings, circle_segments) + sizeof(uint32_t))
            {
                if (settings->circle_segments < 3 || settings->circle_segments > 0xFFFF) return WIFC_ERROR_INVALID_ARGUMENT;
                loaderSettings.CIRCLE_SEGMENTS = static_cast<uint16_t>(settings->circle_segments);
            }
        }
        const uint32_t modelID = api->manager.CreateModel(loaderSettings);
        const auto source = [data, size](char *dest, size_t sourceOffset, size_t destSize) -> uint32_t {
            if (sourceOffset >= size) return 0;
            const size_t n = std::min(destSize, size - sourceOffset);
            std::memcpy(dest, data + sourceOffset, n);
            return static_cast<uint32_t>(n);
        };
        // As the JS API, a file without a FILE_SCHEMA header is not an IFC model.
        auto *loader = api->manager.GetIfcLoader(modelID);
        if (!loader->LoadFile(source) || loader->GetHeaderLinesWithType(webifc::schema::FILE_SCHEMA).empty())
        {
            api->manager.CloseModel(modelID);
            return WIFC_ERROR_PARSE;
        }
        *out_model_id = modelID;
        return WIFC_OK;
    });
}

wifc_status wifc_model_close(wifc_api *api, uint32_t model_id)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    if (!api->manager.IsModelOpen(model_id)) return WIFC_ERROR_INVALID_MODEL;
    return Guard([&] {
        api->manager.CloseModel(model_id);
        return WIFC_OK;
    });
}

wifc_status wifc_model_line_count(wifc_api *api, uint32_t model_id, uint32_t *out_count)
{
    if (api == nullptr || out_count == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    if (!api->manager.IsModelOpen(model_id)) return WIFC_ERROR_INVALID_MODEL;
    return Guard([&] {
        *out_count = static_cast<uint32_t>(api->manager.GetIfcLoader(model_id)->GetAllLines().size());
        return WIFC_OK;
    });
}

wifc_status wifc_model_line_type(wifc_api *api, uint32_t model_id, uint32_t express_id, uint32_t *out_type)
{
    if (api == nullptr || out_type == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    if (!api->manager.IsModelOpen(model_id)) return WIFC_ERROR_INVALID_MODEL;
    return Guard([&] {
        auto *loader = api->manager.GetIfcLoader(model_id);
        *out_type = loader->IsValidExpressID(express_id) ? loader->GetLineType(express_id) : 0;
        return WIFC_OK;
    });
}

wifc_status wifc_model_stream_meshes(wifc_api *api, uint32_t model_id, wifc_mesh_callback callback, void *user_data)
{
    if (api == nullptr || callback == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    if (!api->manager.IsModelOpen(model_id)) return WIFC_ERROR_INVALID_MODEL;
    return Guard([&] {
        auto *loader = api->manager.GetIfcLoader(model_id);
        auto *processor = api->manager.GetGeometryProcessor(model_id);
        std::vector<wifc_placed_geometry> placed;
        for (const uint32_t type : api->manager.GetSchemaManager().GetIfcElementList())
        {
            if (type == webifc::schema::IFCOPENINGELEMENT || type == webifc::schema::IFCSPACE || type == webifc::schema::IFCOPENINGSTANDARDCASE)
                continue;
            for (const uint32_t id : loader->GetExpressIDsWithType(type))
            {
                webifc::geometry::IfcFlatMesh mesh = processor->GetFlatMesh(id, true);
                placed.clear();
                for (auto &geom : mesh.geometries)
                {
                    auto &flat = processor->GetGeometry(geom.geometryExpressID);
                    flat.GetVertexData();
                    wifc_placed_geometry p{};
                    p.geometry_express_id = geom.geometryExpressID;
                    for (int k = 0; k < 4; k++) p.color[k] = geom.color[k];
                    for (int k = 0; k < 16; k++) p.transform[k] = geom.flatTransformation[k];
                    p.vertices = flat.fvertexData.empty() ? nullptr : flat.fvertexData.data();
                    p.vertex_count = flat.fvertexData.size() / 6;
                    p.indices = flat.indexData.empty() ? nullptr : flat.indexData.data();
                    p.index_count = flat.indexData.size();
                    placed.push_back(p);
                }
                int stop = 0;
                if (!placed.empty()) stop = callback(id, placed.data(), placed.size(), user_data);
                // geometry is alive for the callback only, as in the wasm binding
                processor->Clear(true);
                if (stop != 0) return WIFC_ERROR_ABORTED;
            }
        }
        return WIFC_OK;
    });
}

} // extern "C"
