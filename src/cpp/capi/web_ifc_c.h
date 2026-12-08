/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

/*
 * web-ifc C API (read-only, first slice).
 *
 * Plain C types only. Every function returns a wifc_status; results are written through out-parameters, which
 * are left untouched when the call fails.
 *
 * Ownership:
 * - wifc_api is an opaque handle created by wifc_api_create and released by wifc_api_destroy, which also closes
 *   any model still open in it.
 * - Buffers passed IN (the IFC file) are only read during the call; the caller keeps ownership and may free them
 *   as soon as the call returns.
 * - Buffers passed OUT to a callback (vertices, indices, the wifc_placed_geometry array) are owned by the library
 *   and valid only until the callback returns. Copy what you need to keep.
 *
 * Threading: one wifc_api may be used by one thread at a time. Do not call into the same wifc_api from a
 * callback.
 *
 * Compatibility: structs passed in carry their own size (struct_size) so fields can be appended later; enum values
 * are never reused. WIFC_ABI_VERSION changes when an existing declaration changes incompatibly.
 */

#ifndef WEB_IFC_C_H
#define WEB_IFC_C_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && defined(WIFC_BUILD_SHARED)
#define WIFC_API __declspec(dllexport)
#elif defined(_WIN32) && defined(WIFC_USE_SHARED)
#define WIFC_API __declspec(dllimport)
#elif defined(__GNUC__)
#define WIFC_API __attribute__((visibility("default")))
#else
#define WIFC_API
#endif

#define WIFC_ABI_VERSION 1

typedef enum wifc_status
{
    WIFC_OK = 0,
    WIFC_ERROR_INVALID_ARGUMENT = 1, /* a required pointer is NULL, or a size is invalid */
    WIFC_ERROR_INVALID_MODEL = 2,    /* the model ID is not open in this wifc_api */
    WIFC_ERROR_PARSE = 3,            /* the file could not be read as IFC */
    WIFC_ERROR_OUT_OF_MEMORY = 4,
    WIFC_ERROR_INTERNAL = 5,         /* an unexpected failure inside web-ifc */
    WIFC_ERROR_ABORTED = 6           /* the callback asked to stop */
} wifc_status;

typedef struct wifc_api wifc_api;

/* Loader settings. Initialise with wifc_settings_default; NULL anywhere means defaults. */
typedef struct wifc_settings
{
    uint32_t struct_size;          /* sizeof(wifc_settings) */
    int32_t coordinate_to_origin;  /* non-zero: move the model near the origin (default 0) */
    uint32_t circle_segments;      /* segments of circles and arcs (default 12) */
} wifc_settings;

/* One placed geometry of a product, as given to a wifc_mesh_callback. */
typedef struct wifc_placed_geometry
{
    uint32_t geometry_express_id;  /* express ID of the representation item */
    double color[4];               /* r, g, b, a in 0..1 */
    double transform[16];          /* placement, column-major 4x4, model frame (Y up), metres */
    const float *vertices;         /* 6 floats per vertex: x, y, z, nx, ny, nz (local frame of the geometry) */
    size_t vertex_count;           /* number of vertices (vertices holds 6 * vertex_count floats) */
    const uint32_t *indices;       /* 3 per triangle, into vertices */
    size_t index_count;            /* number of indices */
} wifc_placed_geometry;

/* Called once per product that has geometry. Return 0 to continue, non-zero to stop streaming (the stream call
 * then returns WIFC_ERROR_ABORTED). The pointers are valid only during the call. */
typedef int (*wifc_mesh_callback)(uint32_t product_express_id, const wifc_placed_geometry *geometries,
                                  size_t geometry_count, void *user_data);

WIFC_API uint32_t wifc_abi_version(void);
WIFC_API void wifc_settings_default(wifc_settings *settings);

WIFC_API wifc_status wifc_api_create(wifc_api **out_api);
WIFC_API wifc_status wifc_api_destroy(wifc_api *api);

/* Opens a model from an IFC (STEP) file in memory. */
WIFC_API wifc_status wifc_model_open_buffer(wifc_api *api, const uint8_t *data, size_t size,
                                            const wifc_settings *settings, uint32_t *out_model_id);
WIFC_API wifc_status wifc_model_close(wifc_api *api, uint32_t model_id);

/* Number of lines (entities) in the model, header excluded. */
WIFC_API wifc_status wifc_model_line_count(wifc_api *api, uint32_t model_id, uint32_t *out_count);
/* IFC type code (the CRC32 of the upper-case entity name, as in the JS API) of a line; 0 if it does not exist. */
WIFC_API wifc_status wifc_model_line_type(wifc_api *api, uint32_t model_id, uint32_t express_id, uint32_t *out_type);

/* Streams the meshes of every product, in the same order and with the same data as the JS API's StreamAllMeshes
 * (openings and spaces excluded). */
WIFC_API wifc_status wifc_model_stream_meshes(wifc_api *api, uint32_t model_id, wifc_mesh_callback callback,
                                              void *user_data);

#ifdef __cplusplus
}
#endif

#endif /* WEB_IFC_C_H */
