/*
 * Mesa 3-D graphics library
 * Version:  7.0.1
 *
 * Copyright (C) 1999-2007  Brian Paul   All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * BRIAN PAUL BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
 * AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */


#include "glheader.h"
#include "colormac.h"
#include "image.h"
#include "imports.h"
#include <float.h>

/* This implements the IEEE scalar macro below, including its bitwise
 * handling of negative values and NaNs. Extended-precision evaluation
 * and DEBUG use different rounding, so retain their scalar macros. MSVC
 * AVX builds also retain scalar arithmetic because its intrinsics cannot
 * express the scalar macro's compiler-controlled multiply/add contraction. */
#if defined(USE_IEEE) && !defined(DEBUG) && \
    defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0 && \
    !defined(MESA_COLOR_SCALAR) && \
    !(defined(_MSC_VER) && !defined(__clang__) && defined(__AVX__)) && \
    (defined(__SSE2__) || defined(_M_X64) || \
     (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define MESA_COLOR_SSE2 1
#else
#define MESA_COLOR_SSE2 0
#endif


#if MESA_COLOR_SSE2
static void
float_to_ubyte(const GLubyte *input, GLubyte *output, GLuint count,
               const GLubyte mask[])
{
    const __m128 scale = _mm_set1_ps(255.0F / 256.0F);
    const __m128 bias = _mm_set1_ps(32768.0F);
    const __m128i limit = _mm_set1_epi32(IEEE_0996 - 1);
    const __m128i lowByte = _mm_set1_epi32(255);
    GLuint i;
    for (i = 0; i < count; ++i) {
        if (!mask || mask[i]) {
            __m128i bits, negative, high, rounded;
            __m128 value;
            GLuint pixel;
            /* Load one complete pixel before writing four bytes. This
             * supports in-place shrinking and unaligned allocation ends. */
            memcpy(&bits, input + i * sizeof(bits), sizeof(bits));
            negative = _mm_srai_epi32(bits, 31);
            high = _mm_cmpgt_epi32(bits, limit);
            /* Do not perform arithmetic on values the scalar macro clamps,
             * especially signaling NaNs and infinities. Signed comparisons
             * preserve its negative-NaN -> 0, positive-NaN -> 255 behavior. */
            value = _mm_castsi128_ps(_mm_andnot_si128(
                _mm_or_si128(negative, high), bits));
            /* A single vector expression follows the scalar expression's
             * FP contraction policy. In particular, Clang may fuse scalar
             * a*b+c with FMA while keeping nested SSE intrinsics separate. */
#if defined(__GNUC__) || defined(__clang__)
            value = value * scale + bias;
#else
            value = _mm_add_ps(_mm_mul_ps(value, scale), bias);
#endif
            rounded = _mm_castps_si128(value);
            rounded = _mm_and_si128(_mm_or_si128(rounded, high), lowByte);
            rounded = _mm_packs_epi32(rounded, rounded);
            rounded = _mm_packus_epi16(rounded, rounded);
            pixel = (GLuint) _mm_cvtsi128_si32(rounded);
            memcpy(output + i * sizeof(pixel), &pixel, sizeof(pixel));
        }
    }
}
#endif


/**
 * Convert an array of RGBA colors from one datatype to another.
 * Source and destination may be identical, or they must not overlap.
 * Expand backwards and shrink forwards so no output overwrites unread
 * input. Snapshot each pixel before storing: the first pixel overlaps
 * even with the correct traversal direction. Small memcpy calls also
 * avoid alignment and aliasing assumptions between unlike channel types.
 * Masked destination pixels are left untouched in either case.
 */
void
_mesa_convert_colors(GLenum srcType, const GLvoid *src,
		     GLenum dstType, GLvoid *dst,
		     GLuint count, const GLubyte mask[])
{
    const GLubyte *input = (const GLubyte *) src;
    GLubyte *output = (GLubyte *) dst;

    ASSERT(srcType != dstType);

    switch (srcType) {
	case GL_UNSIGNED_BYTE:
	    if (dstType == GL_UNSIGNED_SHORT) {
		GLuint i;
		for (i = count; i-- > 0;) {
		    if (!mask || mask[i]) {
			GLubyte rgba[4];
			GLushort color[4];
			memcpy(rgba, input + i * sizeof(rgba), sizeof(rgba));
			color[RCOMP] = UBYTE_TO_USHORT(rgba[RCOMP]);
			color[GCOMP] = UBYTE_TO_USHORT(rgba[GCOMP]);
			color[BCOMP] = UBYTE_TO_USHORT(rgba[BCOMP]);
			color[ACOMP] = UBYTE_TO_USHORT(rgba[ACOMP]);
			memcpy(output + i * sizeof(color), color, sizeof(color));
		    }
		}
	    } else {
		GLuint i;
		ASSERT(dstType == GL_FLOAT);
		for (i = count; i-- > 0;) {
		    if (!mask || mask[i]) {
			GLubyte rgba[4];
			GLfloat color[4];
			memcpy(rgba, input + i * sizeof(rgba), sizeof(rgba));
			color[RCOMP] = UBYTE_TO_FLOAT(rgba[RCOMP]);
			color[GCOMP] = UBYTE_TO_FLOAT(rgba[GCOMP]);
			color[BCOMP] = UBYTE_TO_FLOAT(rgba[BCOMP]);
			color[ACOMP] = UBYTE_TO_FLOAT(rgba[ACOMP]);
			memcpy(output + i * sizeof(color), color, sizeof(color));
		    }
		}
	    }
	    break;
	case GL_UNSIGNED_SHORT:
	    if (dstType == GL_UNSIGNED_BYTE) {
		GLuint i;
		for (i = 0; i < count; i++) {
		    if (!mask || mask[i]) {
			GLushort rgba[4];
			GLubyte color[4];
			memcpy(rgba, input + i * sizeof(rgba), sizeof(rgba));
			color[RCOMP] = USHORT_TO_UBYTE(rgba[RCOMP]);
			color[GCOMP] = USHORT_TO_UBYTE(rgba[GCOMP]);
			color[BCOMP] = USHORT_TO_UBYTE(rgba[BCOMP]);
			color[ACOMP] = USHORT_TO_UBYTE(rgba[ACOMP]);
			memcpy(output + i * sizeof(color), color, sizeof(color));
		    }
		}
	    } else {
		GLuint i;
		ASSERT(dstType == GL_FLOAT);
		for (i = count; i-- > 0;) {
		    if (!mask || mask[i]) {
			GLushort rgba[4];
			GLfloat color[4];
			memcpy(rgba, input + i * sizeof(rgba), sizeof(rgba));
			color[RCOMP] = USHORT_TO_FLOAT(rgba[RCOMP]);
			color[GCOMP] = USHORT_TO_FLOAT(rgba[GCOMP]);
			color[BCOMP] = USHORT_TO_FLOAT(rgba[BCOMP]);
			color[ACOMP] = USHORT_TO_FLOAT(rgba[ACOMP]);
			memcpy(output + i * sizeof(color), color, sizeof(color));
		    }
		}
	    }
	    break;
	case GL_FLOAT:
	    if (dstType == GL_UNSIGNED_BYTE) {
#if MESA_COLOR_SSE2
                float_to_ubyte(input, output, count, mask);
#else
		GLuint i;
		for (i = 0; i < count; i++) {
		    if (!mask || mask[i]) {
			GLfloat rgba[4];
			GLubyte color[4];
			memcpy(rgba, input + i * sizeof(rgba), sizeof(rgba));
			UNCLAMPED_FLOAT_TO_UBYTE(color[RCOMP], rgba[RCOMP]);
			UNCLAMPED_FLOAT_TO_UBYTE(color[GCOMP], rgba[GCOMP]);
			UNCLAMPED_FLOAT_TO_UBYTE(color[BCOMP], rgba[BCOMP]);
			UNCLAMPED_FLOAT_TO_UBYTE(color[ACOMP], rgba[ACOMP]);
			memcpy(output + i * sizeof(color), color, sizeof(color));
		    }
		}
#endif
	    } else {
		GLuint i;
		ASSERT(dstType == GL_UNSIGNED_SHORT);
		for (i = 0; i < count; i++) {
		    if (!mask || mask[i]) {
			GLfloat rgba[4];
			GLushort color[4];
			memcpy(rgba, input + i * sizeof(rgba), sizeof(rgba));
			UNCLAMPED_FLOAT_TO_USHORT(color[RCOMP], rgba[RCOMP]);
			UNCLAMPED_FLOAT_TO_USHORT(color[GCOMP], rgba[GCOMP]);
			UNCLAMPED_FLOAT_TO_USHORT(color[BCOMP], rgba[BCOMP]);
			UNCLAMPED_FLOAT_TO_USHORT(color[ACOMP], rgba[ACOMP]);
			memcpy(output + i * sizeof(color), color, sizeof(color));
		    }
		}
	    }
	    break;
	default:
	    _mesa_problem(NULL, "Invalid datatype in _mesa_convert_colors");
    }
}
