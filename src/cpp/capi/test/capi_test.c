/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */

/* Test program for the C API: opens an IFC file, checks the error paths, streams all meshes and prints, as one
 * JSON line, the line count, the type of a line, and the number of products, geometries and triangles with an
 * FNV-1a hash of the mesh data (product ID, geometry ID, colour, transform, vertices, indices, in streaming order),
 * so that the result can be compared with the JS API.
 * Usage: web-ifc-capi-test <file.ifc> [express ID of a line to report]   (exit code 0 on success) */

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

static int stop_at_first(uint32_t product, const wifc_placed_geometry *geometries, size_t count, void *user)
{
    (void)product; (void)geometries; (void)count;
    (*(int *)user)++;
    return 1;
}

#define CHECK(expr, expected) do { wifc_status st_ = (expr); if (st_ != (expected)) { fprintf(stderr, "%s returned %d, expected %d\n", #expr, (int)st_, (int)(expected)); return 1; } } while (0)

int main(int argc, char **argv)
{
    FILE *f;
    long size;
    unsigned char *data;
    wifc_api *api = NULL;
    uint32_t model = 0, lines = 0, type = 0, queried = 1, missing = 0;
    int calls = 0;
    stats s;

    if (argc < 2) { fprintf(stderr, "usage: %s file.ifc [expressID]\n", argv[0]); return 2; }
    if (argc > 2) queried = (uint32_t)strtoul(argv[2], NULL, 10);
    f = fopen(argv[1], "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = (unsigned char *)malloc((size_t)size);
    if (!data || fread(data, 1, (size_t)size, f) != (size_t)size) { fclose(f); return 2; }
    fclose(f);

    if (wifc_abi_version() != WIFC_ABI_VERSION) return 1;

    /* error paths */
    CHECK(wifc_api_create(NULL), WIFC_ERROR_INVALID_ARGUMENT);
    CHECK(wifc_api_create(&api), WIFC_OK);
    CHECK(wifc_model_line_count(api, 12345, &lines), WIFC_ERROR_INVALID_MODEL);
    CHECK(wifc_model_open_buffer(api, NULL, 10, NULL, &model), WIFC_ERROR_INVALID_ARGUMENT);
    CHECK(wifc_model_open_buffer(api, (const uint8_t *)"not an IFC file", 15, NULL, &model), WIFC_ERROR_PARSE);

    /* the file, with default settings, which must match the JS API's defaults */
    CHECK(wifc_model_open_buffer(api, data, (size_t)size, NULL, &model), WIFC_OK);
    free(data); /* the buffer is only read during the call */
    CHECK(wifc_model_line_count(api, model, &lines), WIFC_OK);
    CHECK(wifc_model_line_type(api, model, queried, &type), WIFC_OK);
    CHECK(wifc_model_line_type(api, model, 0xFFFFFFF0u, &missing), WIFC_OK);
    if (missing != 0) { fprintf(stderr, "type of a missing line is %u\n", missing); return 1; }

    CHECK(wifc_model_stream_meshes(api, model, stop_at_first, &calls), WIFC_ERROR_ABORTED);
    if (calls != 1) { fprintf(stderr, "callback called %d times after asking to stop\n", calls); return 1; }

    memset(&s, 0, sizeof(s));
    s.hash = 14695981039346656037ULL;
    CHECK(wifc_model_stream_meshes(api, model, on_mesh, &s), WIFC_OK);

    CHECK(wifc_model_close(api, model), WIFC_OK);
    CHECK(wifc_model_close(api, model), WIFC_ERROR_INVALID_MODEL);
    CHECK(wifc_api_destroy(api), WIFC_OK);

    printf("{\"lines\":%u,\"type\":%u,\"products\":%lu,\"geometries\":%lu,\"triangles\":%llu,\"hash\":\"%016llx\"}\n",
           lines, type, s.products, s.geometries, s.triangles, s.hash);
    return 0;
}
