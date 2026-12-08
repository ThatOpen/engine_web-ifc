/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

// web-ifc C API: a thin layer over ModelManager, following the wasm binding (src/cpp/wasm/web-ifc-wasm.cpp)
// so that both give the same results. No C++ exception crosses this boundary.

#include "web_ifc_c.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <new>
#include <string>
#include <vector>
#include "../web-ifc/modelmanager/ModelManager.h"
#include "../web-ifc/geometry/IfcGeometryProcessor.h"
#include "../web-ifc/parsing/IfcLoader.h"
#include "../web-ifc/schema/IfcSchemaManager.h"
#include "../web-ifc/parsing/StepBinary.h"
#include <cctype>
#include <limits>
#include <sstream>

namespace webifc::parsing
{
    void p21encode(std::string_view input, std::ostringstream &output);
}

struct wifc_api
{
    webifc::manager::ModelManager manager{false};
    std::string lastError;
};

struct wifc_line
{
    uint32_t expressID = 0;
    uint32_t type = 0;
    std::vector<wifc_value> values;   // top-level arguments first, then children, each set of children contiguous
    size_t argumentCount = 0;
    std::deque<std::string> strings;  // stable storage for the texts
};

namespace
{
    // Runs f with api->lastError cleared, and turns exceptions into status codes with a message.
    template <typename F> wifc_status Guard(wifc_api *api, F &&f)
    {
        api->lastError.clear();
        try
        {
            return f();
        }
        catch (const std::bad_alloc &)
        {
            api->lastError = "out of memory";
            return WIFC_ERROR_OUT_OF_MEMORY;
        }
        catch (const std::exception &e)
        {
            api->lastError = std::string("internal error: ") + e.what();
            return WIFC_ERROR_INTERNAL;
        }
        catch (...)
        {
            api->lastError = "internal error";
            return WIFC_ERROR_INTERNAL;
        }
    }

    wifc_status Fail(wifc_api *api, wifc_status status, const std::string &message)
    {
        api->lastError = message;
        return status;
    }

    wifc_status CheckModel(wifc_api *api, uint32_t model_id)
    {
        if (!api->manager.IsModelOpen(model_id))
            return Fail(api, WIFC_ERROR_INVALID_MODEL, "model " + std::to_string(model_id) + " is not open");
        return WIFC_OK;
    }

    // Intermediate tree of a line's arguments, read from the token tape like GetArgs in the wasm binding.
    struct Node
    {
        wifc_value_kind kind = WIFC_VALUE_EMPTY;
        uint32_t ref = 0;
        uint32_t typeCode = 0;
        int64_t integer = 0;
        double real = 0;
        bool hasText = false;
        std::string text;
        std::vector<Node> children;
    };

    std::vector<Node> ReadArgs(const webifc::parsing::IfcLoader &loader, const webifc::schema::IfcSchemaManager &schema)
    {
        using webifc::parsing::IfcTokenType;
        std::vector<Node> args;
        while (!loader.IsAtEnd())
        {
            const IfcTokenType t = loader.GetTokenType();
            if (t == IfcTokenType::LINE_END || t == IfcTokenType::SET_END) break;
            Node n;
            switch (t)
            {
            case IfcTokenType::EMPTY:
                n.kind = WIFC_VALUE_EMPTY;
                break;
            case IfcTokenType::UNKNOWN: // the tokenizer stores '*' this way
                n.kind = WIFC_VALUE_DERIVED;
                break;
            case IfcTokenType::SET_BEGIN:
                n.kind = WIFC_VALUE_SET;
                n.children = ReadArgs(loader, schema);
                break;
            case IfcTokenType::LABEL:
                loader.StepBack();
                n.kind = WIFC_VALUE_TYPED;
                n.typeCode = schema.IfcTypeToTypeCode(loader.GetStringArgument());
                loader.GetTokenType(); // the opening parenthesis
                n.children = ReadArgs(loader, schema);
                break;
            case IfcTokenType::STRING:
                loader.StepBack();
                n.kind = WIFC_VALUE_STRING;
                n.hasText = true;
                n.text = loader.GetDecodedStringArgument();
                break;
            case IfcTokenType::ENUM:
                loader.StepBack();
                n.kind = WIFC_VALUE_ENUM;
                n.hasText = true;
                n.text = std::string(loader.GetStringArgument());
                break;
            case IfcTokenType::REAL:
                loader.StepBack();
                n.kind = WIFC_VALUE_REAL;
                n.hasText = true;
                n.text = std::string(loader.GetDoubleArgumentAsString());
                n.real = std::strtod(n.text.c_str(), nullptr);
                break;
            case IfcTokenType::INTEGER:
                loader.StepBack();
                n.kind = WIFC_VALUE_INTEGER;
                n.integer = loader.GetIntArgument();
                break;
            case IfcTokenType::REF:
                loader.StepBack();
                n.kind = WIFC_VALUE_REF;
                n.ref = loader.GetRefArgument();
                break;
            case IfcTokenType::BINARY:
                loader.StepBack();
                n.kind = WIFC_VALUE_BINARY;
                n.hasText = true;
                n.text = std::string(loader.GetBinaryArgument());
                break;
            default:
                continue;
            }
            args.push_back(std::move(n));
        }
        return args;
    }

    size_t CountNodes(const std::vector<Node> &nodes)
    {
        size_t count = nodes.size();
        for (const auto &n : nodes) count += CountNodes(n.children);
        return count;
    }

    // Lays out `nodes` at values[at..] and their descendants from `next` on, keeping every set of children contiguous.
    void Flatten(wifc_line &line, const std::vector<Node> &nodes, size_t at, size_t &next)
    {
        for (size_t i = 0; i < nodes.size(); i++)
        {
            const Node &n = nodes[i];
            wifc_value &v = line.values[at + i];
            v = wifc_value{};
            v.kind = n.kind;
            v.ref = n.ref;
            v.type_code = n.typeCode;
            v.integer = n.integer;
            v.real = n.real;
            if (n.hasText)
            {
                line.strings.push_back(n.text);
                v.text = line.strings.back().c_str();
                v.text_length = line.strings.back().size();
            }
            if (n.kind == WIFC_VALUE_SET || n.kind == WIFC_VALUE_TYPED)
            {
                const size_t first = next;
                next += n.children.size();
                v.child_count = n.children.size();
                v.children = v.child_count ? &line.values[first] : nullptr;
                Flatten(line, n.children, first, next);
            }
        }
    }

    wifc_line *MakeLine(uint32_t expressID, uint32_t type, const std::vector<Node> &args)
    {
        auto *line = new wifc_line();
        line->expressID = expressID;
        line->type = type;
        line->argumentCount = args.size();
        line->values.resize(CountNodes(args)); // sized once, so pointers into it stay valid
        size_t next = args.size();
        Flatten(*line, args, 0, next);
        return line;
    }

    wifc_status StreamIds(wifc_api *api, uint32_t model_id, const std::vector<uint32_t> &ids, wifc_mesh_callback callback, void *user_data)
    {
        auto *processor = api->manager.GetGeometryProcessor(model_id);
        std::vector<wifc_placed_geometry> placed;
        for (const uint32_t id : ids)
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
            if (stop != 0) return Fail(api, WIFC_ERROR_ABORTED, "stopped by the callback at product #" + std::to_string(id));
        }
        return WIFC_OK;
    }

    // True if the caller's settings struct is large enough to contain `field`.
    template <typename T> bool Has(const wifc_settings *s, const T *field)
    {
        const size_t end = static_cast<size_t>(reinterpret_cast<const char *>(field) - reinterpret_cast<const char *>(s)) + sizeof(T);
        return s->struct_size >= end;
    }

    wifc_status OpenSource(wifc_api *api, const std::function<uint32_t(char *, size_t, size_t)> &source, const wifc_settings *settings, uint32_t *out_model_id)
    {
        // (the caller runs this inside Guard)
        {
            if (out_model_id == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_model_id is required");
            webifc::manager::LoaderSettings ls;
            if (settings != nullptr)
            {
                if (settings->struct_size < sizeof(uint32_t)) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "settings->struct_size is too small");
                // Fields are read only if the caller's struct is large enough to hold them.
                if (Has(settings, &settings->coordinate_to_origin)) ls.COORDINATE_TO_ORIGIN = settings->coordinate_to_origin != 0;
                if (Has(settings, &settings->circle_segments))
                {
                    if (settings->circle_segments < 3 || settings->circle_segments > 0xFFFF) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "circle_segments must be 3..65535");
                    ls.CIRCLE_SEGMENTS = static_cast<uint16_t>(settings->circle_segments);
                }
                if (Has(settings, &settings->tape_size))
                {
                    if (settings->tape_size == 0) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "tape_size must not be 0");
                    ls.TAPE_SIZE = settings->tape_size;
                }
                if (Has(settings, &settings->memory_limit)) ls.MEMORY_LIMIT = static_cast<uint32_t>(std::min<uint64_t>(settings->memory_limit, 0xFFFFFFFFu));
                if (Has(settings, &settings->linewriter_buffer)) ls.LINEWRITER_BUFFER = static_cast<uint16_t>(std::min<uint32_t>(settings->linewriter_buffer, 0xFFFF));
                if (Has(settings, &settings->tolerance_plane_intersection)) ls.TOLERANCE_PLANE_INTERSECTION = settings->tolerance_plane_intersection;
                if (Has(settings, &settings->tolerance_plane_deviation)) ls.TOLERANCE_PLANE_DEVIATION = settings->tolerance_plane_deviation;
                if (Has(settings, &settings->tolerance_back_deviation_distance)) ls.TOLERANCE_BACK_DEVIATION_DISTANCE = settings->tolerance_back_deviation_distance;
                if (Has(settings, &settings->tolerance_inside_outside_perimeter)) ls.TOLERANCE_INSIDE_OUTSIDE_PERIMETER = settings->tolerance_inside_outside_perimeter;
                if (Has(settings, &settings->tolerance_scalar_equality)) ls.TOLERANCE_SCALAR_EQUALITY = settings->tolerance_scalar_equality;
                if (Has(settings, &settings->plane_refit_iterations)) ls.PLANE_REFIT_ITERATIONS = static_cast<uint16_t>(std::min<uint32_t>(settings->plane_refit_iterations, 0xFFFF));
                if (Has(settings, &settings->boolean_union_threshold)) ls.BOOLEAN_UNION_THRESHOLD = static_cast<uint16_t>(std::min<uint32_t>(settings->boolean_union_threshold, 0xFFFF));
                if (Has(settings, &settings->export_polylines)) ls.EXPORT_POLYLINES = settings->export_polylines != 0;
            }
            const uint32_t modelID = api->manager.CreateModel(ls);
            auto *loader = api->manager.GetIfcLoader(modelID);
            if (!loader->LoadFile(source))
            {
                api->manager.CloseModel(modelID);
                return Fail(api, WIFC_ERROR_PARSE, "the data could not be tokenized as STEP");
            }
            // As the JS API, a file without a FILE_SCHEMA header is not an IFC model.
            if (loader->GetHeaderLinesWithType(webifc::schema::FILE_SCHEMA).empty())
            {
                api->manager.CloseModel(modelID);
                return Fail(api, WIFC_ERROR_PARSE, "no FILE_SCHEMA header: not an IFC model");
            }
            *out_model_id = modelID;
            return WIFC_OK;
        }
    }
    
    // ---- writing: check a value tree, then push it to the token tape as the wasm binding's WriteLine does ----

    bool IsKnownType(const webifc::schema::IfcSchemaManager &schema, uint32_t typeCode)
    {
        return schema.IfcTypeCodeToType(typeCode) != "<web-ifc-type-unknown>";
    }

    bool IsNumberText(const char *text, size_t length)
    {
        if (text == nullptr || length == 0) return false;
        std::string copy(text, length);
        char *end = nullptr;
        std::strtod(copy.c_str(), &end);
        return end == copy.c_str() + copy.size();
    }

    std::string EncodeString(const wifc_value &v)
    {
        std::ostringstream encoded;
        webifc::parsing::p21encode(std::string_view(v.text, v.text_length), encoded);
        return encoded.str();
    }

    // Returns an empty string if the values can be written, the reason otherwise.
    std::string CheckValues(const webifc::schema::IfcSchemaManager &schema, const wifc_value *values, size_t count, int depth)
    {
        if (count > 0 && values == nullptr) return "a list of values is NULL";
        if (depth > 64) return "values nested deeper than 64 levels";
        for (size_t i = 0; i < count; i++)
        {
            const wifc_value &v = values[i];
            switch (v.kind)
            {
            case WIFC_VALUE_EMPTY:
            case WIFC_VALUE_DERIVED:
            case WIFC_VALUE_REF:
            case WIFC_VALUE_INTEGER:
                break;
            case WIFC_VALUE_STRING:
                if (v.text == nullptr && v.text_length > 0) return "a STRING value has no text";
                if (v.text != nullptr && EncodeString(v).size() > std::numeric_limits<uint16_t>::max()) return "a STRING value is too long";
                break;
            case WIFC_VALUE_ENUM:
                if (v.text == nullptr || v.text_length == 0 || v.text_length > std::numeric_limits<uint16_t>::max()) return "an ENUM value has no name";
                for (size_t k = 0; k < v.text_length; k++)
                    if (!std::isalnum(static_cast<unsigned char>(v.text[k])) && v.text[k] != '_') return "an ENUM name may only contain letters, digits and _";
                break;
            case WIFC_VALUE_REAL:
                if (v.text != nullptr && (!IsNumberText(v.text, v.text_length) || v.text_length > std::numeric_limits<uint16_t>::max())) return "a REAL text is not a number";
                if (v.text == nullptr && !std::isfinite(v.real)) return "a REAL value is not finite";
                break;
            case WIFC_VALUE_BINARY:
                if (v.text == nullptr || !webifc::parsing::IsValidStepBinary(std::string_view(v.text, v.text_length))) return "a BINARY value is not valid STEP binary";
                break;
            case WIFC_VALUE_TYPED:
                if (!IsKnownType(schema, v.type_code)) return "unknown type code " + std::to_string(v.type_code);
                [[fallthrough]];
            case WIFC_VALUE_SET:
            {
                auto reason = CheckValues(schema, v.children, v.child_count, depth + 1);
                if (!reason.empty()) return reason;
                break;
            }
            default:
                return "unknown value kind " + std::to_string(v.kind);
            }
        }
        return "";
    }

    void PushText(webifc::parsing::IfcLoader &loader, const std::string &text)
    {
        loader.Push<uint16_t>(static_cast<uint16_t>(text.size()));
        loader.Push((void *)text.data(), text.size());
    }

    void PushValues(webifc::parsing::IfcLoader &loader, const webifc::schema::IfcSchemaManager &schema, const wifc_value *values, size_t count)
    {
        using webifc::parsing::IfcTokenType;
        loader.Push<uint8_t>(IfcTokenType::SET_BEGIN);
        for (size_t i = 0; i < count; i++)
        {
            const wifc_value &v = values[i];
            switch (v.kind)
            {
            case WIFC_VALUE_EMPTY: loader.Push<uint8_t>(IfcTokenType::EMPTY); break;
            case WIFC_VALUE_DERIVED: loader.Push<uint8_t>(IfcTokenType::UNKNOWN); break;
            case WIFC_VALUE_REF:
                loader.Push<uint8_t>(IfcTokenType::REF);
                loader.Push<uint32_t>(v.ref);
                break;
            case WIFC_VALUE_INTEGER:
                loader.Push<uint8_t>(IfcTokenType::INTEGER);
                loader.PushInt(v.integer);
                break;
            case WIFC_VALUE_REAL:
                loader.Push<uint8_t>(IfcTokenType::REAL);
                if (v.text != nullptr) PushText(loader, std::string(v.text, v.text_length));
                else loader.PushDouble(v.real);
                break;
            case WIFC_VALUE_STRING:
                loader.Push<uint8_t>(IfcTokenType::STRING);
                PushText(loader, v.text ? EncodeString(v) : std::string());
                break;
            case WIFC_VALUE_ENUM:
                loader.Push<uint8_t>(IfcTokenType::ENUM);
                PushText(loader, std::string(v.text, v.text_length));
                break;
            case WIFC_VALUE_BINARY:
            {
                std::string digits(v.text, v.text_length);
                std::transform(digits.begin(), digits.end(), digits.begin(), webifc::parsing::CanonicalBinaryDigit);
                loader.Push<uint8_t>(IfcTokenType::BINARY);
                loader.Push<webifc::parsing::BinaryLength>(static_cast<webifc::parsing::BinaryLength>(digits.size()));
                loader.Push((void *)digits.data(), digits.size());
                break;
            }
            case WIFC_VALUE_TYPED:
            {
                std::string name = schema.IfcTypeCodeToType(v.type_code);
                std::transform(name.begin(), name.end(), name.begin(), ::toupper);
                loader.Push<uint8_t>(IfcTokenType::LABEL);
                PushText(loader, name);
                PushValues(loader, schema, v.children, v.child_count);
                break;
            }
            case WIFC_VALUE_SET:
                PushValues(loader, schema, v.children, v.child_count);
                break;
            default:
                break;
            }
        }
        loader.Push<uint8_t>(IfcTokenType::SET_END);
    }

    wifc_status WriteHeaderLine(wifc_api *api, uint32_t model_id, uint32_t header_type, const wifc_value *arguments, size_t argument_count)
    {
        const auto &schema = api->manager.GetSchemaManager();
        if (header_type != webifc::schema::FILE_DESCRIPTION && header_type != webifc::schema::FILE_NAME && header_type != webifc::schema::FILE_SCHEMA)
            return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "header type " + std::to_string(header_type) + " is not FILE_DESCRIPTION, FILE_NAME or FILE_SCHEMA");
        const std::string reason = CheckValues(schema, arguments, argument_count, 0);
        if (!reason.empty()) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, reason);
        auto &loader = *api->manager.GetIfcLoader(model_id);
        const uint32_t start = static_cast<uint32_t>(loader.GetTotalSize());
        loader.Push<uint8_t>(webifc::parsing::IfcTokenType::LABEL);
        PushText(loader, schema.IfcTypeCodeToType(header_type));
        PushValues(loader, schema, arguments, argument_count);
        loader.Push<uint8_t>(webifc::parsing::IfcTokenType::LINE_END);
        loader.ReplaceHeaderLineTape(header_type, start);
        return WIFC_OK;
    }

    wifc_status WriteLine(wifc_api *api, uint32_t model_id, uint32_t express_id, uint32_t type, const wifc_value *arguments, size_t argument_count)
    {
        const auto &schema = api->manager.GetSchemaManager();
        if (express_id == 0) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "express ID 0 is not valid");
        if (!IsKnownType(schema, type)) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "unknown type code " + std::to_string(type));
        const std::string reason = CheckValues(schema, arguments, argument_count, 0);
        if (!reason.empty()) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, reason);
        auto &loader = *api->manager.GetIfcLoader(model_id);
        const uint32_t start = static_cast<uint32_t>(loader.GetTotalSize());
        loader.Push<uint8_t>(webifc::parsing::IfcTokenType::REF);
        loader.Push<uint32_t>(express_id);
        std::string name = schema.IfcTypeCodeToType(type);
        std::transform(name.begin(), name.end(), name.begin(), ::toupper);
        loader.Push<uint8_t>(webifc::parsing::IfcTokenType::LABEL);
        PushText(loader, name);
        PushValues(loader, schema, arguments, argument_count);
        loader.Push<uint8_t>(webifc::parsing::IfcTokenType::LINE_END);
        loader.UpdateLineTape(express_id, type, start);
        return WIFC_OK;
    }

    wifc_status CopyIds(wifc_api *api, const std::vector<uint32_t> &ids, uint32_t *out_ids, size_t capacity, size_t *out_count)
    {
        *out_count = ids.size();
        if (out_ids == nullptr || capacity < ids.size())
        {
            if (ids.empty()) return WIFC_OK;
            return Fail(api, WIFC_ERROR_BUFFER_TOO_SMALL, std::to_string(ids.size()) + " IDs do not fit in a buffer of " + std::to_string(capacity));
        }
        std::copy(ids.begin(), ids.end(), out_ids);
        return WIFC_OK;
    }
}

extern "C" {

uint32_t wifc_abi_version(void)
{
    return WIFC_ABI_VERSION;
}

const char *wifc_last_error(const wifc_api *api)
{
    if (api == nullptr) return "invalid wifc_api (NULL)";
    return api->lastError.c_str();
}

void wifc_settings_default(wifc_settings *settings)
{
    if (settings == nullptr) return;
    const webifc::manager::LoaderSettings d;
    settings->struct_size = sizeof(wifc_settings);
    settings->coordinate_to_origin = d.COORDINATE_TO_ORIGIN ? 1 : 0;
    settings->circle_segments = d.CIRCLE_SEGMENTS;
    settings->tape_size = d.TAPE_SIZE;
    settings->memory_limit = d.MEMORY_LIMIT;
    settings->linewriter_buffer = d.LINEWRITER_BUFFER;
    settings->tolerance_plane_intersection = d.TOLERANCE_PLANE_INTERSECTION;
    settings->tolerance_plane_deviation = d.TOLERANCE_PLANE_DEVIATION;
    settings->tolerance_back_deviation_distance = d.TOLERANCE_BACK_DEVIATION_DISTANCE;
    settings->tolerance_inside_outside_perimeter = d.TOLERANCE_INSIDE_OUTSIDE_PERIMETER;
    settings->tolerance_scalar_equality = d.TOLERANCE_SCALAR_EQUALITY;
    settings->plane_refit_iterations = d.PLANE_REFIT_ITERATIONS;
    settings->boolean_union_threshold = d.BOOLEAN_UNION_THRESHOLD;
    settings->export_polylines = d.EXPORT_POLYLINES ? 1 : 0;
}

wifc_status wifc_api_create(wifc_api **out_api)
{
    if (out_api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    try
    {
        *out_api = new wifc_api();
        return WIFC_OK;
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

wifc_status wifc_api_destroy(wifc_api *api)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    try
    {
        api->manager.CloseAllModels();
        delete api;
        return WIFC_OK;
    }
    catch (...)
    {
        return WIFC_ERROR_INTERNAL;
    }
}

wifc_status wifc_model_open_buffer(wifc_api *api, const uint8_t *data, size_t size, const wifc_settings *settings, uint32_t *out_model_id)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (data == nullptr && size > 0) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "data is required");
        return OpenSource(api, [data, size](char *dest, size_t sourceOffset, size_t destSize) -> uint32_t {
            if (sourceOffset >= size) return 0;
            const size_t n = std::min(destSize, size - sourceOffset);
            std::memcpy(dest, data + sourceOffset, n);
            return static_cast<uint32_t>(n);
        }, settings, out_model_id);
    });
}

wifc_status wifc_model_open_callback(wifc_api *api, wifc_read_callback read, void *user_data, const wifc_settings *settings, uint32_t *out_model_id)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (read == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "read is required");
        return OpenSource(api, [read, user_data](char *dest, size_t sourceOffset, size_t destSize) -> uint32_t {
            const size_t n = read(user_data, reinterpret_cast<uint8_t *>(dest), sourceOffset, destSize);
            return static_cast<uint32_t>(std::min(n, destSize));
        }, settings, out_model_id);
    });
}

wifc_status wifc_model_line_ids(wifc_api *api, uint32_t model_id, uint32_t *out_ids, size_t capacity, size_t *out_count)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (out_count == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_count is required");
        if (auto st = CheckModel(api, model_id)) return st;
        return CopyIds(api, api->manager.GetIfcLoader(model_id)->GetAllLines(), out_ids, capacity, out_count);
    });
}

wifc_status wifc_model_line_ids_of_type(wifc_api *api, uint32_t model_id, uint32_t type, uint32_t *out_ids, size_t capacity, size_t *out_count)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (out_count == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_count is required");
        if (auto st = CheckModel(api, model_id)) return st;
        return CopyIds(api, api->manager.GetIfcLoader(model_id)->GetExpressIDsWithType(type), out_ids, capacity, out_count);
    });
}

wifc_status wifc_model_close(wifc_api *api, uint32_t model_id)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (auto st = CheckModel(api, model_id)) return st;
        api->manager.CloseModel(model_id);
        return WIFC_OK;
    });
}

wifc_status wifc_model_line_count(wifc_api *api, uint32_t model_id, uint32_t *out_count)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (out_count == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_count is required");
        if (auto st = CheckModel(api, model_id)) return st;
        *out_count = static_cast<uint32_t>(api->manager.GetIfcLoader(model_id)->GetAllLines().size());
        return WIFC_OK;
    });
}

wifc_status wifc_model_line_type(wifc_api *api, uint32_t model_id, uint32_t express_id, uint32_t *out_type)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (out_type == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_type is required");
        if (auto st = CheckModel(api, model_id)) return st;
        auto *loader = api->manager.GetIfcLoader(model_id);
        *out_type = loader->IsValidExpressID(express_id) ? loader->GetLineType(express_id) : 0;
        return WIFC_OK;
    });
}

wifc_status wifc_model_get_line(wifc_api *api, uint32_t model_id, uint32_t express_id, wifc_line **out_line)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (out_line == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_line is required");
        if (auto st = CheckModel(api, model_id)) return st;
        auto *loader = api->manager.GetIfcLoader(model_id);
        const uint32_t type = loader->IsValidExpressID(express_id) ? loader->GetLineType(express_id) : 0;
        if (type == 0) return Fail(api, WIFC_ERROR_NOT_FOUND, "no line #" + std::to_string(express_id));
        loader->MoveToArgumentOffset(express_id, 0);
        *out_line = MakeLine(express_id, type, ReadArgs(*loader, api->manager.GetSchemaManager()));
        return WIFC_OK;
    });
}

wifc_status wifc_model_get_header_line(wifc_api *api, uint32_t model_id, uint32_t header_type, wifc_line **out_line)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (out_line == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_line is required");
        if (auto st = CheckModel(api, model_id)) return st;
        auto *loader = api->manager.GetIfcLoader(model_id);
        const auto lines = loader->GetHeaderLinesWithType(header_type);
        if (lines.empty()) return Fail(api, WIFC_ERROR_NOT_FOUND, "no header line of type " + std::to_string(header_type));
        loader->MoveToHeaderLineArgument(lines[0], 0);
        *out_line = MakeLine(lines[0], header_type, ReadArgs(*loader, api->manager.GetSchemaManager()));
        return WIFC_OK;
    });
}

wifc_status wifc_line_get(const wifc_line *line, uint32_t *out_express_id, uint32_t *out_type, const wifc_value **out_arguments, size_t *out_argument_count)
{
    if (line == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    if (out_express_id) *out_express_id = line->expressID;
    if (out_type) *out_type = line->type;
    if (out_arguments) *out_arguments = line->argumentCount ? line->values.data() : nullptr;
    if (out_argument_count) *out_argument_count = line->argumentCount;
    return WIFC_OK;
}

wifc_status wifc_line_free(wifc_line *line)
{
    if (line == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    delete line;
    return WIFC_OK;
}

wifc_status wifc_model_get_mesh(wifc_api *api, uint32_t model_id, uint32_t product_express_id, wifc_mesh_callback callback, void *user_data)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (callback == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "callback is required");
        if (auto st = CheckModel(api, model_id)) return st;
        if (!api->manager.GetIfcLoader(model_id)->IsValidExpressID(product_express_id))
            return Fail(api, WIFC_ERROR_NOT_FOUND, "no line #" + std::to_string(product_express_id));
        return StreamIds(api, model_id, {product_express_id}, callback, user_data);
    });
}

wifc_status wifc_model_stream_meshes_of_types(wifc_api *api, uint32_t model_id, const uint32_t *types, size_t type_count, wifc_mesh_callback callback, void *user_data)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (callback == nullptr || (types == nullptr && type_count > 0)) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "callback and types are required");
        if (auto st = CheckModel(api, model_id)) return st;
        auto *loader = api->manager.GetIfcLoader(model_id);
        for (size_t i = 0; i < type_count; i++)
        {
            if (auto st = StreamIds(api, model_id, loader->GetExpressIDsWithType(types[i]), callback, user_data)) return st;
        }
        return WIFC_OK;
    });
}

wifc_status wifc_model_stream_meshes(wifc_api *api, uint32_t model_id, wifc_mesh_callback callback, void *user_data)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (callback == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "callback is required");
        if (auto st = CheckModel(api, model_id)) return st;
        auto *loader = api->manager.GetIfcLoader(model_id);
        for (const uint32_t type : api->manager.GetSchemaManager().GetIfcElementList())
        {
            if (type == webifc::schema::IFCOPENINGELEMENT || type == webifc::schema::IFCSPACE || type == webifc::schema::IFCOPENINGSTANDARDCASE)
                continue;
            if (auto st = StreamIds(api, model_id, loader->GetExpressIDsWithType(type), callback, user_data)) return st;
        }
        return WIFC_OK;
    });
}

wifc_status wifc_model_write_line(wifc_api *api, uint32_t model_id, uint32_t express_id, uint32_t type, const wifc_value *arguments, size_t argument_count)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (auto st = CheckModel(api, model_id)) return st;
        return WriteLine(api, model_id, express_id, type, arguments, argument_count);
    });
}

wifc_status wifc_model_create_line(wifc_api *api, uint32_t model_id, uint32_t type, const wifc_value *arguments, size_t argument_count, uint32_t *out_express_id)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (out_express_id == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "out_express_id is required");
        if (auto st = CheckModel(api, model_id)) return st;
        const uint32_t id = api->manager.GetIfcLoader(model_id)->GetMaxExpressId() + 1;
        if (id == 0) return Fail(api, WIFC_ERROR_INTERNAL, "no express ID left");
        if (auto st = WriteLine(api, model_id, id, type, arguments, argument_count)) return st;
        *out_express_id = id;
        return WIFC_OK;
    });
}

wifc_status wifc_model_write_header_line(wifc_api *api, uint32_t model_id, uint32_t header_type, const wifc_value *arguments, size_t argument_count)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (auto st = CheckModel(api, model_id)) return st;
        return WriteHeaderLine(api, model_id, header_type, arguments, argument_count);
    });
}

wifc_status wifc_model_delete_line(wifc_api *api, uint32_t model_id, uint32_t express_id)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (auto st = CheckModel(api, model_id)) return st;
        auto *loader = api->manager.GetIfcLoader(model_id);
        if (!loader->IsValidExpressID(express_id)) return Fail(api, WIFC_ERROR_NOT_FOUND, "no line #" + std::to_string(express_id));
        loader->RemoveLine(express_id);
        return WIFC_OK;
    });
}

wifc_status wifc_model_save(wifc_api *api, uint32_t model_id, wifc_write_callback write, void *user_data)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (write == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "write is required");
        if (auto st = CheckModel(api, model_id)) return st;
        api->manager.GetIfcLoader(model_id)->SaveFile([&](char *data, size_t size) { write(user_data, reinterpret_cast<const uint8_t *>(data), size); }, false);
        return WIFC_OK;
    });
}

wifc_status wifc_model_save_to_file(wifc_api *api, uint32_t model_id, FILE *file)
{
    if (api == nullptr) return WIFC_ERROR_INVALID_ARGUMENT;
    return Guard(api, [&] {
        if (file == nullptr) return Fail(api, WIFC_ERROR_INVALID_ARGUMENT, "file is required");
        if (auto st = CheckModel(api, model_id)) return st;
        bool failed = false;
        api->manager.GetIfcLoader(model_id)->SaveFile([&](char *data, size_t size) {
            if (!failed && size > 0 && std::fwrite(data, 1, size, file) != size) failed = true;
        }, false);
        if (failed) return Fail(api, WIFC_ERROR_IO, "writing to the file failed");
        return WIFC_OK;
    });
}

} // extern "C"

