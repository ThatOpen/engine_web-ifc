/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

/* Test program for the C API. It opens an IFC file, checks the error paths and messages, streams all meshes and
 * prints a summary (line count, the type of a line, products, geometries, triangles and an FNV-1a hash of all mesh
 * data in streaming order), so that the result can be compared with the JS API.
 * With a request file it also prints, one per line:
 *   "L <id>"   -> LINE <id> <type> <arguments in a canonical text form, the shape of the JS API's raw line data>
 *   "H <type>" -> HEADER <type> <arguments>
 *   "P <id>"   -> MESH <id> <geometries> <hash of the product's meshes>
 *   "T <type>" (all of them) -> TYPES <products> <hash of the meshes streamed for those types>,
 *                                and TYPEIDS <type> <count> <hash of the IDs of that type>
 * It always prints IDS <count> <hash of all line IDs> after the summary.
 * With an output path as third argument, the request file may also hold edits, applied after the above:
 *   "E <id>"   -> rewrites the line with " edited" appended to each top-level STRING argument: EDITED <id>
 *   "D <id>"   -> deletes the line: DELETED <id>
 *   "C <type>" -> creates a line of that type (an IfcCartesianPoint) with coordinates (1.5, -2, 3.25): CREATED <id>
 *   "W <type>" -> rewrites that header line with " edited" appended to each top-level STRING: HEADEREDITED <type>
 * and the model is saved there: SAVED <bytes>. It is also saved to an in-memory FILE (open_memstream) and to
 * "<output path>.file" with wifc_model_save_to_file, both checked to be byte-identical: SAVEDFILE <bytes>.
 * Usage: web-ifc-capi-test <file.ifc> [request file]   (exit code 0 on success) */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web_ifc_c.h"

typedef struct stats
{
    unsigned long long hash;
    unsigned long products;
    unsigned long geometries;
    unsigned long long triangles;
} stats;

static void stats_init(stats *s)
{
    memset(s, 0, sizeof(*s));
    s->hash = 14695981039346656037ULL;
}

static void fnv(stats *s, const void *data, size_t size)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t i;
    for (i = 0; i < size; i++)
    {
        s->hash ^= p[i];
        s->hash *= 1099511628211ULL;
    }
}

static int on_mesh(uint32_t product, const wifc_placed_geometry *geometries, size_t count, void *user)
{
    stats *s = (stats *)user;
    size_t i;
    s->products++;
    fnv(s, &product, sizeof(product));
    for (i = 0; i < count; i++)
    {
        const wifc_placed_geometry *g = &geometries[i];
        s->geometries++;
        s->triangles += g->index_count / 3;
        fnv(s, &g->geometry_express_id, sizeof(g->geometry_express_id));
        fnv(s, g->color, sizeof(g->color));
        fnv(s, g->transform, sizeof(g->transform));
        if (g->vertex_count) fnv(s, g->vertices, g->vertex_count * 6 * sizeof(float));
        if (g->index_count) fnv(s, g->indices, g->index_count * sizeof(uint32_t));
    }
    return 0;
}

typedef struct source
{
    const unsigned char *data;
    size_t size;
    unsigned long reads;
} source;

static size_t read_source(void *user, uint8_t *dest, size_t offset, size_t size)
{
    source *src = (source *)user;
    size_t n;
    src->reads++;
    if (offset >= src->size) return 0;
    n = src->size - offset < size ? src->size - offset : size;
    memcpy(dest, src->data + offset, n);
    return n;
}

/* Prints the count and hash of the IDs given by the two-call pattern (size first, then the IDs). */
static int print_ids(wifc_api *api, uint32_t model, int of_type, uint32_t type)
{
    size_t count = 0, again = 0;
    uint32_t *ids;
    stats s;
    wifc_status st = of_type ? wifc_model_line_ids_of_type(api, model, type, NULL, 0, &count)
                             : wifc_model_line_ids(api, model, NULL, 0, &count);
    if (st != (count ? WIFC_ERROR_BUFFER_TOO_SMALL : WIFC_OK)) { fprintf(stderr, "size query returned %d\n", (int)st); return 1; }
    ids = (uint32_t *)malloc((count ? count : 1) * sizeof(uint32_t));
    st = of_type ? wifc_model_line_ids_of_type(api, model, type, ids, count, &again)
                 : wifc_model_line_ids(api, model, ids, count, &again);
    if (st != WIFC_OK || again != count) { free(ids); return 1; }
    stats_init(&s);
    fnv(&s, ids, count * sizeof(uint32_t));
    if (of_type) printf("TYPEIDS %u %lu %016llx\n", type, (unsigned long)count, s.hash);
    else printf("IDS %lu %016llx\n", (unsigned long)count, s.hash);
    free(ids);
    return 0;
}

static int stop_at_first(uint32_t product, const wifc_placed_geometry *geometries, size_t count, void *user)
{
    (void)product; (void)geometries; (void)count;
    (*(int *)user)++;
    return 1;
}

/* ---- canonical text of argument trees, in the shape of the JS API's GetRawLineData ---- */

static void put_scalar(FILE *out, const wifc_value *v)
{
    switch (v->kind)
    {
    case WIFC_VALUE_ENUM:
        if (strcmp(v->text, "T") == 0) fputs("true", out);
        else if (strcmp(v->text, "F") == 0) fputs("false", out);
        else if (strcmp(v->text, "U") == 0) fputs("U", out);
        else fputs(v->text, out);
        break;
    case WIFC_VALUE_INTEGER: fprintf(out, "%lld", (long long)v->integer); break;
    case WIFC_VALUE_REF: fprintf(out, "%u", v->ref); break;
    default: fwrite(v->text, 1, v->text_length, out); break; /* STRING, REAL, BINARY */
    }
}

static int token_type(int kind)
{
    switch (kind)
    {
    case WIFC_VALUE_STRING: return 1;
    case WIFC_VALUE_ENUM: return 3;
    case WIFC_VALUE_REAL: return 4;
    case WIFC_VALUE_REF: return 5;
    case WIFC_VALUE_INTEGER: return 10;
    case WIFC_VALUE_BINARY: return 11;
    default: return -1;
    }
}

static void put_list(FILE *out, const wifc_value *values, size_t count, int in_object, int in_list);

static void put_item(FILE *out, const wifc_value *v, int in_object)
{
    switch (v->kind)
    {
    case WIFC_VALUE_EMPTY: fputs("$", out); break;
    case WIFC_VALUE_SET: put_list(out, v->children, v->child_count, 0, 1); break;
    case WIFC_VALUE_TYPED:
        fprintf(out, "T%u{", v->type_code);
        put_list(out, v->children, v->child_count, 1, 0);
        fputs("}", out);
        break;
    default:
        if (in_object) fputs("v:", out);
        else fprintf(out, "%d:", token_type(v->kind));
        put_scalar(out, v);
        break;
    }
}

/* The JS API drops derived ('*') values, returns null for an empty argument list outside a set, and a single
 * value (not a list) inside a typed value. */
static void put_list(FILE *out, const wifc_value *values, size_t count, int in_object, int in_list)
{
    size_t i, n = 0, first = 0;
    for (i = 0; i < count; i++)
        if (values[i].kind != WIFC_VALUE_DERIVED) { if (n == 0) first = i; n++; }
    if (n == 0 && !in_list) { fputs("$", out); return; }
    if (n == 1 && in_object) { put_item(out, &values[first], in_object); return; }
    fputs("[", out);
    for (i = 0, n = 0; i < count; i++)
    {
        if (values[i].kind == WIFC_VALUE_DERIVED) continue;
        if (n++) fputs(",", out);
        put_item(out, &values[i], in_object);
    }
    fputs("]", out);
}

typedef struct out_buffer
{
    unsigned char *data;
    size_t size, capacity;
} out_buffer;

static void collect(void *user, const uint8_t *data, size_t size)
{
    out_buffer *b = (out_buffer *)user;
    if (b->size + size > b->capacity)
    {
        size_t cap = b->capacity ? b->capacity : 65536;
        while (cap < b->size + size) cap *= 2;
        b->data = (unsigned char *)realloc(b->data, cap);
        b->capacity = cap;
    }
    memcpy(b->data + b->size, data, size);
    b->size += size;
}

#define CHECK(expr, expected) do { wifc_status st_ = (expr); if (st_ != (expected)) { fprintf(stderr, "%s returned %d, expected %d (%s)\n", #expr, (int)st_, (int)(expected), wifc_last_error(api)); return 1; } } while (0)

int main(int argc, char **argv)
{
    FILE *f, *req = NULL;
    long size;
    unsigned char *data;
    wifc_api *api = NULL;
    wifc_settings settings;
    wifc_line *line = NULL;
    uint32_t model = 0, lines = 0, type = 0, missing = 0, id = 0, ltype = 0;
    const wifc_value *args = NULL;
    size_t nargs = 0;
    int calls = 0;
    stats s;
    char kind;
    unsigned long value;
    uint32_t types[64];
    size_t ntypes = 0, i;
    source src;
    uint32_t model2 = 0;
    unsigned long long full_hash;
    unsigned long edits[256][2];
    size_t nedits = 0;

    if (argc < 2) { fprintf(stderr, "usage: %s file.ifc [request file]\n", argv[0]); return 2; }
    f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = (unsigned char *)malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, f) != (size_t)size) { fclose(f); return 2; }
    fclose(f);

    if (wifc_abi_version() != WIFC_ABI_VERSION) return 1;
    if (wifc_last_error(NULL) == NULL) return 1;

    /* error paths and messages */
    if (wifc_api_create(NULL) != WIFC_ERROR_INVALID_ARGUMENT) return 1;
    CHECK(wifc_api_create(&api), WIFC_OK);
    CHECK(wifc_model_line_count(api, 12345, &lines), WIFC_ERROR_INVALID_MODEL);
    if (strstr(wifc_last_error(api), "12345") == NULL) { fprintf(stderr, "message: %s\n", wifc_last_error(api)); return 1; }
    CHECK(wifc_model_open_buffer(api, NULL, 10, NULL, &model), WIFC_ERROR_INVALID_ARGUMENT);
    CHECK(wifc_model_open_buffer(api, (const uint8_t *)"not an IFC file", 15, NULL, &model), WIFC_ERROR_PARSE);
    if (wifc_last_error(api)[0] == 0) return 1;
    wifc_settings_default(&settings);
    settings.circle_segments = 2;
    CHECK(wifc_model_open_buffer(api, data, (size_t)size, &settings, &model), WIFC_ERROR_INVALID_ARGUMENT);

    /* the file, with the default settings given explicitly; they must match the JS API's defaults */
    wifc_settings_default(&settings);
    CHECK(wifc_model_open_buffer(api, data, (size_t)size, &settings, &model), WIFC_OK);
    if (wifc_last_error(api)[0] != 0) return 1;
    CHECK(wifc_model_line_count(api, model, &lines), WIFC_OK);
    CHECK(wifc_model_line_type(api, model, 1, &type), WIFC_OK);
    CHECK(wifc_model_line_type(api, model, 0xFFFFFFF0u, &missing), WIFC_OK);
    if (missing != 0) return 1;
    CHECK(wifc_model_get_line(api, model, 0xFFFFFFF0u, &line), WIFC_ERROR_NOT_FOUND);
    CHECK(wifc_model_get_header_line(api, model, 12345, &line), WIFC_ERROR_NOT_FOUND);
    CHECK(wifc_model_get_mesh(api, model, 0xFFFFFFF0u, on_mesh, &s), WIFC_ERROR_NOT_FOUND);
    CHECK(wifc_model_stream_meshes(api, model, NULL, NULL), WIFC_ERROR_INVALID_ARGUMENT);

    CHECK(wifc_model_stream_meshes(api, model, stop_at_first, &calls), WIFC_ERROR_ABORTED);
    if (calls != 1) return 1;

    stats_init(&s);
    CHECK(wifc_model_stream_meshes(api, model, on_mesh, &s), WIFC_OK);
    printf("{\"lines\":%u,\"type\":%u,\"products\":%lu,\"geometries\":%lu,\"triangles\":%llu,\"hash\":\"%016llx\"}\n",
           lines, type, s.products, s.geometries, s.triangles, s.hash);
    full_hash = s.hash;
    if (print_ids(api, model, 0, 0)) return 1;

    /* the same file through a read callback gives the same meshes */
    src.data = data; src.size = (size_t)size; src.reads = 0;
    CHECK(wifc_model_open_callback(api, NULL, NULL, NULL, &model2), WIFC_ERROR_INVALID_ARGUMENT);
    CHECK(wifc_model_open_callback(api, read_source, &src, NULL, &model2), WIFC_OK);
    stats_init(&s);
    CHECK(wifc_model_stream_meshes(api, model2, on_mesh, &s), WIFC_OK);
    if (s.hash != full_hash || src.reads == 0) { fprintf(stderr, "callback open differs\n"); return 1; }
    CHECK(wifc_model_close(api, model2), WIFC_OK);

    if (argc > 2)
    {
        req = fopen(argv[2], "r");
        if (!req) { fprintf(stderr, "cannot open %s\n", argv[2]); return 2; }
        while (fscanf(req, " %c %lu", &kind, &value) == 2)
        {
            if (kind == 'L' || kind == 'H')
            {
                if (kind == 'L') CHECK(wifc_model_get_line(api, model, (uint32_t)value, &line), WIFC_OK);
                else CHECK(wifc_model_get_header_line(api, model, (uint32_t)value, &line), WIFC_OK);
                CHECK(wifc_line_get(line, &id, &ltype, &args, &nargs), WIFC_OK);
                if (kind == 'L') printf("LINE %u %u ", id, ltype);
                else printf("HEADER %u ", ltype);
                put_list(stdout, args, nargs, 0, 0);
                printf("\n");
                CHECK(wifc_line_free(line), WIFC_OK);
            }
            else if (kind == 'P')
            {
                stats_init(&s);
                CHECK(wifc_model_get_mesh(api, model, (uint32_t)value, on_mesh, &s), WIFC_OK);
                printf("MESH %lu %lu %016llx\n", value, s.geometries, s.hash);
            }
            else if (kind == 'T' && ntypes < 64)
            {
                types[ntypes++] = (uint32_t)value;
            }
            else if ((kind == 'E' || kind == 'D' || kind == 'C' || kind == 'W') && nedits < 256)
            {
                edits[nedits][0] = (unsigned long)kind;
                edits[nedits][1] = value;
                nedits++;
            }
        }
        fclose(req);
        for (i = 0; i < ntypes; i++)
            if (print_ids(api, model, 1, types[i])) return 1;
        if (ntypes)
        {
            stats_init(&s);
            CHECK(wifc_model_stream_meshes_of_types(api, model, types, ntypes, on_mesh, &s), WIFC_OK);
            printf("TYPES %lu %016llx\n", s.products, s.hash);
        }
    }

    if (argc > 3)
    {
        wifc_value bad;
        out_buffer saved = {NULL, 0, 0};
        /* writing errors leave the model unchanged */
        memset(&bad, 0, sizeof(bad));
        bad.kind = WIFC_VALUE_ENUM;
        bad.text = "NOT AN ENUM";
        bad.text_length = strlen(bad.text);
        CHECK(wifc_model_write_line(api, model, 1, 12345u, NULL, 0), WIFC_ERROR_INVALID_ARGUMENT);
        CHECK(wifc_model_write_line(api, model, 1, type, &bad, 1), WIFC_ERROR_INVALID_ARGUMENT);
        if (strstr(wifc_last_error(api), "ENUM") == NULL) return 1;
        CHECK(wifc_model_delete_line(api, model, 0xFFFFFFF0u), WIFC_ERROR_NOT_FOUND);
        CHECK(wifc_model_save(api, model, NULL, NULL), WIFC_ERROR_INVALID_ARGUMENT);
        CHECK(wifc_model_save_to_file(api, model, NULL), WIFC_ERROR_INVALID_ARGUMENT);
        CHECK(wifc_model_write_header_line(api, model, 12345u, NULL, 0), WIFC_ERROR_INVALID_ARGUMENT);

        for (i = 0; i < nedits; i++)
        {
            const char kindEdit = (char)edits[i][0];
            const uint32_t target = (uint32_t)edits[i][1];
            if (kindEdit == 'E' || kindEdit == 'W')
            {
                wifc_value *copy;
                char **texts;
                size_t k;
                if (kindEdit == 'E') CHECK(wifc_model_get_line(api, model, target, &line), WIFC_OK);
                else CHECK(wifc_model_get_header_line(api, model, target, &line), WIFC_OK);
                CHECK(wifc_line_get(line, &id, &ltype, &args, &nargs), WIFC_OK);
                copy = (wifc_value *)malloc((nargs ? nargs : 1) * sizeof(wifc_value));
                texts = (char **)calloc(nargs ? nargs : 1, sizeof(char *));
                for (k = 0; k < nargs; k++)
                {
                    copy[k] = args[k]; /* children still point into the line, which is alive until freed */
                    if (args[k].kind == WIFC_VALUE_STRING)
                    {
                        texts[k] = (char *)malloc(args[k].text_length + 8);
                        memcpy(texts[k], args[k].text, args[k].text_length);
                        memcpy(texts[k] + args[k].text_length, " edited", 8);
                        copy[k].text = texts[k];
                        copy[k].text_length = args[k].text_length + 7;
                    }
                }
                if (kindEdit == 'E') CHECK(wifc_model_write_line(api, model, target, ltype, copy, nargs), WIFC_OK);
                else CHECK(wifc_model_write_header_line(api, model, target, copy, nargs), WIFC_OK);
                for (k = 0; k < nargs; k++) free(texts[k]);
                free(texts);
                free(copy);
                CHECK(wifc_line_free(line), WIFC_OK);
                if (kindEdit == 'E') printf("EDITED %u\n", target);
                else printf("HEADEREDITED %u\n", target);
            }
            else if (kindEdit == 'D')
            {
                CHECK(wifc_model_delete_line(api, model, target), WIFC_OK);
                printf("DELETED %u\n", target);
            }
            else
            {
                wifc_value coords[3], list;
                uint32_t created = 0;
                memset(coords, 0, sizeof(coords));
                memset(&list, 0, sizeof(list));
                coords[0].kind = WIFC_VALUE_REAL; coords[0].real = 1.5;
                coords[1].kind = WIFC_VALUE_REAL; coords[1].real = -2;
                coords[2].kind = WIFC_VALUE_REAL; coords[2].text = "3.25"; coords[2].text_length = 4;
                list.kind = WIFC_VALUE_SET; list.children = coords; list.child_count = 3;
                CHECK(wifc_model_create_line(api, model, target, &list, 1, &created), WIFC_OK);
                printf("CREATED %u\n", created);
            }
        }
        CHECK(wifc_model_save(api, model, collect, &saved), WIFC_OK);
        f = fopen(argv[3], "wb");
        if (!f || fwrite(saved.data, 1, saved.size, f) != saved.size) { fprintf(stderr, "cannot write %s\n", argv[3]); return 2; }
        fclose(f);
        printf("SAVED %lu\n", (unsigned long)saved.size);
        {
            /* the same model through wifc_model_save_to_file: to an in-memory FILE and to a file on disk */
            char *mem = NULL, *path;
            size_t memSize = 0, readSize = 0;
            unsigned char *back;
#ifdef _WIN32
            /* no open_memstream on Windows: an anonymous temporary file, read back */
            FILE *memFile = tmpfile();
            if (!memFile) return 2;
            CHECK(wifc_model_save_to_file(api, model, memFile), WIFC_OK);
            fflush(memFile);
            memSize = (size_t)ftell(memFile);
            rewind(memFile);
            mem = (char *)malloc(memSize + 1);
            if (!mem || fread(mem, 1, memSize, memFile) != memSize) return 2;
            fclose(memFile);
#else
            FILE *memFile = open_memstream(&mem, &memSize);
            if (!memFile) return 2;
            CHECK(wifc_model_save_to_file(api, model, memFile), WIFC_OK);
            fclose(memFile);
#endif
            if (memSize != saved.size || memcmp(mem, saved.data, memSize) != 0) { fprintf(stderr, "in-memory FILE save differs\n"); return 1; }
            free(mem);
            path = (char *)malloc(strlen(argv[3]) + 6);
            strcpy(path, argv[3]);
            strcat(path, ".file");
            f = fopen(path, "wb");
            if (!f) return 2;
            CHECK(wifc_model_save_to_file(api, model, f), WIFC_OK);
            fclose(f);
            f = fopen(path, "rb");
            back = (unsigned char *)malloc(saved.size + 1);
            readSize = fread(back, 1, saved.size + 1, f);
            fclose(f);
            if (readSize != saved.size || memcmp(back, saved.data, saved.size) != 0) { fprintf(stderr, "FILE save differs\n"); return 1; }
            free(back);
            free(path);
            printf("SAVEDFILE %lu\n", (unsigned long)readSize);
        }
        free(saved.data);
    }

    /* a line stays readable after its model is closed */
    CHECK(wifc_model_get_header_line(api, model, 1109904537u /* FILE_SCHEMA */, &line), WIFC_OK);
    CHECK(wifc_model_close(api, model), WIFC_OK);
    CHECK(wifc_line_get(line, &id, &ltype, &args, &nargs), WIFC_OK);
    if (nargs != 1 || args[0].kind != WIFC_VALUE_SET || args[0].child_count < 1 || args[0].children[0].kind != WIFC_VALUE_STRING) return 1;
    CHECK(wifc_line_free(line), WIFC_OK);
    CHECK(wifc_model_close(api, model), WIFC_ERROR_INVALID_MODEL);
    CHECK(wifc_api_destroy(api), WIFC_OK);
    free(data); /* the source may be freed once its models are closed */
    return 0;
}
