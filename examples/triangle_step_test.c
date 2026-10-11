/* SPDX-License-Identifier: MIT
 * Compare actual edge-walker spans and interpolation bits with final-row
 * stepping enabled and disabled, individually and in ordered batches.
 * The major edge must carry its state across a bottom/top transition even
 * when the left edge changes; a new triangle must reset that state.
 * Read-only consumers also compare direct span storage with private
 * left-edge storage, retaining the latter as the interpolation oracle.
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
#include "swrast/s_shorttri.h"
#include "swrast/s_fragprog.h"
#include "swrast_setup/ss_context.h"
#include "main/colormac.h"

static GLuint reference[64][80];
static GLuint rows, referenceRows, setups, cleanups;
static GLuint singleRowSpans;
static GLuint shortCoverageSetupSkips;
static GLboolean checking, failed, shaderOnly, offsetMode;

/* Mock the packet lifetime only, with no eligible packet shader. Record
 * raw spans before framebuffer operations so the ordinary walker provides
 * an independent interpolation oracle. Public cases cover real shading. */
static void
begin_test_packets(GLcontext *ctx, struct sw_fragment_packet *packet)
{
    (void) ctx;
    packet->program = NULL;
    packet->count = 0;
}

static void
end_test_packets(GLcontext *ctx, struct sw_fragment_packet *packet)
{
    (void) ctx;
    (void) packet;
}

#define _swrast_begin_fragment_packets begin_test_packets
#define _swrast_end_fragment_packets end_test_packets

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

/* Same consumer and expressions, with direct left-edge storage. */
#define NAME fixed_planes_triangle
#define TRIANGLE_READONLY_PLANES 1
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
#define TRIANGLE_READONLY_PLANES 1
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
#define NAME fixed_prepared_offset_batch
#define TRIANGLE_READONLY_PLANES 1
#define TRIANGLE_BATCH 1
#define TRIANGLE_FRAGMENT_PACKETS 1
#define TRIANGLE_COMPACT 1
#define TRIANGLE_PREPARED 1
#define TRIANGLE_OFFSET 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) \
    if (!swrast->SingleRowTrianglesDisabled && eMaj.lines == 1) \
        ++singleRowSpans; \
    record_span(ctx, &span);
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

/* Same consumer and expressions, with direct left-edge storage. */
#define NAME double_planes_triangle
#define TRIANGLE_READONLY_PLANES 1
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
#define TRIANGLE_READONLY_PLANES 1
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

/* Same consumer and expressions, with direct left-edge storage. */
#define NAME fixed_shader_planes_triangle
#define TRIANGLE_READONLY_PLANES 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME fixed_compact_batch
#define TRIANGLE_READONLY_PLANES 1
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

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME fixed_offset_compact_batch
#define TRIANGLE_READONLY_PLANES 1
#define TRIANGLE_BATCH 1
#define TRIANGLE_COMPACT 1
#define TRIANGLE_OFFSET 1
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
#define TRIANGLE_READONLY_PLANES 1
#define TRIANGLE_BATCH 1
#define TRIANGLE_FRAGMENT_PACKETS 1
#define TRIANGLE_COMPACT 1
#define TRIANGLE_PREPARED 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) \
    if (!swrast->SingleRowTrianglesDisabled && eMaj.lines == 1) \
        ++singleRowSpans; \
    record_span(ctx, &span);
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

/* Same consumer and expressions, with direct left-edge storage. */
#define NAME double_shader_planes_triangle
#define TRIANGLE_READONLY_PLANES 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME double_compact_batch
#define TRIANGLE_READONLY_PLANES 1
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

#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
#define NAME double_offset_compact_batch
#define TRIANGLE_READONLY_PLANES 1
#define TRIANGLE_BATCH 1
#define TRIANGLE_COMPACT 1
#define TRIANGLE_OFFSET 1
#define INTERP_Z 1
#define INTERP_W 1
#define INTERP_ATTRIBS 1
#define SETUP_CODE ++setups; span.interpMask |= SPAN_RGBA;
#define CLEANUP_CODE ++cleanups;
#define RENDER_SPAN(span) record_span(ctx, &span);
#include "swrast/s_tritemp.h"
#endif

/* Instantiate the real legacy setup template as the offset reference.
 * Its temporary vertex mutation/restoration precedes the ordinary walker.
 * Unexpected non-filled dispatch is an error in this focused fixture. */
static tnl_triangle_func tri_tab[16];
static tnl_quad_func quad_tab[16];
static swrast_tri_func offsetReferenceDraw;
#define SS_RGBA_BIT 1
#define SS_OFFSET_BIT 2
#define SS_TWOSIDE_BIT 4
#define SS_UNFILLED_BIT 8
#define SS_COLOR(a,b) UNCLAMPED_FLOAT_TO_RGBA_CHAN(a,b)
#define SS_SPEC(a,b) UNCLAMPED_FLOAT_TO_RGB_CHAN(a,b)
#define SS_IND(a,b) (a = b)
#define _swrast_Triangle offsetReferenceDraw
#define _swsetup_render_point_tri(...) abort()
#define _swsetup_render_line_tri(...) abort()
#define IND (SS_RGBA_BIT | SS_OFFSET_BIT)
#define TAG(x) offset_reference_##x
#include "swrast_setup/ss_tritmp.h"
#undef _swrast_Triangle
#undef _swsetup_render_point_tri
#undef _swsetup_render_line_tri

static void
legacy_offset(GLcontext *ctx, const SWvertex *a, const SWvertex *b,
              const SWvertex *c, swrast_tri_func triangle)
{
    SWvertex vertices[3], saved[3];
    vertices[0] = *a; vertices[1] = *b; vertices[2] = *c;
    memcpy(saved, vertices, sizeof(saved));
    SWSETUP_CONTEXT(ctx)->verts = vertices;
    offsetReferenceDraw = triangle;
    offset_reference_triangle(ctx, 0, 1, 2);
    if (memcmp(saved, vertices, sizeof(saved))) {
        fprintf(stderr, "legacy polygon offset did not restore its vertices\n");
        exit(1);
    }
}

static void
fixed_offset_triangle(GLcontext *ctx, const SWvertex *a,
                      const SWvertex *b, const SWvertex *c)
{
    legacy_offset(ctx, a, b, c, fixed_shader_triangle);
}

static void
double_offset_triangle(GLcontext *ctx, const SWvertex *a,
                       const SWvertex *b, const SWvertex *c)
{
    legacy_offset(ctx, a, b, c, double_shader_triangle);
}

static void
fixed_planes_offset_triangle(GLcontext *ctx, const SWvertex *a,
                             const SWvertex *b, const SWvertex *c)
{
    legacy_offset(ctx, a, b, c, fixed_shader_planes_triangle);
}

static void
double_planes_offset_triangle(GLcontext *ctx, const SWvertex *a,
                              const SWvertex *b, const SWvertex *c)
{
    legacy_offset(ctx, a, b, c, double_shader_planes_triangle);
}

typedef void (*compact_func)(GLcontext *, const GLfloat *, const GLuint *, GLuint);
typedef void (*batch_func)(GLcontext *, const SWvertex *, const GLuint *, GLuint);

static int
compare(GLcontext *ctx, swrast_tri_func triangle, swrast_tri_func direct,
        batch_func batch,
        compact_func compact, compact_func prepared, const GLfloat xy[6],
        GLuint permutation, GLuint variant)
{
    static const GLuint order[6][3] = {
        {0, 1, 2}, {1, 2, 0}, {2, 0, 1},
        {0, 2, 1}, {2, 1, 0}, {1, 0, 2}
    };
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    static const GLuint elements[17] = {3, 4, 5, 0, 0, 0, 0, 1, 2, 2, 2, 2, 2, 1, 0, 99, 99};
    SWvertex vertices[6], consecutive[17];
    GLfloat packed[6 * 16], consecutivePacked[17 * 16];
    GLfloat savedPacked[6 * 16], savedConsecutivePacked[17 * 16];
    GLfloat preparedPacked[6 * 18], preparedConsecutive[17 * 18];
    GLfloat savedPrepared[6 * 18], savedPreparedConsecutive[17 * 18];
    GLuint stride;
    GLuint preparedStride = 0;
    GLuint i, a, c, side, referenceSetups = 0;
    const GLuint originalSides = prepared ? 10u : batch || compact ? 6u : 2u;
    memset(vertices, 0, sizeof(vertices));
    ctx->Light.ShadeModel = variant & 1 ? GL_FLAT : GL_SMOOTH;
    ctx->DrawBuffer->Visual.depthBits = variant & 2 ? 16 : 24;
    ctx->DrawBuffer->_DepthMaxF = variant & 2 ? 65535.0f : 16777215.0f;
    swrast->_NumActiveAttribs = (variant >> 3) & 3;
    if (offsetMode) {
        static const GLfloat factors[] = {0, 1, -1, .3f, -.75f, 16, -1024, .00001f};
        static const GLfloat units[] = {0, 1, -1, .7f, -.7f, 32, -32, .125f};
        ctx->Polygon.OffsetFactor = factors[variant % 8];
        ctx->Polygon.OffsetUnits = units[(variant / 4) % 8];
        ctx->DrawBuffer->_MRD = variant & 4 ? .5f : 1.0f;
    }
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
    /* Seed edge scratch with different geometry before the tested triangle.
     * Alternate empty top/bottom halves and two nonempty halves, then pass
     * through degenerate triangles before both windings of the main shape.
     * A batch must not consume fields left by a preceding nonempty edge. */
    {
        static const GLfloat seed[][6] = {
            {.25f, .25f, 2.25f, .25f, .25f, 2.25f},
            {.25f, .25f, 2.25f, 2.25f, .25f, 2.25f},
            {.25f, .25f, 2.25f, 1.25f, .25f, 2.25f}
        };
        for (i = 0; i < 3; ++i) {
            const GLuint v = order[(permutation + variant) % 6][i];
            vertices[3 + i] = vertices[v];
            vertices[3 + i].win[0] = seed[variant % 3][2 * v];
            vertices[3 + i].win[1] = seed[variant % 3][2 * v + 1];
        }
    }
    /* Poisoned incomplete tails must remain unread and unchanged. */
    for (i = 0; i < 15; ++i) consecutive[i] = vertices[elements[i]];
    memset(consecutive + 15, 0xff, 2 * sizeof(SWvertex));
    if (compact) {
        for (i = 0; i < 6; ++i) {
            memcpy(packed + i * stride, vertices[i].win, 4 * sizeof(GLfloat));
            for (a = 0; a < swrast->_NumActiveAttribs; ++a)
                memcpy(packed + i * stride + 4 * (a + 1),
                       vertices[i].attrib[swrast->_ActiveAttribs[a]],
                       4 * sizeof(GLfloat));
        }
        for (i = 0; i < 15; ++i)
            memcpy(consecutivePacked + i * stride, packed + elements[i] * stride,
                   stride * sizeof(GLfloat));
        memset(consecutivePacked + 15 * stride, 0xff, 2 * stride * sizeof(GLfloat));
        memcpy(savedPacked, packed, 6 * stride * sizeof(GLfloat));
        memcpy(savedConsecutivePacked, consecutivePacked, 17 * stride * sizeof(GLfloat));
    }
    if (prepared) {
        const GLuint extra = offsetMode ? 2 : 0;
        preparedStride = stride + extra;
        memset(preparedPacked, 0xff, sizeof(preparedPacked));
        memset(preparedConsecutive, 0xff, sizeof(preparedConsecutive));
        for (i = 0; i < 15; ++i) {
            memcpy(preparedConsecutive + i * preparedStride,
                   consecutivePacked + i * stride, 4 * sizeof(GLfloat));
            memcpy(preparedConsecutive + i * preparedStride + 4 + extra,
                   consecutivePacked + i * stride + 4, (stride - 4) * sizeof(GLfloat));
            if (i < 6) {
                memcpy(preparedPacked + i * preparedStride,
                       packed + i * stride, 4 * sizeof(GLfloat));
                memcpy(preparedPacked + i * preparedStride + 4 + extra,
                       packed + i * stride + 4, (stride - 4) * sizeof(GLfloat));
            }
        }
        memcpy(savedPreparedConsecutive, preparedConsecutive, sizeof(preparedConsecutive));
        if (!sw_prepare_compact_coordinates(preparedPacked, preparedStride, 6, offsetMode) ||
            !sw_prepare_compact_coordinates(preparedConsecutive, preparedStride, 15, offsetMode)) return 1;
        for (i = 0; i < 15; ++i) {
            if (memcmp(preparedConsecutive + i * preparedStride + 2,
                       consecutivePacked + i * stride + 2, 2 * sizeof(GLfloat)) ||
                memcmp(preparedConsecutive + i * preparedStride + 4 + extra,
                       consecutivePacked + i * stride + 4, (stride - 4) * sizeof(GLfloat))) return 1;
            if (offsetMode && memcmp(preparedConsecutive + i * preparedStride + 4,
                                     consecutivePacked + i * stride, 2 * sizeof(GLfloat))) return 1;
        }
        if (memcmp(preparedConsecutive + 15 * preparedStride,
                   savedPreparedConsecutive + 15 * preparedStride,
                   2 * preparedStride * sizeof(GLfloat))) return 1;
        memcpy(savedPrepared, preparedPacked, sizeof(preparedPacked));
        memcpy(savedPreparedConsecutive, preparedConsecutive, sizeof(preparedConsecutive));
    }
    failed = GL_FALSE;
    for (side = 0; side < originalSides + 2; ++side) {
        swrast->FinalRowSkipDisabled = !(side & 1);
        swrast->SingleRowTrianglesDisabled = !(side & 1);
        checking = side;
        rows = setups = cleanups = 0;
        if (side < 2 || side >= originalSides) {
            /* Append both final-row settings for the direct-storage
             * instance; side zero remains the private-storage oracle. */
            swrast_tri_func draw = side >= originalSides ? direct : triangle;
            draw(ctx, vertices + 3, vertices + 4, vertices + 5);
            draw(ctx, vertices, vertices + 1, vertices + 2);
            draw(ctx, vertices + 2, vertices + 1, vertices);
        } else if (side >= 6) {
            prepared(ctx, side < 8 ? preparedPacked : preparedConsecutive,
                     side < 8 ? elements : NULL, 15 + variant % 3);
        } else if (compact) {
            compact(ctx, side < 4 ? packed : consecutivePacked,
                    side < 4 ? elements : NULL, 15 + variant % 3);
        } else if (side < 4) {
            batch(ctx, vertices, elements, 15 + variant % 3);
        } else {
            batch(ctx, consecutive, NULL, 15 + variant % 3);
        }
        if (setups != cleanups) failed = GL_TRUE;
        if (compact &&
            (memcmp(savedPacked, packed, 6 * stride * sizeof(GLfloat)) ||
             memcmp(savedConsecutivePacked, consecutivePacked, 17 * stride * sizeof(GLfloat))))
            failed = GL_TRUE;
        if (prepared &&
            (memcmp(savedPrepared, preparedPacked, sizeof(preparedPacked)) ||
             memcmp(savedPreparedConsecutive, preparedConsecutive, sizeof(preparedConsecutive))))
            failed = GL_TRUE;
        if (!side) {
            referenceRows = rows;
            referenceSetups = setups;
        } else {
            if (rows != referenceRows) failed = GL_TRUE;
            /* Empty prepared triangles may now skip setup entirely. Keep
             * every surviving span bit-exact, and require setup/cleanup
             * balance above. Other adapters retain their original counts. */
            if (SWRAST_PREPARED_GEOMETRY_PACKETS && prepared &&
                side >= 6 && side < originalSides) {
                if (setups > referenceSetups) failed = GL_TRUE;
                else shortCoverageSetupSkips += referenceSetups - setups;
            } else if (setups != referenceSetups) failed = GL_TRUE;
        }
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
    static SScontext swsetup;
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
                                               fixed_shader_triangle, double_shader_triangle,
                                               fixed_offset_triangle, double_offset_triangle};
    static const swrast_tri_func directTriangles[] = {
        fixed_planes_triangle, double_planes_triangle,
        fixed_shader_planes_triangle, double_shader_planes_triangle,
        fixed_planes_offset_triangle, double_planes_offset_triangle
    };
#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0
    static const batch_func batches[] = {fixed_triangle_batch, double_triangle_batch, NULL, NULL, NULL, NULL};
    static const compact_func compacts[] = {NULL, NULL, fixed_compact_batch, double_compact_batch,
                                             fixed_offset_compact_batch, double_offset_compact_batch};
#else
    static const batch_func batches[] = {NULL, NULL, NULL, NULL, NULL, NULL};
    static const compact_func compacts[] = {NULL, NULL, NULL, NULL, NULL, NULL};
#endif
#if SWRAST_PREPARED_COMPACT_COORDS
    static const compact_func prepared[] = {NULL, NULL, fixed_prepared_batch, NULL,
                                          fixed_prepared_offset_batch, NULL};
#else
    static const compact_func prepared[] = {NULL, NULL, NULL, NULL, NULL, NULL};
#endif
    uint32_t state = UINT32_C(0x14ac9563);
    GLuint mode, shape, x, y, permutation, i;
    if (check_prepared_coordinate_range()) return 1;
    ctx.swrast_context = &swrast;
    ctx.swsetup_context = &swsetup;
    offset_reference_init();
    ctx.DrawBuffer = &fb;
    swrast._BackfaceSign = 1.0f;
    swrast._ActiveAttribs[0] = FRAG_ATTRIB_TEX0;
    swrast._ActiveAttribs[1] = FRAG_ATTRIB_VAR0;
    swrast._ActiveAttribs[2] = FRAG_ATTRIB_VAR0 + 3;
    for (mode = 0; mode < 6; ++mode) {
        GLuint cases = 0;
        shaderOnly = mode >= 2;
        offsetMode = mode >= 4;
        ctx.Polygon.OffsetFill = offsetMode;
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
                        if (compare(&ctx, triangles[mode], directTriangles[mode], batches[mode], compacts[mode], prepared[mode], xy, permutation, cases % 32)) return 1;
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
            if (compare(&ctx, triangles[mode], directTriangles[mode], batches[mode], compacts[mode], prepared[mode], xy, i % 6, i % 32)) return 1;
            ++cases;
        }
        swrast._BackfaceCullSign = 0.0f;
        printf("%s%s%s: %u exact interpolated span streams matched\n",
               offsetMode ? "offset " : "", shaderOnly ? "shader " : "", mode & 1 ? "double" : "fixed", cases);
    }
#if SWRAST_PREPARED_GEOMETRY_PACKETS
    if (!singleRowSpans || !shortCoverageSetupSkips) return 1;
    printf("%u one-row span streams exercised the direct path\n", singleRowSpans);
    printf("%u empty short-triangle setups skipped with identical span streams\n",
           shortCoverageSetupSkips);
#endif
    return 0;
}
