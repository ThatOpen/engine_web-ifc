# web-ifc C API (opt-in)

`src/cpp/capi/web_ifc_c.h` is a plain C interface to web-ifc, for languages that bind to C (C, Rust, Zig, Python
`ctypes`, ...). It uses no C++, STL or glm types. It is **off by default**: nothing about it is built unless you
ask for it.

## Build

Native (Linux, macOS, Windows), with CMake 3.18+ and a C++20 compiler:

```sh
cmake -S src/cpp -B build -DCMAKE_BUILD_TYPE=Release -DWEB_IFC_C_API=ON
cmake --build build --target web-ifc-c web-ifc-capi-test
./build/web-ifc-capi-test tests/ifcfiles/public/AC20-FZK-Haus.ifc
```

This builds the shared library `web-ifc-c` (`libweb-ifc-c.so`, `.dylib` or `web-ifc-c.dll`), which exports only
the `wifc_*` functions, and the C test program. The mesh hash in the test program's summary can differ between
toolchains: the order of the types in `wifc_model_stream_meshes` follows the C++ standard library, and a few
vertex values can differ in their last bit.

With emscripten, the same option builds the test program as a node program (the C API and web-ifc compiled
together), which is how it is checked without a native toolchain:

```sh
emcmake cmake -S src/cpp -B build_capi -G Ninja -DEMSCRIPTEN=true -DCMAKE_BUILD_TYPE=Release -DWEB_IFC_C_API=ON
ninja -C build_capi web-ifc-capi-test
node build_capi/web-ifc-capi-test.js tests/ifcfiles/public/AC20-FZK-Haus.ifc
```

`src/cpp/capi/test/capi_smoke.py` is an optional example of using the shared library from Python with the
standard library's `ctypes` (no extra packages). Nothing runs it by default. It prints the same summary and hash
as the C test program, and with the same request file and output path it applies the same edits and saves
byte-identical files:

```sh
python src/cpp/capi/test/capi_smoke.py build/libweb-ifc-c.so tests/ifcfiles/public/AC20-FZK-Haus.ifc
```

On Windows, `--dll-dir <dir>` adds a directory searched for the library's own dependencies (for example the C++
runtime DLLs of the toolchain). `wifc_model_save_to_file` needs a `FILE` from the library's C runtime; the
example takes `fopen` from UCRT (`ucrtbase`) on Windows and from libc elsewhere.

## Rules

- **Status codes.** Every function returns a `wifc_status` (`WIFC_OK` = 0). Results are written through
  out-parameters, which are left untouched on failure. `wifc_last_error(api)` gives a readable message for the
  last failed call on a handle (`""` after a successful call).
- **Handles.** `wifc_api_create` / `wifc_api_destroy`. Destroying a handle closes its models. Models are numbered
  per handle.
- **Model source.** The buffer given to `wifc_model_open_buffer`, or the callback and user data given to
  `wifc_model_open_callback`, stays owned by the caller and must remain valid until the model is closed: web-ifc
  reads it again when it drops and reloads token chunks (see `memory_limit`).
- **Lines.** `wifc_model_get_line` and `wifc_model_get_header_line` return a `wifc_line` owned by the caller, to be
  released with `wifc_line_free`. All values and strings reachable from it stay valid until then, even after the
  model is closed. Strings are UTF-8 and zero-terminated.
- **Meshes.** The mesh functions call a callback once per product, with an array of `wifc_placed_geometry`. The
  arrays, vertices and indices belong to web-ifc and are valid only during the callback. Return non-zero from
  the callback to stop (the call then returns `WIFC_ERROR_ABORTED`).
- **ID lists.** Functions that return IDs write them to a caller buffer. A first call with capacity 0 returns the
  count (and `WIFC_ERROR_BUFFER_TOO_SMALL` if there are any).
- **Settings.** Initialise a `wifc_settings` with `wifc_settings_default` and change what you need. `struct_size`
  lets fields be added later without breaking older callers. `NULL` means defaults.
- **Writing.** `wifc_model_write_line` (create or replace a line under an express ID), `wifc_model_create_line`
  (next free ID), `wifc_model_write_header_line` (replaces FILE_DESCRIPTION, FILE_NAME or FILE_SCHEMA),
  `wifc_model_delete_line`, `wifc_model_save_to_file` (to an open `FILE`) and `wifc_model_save` (the file comes out in pieces through a callback;
  each piece is valid only during the call). Values to write use the same `wifc_value` tree that reading returns,
  so a line can be read, changed and written back; they are only read during the call, and the whole tree is
  checked first, so a rejected write leaves the model unchanged.
- **Threads.** A handle may be used by one thread at a time. Do not call into the same handle from a callback.
- **Not included:** the JS API's boolean reserve. Booleans always use web-ifc's own kernel, so meshes equal the
  JS API's with the reserve off (`SetBooleanFallback(null)`).
- **Compatibility.** Not frozen yet: version 1 may still change until the maintainers decide. After that,
  `WIFC_ABI_VERSION` changes when an existing declaration changes incompatibly. Enum values are
  never reused, and structs passed in only grow at the end.

## Example

```c
#include <stdio.h>
#include "web_ifc_c.h"

static int on_mesh(uint32_t product, const wifc_placed_geometry *g, size_t count, void *user)
{
    size_t i, *triangles = (size_t *)user;
    for (i = 0; i < count; i++) *triangles += g[i].index_count / 3;
    return 0; /* continue */
}

int count_triangles(const uint8_t *ifc, size_t size)
{
    wifc_api *api;
    uint32_t model;
    size_t triangles = 0;
    if (wifc_api_create(&api) != WIFC_OK) return -1;
    if (wifc_model_open_buffer(api, ifc, size, NULL, &model) != WIFC_OK)
    {
        fprintf(stderr, "open failed: %s\n", wifc_last_error(api));
        wifc_api_destroy(api);
        return -1;
    }
    wifc_model_stream_meshes(api, model, on_mesh, &triangles);
    wifc_model_close(api, model); /* the ifc buffer may be freed from here on */
    wifc_api_destroy(api);
    return (int)triangles;
}
```

Reading a line's arguments:

```c
wifc_line *line;
const wifc_value *args;
size_t n, i;
uint32_t id, type;
if (wifc_model_get_line(api, model, 123, &line) == WIFC_OK)
{
    wifc_line_get(line, &id, &type, &args, &n);
    for (i = 0; i < n; i++)
        if (args[i].kind == WIFC_VALUE_STRING) printf("argument %zu: %s\n", i, args[i].text);
    wifc_line_free(line);
}
```
