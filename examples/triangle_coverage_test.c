/* SPDX-License-Identifier: MIT
 * Compare the production edge walker's span stream with early empty-row
 * rejection enabled and disabled. Exercise both coordinate formats without
 * duplicating their rounding rules or depending on framebuffer quantization.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "main/glheader.h"
#include "main/imports.h"
#include "main/macros.h"
#include "swrast/s_context.h"

struct coverage {
    GLuint count, pixels;
    GLint spans[64][4];
};

static struct coverage result;
static GLuint setups;

static void
record_span(const SWspan *span)
{
    GLint *row;
    if (result.count == 64) {
        fprintf(stderr, "coverage fixture exceeded its row bound\n");
        exit(1);
    }
    row = result.spans[result.count++];
    row[0] = span->x;
    row[1] = span->y;
    row[2] = span->end;
    row[3] = span->facing;
    result.pixels += span->end;
}

#define NAME fixed_triangle
#define SETUP_CODE ++setups;
#define RENDER_SPAN(span) record_span(&span);
#include "swrast/s_tritemp.h"

#undef TRIANGLE_WALK_DOUBLE
#define TRIANGLE_WALK_DOUBLE 1
#define NAME double_triangle
#define SETUP_CODE ++setups;
#define RENDER_SPAN(span) record_span(&span);
#include "swrast/s_tritemp.h"

static int
compare(GLcontext *ctx, swrast_tri_func triangle, const GLfloat xy[6],
        unsigned permutation, unsigned *skipped)
{
    static const unsigned order[6][3] = {
        {0, 1, 2}, {1, 2, 0}, {2, 0, 1},
        {0, 2, 1}, {2, 1, 0}, {1, 0, 2}
    };
    SWvertex vertices[3];
    struct coverage reference;
    unsigned i, referenceSetups;
    memset(vertices, 0, sizeof(vertices));
    for (i = 0; i < 3; ++i) {
        const unsigned v = order[permutation][i];
        vertices[i].win[0] = xy[2*v];
        vertices[i].win[1] = xy[2*v+1];
    }
    SWRAST_CONTEXT(ctx)->EmptyTriangleCullDisabled = GL_TRUE;
    memset(&result, 0, sizeof(result));
    setups = 0;
    triangle(ctx, vertices, vertices + 1, vertices + 2);
    reference = result;
    referenceSetups = setups;
    SWRAST_CONTEXT(ctx)->EmptyTriangleCullDisabled = GL_FALSE;
    memset(&result, 0, sizeof(result));
    setups = 0;
    triangle(ctx, vertices, vertices + 1, vertices + 2);
    if (memcmp(&reference, &result, sizeof(result)) || setups > referenceSetups) {
        fprintf(stderr, "coverage changed at permutation %u: "
                "(%g,%g) (%g,%g) (%g,%g)\n", permutation,
                xy[0], xy[1], xy[2], xy[3], xy[4], xy[5]);
        return 1;
    }
    *skipped += referenceSetups - setups;
    return 0;
}

int main(void)
{
    static GLcontext ctx;
    static SWcontext swrast;
    static const GLfloat shapes[][6] = {
        { .9f, .3f, 1.2f, .3f, .9f, .8f }, /* One row, no pixel centers. */
        { .2f, .2f, .9f, .2f, .2f, .9f }, /* Exactly one interior sample. */
        { 0, 0, 1, .125f, .125f, 1 },
        { 0, 0, 1, .875f, 0, 1 },
        { 0, 0, 1, 1, 0, 1 },
        { 0, 0, 8, .5f, .125f, .875f },
        { 0, 0, .25f, 8, .5f, 0 },
        { 0, 0, 1, 1, 2, 2 }
    };
    static const swrast_tri_func triangles[] = { fixed_triangle, double_triangle };
    unsigned mode, shape, x, y, winding, i;
    uint32_t state = UINT32_C(0x41a72c9b);
    ctx.swrast_context = &swrast;
    swrast._BackfaceSign = 1.0f;
    for (mode = 0; mode < 2; ++mode) {
        unsigned skipped = 0, cases = 0;
        /* Analytically unambiguous cases also check the fixture itself. */
        for (shape = 0; shape < 2; ++shape) {
            unsigned rejected = 0;
            if (compare(&ctx, triangles[mode], shapes[shape], 0, &rejected) ||
                result.pixels != shape || rejected != !shape) return 1;
        }
        /* Slide edges across half-pixel and fixed-point snap boundaries.
         * Reordered vertices exercise both directions and empty halves. */
        for (shape = 0; shape < sizeof(shapes)/sizeof(shapes[0]); ++shape)
            for (y = 0; y < 64; ++y)
                for (x = 0; x < 64; ++x)
                    for (winding = 0; winding < 6; ++winding) {
                        GLfloat xy[6];
                        for (i = 0; i < 3; ++i) {
                            xy[2*i] = shapes[shape][2*i] + x/32.0f - .75f;
                            xy[2*i+1] = shapes[shape][2*i+1] + y/32.0f - .75f;
                        }
                        if (compare(&ctx, triangles[mode], xy, winding, &skipped)) return 1;
                        ++cases;
                    }
        /* Unrelated endpoint fractions catch slope-rounding interactions.
         * Include culling in either direction and negative window positions. */
        for (i = 0; i < 100000; ++i) {
            GLfloat xy[6];
            unsigned c;
            for (c = 0; c < 6; ++c) {
                state = state*UINT32_C(1664525) + UINT32_C(1013904223);
                xy[c] = (GLfloat) ((state >> 8) & 1023)/128.0f - 2.0f;
            }
            swrast._BackfaceCullSign = (GLfloat) ((int) (i % 3) - 1);
            if (compare(&ctx, triangles[mode], xy, i % 6, &skipped)) return 1;
            ++cases;
        }
        swrast._BackfaceCullSign = 0.0f;
        if (!skipped) return 1;
        printf("%s: %u identical span streams, %u empty setups skipped\n",
               mode ? "double" : "fixed", cases, skipped);
    }
    return 0;
}
