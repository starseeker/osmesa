/* SPDX-License-Identifier: MIT */
#ifndef S_COMPACT_H
#define S_COMPACT_H

#include <float.h>
#include <limits.h>
#include "glheader.h"
#include "imports.h"
#include "mtypes.h"

/* A 32-bit two's-complement coordinate with the subpixel low bits cleared fits
 * exactly in a binary float with this many significant bits. The usual
 * 11 fractional / 4 subpixel bits require 24 bits, including near either
 * signed endpoint. Other formats retain ordinary compact coordinates. */
#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0 && \
    !TRIANGLE_WALK_DOUBLE && FLT_RADIX == 2 && \
    INT_MAX == 2147483647 && INT_MIN == (-2147483647 - 1) && \
    FIXED_SHIFT >= SUB_PIXEL_BITS && \
    FLT_MANT_DIG >= 31 - FIXED_SHIFT + SUB_PIXEL_BITS
#define SWRAST_PREPARED_COMPACT_COORDS 1
#else
#define SWRAST_PREPARED_COMPACT_COORDS 0
#endif

/* Scalar and packed expressions can contract different products when FMA
 * is enabled. Preserve the original scalar arithmetic on those targets
 * and with relaxed math modes, even when ordinary prepared XY is valid. */
#if SWRAST_PREPARED_COMPACT_COORDS && \
    !defined(__FMA__) && !defined(__FMA4__) && !defined(__FAST_MATH__) && \
    !defined(__ASSOCIATIVE_MATH__) && !defined(__RECIPROCAL_MATH__) && \
    !(defined(_MSC_VER) && (defined(__AVX2__) || defined(_M_FP_FAST))) && \
    (defined(__SSE2__) || defined(_M_X64) || \
     (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define SWRAST_PREPARED_GEOMETRY_PACKETS 1

struct sw_compact_geometry_packet {
    const GLfloat *vertex[4][3];
    GLuint order[4], facing[4];
    GLfloat dx[3][4], dy[3][4], inverseArea[4];
};

/* Encode min/mid/max vertex indices in consecutive pairs of bits. The
 * selector bits are (y0 <= y1), insert-v2-at-end and insert-v2-at-start.
 * End insertion wins ties, exactly as in the scalar Y-sort branches. */
static const GLubyte sw_compact_geometry_order[6] = {9, 24, 33, 36, 6, 18};

static INLINE __m128
sw_compact_select(__m128 mask, __m128 yes, __m128 no)
{
    return _mm_or_ps(_mm_and_ps(mask, yes), _mm_andnot_ps(mask, no));
}

static INLINE void
sw_compact_load_xy(const GLfloat *const vertex[4][3], GLuint slot,
                   __m128 *x, __m128 *y)
{
    const __m128 zero = _mm_setzero_ps();
    const __m128 a = _mm_loadl_pi(zero, (const __m64 *) vertex[0][slot]);
    const __m128 b = _mm_loadl_pi(zero, (const __m64 *) vertex[1][slot]);
    const __m128 c = _mm_loadl_pi(zero, (const __m64 *) vertex[2][slot]);
    const __m128 d = _mm_loadl_pi(zero, (const __m64 *) vertex[3][slot]);
    const __m128 ab = _mm_movelh_ps(a, b), cd = _mm_movelh_ps(c, d);
    *x = _mm_shuffle_ps(ab, cd, _MM_SHUFFLE(2, 0, 2, 0));
    *y = _mm_shuffle_ps(ab, cd, _MM_SHUFFLE(3, 1, 3, 1));
}

/* Prepare four complete triangles from immutable snapped records. A live
 * lane retains the scalar sort's tie rules, integer edge differences,
 * rounded area operations and exact division. The ordinary walker still
 * computes slopes, sample endpoints, offset and interpolation planes.
 * No reciprocal approximation or replacement coverage rule is involved. */
static INLINE GLuint
sw_prepare_compact_geometry(const GLfloat *vertices, GLuint stride,
    const GLuint *elements, GLfloat backfaceSign, GLfloat cullSign,
    struct sw_compact_geometry_packet *packet)
{
    __m128 x0, x1, x2, y0, y1, y2;
    GLuint lane, slot, mask;
    for (lane = 0; lane < 4; ++lane)
        for (slot = 0; slot < 3; ++slot) {
            const GLuint i = lane * 3 + slot;
            packet->vertex[lane][slot] = vertices + stride * (elements ? elements[i] : i);
        }
    sw_compact_load_xy(packet->vertex, 0, &x0, &y0);
    sw_compact_load_xy(packet->vertex, 1, &x1, &y1);
    sw_compact_load_xy(packet->vertex, 2, &x2, &y2);
    {
        const __m128 order01 = _mm_cmple_ps(y0, y1);
        const __m128 lowY = _mm_min_ps(y0, y1), highY = _mm_max_ps(y0, y1);
        const __m128 atEnd = _mm_cmple_ps(highY, y2);
        const __m128 atStart = _mm_andnot_ps(atEnd, _mm_cmple_ps(y2, lowY));
        const __m128 lowX = sw_compact_select(order01, x0, x1);
        const __m128 highX = sw_compact_select(order01, x1, x0);
        const __m128i minX = _mm_cvttps_epi32(sw_compact_select(atStart, x2, lowX));
        const __m128i midX = _mm_cvttps_epi32(sw_compact_select(atEnd, highX,
                                              sw_compact_select(atStart, lowX, x2)));
        const __m128i maxX = _mm_cvttps_epi32(sw_compact_select(atEnd, x2, highX));
        const __m128i minY = _mm_cvttps_epi32(_mm_min_ps(lowY, y2));
        const __m128i midY = _mm_cvttps_epi32(_mm_min_ps(highY, _mm_max_ps(lowY, y2)));
        const __m128i maxY = _mm_cvttps_epi32(_mm_max_ps(highY, y2));
        const __m128 scale = _mm_set1_ps(1.0F / FIXED_SCALE);
        const __m128 mx = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxX, minX)), scale);
        const __m128 my = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxY, minY)), scale);
        const __m128 bx = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(midX, minX)), scale);
        const __m128 by = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(midY, minY)), scale);
        const __m128 area = _mm_sub_ps(_mm_mul_ps(mx, by), _mm_mul_ps(bx, my));
        const __m128 sign = _mm_set1_ps(-0.0F);
        const __m128 flip = _mm_xor_ps(order01, _mm_or_ps(atEnd, atStart));
        const __m128 bf = _mm_xor_ps(_mm_set1_ps(backfaceSign), _mm_and_ps(flip, sign));
        const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0F);
        const __m128 infinity = _mm_castsi128_ps(_mm_set1_epi32(0x7f800000));
        const __m128 finite = _mm_cmplt_ps(_mm_andnot_ps(sign, area), infinity);
        const __m128 culled = _mm_cmplt_ps(_mm_mul_ps(_mm_mul_ps(area, bf),
                                                     _mm_set1_ps(cullSign)), zero);
        const __m128i height = _mm_sub_epi32(maxY, minY);
        const __m128i first = _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), minY),
                                          _mm_set1_epi32(FIXED_FRAC_MASK));
        const __m128i bias = _mm_set1_epi32(INT_MIN);
        const __m128 rows = _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_xor_si128(height, bias),
                                                           _mm_xor_si128(first, bias)));
        const __m128 live = _mm_and_ps(rows, _mm_andnot_ps(culled,
                                          _mm_and_ps(finite, _mm_cmpneq_ps(area, zero))));
        __m128 inv;
        __m128i order, facing;
        mask = (GLuint) _mm_movemask_ps(live);
        if (!mask) return 0;
        /* Rejected lanes never divide by zero or a nonfinite area. */
        inv = _mm_div_ps(one, sw_compact_select(live, area, one));
        facing = _mm_and_si128(_mm_castps_si128(_mm_cmpgt_ps(_mm_mul_ps(inv, bf), zero)),
                               _mm_set1_epi32(1));
        order = _mm_or_si128(_mm_and_si128(_mm_castps_si128(order01), _mm_set1_epi32(1)),
                 _mm_or_si128(_mm_and_si128(_mm_castps_si128(atEnd), _mm_set1_epi32(2)),
                              _mm_and_si128(_mm_castps_si128(atStart), _mm_set1_epi32(4))));
        _mm_storeu_si128((__m128i *) packet->order, order);
        _mm_storeu_si128((__m128i *) packet->facing, facing);
        _mm_storeu_ps(packet->inverseArea, inv);
        _mm_storeu_ps(packet->dx[0], mx);
        _mm_storeu_ps(packet->dy[0], my);
        _mm_storeu_ps(packet->dx[1], _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxX, midX)), scale));
        _mm_storeu_ps(packet->dy[1], _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxY, midY)), scale));
        _mm_storeu_ps(packet->dx[2], bx);
        _mm_storeu_ps(packet->dy[2], by);
    }
    return mask;
}
#else
#define SWRAST_PREPARED_GEOMETRY_PACKETS 0
#endif

/* Preserve Z, W and the attribute payload. Offset records reserve two
 * words after XYZW for the unsnapped X/Y needed by the slope calculation.
 * Only the prepared triangle entry can consume the resulting format. */
static INLINE GLboolean
sw_prepare_compact_coordinates(GLfloat *vertices, GLuint stride, GLuint count,
                               GLboolean preserveWindowXY)
{
#if SWRAST_PREPARED_COMPACT_COORDS
    const GLint snapMask = ~((FIXED_ONE / (1 << SUB_PIXEL_BITS)) - 1);
    GLuint i;
    if (sizeof(GLfixed) != 4)
        return GL_FALSE;
    for (i = 0; i < count; ++i, vertices += stride) {
        const GLfixed x = FloatToFixed(vertices[0] + 0.5F) & snapMask;
        const GLfixed y = FloatToFixed(vertices[1] - 0.5F) & snapMask;
        if (preserveWindowXY) {
            vertices[4] = vertices[0];
            vertices[5] = vertices[1];
        }
        vertices[0] = (GLfloat) x;
        vertices[1] = (GLfloat) y;
    }
    return GL_TRUE;
#else
    (void) vertices;
    (void) stride;
    (void) count;
    (void) preserveWindowXY;
    return GL_FALSE;
#endif
}

#endif
