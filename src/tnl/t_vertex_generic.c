
/*
 * Copyright 2003 Tungsten Graphics, inc.
 * All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * on the rights to use, copy, modify, merge, publish, distribute, sub
 * license, and/or sell copies of the Software, and to permit persons to whom
 * the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.  IN NO EVENT SHALL
 * TUNGSTEN GRAPHICS AND/OR THEIR SUPPLIERS BE LIABLE FOR ANY CLAIM,
 * DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
 * USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * Authors:
 *    Keith Whitwell <keithw@tungstengraphics.com>
 */

#include "glheader.h"
#include "context.h"
#include "colormac.h"
#include "t_context.h"
#include "t_vertex.h"
#include "simple_list.h"
#include <float.h>
#include <limits.h>

/* x87 float expressions may retain extended intermediates. Keep their
 * scalar arithmetic rather than introducing SSE rounding at each step. */
#if !defined(MESA_VERTEX_EMIT_SCALAR) && \
    (!defined(FLT_EVAL_METHOD) || FLT_EVAL_METHOD == 0) && \
    (defined(__SSE2__) || defined(_M_X64) || \
    (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define MESA_VERTEX_EMIT_SIMD 1
#else
#define MESA_VERTEX_EMIT_SIMD 0
#endif

/* Prepared fixed coordinates must fit exactly in their float records.
 * Retain the two-pass builder when contraction/reassociation could change
 * the viewport result before snapping, or when C uses wider intermediates. */
#if MESA_VERTEX_EMIT_SIMD && defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0 && \
    !TRIANGLE_WALK_DOUBLE && FLT_RADIX == 2 && \
    INT_MAX == 2147483647 && INT_MIN == (-2147483647 - 1) && \
    FIXED_SHIFT >= SUB_PIXEL_BITS && \
    FLT_MANT_DIG >= 31 - FIXED_SHIFT + SUB_PIXEL_BITS && \
    !defined(__FMA__) && !defined(__FMA4__) && !defined(__FAST_MATH__) && \
    !defined(__ASSOCIATIVE_MATH__) && !defined(__RECIPROCAL_MATH__) && \
    !(defined(_MSC_VER) && (defined(__AVX2__) || defined(_M_FP_FAST)))
#define MESA_VERTEX_PREPARED_EMIT 1
#else
#define MESA_VERTEX_PREPARED_EMIT 0
#endif


/*
 * These functions take the NDC coordinates pointed to by 'in', apply the
 * NDC->Viewport mapping and store the results at 'v'.
 */

static INLINE void insert_4f_viewport_4(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[5] * in[1] + vp[13];
    out[2] = vp[10] * in[2] + vp[14];
    out[3] = in[3];
}

static INLINE void insert_4f_viewport_3(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[5] * in[1] + vp[13];
    out[2] = vp[10] * in[2] + vp[14];
    out[3] = 1;
}

static INLINE void insert_4f_viewport_2(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[5] * in[1] + vp[13];
    out[2] = vp[14];
    out[3] = 1;
}

static INLINE void insert_4f_viewport_1(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[13];
    out[2] = vp[14];
    out[3] = 1;
}

static INLINE void insert_3f_viewport_3(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[5] * in[1] + vp[13];
    out[2] = vp[10] * in[2] + vp[14];
}

static INLINE void insert_3f_viewport_2(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[5] * in[1] + vp[13];
    out[2] = vp[10] * in[2] + vp[14];
}

static INLINE void insert_3f_viewport_1(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[13];
    out[2] = vp[14];
}

static INLINE void insert_2f_viewport_2(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[5] * in[1] + vp[13];
}

static INLINE void insert_2f_viewport_1(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    GLfloat *out = (GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = vp[0] * in[0] + vp[12];
    out[1] = vp[13];
}


/*
 * These functions do the same as above, except for the viewport mapping.
 */

static INLINE void insert_4f_4(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[2];
    out[3] = in[3];
}

static INLINE void insert_4f_3(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[2];
    out[3] = 1;
}

static INLINE void insert_4f_2(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = 0;
    out[3] = 1;
}

static INLINE void insert_4f_1(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = 0;
    out[2] = 0;
    out[3] = 1;
}

static INLINE void insert_3f_xyw_4(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[3];
}

static INLINE void insert_3f_xyw_err(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    (void) a;
    (void) v;
    (void) in;
    _mesa_exit(1);
}

static INLINE void insert_3f_3(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[2];
}

static INLINE void insert_3f_2(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = 0;
}

static INLINE void insert_3f_1(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = 0;
    out[2] = 0;
}


static INLINE void insert_2f_2(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
}

static INLINE void insert_2f_1(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
    out[1] = 0;
}

static INLINE void insert_1f_1(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    GLfloat *out = (GLfloat *)(v);
    (void) a;

    out[0] = in[0];
}

static INLINE void insert_null(const struct tnl_clipspace_attr *a, GLubyte *v, const GLfloat *in)
{
    (void) a;
    (void) v;
    (void) in;
}

static INLINE void insert_4chan_4f_rgba_4(const struct tnl_clipspace_attr *a, GLubyte *v,
	const GLfloat *in)
{
    GLchan *c = (GLchan *)v;
    (void) a;
    UNCLAMPED_FLOAT_TO_CHAN(c[0], in[0]);
    UNCLAMPED_FLOAT_TO_CHAN(c[1], in[1]);
    UNCLAMPED_FLOAT_TO_CHAN(c[2], in[2]);
    UNCLAMPED_FLOAT_TO_CHAN(c[3], in[3]);
}

static INLINE void insert_4chan_4f_rgba_3(const struct tnl_clipspace_attr *a, GLubyte *v,
	const GLfloat *in)
{
    GLchan *c = (GLchan *)v;
    (void) a;
    UNCLAMPED_FLOAT_TO_CHAN(c[0], in[0]);
    UNCLAMPED_FLOAT_TO_CHAN(c[1], in[1]);
    UNCLAMPED_FLOAT_TO_CHAN(c[2], in[2]);
    c[3] = CHAN_MAX;
}

static INLINE void insert_4chan_4f_rgba_2(const struct tnl_clipspace_attr *a, GLubyte *v,
	const GLfloat *in)
{
    GLchan *c = (GLchan *)v;
    (void) a;
    UNCLAMPED_FLOAT_TO_CHAN(c[0], in[0]);
    UNCLAMPED_FLOAT_TO_CHAN(c[1], in[1]);
    c[2] = 0;
    c[3] = CHAN_MAX;
}

static INLINE void insert_4chan_4f_rgba_1(const struct tnl_clipspace_attr *a, GLubyte *v,
	const GLfloat *in)
{
    GLchan *c = (GLchan *)v;
    (void) a;
    UNCLAMPED_FLOAT_TO_CHAN(c[0], in[0]);
    c[1] = 0;
    c[2] = 0;
    c[3] = CHAN_MAX;
}

static INLINE void insert_4ub_4f_rgba_4(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[2]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[3]);
}

static INLINE void insert_4ub_4f_rgba_3(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[2]);
    v[3] = 0xff;
}

static INLINE void insert_4ub_4f_rgba_2(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    v[2] = 0;
    v[3] = 0xff;
}

static INLINE void insert_4ub_4f_rgba_1(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
    v[1] = 0;
    v[2] = 0;
    v[3] = 0xff;
}

static INLINE void insert_4ub_4f_bgra_4(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[2]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[3]);
}

static INLINE void insert_4ub_4f_bgra_3(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[2]);
    v[3] = 0xff;
}

static INLINE void insert_4ub_4f_bgra_2(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    v[0] = 0;
    v[3] = 0xff;
}

static INLINE void insert_4ub_4f_bgra_1(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[0]);
    v[1] = 0;
    v[0] = 0;
    v[3] = 0xff;
}

static INLINE void insert_4ub_4f_argb_4(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[2]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[3]);
}

static INLINE void insert_4ub_4f_argb_3(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[2]);
    v[0] = 0xff;
}

static INLINE void insert_4ub_4f_argb_2(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[1]);
    v[3] = 0x00;
    v[0] = 0xff;
}

static INLINE void insert_4ub_4f_argb_1(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[0]);
    v[2] = 0x00;
    v[3] = 0x00;
    v[0] = 0xff;
}

static INLINE void insert_4ub_4f_abgr_4(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[2]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[3]);
}

static INLINE void insert_4ub_4f_abgr_3(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[2]);
    v[0] = 0xff;
}

static INLINE void insert_4ub_4f_abgr_2(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[1]);
    v[1] = 0x00;
    v[0] = 0xff;
}

static INLINE void insert_4ub_4f_abgr_1(const struct tnl_clipspace_attr *a, GLubyte *v,
					const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[3], in[0]);
    v[2] = 0x00;
    v[1] = 0x00;
    v[0] = 0xff;
}

static INLINE void insert_3ub_3f_rgb_3(const struct tnl_clipspace_attr *a, GLubyte *v,
				       const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[2]);
}

static INLINE void insert_3ub_3f_rgb_2(const struct tnl_clipspace_attr *a, GLubyte *v,
				       const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    v[2] = 0;
}

static INLINE void insert_3ub_3f_rgb_1(const struct tnl_clipspace_attr *a, GLubyte *v,
				       const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
    v[1] = 0;
    v[2] = 0;
}

static INLINE void insert_3ub_3f_bgr_3(const struct tnl_clipspace_attr *a, GLubyte *v,
				       const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[2]);
}

static INLINE void insert_3ub_3f_bgr_2(const struct tnl_clipspace_attr *a, GLubyte *v,
				       const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[0]);
    UNCLAMPED_FLOAT_TO_UBYTE(v[1], in[1]);
    v[0] = 0;
}

static INLINE void insert_3ub_3f_bgr_1(const struct tnl_clipspace_attr *a, GLubyte *v,
				       const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[2], in[0]);
    v[1] = 0;
    v[0] = 0;
}


static INLINE void insert_1ub_1f_1(const struct tnl_clipspace_attr *a, GLubyte *v,
				   const GLfloat *in)
{
    (void) a;
    UNCLAMPED_FLOAT_TO_UBYTE(v[0], in[0]);
}


/***********************************************************************
 * Functions to perform the reverse operations to the above, for
 * swrast translation and clip-interpolation.
 *
 * Currently always extracts a full 4 floats.
 */

static void extract_4f_viewport(const struct tnl_clipspace_attr *a, GLfloat *out,
				const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    const GLfloat * const vp = a->vp;

    /* Although included for completeness, the position coordinate is
     * usually handled differently during clipping.
     */
    out[0] = (in[0] - vp[12]) / vp[0];
    out[1] = (in[1] - vp[13]) / vp[5];
    out[2] = (in[2] - vp[14]) / vp[10];
    out[3] = in[3];
}

static void extract_3f_viewport(const struct tnl_clipspace_attr *a, GLfloat *out,
				const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = (in[0] - vp[12]) / vp[0];
    out[1] = (in[1] - vp[13]) / vp[5];
    out[2] = (in[2] - vp[14]) / vp[10];
    out[3] = 1;
}


static void extract_2f_viewport(const struct tnl_clipspace_attr *a, GLfloat *out,
				const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    const GLfloat * const vp = a->vp;

    out[0] = (in[0] - vp[12]) / vp[0];
    out[1] = (in[1] - vp[13]) / vp[5];
    out[2] = 0;
    out[3] = 1;
}


static void extract_4f(const struct tnl_clipspace_attr *a, GLfloat *out, const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[2];
    out[3] = in[3];
}

static void extract_3f_xyw(const struct tnl_clipspace_attr *a, GLfloat *out, const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = 0;
    out[3] = in[2];
}


static void extract_3f(const struct tnl_clipspace_attr *a, GLfloat *out, const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = in[2];
    out[3] = 1;
}


static void extract_2f(const struct tnl_clipspace_attr *a, GLfloat *out, const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    (void) a;

    out[0] = in[0];
    out[1] = in[1];
    out[2] = 0;
    out[3] = 1;
}

static void extract_1f(const struct tnl_clipspace_attr *a, GLfloat *out, const GLubyte *v)
{
    const GLfloat *in = (const GLfloat *)v;
    (void) a;

    out[0] = in[0];
    out[1] = 0;
    out[2] = 0;
    out[3] = 1;
}

static void extract_4chan_4f_rgba(const struct tnl_clipspace_attr *a, GLfloat *out,
				  const GLubyte *v)
{
    GLchan *c = (GLchan *)v;
    (void) a;

    out[0] = CHAN_TO_FLOAT(c[0]);
    out[1] = CHAN_TO_FLOAT(c[1]);
    out[2] = CHAN_TO_FLOAT(c[2]);
    out[3] = CHAN_TO_FLOAT(c[3]);
}

static void extract_4ub_4f_rgba(const struct tnl_clipspace_attr *a, GLfloat *out,
				const GLubyte *v)
{
    (void) a;
    out[0] = UBYTE_TO_FLOAT(v[0]);
    out[1] = UBYTE_TO_FLOAT(v[1]);
    out[2] = UBYTE_TO_FLOAT(v[2]);
    out[3] = UBYTE_TO_FLOAT(v[3]);
}

static void extract_4ub_4f_bgra(const struct tnl_clipspace_attr *a, GLfloat *out,
				const GLubyte *v)
{
    (void) a;
    out[2] = UBYTE_TO_FLOAT(v[0]);
    out[1] = UBYTE_TO_FLOAT(v[1]);
    out[0] = UBYTE_TO_FLOAT(v[2]);
    out[3] = UBYTE_TO_FLOAT(v[3]);
}

static void extract_4ub_4f_argb(const struct tnl_clipspace_attr *a, GLfloat *out,
				const GLubyte *v)
{
    (void) a;
    out[3] = UBYTE_TO_FLOAT(v[0]);
    out[0] = UBYTE_TO_FLOAT(v[1]);
    out[1] = UBYTE_TO_FLOAT(v[2]);
    out[2] = UBYTE_TO_FLOAT(v[3]);
}

static void extract_4ub_4f_abgr(const struct tnl_clipspace_attr *a, GLfloat *out,
				const GLubyte *v)
{
    (void) a;
    out[3] = UBYTE_TO_FLOAT(v[0]);
    out[2] = UBYTE_TO_FLOAT(v[1]);
    out[1] = UBYTE_TO_FLOAT(v[2]);
    out[0] = UBYTE_TO_FLOAT(v[3]);
}

static void extract_3ub_3f_rgb(const struct tnl_clipspace_attr *a, GLfloat *out,
			       const GLubyte *v)
{
    (void) a;
    out[0] = UBYTE_TO_FLOAT(v[0]);
    out[1] = UBYTE_TO_FLOAT(v[1]);
    out[2] = UBYTE_TO_FLOAT(v[2]);
    out[3] = 1;
}

static void extract_3ub_3f_bgr(const struct tnl_clipspace_attr *a, GLfloat *out,
			       const GLubyte *v)
{
    (void) a;
    out[2] = UBYTE_TO_FLOAT(v[0]);
    out[1] = UBYTE_TO_FLOAT(v[1]);
    out[0] = UBYTE_TO_FLOAT(v[2]);
    out[3] = 1;
}

static void extract_1ub_1f(const struct tnl_clipspace_attr *a, GLfloat *out, const GLubyte *v)
{
    (void) a;
    out[0] = UBYTE_TO_FLOAT(v[0]);
    out[1] = 0;
    out[2] = 0;
    out[3] = 1;
}


const struct tnl_format_info _tnl_format_info[EMIT_MAX] = {
    {
	"1f",
	extract_1f,
	{ insert_1f_1, insert_1f_1, insert_1f_1, insert_1f_1 },
	sizeof(GLfloat)
    },

    {
	"2f",
	extract_2f,
	{ insert_2f_1, insert_2f_2, insert_2f_2, insert_2f_2 },
	2 * sizeof(GLfloat)
    },

    {
	"3f",
	extract_3f,
	{ insert_3f_1, insert_3f_2, insert_3f_3, insert_3f_3 },
	3 * sizeof(GLfloat)
    },

    {
	"4f",
	extract_4f,
	{ insert_4f_1, insert_4f_2, insert_4f_3, insert_4f_4 },
	4 * sizeof(GLfloat)
    },

    {
	"2f_viewport",
	extract_2f_viewport,
	{
	    insert_2f_viewport_1, insert_2f_viewport_2, insert_2f_viewport_2,
	    insert_2f_viewport_2
	},
	2 * sizeof(GLfloat)
    },

    {
	"3f_viewport",
	extract_3f_viewport,
	{
	    insert_3f_viewport_1, insert_3f_viewport_2, insert_3f_viewport_3,
	    insert_3f_viewport_3
	},
	3 * sizeof(GLfloat)
    },

    {
	"4f_viewport",
	extract_4f_viewport,
	{
	    insert_4f_viewport_1, insert_4f_viewport_2, insert_4f_viewport_3,
	    insert_4f_viewport_4
	},
	4 * sizeof(GLfloat)
    },

    {
	"3f_xyw",
	extract_3f_xyw,
	{
	    insert_3f_xyw_err, insert_3f_xyw_err, insert_3f_xyw_err,
	    insert_3f_xyw_4
	},
	3 * sizeof(GLfloat)
    },

    {
	"1ub_1f",
	extract_1ub_1f,
	{ insert_1ub_1f_1, insert_1ub_1f_1, insert_1ub_1f_1, insert_1ub_1f_1 },
	sizeof(GLubyte)
    },

    {
	"3ub_3f_rgb",
	extract_3ub_3f_rgb,
	{
	    insert_3ub_3f_rgb_1, insert_3ub_3f_rgb_2, insert_3ub_3f_rgb_3,
	    insert_3ub_3f_rgb_3
	},
	3 * sizeof(GLubyte)
    },

    {
	"3ub_3f_bgr",
	extract_3ub_3f_bgr,
	{
	    insert_3ub_3f_bgr_1, insert_3ub_3f_bgr_2, insert_3ub_3f_bgr_3,
	    insert_3ub_3f_bgr_3
	},
	3 * sizeof(GLubyte)
    },

    {
	"4ub_4f_rgba",
	extract_4ub_4f_rgba,
	{
	    insert_4ub_4f_rgba_1, insert_4ub_4f_rgba_2, insert_4ub_4f_rgba_3,
	    insert_4ub_4f_rgba_4
	},
	4 * sizeof(GLubyte)
    },

    {
	"4ub_4f_bgra",
	extract_4ub_4f_bgra,
	{
	    insert_4ub_4f_bgra_1, insert_4ub_4f_bgra_2, insert_4ub_4f_bgra_3,
	    insert_4ub_4f_bgra_4
	},
	4 * sizeof(GLubyte)
    },

    {
	"4ub_4f_argb",
	extract_4ub_4f_argb,
	{
	    insert_4ub_4f_argb_1, insert_4ub_4f_argb_2, insert_4ub_4f_argb_3,
	    insert_4ub_4f_argb_4
	},
	4 * sizeof(GLubyte)
    },

    {
	"4ub_4f_abgr",
	extract_4ub_4f_abgr,
	{
	    insert_4ub_4f_abgr_1, insert_4ub_4f_abgr_2, insert_4ub_4f_abgr_3,
	    insert_4ub_4f_abgr_4
	},
	4 * sizeof(GLubyte)
    },

    {
	"4chan_4f_rgba",
	extract_4chan_4f_rgba,
	{
	    insert_4chan_4f_rgba_1, insert_4chan_4f_rgba_2, insert_4chan_4f_rgba_3,
	    insert_4chan_4f_rgba_4
	},
	4 * sizeof(GLchan)
    },

    {
	"pad",
	NULL,
	{ NULL, NULL, NULL, NULL },
	0
    }

};




/***********************************************************************
 * Hardwired fastpaths for emitting whole vertices or groups of
 * vertices
 */
#define EMIT5(NR, F0, F1, F2, F3, F4, NAME)				\
static void NAME( GLcontext *ctx,					\
		  GLuint count,						\
		  GLubyte *v )						\
{									\
   struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);			\
   struct tnl_clipspace_attr *a = vtx->attr;				\
   GLuint i;								\
									\
   for (i = 0 ; i < count ; i++, v += vtx->vertex_size) {		\
      if (NR > 0) {							\
	 F0( &a[0], v + a[0].vertoffset, (GLfloat *)a[0].inputptr );	\
	 a[0].inputptr += a[0].inputstride;				\
      }									\
      									\
      if (NR > 1) {							\
	 F1( &a[1], v + a[1].vertoffset, (GLfloat *)a[1].inputptr );	\
	 a[1].inputptr += a[1].inputstride;				\
      }									\
      									\
      if (NR > 2) {							\
	 F2( &a[2], v + a[2].vertoffset, (GLfloat *)a[2].inputptr );	\
	 a[2].inputptr += a[2].inputstride;				\
      }									\
      									\
      if (NR > 3) {							\
	 F3( &a[3], v + a[3].vertoffset, (GLfloat *)a[3].inputptr );	\
	 a[3].inputptr += a[3].inputstride;				\
      }									\
									\
      if (NR > 4) {							\
	 F4( &a[4], v + a[4].vertoffset, (GLfloat *)a[4].inputptr );	\
	 a[4].inputptr += a[4].inputstride;				\
      }									\
   }									\
}


#define EMIT2(F0, F1, NAME) EMIT5(2, F0, F1, insert_null, \
				  insert_null, insert_null, NAME)

#define EMIT3(F0, F1, F2, NAME) EMIT5(3, F0, F1, F2, insert_null, \
				      insert_null, NAME)

#define EMIT4(F0, F1, F2, F3, NAME) EMIT5(4, F0, F1, F2, F3, \
				          insert_null, NAME)


EMIT2(insert_3f_viewport_3, insert_4ub_4f_rgba_4, emit_viewport3_rgba4)
EMIT2(insert_3f_viewport_3, insert_4ub_4f_bgra_4, emit_viewport3_bgra4)
EMIT2(insert_3f_3, insert_4ub_4f_rgba_4, emit_xyz3_rgba4)

EMIT3(insert_4f_viewport_4, insert_4ub_4f_rgba_4, insert_2f_2, emit_viewport4_rgba4_st2)
EMIT3(insert_4f_viewport_4, insert_4ub_4f_bgra_4, insert_2f_2,  emit_viewport4_bgra4_st2)
EMIT3(insert_4f_4, insert_4ub_4f_rgba_4, insert_2f_2, emit_xyzw4_rgba4_st2)

EMIT4(insert_4f_viewport_4, insert_4ub_4f_rgba_4, insert_2f_2, insert_2f_2, emit_viewport4_rgba4_st2_st2)
EMIT4(insert_4f_viewport_4, insert_4ub_4f_bgra_4, insert_2f_2, insert_2f_2,  emit_viewport4_bgra4_st2_st2)
EMIT4(insert_4f_4, insert_4ub_4f_rgba_4, insert_2f_2, insert_2f_2, emit_xyzw4_rgba4_st2_st2)

/* Resolve these common shader layouts once, so the vertex loop contains
 * only the established inserts, without an attribute loop or format test.
 * Input strides, offsets and pointer advancement retain the EMIT contract. */
EMIT2(insert_4f_viewport_4, insert_4f_4, emit_viewport4_float4)
EMIT3(insert_4f_viewport_4, insert_4f_4, insert_4f_4, emit_viewport4_float4_float4)
EMIT4(insert_4f_viewport_4, insert_4f_4, insert_4f_4, insert_4f_4, emit_viewport4_float4_float4_float4)
EMIT5(5, insert_4f_viewport_4, insert_4f_4, insert_4f_4, insert_4f_4, insert_4f_4,
      emit_viewport4_float4_float4_float4_float4)

/* Shader outputs commonly consist of a viewport position, float vectors
 * and scalar fields such as point size. Inline their established inserts
 * instead of dispatching a callback for every attribute of every vertex.
 * Preserve vertex/attribute order, source strides and pointer advancement;
 * short vectors and converted colors retain the generic emitter. */
static void
emit_float_attributes(GLcontext *ctx, GLuint count, GLubyte *v)
{
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    struct tnl_clipspace_attr *a = vtx->attr;
    const GLuint attr_count = vtx->attr_count;
    const GLuint stride = vtx->vertex_size;
    GLuint i, j;

    for (i = 0; i < count; ++i, v += stride) {
        const GLfloat *in = (const GLfloat *) a[0].inputptr;
        a[0].inputptr += a[0].inputstride;
        insert_4f_viewport_4(a, v + a[0].vertoffset, in);
        for (j = 1; j < attr_count; ++j) {
            in = (const GLfloat *) a[j].inputptr;
            a[j].inputptr += a[j].inputstride;
            if (a[j].emit == insert_4f_4)
                insert_4f_4(a + j, v + a[j].vertoffset, in);
            else
                insert_1f_1(a + j, v + a[j].vertoffset, in);
        }
    }
}


/* Batch preparation requires that emission cannot overwrite an input or
 * viewport matrix. Integer differences avoid overflowing range-end addresses.
 * The generic path preserves the original order for aliases. */
static GLboolean
emit_ranges_overlap(const void *a, size_t asize, const void *b, size_t bsize)
{
    const uintptr_t x = (uintptr_t) a, y = (uintptr_t) b;
    return x <= y ? y - x < asize : x - y < bsize;
}

static GLboolean
emit_inputs_unaliased(const struct tnl_clipspace *vtx, GLuint count,
                      const GLubyte *dest)
{
    const size_t limit = (size_t) -1;
    size_t outputBytes;
    GLuint j;
    if (!vtx->vertex_size || count > limit / vtx->vertex_size) return GL_FALSE;
    outputBytes = (size_t) count * vtx->vertex_size;
    for (j = 0; j < vtx->attr_count; ++j) {
        const struct tnl_clipspace_attr *a = vtx->attr + j;
        size_t inputBytes = a->inputsize * sizeof(GLfloat);
        if (a->vertoffset > vtx->vertex_size ||
            a->vertattrsize > vtx->vertex_size - a->vertoffset)
            return GL_FALSE;
        if (a->inputstride && count - 1 > (limit - inputBytes) / a->inputstride)
            return GL_FALSE;
        inputBytes += (size_t) (count - 1) * a->inputstride;
        if (emit_ranges_overlap(a->inputptr, inputBytes, dest, outputBytes) ||
            (a->vp && emit_ranges_overlap(a->vp, 16 * sizeof(GLfloat), dest, outputBytes)))
            return GL_FALSE;
    }
    return GL_TRUE;
}

union emit_packed_value {
    GLfloat floats[4];
    GLchan channels[4];
    GLubyte bytes[16];
};

/* Resolve constant copies outside the vertex loop. Fixed-size memcpy keeps
 * byte colors, float payloads and unaligned destinations bit-exact, without
 * treating packed bytes as float values or copying record padding. */
#define PACKED_COPY(N) \
static void emit_packed_##N(const struct tnl_clipspace_attr *a, \
                           GLubyte *out, const GLfloat *in) \
{ \
    (void) a; \
    memcpy(out, in, N); \
}
PACKED_COPY(1)
PACKED_COPY(3)
PACKED_COPY(4)
PACKED_COPY(8)
PACKED_COPY(12)
PACKED_COPY(16)
#undef PACKED_COPY

static tnl_insert_func
emit_packed_copy(GLuint bytes)
{
    switch (bytes) {
    case 1: return emit_packed_1;
    case 3: return emit_packed_3;
    case 4: return emit_packed_4;
    case 8: return emit_packed_8;
    case 12: return emit_packed_12;
    case 16: return emit_packed_16;
    default: return NULL;
    }
}

static GLboolean
emit_constant_layout(const struct tnl_clipspace *vtx)
{
    GLboolean constant = GL_FALSE;
    GLuint j;
    for (j = 0; j < vtx->attr_count; ++j)
        constant |= !vtx->attr[j].inputstride;
    if (!constant) return GL_FALSE;
    for (j = 0; j < vtx->attr_count; ++j) {
        const struct tnl_clipspace_attr *a = vtx->attr + j;
        /* Every write must fit in the range checked for input aliases.
         * Overlapping fields within a record retain their write order. */
        if (a->vertoffset > vtx->vertex_size ||
            a->vertattrsize > vtx->vertex_size - a->vertoffset)
            return GL_FALSE;
        if (!a->inputstride && !emit_packed_copy(a->vertattrsize)) return GL_FALSE;
    }
    return constant;
}

static void
emit_constant_attributes(GLcontext *ctx, GLuint count, GLubyte *v)
{
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    struct tnl_clipspace_attr *a = vtx->attr;
    struct {
        union emit_packed_value packed;
        tnl_insert_func emit;
        const GLubyte *input;
    } plan[_TNL_ATTRIB_MAX];
    GLuint i, j;
    if (count < 2 || !emit_inputs_unaliased(vtx, count, v)) {
        _tnl_generic_emit(ctx, count, v);
        return;
    }
    for (j = 0; j < vtx->attr_count; ++j) {
        plan[j].input = a[j].inputptr;
        plan[j].emit = a[j].emit;
        if (!a[j].inputstride) {
            a[j].emit(a + j, plan[j].packed.bytes, (const GLfloat *) a[j].inputptr);
            plan[j].input = plan[j].packed.bytes;
            plan[j].emit = emit_packed_copy(a[j].vertattrsize);
        }
    }
    for (i = 0; i < count; ++i, v += vtx->vertex_size)
        for (j = 0; j < vtx->attr_count; ++j) {
            const GLfloat *in = (const GLfloat *) plan[j].input;
            plan[j].input += a[j].inputstride;
            plan[j].emit(a + j, v + a[j].vertoffset, in);
        }
    for (j = 0; j < vtx->attr_count; ++j)
        a[j].inputptr += (size_t) count * a[j].inputstride;
}

/* Keep the common position-plus-constant layout in one vertex loop. The
 * established converter runs once under this call's rounding mode. Values
 * are never cached across batches, uniform changes or viewport updates. */
#define EMIT_CONSTANT_POSITION(POS, N, NAME) \
static void NAME(GLcontext *ctx, GLuint count, GLubyte *v) \
{ \
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx); \
    struct tnl_clipspace_attr *a = vtx->attr; \
    union emit_packed_value packed; \
    GLuint i; \
    if (count < 2 || !emit_inputs_unaliased(vtx, count, v)) { \
        _tnl_generic_emit(ctx, count, v); \
        return; \
    } \
    a[1].emit(a + 1, packed.bytes, (const GLfloat *) a[1].inputptr); \
    for (i = 0; i < count; ++i, v += vtx->vertex_size) { \
        POS(a, v + a[0].vertoffset, (const GLfloat *) a[0].inputptr); \
        a[0].inputptr += a[0].inputstride; \
        memcpy(v + a[1].vertoffset, packed.bytes, N); \
    } \
}
EMIT_CONSTANT_POSITION(insert_4f_viewport_3, 4, emit_viewport3_constant4)
EMIT_CONSTANT_POSITION(insert_4f_viewport_3, 8, emit_viewport3_constant8)
EMIT_CONSTANT_POSITION(insert_4f_viewport_3, 16, emit_viewport3_constant16)
EMIT_CONSTANT_POSITION(insert_4f_viewport_4, 4, emit_viewport4_constant4)
EMIT_CONSTANT_POSITION(insert_4f_viewport_4, 8, emit_viewport4_constant8)
EMIT_CONSTANT_POSITION(insert_4f_viewport_4, 16, emit_viewport4_constant16)
#undef EMIT_CONSTANT_POSITION

#if MESA_VERTEX_EMIT_SIMD
/* Prepare the viewport once per call, then transform XYZ together. Mask W
 * before arithmetic and copy its original bits afterward: multiplying W by
 * one or adding zero would change signed zero or a NaN payload. The scalar
 * emitter remains the fallback for aliases and short/converted layouts. */
static INLINE __m128
emit_viewport_position(const GLfloat *in, GLuint size,
                       __m128 scale, __m128 bias, __m128 xyz)
{
    __m128 value, result;
    if (size == 4)
        value = _mm_loadu_ps(in);
    else {
        const __m128 xy = _mm_castsi128_ps(_mm_loadl_epi64((const __m128i *) in));
        const __m128 zw = _mm_unpacklo_ps(_mm_load_ss(in + 2), _mm_set_ss(1.0f));
        value = _mm_movelh_ps(xy, zw);
    }
    result = _mm_add_ps(_mm_mul_ps(scale, _mm_and_ps(value, xyz)), bias);
    return _mm_or_ps(_mm_and_ps(result, xyz), _mm_andnot_ps(xyz, value));
}

/* NR and PACKED are compile-time layout choices. Keep one vertex-major
 * loop, including overlapping output fields, and copy no record padding.
 * Bind source cursors, strides and destinations after any color converter
 * has run. None of these values survives a call or viewport/state change. */
#define EMIT_VIEWPORT_BATCH(NR, PACKED, SIZE, NAME) \
static void NAME(GLcontext *ctx, GLuint count, GLubyte *v) \
{ \
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx); \
    struct tnl_clipspace_attr *a = vtx->attr; \
    const GLubyte *input[NR]; \
    GLuint strides[NR], offsets[NR], i, j; \
    const GLuint stride = vtx->vertex_size; \
    union emit_packed_value packed; \
    __m128 scale, bias; \
    const __m128 xyz = _mm_castsi128_ps(_mm_set_epi32(0, -1, -1, -1)); \
    if (count < 2 || !emit_inputs_unaliased(vtx, count, v)) { \
        _tnl_generic_emit(ctx, count, v); \
        return; \
    } \
    if (PACKED) a[1].emit(a + 1, packed.bytes, (const GLfloat *) a[1].inputptr); \
    for (j = 0; j < NR; ++j) { \
        input[j] = a[j].inputptr; \
        strides[j] = a[j].inputstride; \
        offsets[j] = a[j].vertoffset; \
    } \
    scale = _mm_set_ps(0, a[0].vp[10], a[0].vp[5], a[0].vp[0]); \
    bias = _mm_set_ps(0, a[0].vp[14], a[0].vp[13], a[0].vp[12]); \
    for (i = 0; i < count; ++i, v += stride) { \
        const __m128 position = emit_viewport_position((const GLfloat *) input[0], \
                                                       SIZE, scale, bias, xyz); \
        _mm_storeu_ps((GLfloat *) (v + offsets[0]), position); \
        for (j = 1; j < NR; ++j) { \
            if (PACKED) memcpy(v + offsets[j], packed.bytes, PACKED); \
            else memcpy(v + offsets[j], input[j], 16); \
        } \
        for (j = 0; j < NR; ++j) input[j] += strides[j]; \
    } \
    for (j = 0; j < NR; ++j) a[j].inputptr = (GLubyte *) input[j]; \
}
EMIT_VIEWPORT_BATCH(2, 0, 4, emit_viewport_batch_float1)
EMIT_VIEWPORT_BATCH(3, 0, 4, emit_viewport_batch_float2)
EMIT_VIEWPORT_BATCH(4, 0, 4, emit_viewport_batch_float3)
EMIT_VIEWPORT_BATCH(5, 0, 4, emit_viewport_batch_float4)
EMIT_VIEWPORT_BATCH(2, 4, 3, emit_viewport_batch3_constant4)
EMIT_VIEWPORT_BATCH(2, 8, 3, emit_viewport_batch3_constant8)
EMIT_VIEWPORT_BATCH(2, 16, 3, emit_viewport_batch3_constant16)
EMIT_VIEWPORT_BATCH(2, 4, 4, emit_viewport_batch4_constant4)
EMIT_VIEWPORT_BATCH(2, 8, 4, emit_viewport_batch4_constant8)
EMIT_VIEWPORT_BATCH(2, 16, 4, emit_viewport_batch4_constant16)
#undef EMIT_VIEWPORT_BATCH

/* Mixed vector/scalar layouts and larger varying lists do not fit the
 * unrolled emitters above. Bind their cursors and copy widths once per
 * call, and share the prepared viewport transform. Keep vertex/attribute
 * order even when fields overlap; input and viewport aliases retain the
 * original emitter so earlier stores remain visible to subsequent reads. */
static void
emit_viewport_batch_attributes(GLcontext *ctx, GLuint count, GLubyte *v)
{
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    struct tnl_clipspace_attr *a = vtx->attr;
    struct {
        const GLubyte *input;
        GLuint stride, offset;
        GLboolean vector;
    } plan[_TNL_ATTRIB_MAX];
    const GLuint stride = vtx->vertex_size, attributes = vtx->attr_count;
    const __m128 xyz = _mm_castsi128_ps(_mm_set_epi32(0, -1, -1, -1));
    __m128 scale, bias;
    GLuint i, j;
    if (count < 2 || !emit_inputs_unaliased(vtx, count, v)) {
        emit_float_attributes(ctx, count, v);
        return;
    }
    for (j = 0; j < attributes; ++j) {
        plan[j].input = a[j].inputptr;
        plan[j].stride = a[j].inputstride;
        plan[j].offset = a[j].vertoffset;
        plan[j].vector = a[j].emit == insert_4f_4;
    }
    scale = _mm_set_ps(0, a[0].vp[10], a[0].vp[5], a[0].vp[0]);
    bias = _mm_set_ps(0, a[0].vp[14], a[0].vp[13], a[0].vp[12]);
    for (i = 0; i < count; ++i, v += stride) {
        const __m128 position = emit_viewport_position(
            (const GLfloat *) plan[0].input, 4, scale, bias, xyz);
        _mm_storeu_ps((GLfloat *) (v + plan[0].offset), position);
        plan[0].input += plan[0].stride;
        for (j = 1; j < attributes; ++j) {
            if (plan[j].vector)
                memcpy(v + plan[j].offset, plan[j].input, 16);
            else
                memcpy(v + plan[j].offset, plan[j].input, 4);
            plan[j].input += plan[j].stride;
        }
    }
    for (j = 0; j < attributes; ++j)
        a[j].inputptr = (GLubyte *) plan[j].input;
}
#endif

#if MESA_VERTEX_PREPARED_EMIT
/* Match FloatToFixed's sign-dependent half then truncation, rather than
 * using the current SIMD rounding mode for integer conversion. Clear Z/W
 * before all arithmetic and before conversion: unused 0.5 lanes would
 * otherwise raise inexact even when both X/Y conversions are exact. */
static INLINE __m128
emit_prepared_position(__m128 position, __m128 xy, __m128 half,
                       __m128 scale, __m128i snapMask)
{
    const __m128 shifted = _mm_add_ps(_mm_and_ps(position, xy), half);
    const __m128 fixed = _mm_mul_ps(shifted, scale);
    const __m128 positive = _mm_cmpge_ps(fixed, _mm_setzero_ps());
    const __m128 bias = _mm_or_ps(_mm_and_ps(positive, _mm_set1_ps(0.5f)),
                                _mm_andnot_ps(positive, _mm_set1_ps(-0.5f)));
    const __m128 rounded = _mm_and_ps(_mm_add_ps(fixed, bias), xy);
    const __m128i snapped = _mm_and_si128(_mm_cvttps_epi32(rounded), snapMask);
    return _mm_or_ps(_mm_and_ps(_mm_cvtepi32_ps(snapped), xy),
                     _mm_andnot_ps(xy, position));
}

/* The caller validates the exact packed map and disjoint inputs before any
 * store. OFFSET and NR specialize the common layouts without adding a
 * per-attribute callback or a separate read/rewrite of emitted positions. */
#define EMIT_PREPARED_BATCH(NR, OFFSET, NAME) \
static void NAME(GLcontext *ctx, GLuint count, GLubyte *v) \
{ \
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx); \
    struct tnl_clipspace_attr *a = vtx->attr; \
    const GLubyte *input[NR]; \
    GLuint strides[NR], i, j; \
    const __m128 xyz = _mm_castsi128_ps(_mm_set_epi32(0, -1, -1, -1)); \
    const __m128 xy = _mm_castsi128_ps(_mm_set_epi32(0, 0, -1, -1)); \
    const __m128 half = _mm_set_ps(0, 0, -0.5f, 0.5f); \
    const __m128 scale = _mm_set1_ps(FIXED_SCALE); \
    const __m128i snapMask = _mm_set1_epi32(~((FIXED_ONE / (1 << SUB_PIXEL_BITS)) - 1)); \
    const __m128 vpScale = _mm_set_ps(0, a[0].vp[10], a[0].vp[5], a[0].vp[0]); \
    const __m128 vpBias = _mm_set_ps(0, a[0].vp[14], a[0].vp[13], a[0].vp[12]); \
    for (j = 0; j < NR; ++j) { \
        input[j] = a[j].inputptr; \
        strides[j] = a[j].inputstride; \
    } \
    for (i = 0; i < count; ++i, v += vtx->vertex_size) { \
        const __m128 position = emit_viewport_position((const GLfloat *) input[0], \
                                                       4, vpScale, vpBias, xyz); \
        if (OFFSET) _mm_storel_pi((__m64 *) (v + 16), position); \
        _mm_storeu_ps((GLfloat *) v, emit_prepared_position(position, xy, half, scale, snapMask)); \
        for (j = 1; j < NR; ++j) \
            memcpy(v + (4 * j + OFFSET) * sizeof(GLfloat), input[j], 16); \
        for (j = 0; j < NR; ++j) input[j] += strides[j]; \
    } \
    for (j = 0; j < NR; ++j) a[j].inputptr = (GLubyte *) input[j]; \
}
EMIT_PREPARED_BATCH(2, 0, emit_prepared_float1)
EMIT_PREPARED_BATCH(3, 0, emit_prepared_float2)
EMIT_PREPARED_BATCH(4, 0, emit_prepared_float3)
EMIT_PREPARED_BATCH(5, 0, emit_prepared_float4)
EMIT_PREPARED_BATCH(2, 2, emit_prepared_offset_float1)
EMIT_PREPARED_BATCH(3, 2, emit_prepared_offset_float2)
EMIT_PREPARED_BATCH(4, 2, emit_prepared_offset_float3)
EMIT_PREPARED_BATCH(5, 2, emit_prepared_offset_float4)
#undef EMIT_PREPARED_BATCH
#endif

GLboolean
_tnl_emit_prepared_vertices(GLcontext *ctx, GLuint count, GLubyte *dest,
                            GLboolean preserveWindowXY)
{
#if MESA_VERTEX_PREPARED_EMIT
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    static const tnl_emit_func ordinary[] = {emit_viewport_batch_float1,
        emit_viewport_batch_float2, emit_viewport_batch_float3, emit_viewport_batch_float4};
    static const tnl_emit_func prepared[2][4] = {
        {emit_prepared_float1, emit_prepared_float2, emit_prepared_float3, emit_prepared_float4},
        {emit_prepared_offset_float1, emit_prepared_offset_float2,
         emit_prepared_offset_float3, emit_prepared_offset_float4}
    };
    const GLuint attributes = vtx->attr_count, extra = preserveWindowXY ? 2 : 0;
    GLuint j;
    if (sizeof(GLfixed) != 4 || count < 2 || attributes < 2 || attributes > 5 ||
        vtx->emit != ordinary[attributes - 2] ||
        vtx->vertex_size != (4 * attributes + extra) * sizeof(GLfloat))
        return GL_FALSE;
    for (j = 0; j < attributes; ++j)
        if (vtx->attr[j].vertoffset != (4 * j + (j ? extra : 0)) * sizeof(GLfloat))
            return GL_FALSE;
    if (!emit_inputs_unaliased(vtx, count, dest)) return GL_FALSE;
    prepared[preserveWindowXY != 0][attributes - 2](ctx, count, dest);
    return GL_TRUE;
#else
    (void) ctx; (void) count; (void) dest; (void) preserveWindowXY;
    return GL_FALSE;
#endif
}

/* Use the codegen paths to select one of a number of hardwired
 * fastpaths.
 */
void _tnl_generate_hardwired_emit(GLcontext *ctx)
{
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    tnl_emit_func func = NULL;
    GLboolean floatLayout = GL_FALSE;
#if MESA_VERTEX_EMIT_SIMD
    const char *disableViewport = getenv("OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT");
    const GLboolean viewportSimd =
        !(disableViewport && disableViewport[0] && disableViewport[0] != '0');
#endif

    /* Does it fit a hardwired fastpath?  Help! this is growing out of
     * control!
     */
    switch (vtx->attr_count) {
	case 2:
	    if (vtx->attr[0].emit == insert_3f_viewport_3) {
		if (vtx->attr[1].emit == insert_4ub_4f_bgra_4)
		    func = emit_viewport3_bgra4;
		else if (vtx->attr[1].emit == insert_4ub_4f_rgba_4)
		    func = emit_viewport3_rgba4;
	    } else if (vtx->attr[0].emit == insert_3f_3 &&
		       vtx->attr[1].emit == insert_4ub_4f_rgba_4) {
		func = emit_xyz3_rgba4;
	    }
	    break;
	case 3:
	    if (vtx->attr[2].emit == insert_2f_2) {
		if (vtx->attr[1].emit == insert_4ub_4f_rgba_4) {
		    if (vtx->attr[0].emit == insert_4f_viewport_4)
			func = emit_viewport4_rgba4_st2;
		    else if (vtx->attr[0].emit == insert_4f_4)
			func = emit_xyzw4_rgba4_st2;
		} else if (vtx->attr[1].emit == insert_4ub_4f_bgra_4 &&
			   vtx->attr[0].emit == insert_4f_viewport_4)
		    func = emit_viewport4_bgra4_st2;
	    }
	    break;
	case 4:
	    if (vtx->attr[2].emit == insert_2f_2 &&
		vtx->attr[3].emit == insert_2f_2) {
		if (vtx->attr[1].emit == insert_4ub_4f_rgba_4) {
		    if (vtx->attr[0].emit == insert_4f_viewport_4)
			func = emit_viewport4_rgba4_st2_st2;
		    else if (vtx->attr[0].emit == insert_4f_4)
			func = emit_xyzw4_rgba4_st2_st2;
		} else if (vtx->attr[1].emit == insert_4ub_4f_bgra_4 &&
			   vtx->attr[0].emit == insert_4f_viewport_4)
		    func = emit_viewport4_bgra4_st2_st2;
	    }
	    break;
    }

    if (!func && vtx->attr_count &&
        vtx->attr[0].emit == insert_4f_viewport_4) {
        const char *disable = getenv("OSMESA_DISABLE_FLOAT_VERTEX_EMIT");
        GLboolean vectors = GL_TRUE;
        GLuint j;
        for (j = 1; j < vtx->attr_count; ++j) {
            if (vtx->attr[j].emit == insert_1f_1)
                vectors = GL_FALSE;
            else if (vtx->attr[j].emit != insert_4f_4)
                break;
        }
        if (j == vtx->attr_count &&
            !(disable && disable[0] && disable[0] != '0')) {
            floatLayout = GL_TRUE;
            func = emit_float_attributes;
#if MESA_VERTEX_EMIT_SIMD
            if (viewportSimd) func = emit_viewport_batch_attributes;
#endif
            if (vectors && vtx->attr_count >= 2 && vtx->attr_count <= 5) {
                static const tnl_emit_func emitters[] = {
                    emit_viewport4_float4,
                    emit_viewport4_float4_float4,
                    emit_viewport4_float4_float4_float4,
                    emit_viewport4_float4_float4_float4_float4
                };
                func = emitters[vtx->attr_count - 2];
#if MESA_VERTEX_EMIT_SIMD
                if (viewportSimd) {
                    static const tnl_emit_func batches[] = {
                        emit_viewport_batch_float1, emit_viewport_batch_float2,
                        emit_viewport_batch_float3, emit_viewport_batch_float4
                    };
                    func = batches[vtx->attr_count - 2];
                }
#endif
            }
        }
    }
    /* These inline float layouts already copy packed values. Replacing
     * them with per-attribute callbacks adds work; retain them unless the
     * viewport position itself is constant and its arithmetic can go away. */
    if ((!floatLayout || !vtx->attr[0].inputstride) && emit_constant_layout(vtx)) {
        const char *disable = getenv("OSMESA_DISABLE_CONSTANT_VERTEX_EMIT");
        if (!(disable && disable[0] && disable[0] != '0')) {
            func = emit_constant_attributes;
            if (vtx->attr_count == 2 && vtx->attr[0].inputstride &&
                !vtx->attr[1].inputstride &&
                (vtx->attr[0].emit == insert_4f_viewport_3 ||
                 vtx->attr[0].emit == insert_4f_viewport_4)) {
                static const tnl_emit_func emitters[2][3] = {
                    {emit_viewport3_constant4, emit_viewport3_constant8, emit_viewport3_constant16},
                    {emit_viewport4_constant4, emit_viewport4_constant8, emit_viewport4_constant16}
                };
                const GLuint size = vtx->attr[1].vertattrsize;
                if (size == 4 || size == 8 || size == 16) {
                    func = emitters[vtx->attr[0].emit == insert_4f_viewport_4]
                                   [size == 4 ? 0 : size == 8 ? 1 : 2];
#if MESA_VERTEX_EMIT_SIMD
                    if (viewportSimd) {
                        static const tnl_emit_func batches[2][3] = {
                            {emit_viewport_batch3_constant4, emit_viewport_batch3_constant8,
                             emit_viewport_batch3_constant16},
                            {emit_viewport_batch4_constant4, emit_viewport_batch4_constant8,
                             emit_viewport_batch4_constant16}
                        };
                        func = batches[vtx->attr[0].emit == insert_4f_viewport_4]
                                      [size == 4 ? 0 : size == 8 ? 1 : 2];
                    }
#endif
                }
            }
        }
    }
    vtx->emit = func;
}

/***********************************************************************
 * Generic (non-codegen) functions for whole vertices or groups of
 * vertices
 */

void _tnl_generic_emit(GLcontext *ctx,
		       GLuint count,
		       GLubyte *v)
{
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    struct tnl_clipspace_attr *a = vtx->attr;
    const GLuint attr_count = vtx->attr_count;
    const GLuint stride = vtx->vertex_size;
    GLuint i, j;

    for (i = 0 ; i < count ; i++, v += stride) {
	for (j = 0; j < attr_count; j++) {
	    GLfloat *in = (GLfloat *)a[j].inputptr;
	    a[j].inputptr += a[j].inputstride;
	    a[j].emit(&a[j], v + a[j].vertoffset, in);
	}
    }
}


void _tnl_generic_interp(GLcontext *ctx,
			 GLfloat t,
			 GLuint edst, GLuint eout, GLuint ein,
			 GLboolean force_boundary)
{
    TNLcontext *tnl = TNL_CONTEXT(ctx);
    struct vertex_buffer *VB = &tnl->vb;
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    const GLubyte *vin  = vtx->vertex_buf + ein  * vtx->vertex_size;
    const GLubyte *vout = vtx->vertex_buf + eout * vtx->vertex_size;
    GLubyte *vdst = vtx->vertex_buf + edst * vtx->vertex_size;
    const struct tnl_clipspace_attr *a = vtx->attr;
    const GLuint attr_count = vtx->attr_count;
    GLuint j;
    (void) force_boundary;

    if (tnl->NeedNdcCoords) {
	const GLfloat *dstclip = VB->ClipPtr->data[edst];
	if (dstclip[3] != 0.0) {
	    const GLfloat w = 1.0f / dstclip[3];
	    GLfloat pos[4];

	    pos[0] = dstclip[0] * w;
	    pos[1] = dstclip[1] * w;
	    pos[2] = dstclip[2] * w;
	    pos[3] = w;

	    a[0].insert[4-1](&a[0], vdst, pos);
	}
    } else {
	a[0].insert[4-1](&a[0], vdst, VB->ClipPtr->data[edst]);
    }


    for (j = 1; j < attr_count; j++) {
	GLfloat fin[4], fout[4], fdst[4];

	a[j].extract(&a[j], fin, vin + a[j].vertoffset);
	a[j].extract(&a[j], fout, vout + a[j].vertoffset);

	INTERP_F(t, fdst[3], fout[3], fin[3]);
	INTERP_F(t, fdst[2], fout[2], fin[2]);
	INTERP_F(t, fdst[1], fout[1], fin[1]);
	INTERP_F(t, fdst[0], fout[0], fin[0]);

	a[j].insert[4-1](&a[j], vdst + a[j].vertoffset, fdst);
    }
}


/* Extract color attributes from one vertex and insert them into
 * another.  (Shortcircuit extract/insert with memcpy).
 */
void _tnl_generic_copy_pv(GLcontext *ctx, GLuint edst, GLuint esrc)
{
    struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx);
    GLubyte *vsrc = vtx->vertex_buf + esrc * vtx->vertex_size;
    GLubyte *vdst = vtx->vertex_buf + edst * vtx->vertex_size;
    const struct tnl_clipspace_attr *a = vtx->attr;
    const GLuint attr_count = vtx->attr_count;
    GLuint j;

    for (j = 0; j < attr_count; j++) {
	if (a[j].attrib == VERT_ATTRIB_COLOR0 ||
	    a[j].attrib == VERT_ATTRIB_COLOR1) {

	    memcpy(vdst + a[j].vertoffset,
			 vsrc + a[j].vertoffset,
			 a[j].vertattrsize);
	}
    }
}


/* Helper functions for hardware which doesn't put back colors and/or
 * edgeflags into vertices.
 */
void _tnl_generic_interp_extras(GLcontext *ctx,
				GLfloat t,
				GLuint dst, GLuint out, GLuint in,
				GLboolean force_boundary)
{
    struct vertex_buffer *VB = &TNL_CONTEXT(ctx)->vb;

    /* If stride is zero, ColorPtr[1] is constant across the VB, so
     * there is no point interpolating between two values as they will
     * be identical.  In all other cases, this value is generated by
     * t_vb_lighttmp.h and has a stride of 4 dwords.
     */
    if (VB->ColorPtr[1] && VB->ColorPtr[1]->stride) {
	assert(VB->ColorPtr[1]->stride == 4 * sizeof(GLfloat));

	INTERP_4F(t,
		  VB->ColorPtr[1]->data[dst],
		  VB->ColorPtr[1]->data[out],
		  VB->ColorPtr[1]->data[in]);
    }

    if (VB->SecondaryColorPtr[1]) {
	assert(VB->SecondaryColorPtr[1]->stride == 4 * sizeof(GLfloat));

	INTERP_3F(t,
		  VB->SecondaryColorPtr[1]->data[dst],
		  VB->SecondaryColorPtr[1]->data[out],
		  VB->SecondaryColorPtr[1]->data[in]);
    }

    if (VB->IndexPtr[1]) {
	VB->IndexPtr[1]->data[dst][0] = LINTERP(t,
						VB->IndexPtr[1]->data[out][0],
						VB->IndexPtr[1]->data[in][0]);
    }

    if (VB->EdgeFlag) {
	VB->EdgeFlag[dst] = VB->EdgeFlag[out] || force_boundary;
    }

    _tnl_generic_interp(ctx, t, dst, out, in, force_boundary);
}

void _tnl_generic_copy_pv_extras(GLcontext *ctx,
				 GLuint dst, GLuint src)
{
    struct vertex_buffer *VB = &TNL_CONTEXT(ctx)->vb;

    /* See above comment:
     */
    if (VB->ColorPtr[1] && VB->ColorPtr[1]->stride) {
	COPY_4FV(VB->ColorPtr[1]->data[dst],
		 VB->ColorPtr[1]->data[src]);
    }

    if (VB->SecondaryColorPtr[1]) {
	COPY_4FV(VB->SecondaryColorPtr[1]->data[dst],
		 VB->SecondaryColorPtr[1]->data[src]);
    }

    if (VB->IndexPtr[1]) {
	VB->IndexPtr[1]->data[dst][0] = VB->IndexPtr[1]->data[src][0];
    }

    _tnl_generic_copy_pv(ctx, dst, src);
}



/*
 * Local Variables:
 * tab-width: 8
 * mode: C
 * indent-tabs-mode: t
 * c-file-style: "stroustrup"
 * End:
 * ex: shiftwidth=4 tabstop=8
 */
