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

/* Compile packed geometry independently so changes to its SIMD schedule
 * do not change classic triangle compilation. The ordinary walker still
 * owns surviving edge records and interpolation. */
extern GLuint
_swrast_prepare_compact_geometry(const GLfloat *vertices, GLuint stride,
    const GLuint *elements, GLfloat backfaceSign, GLfloat cullSign,
    struct sw_compact_geometry_packet *packet);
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
