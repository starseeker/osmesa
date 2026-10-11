/* SPDX-License-Identifier: MIT
 * Compiled into a private renderer only. Capture is never enabled in a timed
 * run. Clear boundaries select one complete frame, and ordered submissions
 * retain the real post-clip, prepared window coordinates used by Obol.
 */
#include "trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned frame;
static FILE *geometry;

void
prototype_trace_clear(unsigned width, unsigned height)
{
    const char *prefix = getenv("OSMESA_PROTOTYPE_CAPTURE");
    const char *selected = getenv("OSMESA_PROTOTYPE_FRAME");
    const unsigned wanted = selected ? (unsigned) strtoul(selected, NULL, 10) : 1;
    char path[4096];
    ++frame;
    if (geometry) { fclose(geometry); geometry = NULL; }
    if (prefix && frame == wanted) {
        struct prototype_geometry_header h = {0x54494c45, width, height, frame};
        snprintf(path, sizeof(path), "%s.geometry", prefix);
        geometry = fopen(path, "wb");
        if (!geometry || fwrite(&h, sizeof(h), 1, geometry) != 1) abort();
    }
}

void
prototype_trace_triangles(const float *vertices, unsigned stride,
    const unsigned *elements, unsigned count, float backface, float cull)
{
    unsigned i, j;
    if (!geometry) return;
    for (i = 0; i + 2 < count; i += 3) {
        struct prototype_triangle triangle;
        triangle.backface = backface;
        triangle.cull = cull;
        for (j = 0; j < 3; ++j)
            memcpy(triangle.win[j], vertices + stride *
                (elements ? elements[i + j] : i + j), sizeof(triangle.win[j]));
        if (fwrite(&triangle, sizeof(triangle), 1, geometry) != 1) abort();
    }
    fflush(geometry);
}

void
prototype_trace_kernel(const struct mesa_kernel *k, const float (*values)[4])
{
    static const struct mesa_kernel *seen[32];
    static unsigned count;
    const char *prefix = getenv("OSMESA_PROTOTYPE_CAPTURE");
    const char *selected = getenv("OSMESA_PROTOTYPE_FRAME");
    const unsigned wanted = selected ? (unsigned) strtoul(selected, NULL, 10) : 1;
    struct prototype_kernel_header h;
    unsigned i;
    char path[4096];
    FILE *out;
    if (!prefix || frame != wanted || !k->native_code || k->target != GL_FRAGMENT_PROGRAM_ARB ||
        k->texture_count || k->output_count != 1 ||
        k->output_attributes[0] != FRAG_RESULT_COLR) return;
    for (i = 0; i < count; ++i) if (seen[i] == k) return;
    if (count == 32) abort();
    seen[count] = k;
    memset(&h, 0, sizeof(h));
    h.magic = 0x53494d44;
    h.count = k->count; h.uniform_count = k->uniform_count;
    h.input_count = k->input_count; h.input_groups = k->input_group_count;
    h.guards = k->guards != NULL; h.stages = k->stage_count;
    h.derivatives = k->derivatives; h.quad = k->quad;
    memcpy(h.output, k->output[FRAG_RESULT_COLR], sizeof(h.output));
    snprintf(path, sizeof(path), "%s.kernel-%u", prefix, count++);
    out = fopen(path, "wb");
    if (!out) abort();
#define WRITE(data, size, n) do { if (fwrite(data, size, n, out) != (n)) abort(); } while (0)
    WRITE(&h, sizeof(h), 1);
    WRITE(k->nodes, sizeof(*k->nodes), k->count);
    WRITE(k->schedule, sizeof(*k->schedule), k->count);
    if (h.guards) {
        WRITE(k->guards, sizeof(*k->guards), k->count);
        WRITE(k->guard_end, sizeof(*k->guard_end), k->count);
    }
    WRITE(k->input_groups, sizeof(*k->input_groups), k->input_group_count);
    /* Only range boundaries are serialized, never executable addresses. */
    for (i = 0; i < k->stage_count; ++i) {
        const unsigned range[3] = {k->stages[i].first, k->stages[i].end,
                                   k->stages[i].texture};
        WRITE(range, sizeof(unsigned), 3);
    }
    WRITE(values, sizeof(*values), k->count);
#undef WRITE
    if (fclose(out)) abort();
}
