/* SPDX-License-Identifier: MIT
 * Compare complete vertex records and source cursors with the generic
 * emitter. Tight input arrays and output canaries expose overreads and
 * writes hidden by framebuffer conversion or clipping.
 */
#define _POSIX_C_SOURCE 200809L
#include <fenv.h>
#include <float.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "main/glheader.h"
#include "main/context.h"
#include "main/macros.h"
#include "tnl/t_context.h"
#include "tnl/t_vertex.h"
#include "swrast/s_compact.h"
#if defined(__SSE__) || defined(_M_X64) || \
    (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define TEST_SSE_ROUNDING 1
#else
#define TEST_SSE_ROUNDING 0
#endif

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

GLfloat _mesa_ubyte_to_float_color_tab[256];
static int nextRounding = -1;
static int exceptionalPosition;
#if TEST_SSE_ROUNDING
static unsigned nextSseRounding = ~0u;
#endif
static tnl_insert_func countedInsert;
static GLuint conversions;

static void
count_conversion(const struct tnl_clipspace_attr *a, GLubyte *out, const GLfloat *in)
{
    ++conversions;
    countedInsert(a, out, in);
}

void _mesa_exit(int status)
{
    fprintf(stderr, "unexpected vertex conversion exit: %d\n", status);
    exit(status ? status : 1);
}

static void
disable_option(const char *option, int disable)
{
#ifdef _WIN32
    _putenv_s(option, disable ? "1" : "0");
#else
    setenv(option, disable ? "1" : "0", 1);
#endif
}

static int
compare(GLcontext *ctx[2], GLuint attributes, GLuint count, GLuint layout,
        GLuint strideMode, GLuint positionSize, GLuint alias)
{
    static const uint32_t values[] = {
        0x00000000, 0x80000000, 0x3f800000, 0xbf000000, 0x7f800000,
        0xff800000, 0x7fc12345, 0x00000001, 0x00800000, 0x7f7fffff
    };
    GLfloat viewport[16] = {0};
    GLfloat saved[_TNL_ATTRIB_MAX][4];
    GLubyte *source[_TNL_ATTRIB_MAX] = {0}, *buffers[2] = {0};
    GLubyte *initial[2][_TNL_ATTRIB_MAX];
    const GLuint vertexSize = alias == 7 ? 8 : attributes * 24 + 16;
    const GLuint outputOffset = 4 + (alias == 3 ? vertexSize : 0);
    const size_t bytes = (count + 1) * vertexSize + attributes * 24 + 32;
    const GLboolean inputAlias = alias >= 1 && alias <= 5;
    const GLboolean counted = attributes == 2 && layout == 3 && strideMode == 3 && !alias;
    const int savedRounding = fegetround();
#if TEST_SSE_ROUNDING
    const unsigned savedSse = _mm_getcsr();
#endif
    GLuint j, n, c, side;
    tnl_emit_func oldEmit;
    int ok = 0;
#if defined(FE_ALL_EXCEPT)
    int exceptions[2] = {0};
#endif
    GLboolean eligible = positionSize == 4 && layout < 2;
    if (attributes == 1) eligible = positionSize == 4;
    viewport[0] = 32.75f; viewport[5] = -12.5f; viewport[10] = .125f;
    viewport[12] = .1f; viewport[13] = 23.3f; viewport[14] = -.2f;
    for (side = 0; side < 2; ++side) {
        struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx[side]);
        memset(vtx, 0, sizeof(*vtx));
        vtx->attr_count = attributes;
        vtx->vertex_size = vertexSize;
        buffers[side] = malloc(bytes);
        if (!buffers[side]) goto cleanup;
        memset(buffers[side], 0xcd, bytes);
    }
    for (j = 0; j < attributes; ++j) {
        GLenum format = j ? EMIT_4F : EMIT_4F_VIEWPORT;
        GLuint size = j ? 4 : positionSize;
        GLuint stride;
        size_t inputBytes;
        if (j && layout == 1 && j % 3 == 1) {
            format = EMIT_1F;
            size = j % 4 + 1;
        } else if (j && layout == 2) {
            size = j % 3 + 1; /* Four-float outputs need (0,0,1) defaults. */
        } else if (j && layout == 3) {
            format = EMIT_4CHAN_4F_RGBA;
        } else if (j && layout == 4) {
            static const GLenum formats[] = {EMIT_1UB_1F, EMIT_3UB_3F_RGB,
                EMIT_3UB_3F_BGR, EMIT_4UB_4F_RGBA, EMIT_4UB_4F_BGRA,
                EMIT_4UB_4F_ARGB, EMIT_4UB_4F_ABGR, EMIT_2F, EMIT_3F, EMIT_3F_XYW};
            format = formats[(j - 1) % ARRAY_SIZE(formats)];
            size = format == EMIT_3F_XYW ? 4 : j % 4 + 1;
        }
        stride = strideMode == 0 ? size * sizeof(GLfloat) :
                 strideMode == 1 || (strideMode == 3 && j) ||
                 (strideMode == 4 && j % 2) ? 0 : 7 * sizeof(GLfloat);
        inputBytes = count && stride ? count * stride : size * sizeof(GLfloat);
        source[j] = malloc(inputBytes);
        if (!source[j]) goto cleanup;
        memset(source[j], 0xa5, inputBytes);
        for (n = 0; n < (stride && count ? count : 1); ++n) {
            GLfloat *v = (GLfloat *) (source[j] + n * stride);
            for (c = 0; c < size; ++c) {
                if (!j && exceptionalPosition && (exceptionalPosition == 1 || c == 3)) {
                    uint32_t bits = values[(n + c) % ARRAY_SIZE(values)];
                    /* Extended-float C loads can quiet signaling NaNs even
                     * for copies. That path retains its existing semantics;
                     * the new packed path must preserve W without a load
                     * through wider floating-point precision. */
#if !defined(FLT_EVAL_METHOD) || FLT_EVAL_METHOD == 0
                    if ((n + c) % (2 * ARRAY_SIZE(values)) == 6) bits = 0x7f812345;
#endif
                    memcpy(v + c, &bits, sizeof(GLfloat));
                }
                else if (!j) v[c] = ((int) ((n + c) % 13) - 6) / 7.0f;
                else if (format >= EMIT_1UB_1F) v[c] = .013f + ((n + c) % 17) / 17.0f;
                else memcpy(v + c, values + (n + j + c) % ARRAY_SIZE(values), sizeof(GLfloat));
            }
        }
        memcpy(saved[j], source[j], size * sizeof(GLfloat));
        for (side = 0; side < 2; ++side) {
            struct tnl_clipspace_attr *a = (GET_VERTEX_STATE(ctx[side]))->attr + j;
            a->attrib = j;
            a->format = format;
            a->vertoffset = j * (alias == 6 ? 8 : 24);
            a->vertattrsize = _tnl_format_info[format].attrsize;
            a->inputsize = size;
            a->inputstride = inputAlias ? (alias >= 4 && j ? 0 : vertexSize) : stride;
            a->inputptr = count ? source[j] : NULL;
            if (count && inputAlias) {
                /* Both overlap directions within a record, then a layout
                 * whose reads depend on writes to the preceding vertex.
                 * The latter catches attribute-major loop reordering. */
                GLuint offset = alias == 5 ? 4 + (j ? vertexSize : 24) :
                                alias == 3 ? 4 + (j ? 0 : 24) :
                                (alias == 1 ? 8 : 0) + j * 24;
                a->inputptr = buffers[side] + offset;
                if (alias >= 4) {
                    const GLfloat seed[4] = {.125f, .25f, .5f, .75f};
                    memcpy(a->inputptr, seed, size * sizeof(GLfloat));
                }
            }
            a->insert = _tnl_format_info[format].insert;
            a->extract = _tnl_format_info[format].extract;
            a->emit = a->insert[size - 1];
            a->vp = viewport;
            if (alias == 8) {
                a->vp = (const GLfloat *) buffers[side];
                memcpy(buffers[side], viewport, sizeof(viewport));
            }
            initial[side][j] = a->inputptr;
        }
    }
    /* A disabled eligible format must actually choose the old adapter. */
    disable_option("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", 1);
    disable_option("OSMESA_DISABLE_CONSTANT_VERTEX_EMIT", 1);
    _tnl_generate_hardwired_emit(ctx[1]);
    if (eligible && (GET_VERTEX_STATE(ctx[1]))->emit) goto cleanup;
    disable_option("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", 0);
    _tnl_generate_hardwired_emit(ctx[1]);
    if (eligible && !(GET_VERTEX_STATE(ctx[1]))->emit) goto cleanup;
    oldEmit = (GET_VERTEX_STATE(ctx[1]))->emit;
    disable_option("OSMESA_DISABLE_CONSTANT_VERTEX_EMIT", 0);
    _tnl_generate_hardwired_emit(ctx[1]);
    /* Assert selection for the converted-color layout independently of
     * image equality, so a disabled optimization cannot pass vacuously. */
    if (counted && (GET_VERTEX_STATE(ctx[1]))->emit == oldEmit) goto cleanup;
#if !defined(MESA_VERTEX_EMIT_SCALAR) && \
    (!defined(FLT_EVAL_METHOD) || FLT_EVAL_METHOD == 0) && \
    (defined(__SSE2__) || defined(_M_X64) || \
    (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 2))
    if (!alias && layout < 2 && positionSize == 4 && !strideMode) {
        tnl_emit_func batchEmit = (GET_VERTEX_STATE(ctx[1]))->emit;
        disable_option("OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT", 1);
        _tnl_generate_hardwired_emit(ctx[1]);
        if ((GET_VERTEX_STATE(ctx[1]))->emit == batchEmit) goto cleanup;
        disable_option("OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT", 0);
        _tnl_generate_hardwired_emit(ctx[1]);
        if ((GET_VERTEX_STATE(ctx[1]))->emit != batchEmit) goto cleanup;
    }
#endif
    for (side = 0; side < 2; ++side) {
        struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx[side]);
        tnl_emit_func emit = side && vtx->emit ? vtx->emit : _tnl_generic_emit;
        GLuint first = count / 2;
        if (savedRounding != -1) fesetround(savedRounding);
#if TEST_SSE_ROUNDING
        _mm_setcsr(savedSse);
#endif
#if defined(FE_ALL_EXCEPT)
        if (exceptionalPosition == 2) feclearexcept(FE_ALL_EXCEPT);
#endif
        conversions = 0;
        if (counted) {
            countedInsert = vtx->attr[1].emit;
            vtx->attr[1].emit = count_conversion;
        }
        /* Reuse the selected function across batches and viewport changes.
         * A four-byte prefix makes the destination unaligned to 16 bytes. */
        emit(ctx[side], first, buffers[side] + outputOffset);
        viewport[12] = .7f;
        /* Neither current values nor rounding controls may survive in a
         * cached packing result when the same emitter is called again. */
        if (!inputAlias && count)
            for (j = 0; j < attributes; ++j)
                if (!vtx->attr[j].inputstride) {
                    const GLfloat changed[4] = {.625f, .125f, .75f, 1};
                    memcpy(source[j], changed, vtx->attr[j].inputsize * sizeof(GLfloat));
                }
        if (nextRounding != -1 && fesetround(nextRounding)) goto cleanup;
#if TEST_SSE_ROUNDING
        if (nextSseRounding != ~0u)
            _mm_setcsr((_mm_getcsr() & ~_MM_ROUND_MASK) | nextSseRounding);
#endif
        emit(ctx[side], count - first, buffers[side] + outputOffset + first * vertexSize);
#if defined(FE_ALL_EXCEPT)
        if (exceptionalPosition == 2) exceptions[side] = fetestexcept(FE_ALL_EXCEPT);
#endif
        viewport[12] = .1f;
        if (counted) {
            vtx->attr[1].emit = countedInsert;
            if (conversions != (side ? (first != 0) + (count != first) : count))
                goto cleanup;
        }
        for (j = 0; j < attributes; ++j)
            memcpy(source[j], saved[j], vtx->attr[j].inputsize * sizeof(GLfloat));
        for (j = 0; j < attributes; ++j) {
            GLubyte *want = count ? initial[side][j] + count * vtx->attr[j].inputstride : NULL;
            if (vtx->attr[j].inputptr != want) goto cleanup;
        }
    }
    ok = memcmp(buffers[0], buffers[1], bytes) == 0;
#if defined(FE_ALL_EXCEPT)
    if (exceptionalPosition == 2 && exceptions[0] != exceptions[1]) ok = 0;
#endif
cleanup:
    if (savedRounding != -1) fesetround(savedRounding);
#if TEST_SSE_ROUNDING
    _mm_setcsr(savedSse);
#endif
    if (!ok)
        fprintf(stderr, "vertex emission mismatch: attrs=%u count=%u layout=%u stride=%u size=%u alias=%u\n",
                attributes, count, layout, strideMode, positionSize, alias);
    for (j = 0; j < attributes; ++j) free(source[j]);
    free(buffers[0]); free(buffers[1]);
    return ok;
}

/* Use the existing two-pass emitter/preparer as the numerical oracle.
 * Finite X/Y include half-integer conversion boundaries and signed-range
 * extremes; W and payload copies include signaling NaNs and signed zero.
 * Rejection must leave both output canaries and input cursors untouched. */
static int
compare_prepared(GLcontext *ctx[2], GLuint attributes, GLuint count,
                 GLuint extra, GLuint strideMode, GLuint reject)
{
    static const GLfloat xy[][2] = {
        {-.499755859375f, .500244140625f},
        {-.499755859375f, .500244140625f},
        {0, -0.0f}, {.5f, -.5f}, {-.5f, .5f},
        {.000244140625f, -.000244140625f},
        {32767.999f, -32767.999f}, {1048574.5f, -1048574.5f},
        {-1048574.5f, 1048574.5f}, {.0625f, -.0625f}
    };
    static const uint32_t payload[] = {0x80000000, 0x7fc12345, 0x7f812345, 1, 0x3f800000};
    GLfloat viewport[16] = {0};
    GLfloat saved[5][4];
    GLubyte *source[5] = {0}, *buffers[2] = {0}, *initial[2][5];
    const GLuint record = (attributes * 4 + extra) * sizeof(GLfloat) + (reject == 1 ? 4 : 0);
    const size_t bytes = (count + 1) * record + 64;
    const GLuint prefix = 4;
    const int savedRound = fegetround();
    const GLfloat limit = (GLfloat) (INT_MAX / FIXED_ONE) - 1.0f;
    GLuint side, j, n, c, pass;
    int ok = 0, exceptions[2] = {0};
    GLboolean want = count >= 2 && !reject;
#if !SWRAST_PREPARED_GEOMETRY_PACKETS || defined(MESA_VERTEX_EMIT_SCALAR)
    want = GL_FALSE;
#endif
    viewport[0] = viewport[5] = 1; viewport[10] = .125f;
    disable_option("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", 0);
    disable_option("OSMESA_DISABLE_CONSTANT_VERTEX_EMIT", 1);
    disable_option("OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT", reject == 5);
    for (side = 0; side < 2; ++side) {
        struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx[side]);
        memset(vtx, 0, sizeof(*vtx));
        vtx->attr_count = attributes;
        vtx->vertex_size = record;
        buffers[side] = malloc(bytes);
        if (!buffers[side]) goto cleanup;
        memset(buffers[side], 0xcd, bytes);
    }
    for (j = 0; j < attributes; ++j) {
        const GLuint stride = strideMode == 1 || (strideMode == 2 && j) ? 0 :
                              strideMode == 3 ? 7 * sizeof(GLfloat) : 4 * sizeof(GLfloat);
        source[j] = malloc((count ? count : 1) * (stride ? stride : 4 * sizeof(GLfloat)));
        if (!source[j]) goto cleanup;
        for (n = 0; n < (stride && count ? count : 1); ++n) {
            GLfloat *in = (GLfloat *) (source[j] + n * stride);
            if (!j) {
                in[0] = xy[n % ARRAY_SIZE(xy)][0];
                in[1] = xy[n % ARRAY_SIZE(xy)][1];
                in[0] = CLAMP(in[0], -limit, limit);
                in[1] = CLAMP(in[1], -limit, limit);
                in[2] = .25f;
                memcpy(in + 3, payload + (n + 2) % ARRAY_SIZE(payload), sizeof(GLfloat));
            } else {
                for (c = 0; c < 4; ++c)
                    memcpy(in + c, payload + (n + c + j) % ARRAY_SIZE(payload), sizeof(GLfloat));
            }
        }
        memcpy(saved[j], source[j], sizeof(saved[j]));
        for (side = 0; side < 2; ++side) {
            struct tnl_clipspace_attr *a = (GET_VERTEX_STATE(ctx[side]))->attr + j;
            a->format = j ? EMIT_4F : EMIT_4F_VIEWPORT;
            a->vertoffset = (4 * j + (j ? extra : 0)) * sizeof(GLfloat);
            if (reject == 2 && j == 1) a->vertoffset -= 4;
            a->vertattrsize = 4 * sizeof(GLfloat);
            a->inputsize = 4;
            a->inputstride = stride;
            a->inputptr = reject == 3 && j == 1 ? buffers[side] + prefix : source[j];
            a->insert = _tnl_format_info[a->format].insert;
            a->emit = a->insert[3];
            a->vp = reject == 4 ? (const GLfloat *) buffers[side] : viewport;
            initial[side][j] = a->inputptr;
        }
    }
    for (side = 0; side < 2; ++side) {
        struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx[side]);
        const GLuint chunks = !reject && count >= 4 ? 2 : 1;
        GLuint first = 0;
        _tnl_generate_hardwired_emit(ctx[side]);
        viewport[12] = 0;
        if (savedRound != -1) fesetround(savedRound);
#if defined(FE_ALL_EXCEPT)
        feclearexcept(FE_ALL_EXCEPT);
#endif
        for (pass = 0; pass < chunks; ++pass) {
            const GLuint current = chunks == 1 ? count : pass ? count - first : count / 2;
            GLubyte *out = buffers[side] + prefix + first * record;
            GLboolean emitted = GL_FALSE;
            if (side) {
                emitted = _tnl_emit_prepared_vertices(ctx[side], current, out, extra != 0);
                if (emitted != want) goto cleanup;
                if (!emitted) {
                    for (j = 0; j < attributes; ++j)
                        if (vtx->attr[j].inputptr != initial[side][j] + (size_t) first * vtx->attr[j].inputstride)
                            goto cleanup;
                    for (n = 0; n < current * record; ++n)
                        if (out[n] != 0xcd) goto cleanup;
                }
            }
            if (reject) {
                for (n = 0; n < bytes; ++n)
                    if (buffers[side][n] != 0xcd) goto cleanup;
                continue;
            }
            if (!emitted) {
                (vtx->emit ? vtx->emit : _tnl_generic_emit)(ctx[side], current, out);
                if (!sw_prepare_compact_coordinates((GLfloat *) out, record / sizeof(GLfloat),
                                                     current, extra != 0)) goto cleanup;
            }
            first += current;
            /* The second call reuses the selected emitter after changing
             * viewport, constant input values and rounding controls. */
            if (chunks == 2 && !pass) {
                const GLfloat changed[4] = {.125f, .25f, .5f, 1};
                viewport[12] = .125f;
                for (j = 0; j < attributes; ++j)
                    if (!vtx->attr[j].inputstride) memcpy(source[j], changed, sizeof(changed));
#if defined(FE_UPWARD) && defined(FE_DOWNWARD)
                if (fesetround(savedRound == FE_UPWARD ? FE_DOWNWARD : FE_UPWARD)) goto cleanup;
#endif
            }
        }
#if defined(FE_ALL_EXCEPT)
        exceptions[side] = fetestexcept(FE_ALL_EXCEPT);
#endif
        if (reject) continue;
        for (j = 0; j < attributes; ++j)
            if (vtx->attr[j].inputptr != initial[side][j] + (size_t) count * vtx->attr[j].inputstride)
                goto cleanup;
        for (j = 0; j < attributes; ++j)
            memcpy(source[j], saved[j], sizeof(saved[j]));
    }
    ok = memcmp(buffers[0], buffers[1], bytes) == 0 && exceptions[0] == exceptions[1];
cleanup:
    if (savedRound != -1) fesetround(savedRound);
    if (!ok) fprintf(stderr, "prepared emission mismatch: attrs=%u count=%u extra=%u stride=%u reject=%u flags=%x/%x\n",
                     attributes, count, extra, strideMode, reject, exceptions[0], exceptions[1]);
    for (j = 0; j < attributes; ++j) free(source[j]);
    free(buffers[0]); free(buffers[1]);
    return ok;
}

int main(void)
{
    static const GLuint counts[] = {0, 1, 2, 3, 4, 7, 16, 37};
    static const GLuint attributes[] = {1, 2, 3, 4, 5, 6, 17, 31};
    GLcontext *ctx[2] = {calloc(1, sizeof(GLcontext)), calloc(1, sizeof(GLcontext))};
    GLuint a, n, layout, stride, size, side, alias, comparisons = 0;
    int ok = 1;
    for (side = 0; side < 2; ++side) {
        if (!ctx[side]) return 1;
        ctx[side]->swtnl_context = calloc(1, sizeof(TNLcontext));
        if (!ctx[side]->swtnl_context) return 1;
    }
    for (n = 0; n < 256; ++n) _mesa_ubyte_to_float_color_tab[n] = n / 255.0f;
    disable_option("OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT", 0);
    for (a = 0; a < ARRAY_SIZE(attributes); ++a)
        for (n = 0; n < ARRAY_SIZE(counts); ++n)
            for (layout = 0; layout < 5; ++layout)
                for (stride = 0; stride < 5; ++stride)
                    for (size = 1; size <= 4; ++size) {
                        ok &= compare(ctx, attributes[a], counts[n], layout, stride, size, 0);
                        ++comparisons;
                    }
    /* Cover unrolled and mixed/large float layouts with reads dependent
     * on preceding writes, plus converted formats that retain callbacks. */
    for (a = 2; a <= 6; ++a)
        for (layout = 0; layout < 5; ++layout)
            for (alias = 1; alias <= 8; ++alias)
                for (n = 0; n < ARRAY_SIZE(counts); ++n) {
                    if (layout >= 2 && alias != 6 && alias != 7) continue;
                    ok &= compare(ctx, a, counts[n], layout,
                                  alias == 8 ? 1 : alias >= 6 ? 3 : 0, 4, alias);
                    ++comparisons;
                }
#if defined(FE_TONEAREST) && defined(FE_UPWARD) && defined(FE_DOWNWARD) && defined(FE_TOWARDZERO)
    {
        const int rounds[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
        const int saved = fegetround();
        GLuint r, next;
        for (r = 0; r < ARRAY_SIZE(rounds); ++r)
            for (next = 0; next < ARRAY_SIZE(rounds); ++next)
                for (n = 0; n < ARRAY_SIZE(counts); ++n)
                    for (layout = 3; layout <= 4; ++layout) {
                        if (fesetround(rounds[r])) return 1;
                        nextRounding = rounds[next];
                        ok &= compare(ctx, layout == 3 ? 2 : 17, counts[n], layout, 3, 4, 0);
                        ++comparisons;
                    }
        nextRounding = -1;
        if (saved != -1) fesetround(saved);
    }
    /* Packed XYZ arithmetic must preserve the scalar rounding results;
     * copying W must retain signed zero and both quiet/signaling NaNs. */
    {
        const int rounds[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
        const int saved = fegetround();
        GLuint r;
        for (exceptionalPosition = 1; exceptionalPosition <= 2; ++exceptionalPosition)
        for (r = 0; r < ARRAY_SIZE(rounds); ++r)
            for (a = 1; a <= 6; ++a)
                for (layout = 0; layout <= 3; ++layout)
                    for (size = 3; size <= 4; ++size) {
                        if (fesetround(rounds[r])) return 1;
                        ok &= compare(ctx, a, 37, layout, layout ? 3 : 0, size, 0);
                        ++comparisons;
                    }
        exceptionalPosition = 0;
        if (saved != -1) fesetround(saved);
    }
#endif
#if TEST_SSE_ROUNDING
    {
        const unsigned rounds[] = {_MM_ROUND_NEAREST, _MM_ROUND_UP, _MM_ROUND_DOWN, _MM_ROUND_TOWARD_ZERO};
        for (n = 0; n < ARRAY_SIZE(rounds); ++n) {
            nextSseRounding = rounds[n];
            ok &= compare(ctx, 2, 7, 3, 3, 4, 0);
            ++comparisons;
        }
        nextSseRounding = ~0u;
    }
#endif
    /* The scalar build deliberately retains ordinary emission/preparation.
     * All other adapters must actually dispatch the fused common layouts. */
#if SWRAST_PREPARED_COMPACT_COORDS && defined(FE_TONEAREST) && \
    defined(FE_UPWARD) && defined(FE_DOWNWARD) && defined(FE_TOWARDZERO)
    {
        const int saved = fegetround();
        const int rounds[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
#if TEST_SSE_ROUNDING
        const unsigned savedSse = _mm_getcsr();
#endif
        GLuint r, ftz, extra, reject;
        for (r = 0; r < ARRAY_SIZE(rounds); ++r) for (ftz = 0; ftz < 2; ++ftz) {
            if (fesetround(rounds[r])) return 1;
#if TEST_SSE_ROUNDING
            _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
#endif
            for (a = 2; a <= 5; ++a) for (extra = 0; extra <= 2; extra += 2)
                for (n = 0; n < ARRAY_SIZE(counts); ++n) for (stride = 0; stride < 4; ++stride) {
                    ok &= compare_prepared(ctx, a, counts[n], extra, stride, 0);
                    ++comparisons;
                }
            for (reject = 1; reject <= 5; ++reject)
                for (extra = 0; extra <= 2; extra += 2) {
                    ok &= compare_prepared(ctx, 3, 7, extra, 0, reject);
                    ++comparisons;
                }
        }
        if (saved != -1) fesetround(saved);
#if TEST_SSE_ROUNDING
        _mm_setcsr(savedSse);
#endif
    }
#endif
    for (side = 0; side < 2; ++side) {
        free(ctx[side]->swtnl_context);
        free(ctx[side]);
    }
    if (ok) printf("%u exact vertex-layout comparisons passed\n", comparisons);
    return !ok;
}
