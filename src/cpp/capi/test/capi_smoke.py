# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.

"""Optional smoke test of the C API from Python (standard library ctypes only). Nothing runs it by default.

It loads the shared library built with -DWEB_IFC_C_API=ON and prints the same lines as the C test program
(capi_test.c), so both outputs can be compared:
  {"lines":..,"type":..,"products":..,"geometries":..,"triangles":..,"hash":".."}   (same FNV-1a hash of the meshes)
  IDS <count> <hash of all line IDs>
  HEADER <type> <arguments>   for FILE_DESCRIPTION, FILE_NAME and FILE_SCHEMA
  CALLBACKOPEN <products> <hash>   the same file opened through a read callback
With a request file holding edits (E/D/C/W lines, as for the C test program) and an output path, it applies them,
prints EDITED/DELETED/CREATED/HEADEREDITED, saves through the write callback (SAVED <bytes>) and through
wifc_model_save_to_file with a FILE from the C runtime (SAVEDFILE <bytes>, "<output path>.file"), then reopens the
saved file: REOPENED <lines> <products>.

Usage: python capi_smoke.py [--dll-dir DIR ...] <library> <file.ifc> [request file] [output path]
--dll-dir adds a directory searched for the library's own dependencies (Windows), e.g. the C++ runtime.
"""

import ctypes as C
import json
import os
import struct
import sys

FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA = 599546466, 1390159747, 1109904537
OK, ERROR_ABORTED, ERROR_BUFFER_TOO_SMALL = 0, 6, 8
EMPTY, DERIVED, REF, STRING, ENUM, INTEGER, REAL, SET, TYPED, BINARY = range(10)


class Settings(C.Structure):
    _fields_ = [("struct_size", C.c_uint32), ("coordinate_to_origin", C.c_int32), ("circle_segments", C.c_uint32),
                ("tape_size", C.c_uint32), ("memory_limit", C.c_uint64), ("linewriter_buffer", C.c_uint32),
                ("tolerance_plane_intersection", C.c_double), ("tolerance_plane_deviation", C.c_double),
                ("tolerance_back_deviation_distance", C.c_double),
                ("tolerance_inside_outside_perimeter", C.c_double), ("tolerance_scalar_equality", C.c_double),
                ("plane_refit_iterations", C.c_uint32), ("boolean_union_threshold", C.c_uint32),
                ("export_polylines", C.c_int32)]


class Value(C.Structure):
    pass


Value._fields_ = [("kind", C.c_int32), ("ref", C.c_uint32), ("type_code", C.c_uint32), ("integer", C.c_int64),
                  ("real", C.c_double), ("text", C.c_char_p), ("text_length", C.c_size_t),
                  ("children", C.POINTER(Value)), ("child_count", C.c_size_t)]


class PlacedGeometry(C.Structure):
    _fields_ = [("geometry_express_id", C.c_uint32), ("color", C.c_double * 4), ("transform", C.c_double * 16),
                ("vertices", C.POINTER(C.c_float)), ("vertex_count", C.c_size_t),
                ("indices", C.POINTER(C.c_uint32)), ("index_count", C.c_size_t)]


MESH_CB = C.CFUNCTYPE(C.c_int, C.c_uint32, C.POINTER(PlacedGeometry), C.c_size_t, C.c_void_p)
READ_CB = C.CFUNCTYPE(C.c_size_t, C.c_void_p, C.POINTER(C.c_uint8), C.c_size_t, C.c_size_t)
WRITE_CB = C.CFUNCTYPE(None, C.c_void_p, C.POINTER(C.c_uint8), C.c_size_t)


def load(path):
    lib = C.CDLL(path)
    u32, sz, vp, st = C.c_uint32, C.c_size_t, C.c_void_p, C.c_int
    pu32, psz, pvp = C.POINTER(C.c_uint32), C.POINTER(C.c_size_t), C.POINTER(C.c_void_p)
    sigs = {
        "wifc_abi_version": (u32, []),
        "wifc_last_error": (C.c_char_p, [vp]),
        "wifc_settings_default": (None, [C.POINTER(Settings)]),
        "wifc_api_create": (st, [pvp]),
        "wifc_api_destroy": (st, [vp]),
        "wifc_model_open_buffer": (st, [vp, C.c_char_p, sz, C.POINTER(Settings), pu32]),
        "wifc_model_open_callback": (st, [vp, READ_CB, vp, C.POINTER(Settings), pu32]),
        "wifc_model_close": (st, [vp, u32]),
        "wifc_model_line_count": (st, [vp, u32, pu32]),
        "wifc_model_line_ids": (st, [vp, u32, pu32, sz, psz]),
        "wifc_model_line_type": (st, [vp, u32, u32, pu32]),
        "wifc_model_get_line": (st, [vp, u32, u32, pvp]),
        "wifc_model_get_header_line": (st, [vp, u32, u32, pvp]),
        "wifc_line_get": (st, [vp, pu32, pu32, C.POINTER(C.POINTER(Value)), psz]),
        "wifc_line_free": (st, [vp]),
        "wifc_model_write_line": (st, [vp, u32, u32, u32, C.POINTER(Value), sz]),
        "wifc_model_create_line": (st, [vp, u32, u32, C.POINTER(Value), sz, pu32]),
        "wifc_model_write_header_line": (st, [vp, u32, u32, C.POINTER(Value), sz]),
        "wifc_model_delete_line": (st, [vp, u32, u32]),
        "wifc_model_save": (st, [vp, u32, WRITE_CB, vp]),
        "wifc_model_save_to_file": (st, [vp, u32, vp]),
        "wifc_model_stream_meshes": (st, [vp, u32, MESH_CB, vp]),
    }
    for name, (res, args) in sigs.items():
        f = getattr(lib, name)
        f.restype, f.argtypes = res, args
    return lib


class Fnv:
    def __init__(self):
        self.h = 14695981039346656037

    def add(self, data):
        h = self.h
        for b in data:
            h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
        self.h = h

    def hex(self):
        return "%016x" % self.h


class Api:
    def __init__(self, lib):
        self.lib = lib
        self.handle = C.c_void_p()
        self.check(lib.wifc_api_create(C.byref(self.handle)), "wifc_api_create")

    def check(self, status, what, expected=OK):
        if status != expected:
            msg = self.lib.wifc_last_error(self.handle).decode("utf-8", "replace")
            raise RuntimeError("%s returned %d, expected %d (%s)" % (what, status, expected, msg))

    def __getattr__(self, name):  # api.call("wifc_x", ...) shortcut: api.wifc_x(...) checks WIFC_OK
        f = getattr(self.lib, name)
        return lambda *a: self.check(f(self.handle, *a), name)

    def line(self, header, key):
        """(express ID, type, arguments) of a line; the wifc_line is returned too, to be freed by the caller."""
        line, eid, typ, args, n = C.c_void_p(), C.c_uint32(), C.c_uint32(), C.POINTER(Value)(), C.c_size_t()
        (self.wifc_model_get_header_line if header else self.wifc_model_get_line)(self.model, key, C.byref(line))
        self.check(self.lib.wifc_line_get(line, C.byref(eid), C.byref(typ), C.byref(args), C.byref(n)), "wifc_line_get")
        return line, eid.value, typ.value, args, n.value


class MeshStats:
    """The C test program's statistics and hash, computed by a Python callback."""

    def __init__(self):
        self.products = self.geometries = self.triangles = 0
        self.fnv = Fnv()
        self.callback = MESH_CB(self.on_mesh)  # kept alive as long as this object

    def on_mesh(self, product, geometries, count, _user):
        self.products += 1
        add = self.fnv.add
        add(struct.pack("<I", product))
        for i in range(count):
            g = geometries[i]
            self.geometries += 1
            self.triangles += g.index_count // 3
            add(struct.pack("<I", g.geometry_express_id))
            add(bytes(g.color))
            add(bytes(g.transform))
            if g.vertex_count:
                add(C.string_at(g.vertices, g.vertex_count * 6 * 4))
            if g.index_count:
                add(C.string_at(g.indices, g.index_count * 4))
        return 0


def text_of(values, count, in_object, in_list):
    """Canonical text of an argument list, as capi_test.c's put_list prints it."""
    items = [values[i] for i in range(count) if values[i].kind != DERIVED]
    if not items and not in_list:
        return "$"
    if len(items) == 1 and in_object:
        return item_text(items[0], in_object)
    return "[" + ",".join(item_text(v, in_object) for v in items) + "]"


TOKEN = {STRING: 1, ENUM: 3, REAL: 4, REF: 5, INTEGER: 10, BINARY: 11}


def item_text(v, in_object):
    if v.kind == EMPTY:
        return "$"
    if v.kind == SET:
        return text_of(v.children, v.child_count, False, True)
    if v.kind == TYPED:
        return "T%u{%s}" % (v.type_code, text_of(v.children, v.child_count, True, False))
    if v.kind == ENUM:
        t = v.text.decode()
        scalar = {"T": "true", "F": "false"}.get(t, t)
    elif v.kind == INTEGER:
        scalar = str(v.integer)
    elif v.kind == REF:
        scalar = str(v.ref)
    else:
        scalar = C.string_at(v.text, v.text_length).decode("utf-8")
    return ("v:" if in_object else "%d:" % TOKEN.get(v.kind, -1)) + scalar


def edit_strings(api, header, key):
    """Rewrites a line (or header line) with " edited" appended to each top-level STRING argument."""
    line, _eid, typ, args, n = api.line(header, key)
    copy = (Value * max(n, 1))()
    keep = []
    for k in range(n):
        copy[k] = args[k]  # children still point into the line, alive until it is freed
        if args[k].kind == STRING:
            text = C.string_at(args[k].text, args[k].text_length) + b" edited"
            keep.append(text)
            copy[k].text = text
            copy[k].text_length = len(text)
    if header:
        api.wifc_model_write_header_line(api.model, key, copy, n)
    else:
        api.wifc_model_write_line(api.model, key, typ, copy, n)
    api.check(api.lib.wifc_line_free(line), "wifc_line_free")


def c_runtime():
    """fopen/fclose of the C runtime the library is assumed to use (UCRT on Windows, libc elsewhere)."""
    crt = C.CDLL("ucrtbase") if os.name == "nt" else C.CDLL(None)
    crt.fopen.restype, crt.fopen.argtypes = C.c_void_p, [C.c_char_p, C.c_char_p]
    crt.fclose.restype, crt.fclose.argtypes = C.c_int, [C.c_void_p]
    return crt


def main(argv):
    dll_dirs = []
    while argv and argv[0] == "--dll-dir":
        dll_dirs.append(argv[1])
        argv = argv[2:]
    if len(argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    keep_dirs = [os.add_dll_directory(os.path.abspath(d)) for d in dll_dirs] if hasattr(os, "add_dll_directory") else []
    lib = load(os.path.abspath(argv[0]))
    with open(argv[1], "rb") as f:
        data = f.read()
    if lib.wifc_abi_version() != 1:
        raise RuntimeError("unexpected ABI version %d" % lib.wifc_abi_version())

    settings = Settings()
    lib.wifc_settings_default(C.byref(settings))
    if settings.struct_size != C.sizeof(Settings):
        raise RuntimeError("wifc_settings is %d bytes in the library, %d here" % (settings.struct_size, C.sizeof(Settings)))

    api = Api(lib)
    model = C.c_uint32()
    api.wifc_model_open_buffer(data, len(data), C.byref(settings), C.byref(model))  # data stays alive in main
    api.model = model = model.value

    lines, typ = C.c_uint32(), C.c_uint32()
    api.wifc_model_line_count(model, C.byref(lines))
    api.wifc_model_line_type(model, 1, C.byref(typ))
    stats = MeshStats()
    api.wifc_model_stream_meshes(model, stats.callback, None)
    print(json.dumps({"lines": lines.value, "type": typ.value, "products": stats.products,
                      "geometries": stats.geometries, "triangles": stats.triangles, "hash": stats.fnv.hex()},
                     separators=(",", ":")))

    count = C.c_size_t()
    api.check(lib.wifc_model_line_ids(api.handle, model, None, 0, C.byref(count)), "wifc_model_line_ids",
              ERROR_BUFFER_TOO_SMALL if lines.value else OK)
    ids = (C.c_uint32 * max(count.value, 1))()
    api.wifc_model_line_ids(model, ids, count.value, C.byref(count))
    fnv = Fnv()
    fnv.add(C.string_at(ids, count.value * 4))
    print("IDS %d %s" % (count.value, fnv.hex()))

    for header in (FILE_DESCRIPTION, FILE_NAME, FILE_SCHEMA):
        line, _eid, htype, args, n = api.line(True, header)
        print("HEADER %u %s" % (htype, text_of(args, n, False, False)))
        api.check(lib.wifc_line_free(line), "wifc_line_free")

    # the same file through a read callback (a Python function called from the library)
    def read(_user, dest, offset, size):
        chunk = data[offset:offset + size]
        C.memmove(dest, chunk, len(chunk))
        return len(chunk)
    read_cb = READ_CB(read)  # must stay alive until the model is closed
    model2 = C.c_uint32()
    api.wifc_model_open_callback(read_cb, None, None, C.byref(model2))
    stats2 = MeshStats()
    api.wifc_model_stream_meshes(model2.value, stats2.callback, None)
    api.wifc_model_close(model2.value)
    print("CALLBACKOPEN %d %s" % (stats2.products, stats2.fnv.hex()))
    if stats2.fnv.h != stats.fnv.h:
        raise RuntimeError("the callback open gives different meshes")

    if len(argv) > 3:
        out = argv[3]
        with open(argv[2]) as f:
            edits = [(k, int(v)) for k, v in (l.split() for l in f if l.strip())]
        for kind, target in edits:
            if kind in "EW":
                edit_strings(api, kind == "W", target)
                print(("EDITED %u" if kind == "E" else "HEADEREDITED %u") % target)
            elif kind == "D":
                api.wifc_model_delete_line(model, target)
                print("DELETED %u" % target)
            elif kind == "C":
                coords = (Value * 3)()
                coords[0].kind, coords[0].real = REAL, 1.5
                coords[1].kind, coords[1].real = REAL, -2.0
                coords[2].kind, coords[2].text, coords[2].text_length = REAL, b"3.25", 4
                point = Value(kind=SET, children=coords, child_count=3)
                created = C.c_uint32()
                api.wifc_model_create_line(model, target, C.byref(point), 1, C.byref(created))
                print("CREATED %u" % created.value)

        pieces = []
        write_cb = WRITE_CB(lambda _user, p, n: pieces.append(C.string_at(p, n)))
        api.wifc_model_save(model, write_cb, None)
        saved = b"".join(pieces)
        with open(out, "wb") as f:
            f.write(saved)
        print("SAVED %d" % len(saved))

        crt = c_runtime()
        fp = crt.fopen((out + ".file").encode(), b"wb")
        if not fp:
            raise RuntimeError("fopen failed")
        try:
            api.wifc_model_save_to_file(model, C.c_void_p(fp))
        finally:
            crt.fclose(fp)
        with open(out + ".file", "rb") as f:
            back = f.read()
        if back != saved:
            raise RuntimeError("wifc_model_save_to_file differs from wifc_model_save")
        print("SAVEDFILE %d" % len(back))

        reopened = C.c_uint32()
        api.wifc_model_open_buffer(saved, len(saved), None, C.byref(reopened))
        lines2 = C.c_uint32()
        api.wifc_model_line_count(reopened.value, C.byref(lines2))
        stats3 = MeshStats()
        api.wifc_model_stream_meshes(reopened.value, stats3.callback, None)
        print("REOPENED %d %d" % (lines2.value, stats3.products))
        api.wifc_model_close(reopened.value)

    api.wifc_model_close(model)
    api.check(lib.wifc_api_destroy(api.handle), "wifc_api_destroy")
    del keep_dirs
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
