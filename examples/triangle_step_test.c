/* SPDX-License-Identifier: MIT
 * Compare actual edge-walker spans and interpolation bits with final-row
 * stepping enabled and disabled, individually and in ordered batches.
 * The major edge must carry its state across a bottom/top transition even
 * when the left edge changes; a new triangle must reset that state.
 */
#include <float.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "main/glheader.h"
#include "main/imports.h"
#include "main/macros.h"
#include "swrast/s_context.h"
#include "swrast/s_compact.h"

static GLuint reference[64][80];
static GLuint rows, referenceRows, setups, cleanups;
static GLboolean checking, failed, shaderOnly;

static void
record_span(GLcontext *ctx, const SWspan *span)
{
    const SWcontext *swrast = SWRAST_CONTEXT(ctx);
    GLuint values[80], used = 0, a, c;
    if (rows == 64) {
        fprintf(stderr, "step fixture exceeded its row bound\n");
        exit(1);
    }
    /* Float fields are copied as bits, including signs of zero. Do not
     * compare unused span fields or structure padding. */
#define SAVE(field) do { memcpy(values + used++, &span->field, sizeof(GLuint)); } while (0)
    SAVE(x); SAVE(y); SAVE(end); SAVE(facing); SAVE(interpMask);
    SAVE(z); SAVE(zStep);
    if (!shaderOnly) {
        SAVE(index); SAVE(indexStep);
        SAVE(red); SAVE(redStep); SAVE(green); SAVE(greenStep);
        SAVE(blue); SAVE(blueStep); SAVE(alpha); SAVE(alphaStep);
        SAVE(specRed); SAVE(specRedStep); SAVE(specGreen); SAVE(specGreenStep);
        SAVE(specBlue); SAVE(specBlueStep);
    }
    SAVE(attrStart[FRAG_ATTRIB_WPOS][3]);
    SAVE(attrStepX[FRAG_ATTRIB_WPOS][3]);
    SAVE(attrStepY[FRAG_ATTRIB_WPOS][3]);
    SAVE(attrStepX[FRAG_ATTRIB_WPOS][2]);
    SAVE(attrStepY[FRAG_ATTRIB_WPOS][2]);
    if (!shaderOnly) {
        SAVE(attrStart[FRAG_ATTRIB_FOGC][0]);
        SAVE(attrStepX[FRAG_ATTRIB_FOGC][0]);
        SAVE(attrStepY[FRAG_ATTRIB_FOGC][0]);
    }
    for (a = 0; a < swrast->_NumActiveAttribs; ++a) {
        const GLuint attr = swrast->_ActiveAttribs[a];
        for (c = 0; c < 4; ++c) {
            SAVE(attrStart[attr][c]);
            SAVE(attrStepX[attr][c]);
            SAVE(attrStepY[attr][c]);
        }
    }
#undef SAVE
    if (checking) {
        if (rows >= referenceRows || memcmp(reference[rows], values, used * sizeof(GLuint)))
            failed = GL_TRUE;
    } else memcpy(reference[rows], values, used * sizeof(GLuint));
    ++rows;
}

#define NAME fixed_triangle
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_SPEC 1
#define INTERP_INDEX 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME fixed_triangle_batch
#define TRIANGLE_BATCH 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_SPEC 1
#define INTERP_INDEX 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"
#endif

#undef TRIANGLE_WALK_DOUBLE
#define TRIANGLE_WALK_DOUBLE 1
#define NAME double_triangle
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_SPEC 1
#define INTERP_INDEX 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME double_triangle_batch
#define TRIANGLE_BATCH 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_FOG 1
#define INTERP_RGB 1
#define INTERP_ALPHA 1
#define INTERP_SPEC 1
#define INTERP_INDEX 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"
#endif

/* Shader-only walkers compare identical arithmetic across full records
 * and packed float arrays, including nonconsecutive attributes. */
#undef TRIANGLE_WALK_DOUBLE
#define TRIANGLE_WALK_DOUBLE 0
#define NAME fixed_shader_triangle
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME fixed_compact_batch
#define TRIANGLE_BATCH 1
#define TRIANGLE_COMPACT 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"
#endif

#if SWRAST_PREPARED_COMPACT_COORDS
#define NAME fixed_prepared_batch
#define TRIANGLE_BATCH 1
#define TRIANGLE_COMPACT 1
#define TRIANGLE_PREPARED 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"
#endif

#undef TRIANGLE_WALK_DOUBLE
#define TRIANGLE_WALK_DOUBLE 1
#define NAME double_shader_triangle
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME double_compact_batch
#define TRIANGLE_BATCH 1
#define TRIANGLE_COMPACT 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"
#endif

typedef void (*compact_func)(GLcontext *, const GLfloat *, const GLuint *, GLuint);
typedef void (*batch_func)(GLcontext *, const SWvertex *, const GLuint *, GLuint);

static int
compare(GLcontext *ctx, swrast_tri_func triangle, batch_func batch,
        compact_func compact, compact_func prepared, const GLfloat xy[6],
        GLuint permutation, GLuint variant)
{
    static const GLuint order[6][3] = {
        {0, 1, 2}, {1, 2, 0}, {2, 0, 1},
        {0, 2, 1}, {2, 1, 0}, {1, 0, 2}
    };
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    static const GLuint elements[14] = {0, 0, 0, 0, 1, 2, 2, 2, 2, 2, 1, 0, 99, 99};
    SWvertex vertices[3], consecutive[14];
    GLfloat packed[3 * 16], consecutivePacked[14 * 16];
    GLfloat preparedPacked[3 * 16], preparedConsecutive[14 * 16];
    GLuint stride;
    GLuint i, a, c, side, referenceSetups = 0;
    memset(vertices, 0, sizeof(vertices));
    ctx->Light.ShadeModel = variant & 1 ? GL_FLAT : GL_SMOOTH;
    ctx->DrawBuffer->Visual.depthBits = variant & 2 ? 16 : 24;
    ctx->DrawBuffer->_DepthMaxF = variant & 2 ? 65535.0f : 16777215.0f;
    swrast->_NumActiveAttribs = (variant >> 3) & 3;
    stride = 4 * (1 + swrast->_NumActiveAttribs);
    for (i = 0; i < 3; ++i) {
        const GLuint v = order[permutation][i];
        vertices[i].win[0] = xy[2*v];
        vertices[i].win[1] = xy[2*v+1];
        vertices[i].win[2] = (0.2f + xy[2*v] / 512.0f + xy[2*v+1] / 1024.0f) *
                            ctx->DrawBuffer->_DepthMaxF;
        vertices[i].win[3] = variant & 4 ? 1.0f : .25f + v * .125f;
        vertices[i].index = 1 + v;
        vertices[i].attrib[FRAG_ATTRIB_FOGC][0] = v * .25f;
        for (c = 0; c < 4; ++c) {
            /* Keep fixed-point color gradients representable in slivers;
             * the test targets row transitions, not conversion overflow. */
            const GLfloat scale = CHAN_BITS == 32 ? .125f : 1.0f;
            vertices[i].color[c] = (GLchan) ((v + c + 1) * scale);
            vertices[i].specular[c] = (GLchan) ((3 - v + c) * scale);
        }
        for (a = 0; a < swrast->_NumActiveAttribs; ++a)
            for (c = 0; c < 4; ++c)
                vertices[i].attrib[swrast->_ActiveAttribs[a]][c] =
                    ((GLint) (v * 7 + c * 3 + a) - 9) / 16.0f;
    }
    /* Alternate rejected and covered triangles, including reversed winding.
     * Poisoned trailing indices must not be consumed. The batch uses the
     * same span scratch for both covered triangles, exposing stale fields. */
    for (i = 0; i < 12; ++i) consecutive[i] = vertices[elements[i]];
    memset(consecutive + 12, 0xff, 2 * sizeof(SWvertex));
    if (compact) {
        for (i = 0; i < 3; ++i) {
            memcpy(packed + i * stride, vertices[i].win, 4 * sizeof(GLfloat));
            for (a = 0; a < swrast->_NumActiveAttribs; ++a)
                memcpy(packed + i * stride + 4 * (a + 1),
                       vertices[i].attrib[swrast->_ActiveAttribs[a]],
                       4 * sizeof(GLfloat));
        }
        for (i = 0; i < 12; ++i)
            memcpy(consecutivePacked + i * stride, packed + elements[i] * stride,
                   stride * sizeof(GLfloat));
        memset(consecutivePacked + 12 * stride, 0xff, 2 * stride * sizeof(GLfloat));
    }
    if (prepared) {
        memcpy(preparedPacked, packed, 3 * stride * sizeof(GLfloat));
        memcpy(preparedConsecutive, consecutivePacked, 14 * stride * sizeof(GLfloat));
        if (!sw_prepare_compact_coordinates(preparedPacked, stride, 3) ||
            !sw_prepare_compact_coordinates(preparedConsecutive, stride, 12)) return 1;
        for (i = 0; i < 12; ++i)
            if (memcmp(preparedConsecutive + i * stride + 2,
                       consecutivePacked + i * stride + 2,
                       (stride - 2) * sizeof(GLfloat))) return 1;
        if (memcmp(preparedConsecutive + 12 * stride, consecutivePacked + 12 * stride,
                   2 * stride * sizeof(GLfloat))) return 1;
    }
    failed = GL_FALSE;
    for (side = 0; side < (prepared ? 10u : batch || compact ? 6u : 2u); ++side) {
        swrast->FinalRowSkipDisabled = !(side & 1);
        checking = side;
        rows = setups = cleanups = 0;
        if (side < 2) {
            triangle(ctx, vertices, vertices + 1, vertices + 2);
            triangle(ctx, vertices + 2, vertices + 1, vertices);
        } else if (side >= 6) {
            prepared(ctx, side < 8 ? preparedPacked : preparedConsecutive,
                     side < 8 ? elements : NULL, 12 + variant % 3);
        } else if (compact) {
            compact(ctx, side < 4 ? packed : consecutivePacked,
                    side < 4 ? elements : NULL, 12 + variant % 3);
        } else if (side < 4) {
            batch(ctx, vertices, elements, 12 + variant % 3);
        } else {
            batch(ctx, consecutive, NULL, 12 + variant % 3);
        }
        if (setups != cleanups) failed = GL_TRUE;
        if (!side) {
            referenceRows = rows;
            referenceSetups = setups;
        } else if (rows != referenceRows || setups != referenceSetups) failed = GL_TRUE;
    }
    if (failed)
        fprintf(stderr, "span/interpolation changed, permutation=%u variant=%u: "
                "(%g,%g) (%g,%g) (%g,%g)\n", permutation, variant,
                xy[0], xy[1], xy[2], xy[3], xy[4], xy[5]);
    return failed;
}

/* Exhaust the stored coordinate domain, including both signed endpoints.
 * Rounding mode cannot alter an exactly representable conversion. */
static int
check_prepared_coordinate_range(void)
{
#if SWRAST_PREPARED_COMPACT_COORDS
    const GLfixed step = FIXED_ONE / (1 << SUB_PIXEL_BITS);
    const GLfixed last = INT_MAX & ~(step - 1);
    GLfixed value = INT_MIN;
    if (sizeof(GLfixed) != 4) return 0;
    for (;;) {
        const GLfloat packed = (GLfloat) value;
        if ((GLfixed) packed != value) return 1;
        if (value == last) break;
        value += step;
    }
#endif
    return 0;
}

int main(void)
{
    static GLcontext ctx;
    static SWcontext swrast;
    static struct gl_framebuffer fb;
    static const GLfloat shapes[][6] = {
        {.9f, .3f, 1.2f, .3f, .9f, .8f},
        {.2f, .2f, .9f, .2f, .2f, .9f},
        {0, 0, 1, .125f, .125f, 1},
        {0, 0, 1, .875f, 0, 1},
        {0, 0, 1, 1, 0, 1},
        {0, 0, 8, .5f, .125f, .875f},
        {0, 0, .25f, 8, .5f, 0},
        {0, 0, 4, 2, 1, 8},
        {0, 0, 1, 1, 2, 2}
    };
    static const swrast_tri_func triangles[] = {fixed_triangle, double_triangle,
                                               fixed_shader_triangle, double_shader_triangle};
#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
    static const batch_func batches[] = {fixed_triangle_batch, double_triangle_batch, NULL, NULL};
    static const compact_func compacts[] = {NULL, NULL, fixed_compact_batch, double_compact_batch};
#else
    static const batch_func batches[] = {NULL, NULL, NULL, NULL};
    static const compact_func compacts[] = {NULL, NULL, NULL, NULL};
#endif
#if SWRAST_PREPARED_COMPACT_COORDS
    static const compact_func prepared[] = {NULL, NULL, fixed_prepared_batch, NULL};
#else
    static const compact_func prepared[] = {NULL, NULL, NULL, NULL};
#endif
    uint32_t state = UINT32_C(0x14ac9563);
    GLuint mode, shape, x, y, permutation, i;
    if (check_prepared_coordinate_range()) return 1;
    ctx.swrast_context = &swrast;
    ctx.DrawBuffer = &fb;
    swrast._BackfaceSign = 1.0f;
    swrast._ActiveAttribs[0] = FRAG_ATTRIB_TEX0;
    swrast._ActiveAttribs[1] = FRAG_ATTRIB_VAR0;
    swrast._ActiveAttribs[2] = FRAG_ATTRIB_VAR0 + 3;
    for (mode = 0; mode < 4; ++mode) {
        GLuint cases = 0;
        shaderOnly = mode >= 2;
        for (i = 0; i < 3; ++i) {
            rows = setups = cleanups = 0;
            if (batches[mode]) batches[mode](&ctx, NULL, NULL, i);
            if (compacts[mode]) compacts[mode](&ctx, NULL, NULL, i);
            if (prepared[mode]) prepared[mode](&ctx, NULL, NULL, i);
            if (rows || setups || cleanups) return 1;
        }
        /* Boundary translations and all windings include empty bottom or
         * top halves, single rows, and both major-edge carry directions. */
        for (shape = 0; shape < sizeof(shapes)/sizeof(shapes[0]); ++shape)
            for (y = 0; y < 32; ++y)
                for (x = 0; x < 32; ++x)
                    for (permutation = 0; permutation < 6; ++permutation) {
                        GLfloat xy[6];
                        for (i = 0; i < 3; ++i) {
                            xy[2*i] = shapes[shape][2*i] + x/16.0f - .75f;
                            xy[2*i+1] = shapes[shape][2*i+1] + y/16.0f - .75f;
                        }
                        if (compare(&ctx, triangles[mode], batches[mode], compacts[mode], prepared[mode], xy, permutation, cases % 32)) return 1;
                        ++cases;
                    }
        for (i = 0; i < 50000; ++i) {
            GLfloat xy[6];
            GLuint c;
            for (c = 0; c < 6; ++c) {
                state = state * UINT32_C(1664525) + UINT32_C(1013904223);
                xy[c] = (GLfloat) ((state >> 8) & 1023) / 64.0f - 2.0f;
            }
            swrast._BackfaceCullSign = (GLfloat) ((GLint) (i % 3) - 1);
            if (compare(&ctx, triangles[mode], batches[mode], compacts[mode], prepared[mode], xy, i % 6, i % 32)) return 1;
            ++cases;
        }
        swrast._BackfaceCullSign = 0.0f;
        printf("%s%s: %u exact interpolated span streams matched\n",
               shaderOnly ? "shader " : "", mode & 1 ? "double" : "fixed", cases);
    }
    return 0;
}
