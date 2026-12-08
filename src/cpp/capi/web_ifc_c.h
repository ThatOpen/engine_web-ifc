/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

/*
 * web-ifc C API.
 *
 * Plain C types only. Every function returns a wifc_status; results are written through out-parameters, which
 * are left untouched when the call fails.
 *
 * Ownership:
 * - wifc_api is an opaque handle created by wifc_api_create and released by wifc_api_destroy, which also closes
 *   any model still open in it.
 * - The source of a model (the buffer given to wifc_model_open_buffer, or the callback and user data given to
 *   wifc_model_open_callback) stays owned by the caller and must remain valid until the model is closed: the
 *   loader reads it again when token chunks are dropped and reloaded (see wifc_settings.memory_limit).
 * - Other buffers passed IN are only read during the call.
 * - Arrays of IDs are written to a buffer provided by the caller (see wifc_model_line_ids).
 * - Buffers passed OUT to a callback (vertices, indices, the wifc_placed_geometry array) are owned by the library
 *   and valid only until the callback returns. Copy what you need to keep.
 * - A wifc_line returned by wifc_model_get_line / wifc_model_get_header_line is owned by the caller and released
 *   with wifc_line_free; every wifc_value and string reachable from it stays valid until then, independently of
 *   the model (it may be closed first).
 * - The string returned by wifc_last_error is owned by the wifc_api and valid until the next call on it.
 * - Values passed to wifc_model_write_line / wifc_model_create_line are only read during the call.
 * - The data given to a wifc_write_callback by wifc_model_save is valid only during that call.
 *
 * Threading: one wifc_api may be used by one thread at a time. Do not call into the same wifc_api from a
 * callback.
 *
 * Not provided: the JS API's boolean reserve (SetBooleanFallback / UseBundledBooleanReserve). It is a JS function
 * called from wasm; booleans through this API always use web-ifc's own kernel, so its meshes equal the JS API's
 * with the reserve off.
 *
 * Compatibility: structs passed in carry their own size (struct_size) so fields can be appended later; enum values
 * are never reused. WIFC_ABI_VERSION changes when an existing declaration changes incompatibly. Until the
 * maintainers decide otherwise this API is not frozen: version 1 may still change.
 */

#ifndef WEB_IFC_C_H
#define WEB_IFC_C_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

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
    WIFC_ERROR_ABORTED = 6,          /* the callback asked to stop */
    WIFC_ERROR_NOT_FOUND = 7,        /* no line with this express ID or header type */
    WIFC_ERROR_BUFFER_TOO_SMALL = 8, /* the caller's buffer is too small; the required size has been written */
    WIFC_ERROR_IO = 9                /* writing to a FILE failed */
} wifc_status;

typedef struct wifc_api wifc_api;

/* Loader settings. Initialise with wifc_settings_default; NULL anywhere means defaults. */
typedef struct wifc_settings
{
    uint32_t struct_size;          /* sizeof(wifc_settings) */
    int32_t coordinate_to_origin;  /* non-zero: move the model near the origin (default 0) */
    uint32_t circle_segments;      /* segments of circles and arcs (default 12) */
    /* The fields below match the JS API's LoaderSettings of the same names. */
    uint32_t tape_size;            /* bytes of a token chunk (default 67108864) */
    uint64_t memory_limit;         /* bytes of token chunks kept loaded (default 2147483648) */
    uint32_t linewriter_buffer;    /* lines written at a time when saving (default 10000) */
    double tolerance_plane_intersection;      /* default 1e-4 */
    double tolerance_plane_deviation;         /* default 1e-4 */
    double tolerance_back_deviation_distance; /* default 1e-4 */
    double tolerance_inside_outside_perimeter;/* default 1e-10 */
    double tolerance_scalar_equality;         /* default 1e-4 */
    uint32_t plane_refit_iterations;          /* default 1 */
    uint32_t boolean_union_threshold;         /* default 150 */
    int32_t export_polylines;      /* non-zero: also give wireframe geometry of products without solids (default 0) */
} wifc_settings;

/* A value of a line argument: a tree, as in a STEP file. */
typedef enum wifc_value_kind
{
    WIFC_VALUE_EMPTY = 0,    /* $ */
    WIFC_VALUE_DERIVED = 1,  /* * (an attribute derived by a subtype) */
    WIFC_VALUE_REF = 2,      /* #123: ref */
    WIFC_VALUE_STRING = 3,   /* 'text': text (decoded to UTF-8) */
    WIFC_VALUE_ENUM = 4,     /* .NAME. (and .T., .F., .U.): text without the dots */
    WIFC_VALUE_INTEGER = 5,  /* integer */
    WIFC_VALUE_REAL = 6,     /* real, and text as written in the file */
    WIFC_VALUE_SET = 7,      /* (a, b, ...): children */
    WIFC_VALUE_TYPED = 8,    /* IFCLABEL('x'): type_code of the type name, the inner arguments as children */
    WIFC_VALUE_BINARY = 9    /* "0FF": text as written (hexadecimal digits) */
} wifc_value_kind;

typedef struct wifc_value
{
    int32_t kind;                     /* a wifc_value_kind */
    uint32_t ref;                     /* WIFC_VALUE_REF */
    uint32_t type_code;               /* WIFC_VALUE_TYPED */
    int64_t integer;                  /* WIFC_VALUE_INTEGER */
    double real;                      /* WIFC_VALUE_REAL */
    const char *text;                 /* STRING, ENUM, REAL, BINARY: zero-terminated; NULL otherwise */
    size_t text_length;               /* bytes of text, without the terminator */
    const struct wifc_value *children;/* SET, TYPED: child_count values; NULL otherwise */
    size_t child_count;
} wifc_value;

typedef struct wifc_line wifc_line;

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
/* Message of the last failed call on this wifc_api ("" if the last call succeeded). Never NULL. */
WIFC_API const char *wifc_last_error(const wifc_api *api);
WIFC_API void wifc_settings_default(wifc_settings *settings);

WIFC_API wifc_status wifc_api_create(wifc_api **out_api);
WIFC_API wifc_status wifc_api_destroy(wifc_api *api);

/* Opens a model from an IFC (STEP) file in memory. The buffer must stay valid until the model is closed. */
WIFC_API wifc_status wifc_model_open_buffer(wifc_api *api, const uint8_t *data, size_t size,
                                            const wifc_settings *settings, uint32_t *out_model_id);

/* Reads up to `size` bytes of the source starting at byte `offset` into `dest`, and returns the number of bytes
 * read (0 at or past the end). It may be called for any offset, in any order, also after the open call has
 * returned and until the model is closed. */
typedef size_t (*wifc_read_callback)(void *user_data, uint8_t *dest, size_t offset, size_t size);

/* Opens a model from a source read through a callback (for example a file read on demand). */
WIFC_API wifc_status wifc_model_open_callback(wifc_api *api, wifc_read_callback read, void *user_data,
                                              const wifc_settings *settings, uint32_t *out_model_id);
WIFC_API wifc_status wifc_model_close(wifc_api *api, uint32_t model_id);

/* Number of lines (entities) in the model, header excluded. */
WIFC_API wifc_status wifc_model_line_count(wifc_api *api, uint32_t model_id, uint32_t *out_count);
/* Express IDs of all lines, in the order of the JS API's GetAllLines. `out_count` always receives the number of
 * IDs; if it exceeds `capacity` (or `out_ids` is NULL), nothing is written and WIFC_ERROR_BUFFER_TOO_SMALL is
 * returned, so a first call with capacity 0 gives the size to allocate. */
WIFC_API wifc_status wifc_model_line_ids(wifc_api *api, uint32_t model_id, uint32_t *out_ids, size_t capacity,
                                         size_t *out_count);
/* Express IDs of the lines of one IFC type, in the order of the JS API's GetLineIDsWithType. Same buffer rules. */
WIFC_API wifc_status wifc_model_line_ids_of_type(wifc_api *api, uint32_t model_id, uint32_t type, uint32_t *out_ids,
                                                 size_t capacity, size_t *out_count);
/* IFC type code (the CRC32 of the upper-case entity name, as in the JS API) of a line; 0 if it does not exist. */
WIFC_API wifc_status wifc_model_line_type(wifc_api *api, uint32_t model_id, uint32_t express_id, uint32_t *out_type);

/* The arguments of a line, as a tree. The result is owned by the caller: release it with wifc_line_free. */
WIFC_API wifc_status wifc_model_get_line(wifc_api *api, uint32_t model_id, uint32_t express_id, wifc_line **out_line);
/* The first header line of a type (FILE_DESCRIPTION, FILE_NAME or FILE_SCHEMA type code). Same ownership. */
WIFC_API wifc_status wifc_model_get_header_line(wifc_api *api, uint32_t model_id, uint32_t header_type, wifc_line **out_line);
/* Reads a line result: its express ID (for a header line, its index), type code and top-level arguments. */
WIFC_API wifc_status wifc_line_get(const wifc_line *line, uint32_t *out_express_id, uint32_t *out_type,
                                   const wifc_value **out_arguments, size_t *out_argument_count);
WIFC_API wifc_status wifc_line_free(wifc_line *line);

/* ---- writing ----
 * Lines are written as a tree of wifc_value, the same form wifc_model_get_line returns, so a line can be read,
 * changed and written back. Only kind and the field of that kind are read: ref (REF), integer (INTEGER), text
 * (STRING: UTF-8, encoded for STEP on writing; ENUM: the name without dots; BINARY: hexadecimal digits), real or
 * text (REAL: text, if not NULL, is written as is and must be a number; otherwise real), children (SET, TYPED),
 * type_code (TYPED). The whole tree is checked before anything is written; on failure the model is unchanged. */

/* Writes line #express_id with an IFC type code and its arguments, replacing the line if it exists. */
WIFC_API wifc_status wifc_model_write_line(wifc_api *api, uint32_t model_id, uint32_t express_id, uint32_t type,
                                           const wifc_value *arguments, size_t argument_count);
/* Writes a new line under the next free express ID (one above the largest), returned in out_express_id. */
WIFC_API wifc_status wifc_model_create_line(wifc_api *api, uint32_t model_id, uint32_t type, const wifc_value *arguments,
                                            size_t argument_count, uint32_t *out_express_id);
/* Writes a header line (header_type: the FILE_DESCRIPTION, FILE_NAME or FILE_SCHEMA type code, as returned by
 * wifc_model_get_header_line), replacing the existing one of that type. */
WIFC_API wifc_status wifc_model_write_header_line(wifc_api *api, uint32_t model_id, uint32_t header_type,
                                                  const wifc_value *arguments, size_t argument_count);
/* Removes a line. References to it in other lines are left as they are. */
WIFC_API wifc_status wifc_model_delete_line(wifc_api *api, uint32_t model_id, uint32_t express_id);

/* Receives a piece of the saved file; the pieces arrive in order. */
typedef void (*wifc_write_callback)(void *user_data, const uint8_t *data, size_t size);
/* Saves the model as an IFC (STEP) file through the callback, as the JS API's SaveModel does. */
WIFC_API wifc_status wifc_model_save(wifc_api *api, uint32_t model_id, wifc_write_callback write, void *user_data);
/* Saves the model to an open FILE (opened for binary writing by the caller, who also closes it); the same bytes as
 * wifc_model_save. Returns WIFC_ERROR_IO if a write fails. The FILE must come from the same C runtime as this
 * library. */
WIFC_API wifc_status wifc_model_save_to_file(wifc_api *api, uint32_t model_id, FILE *file);

/* The meshes of one product, as one call of the callback (not called if the product has no geometry). */
WIFC_API wifc_status wifc_model_get_mesh(wifc_api *api, uint32_t model_id, uint32_t product_express_id,
                                         wifc_mesh_callback callback, void *user_data);
/* Streams the meshes of the products of the given IFC types, type after type. */
WIFC_API wifc_status wifc_model_stream_meshes_of_types(wifc_api *api, uint32_t model_id, const uint32_t *types,
                                                       size_t type_count, wifc_mesh_callback callback, void *user_data);

/* Streams the meshes of every product, with the same data as the JS API's StreamAllMeshes (openings and spaces
 * excluded). The products of each type come in the same order; the order of the types follows the iteration of the
 * library's element type set, so it matches the JS API with libc++ (emscripten, clang) but not with other C++
 * standard libraries (e.g. libstdc++ with GCC). Use wifc_model_stream_meshes_of_types for a fixed type order. */
WIFC_API wifc_status wifc_model_stream_meshes(wifc_api *api, uint32_t model_id, wifc_mesh_callback callback,
                                              void *user_data);

#ifdef __cplusplus
}
#endif

#endif /* WEB_IFC_C_H */
