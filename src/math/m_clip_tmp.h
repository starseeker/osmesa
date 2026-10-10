/*
 * Mesa 3-D graphics library
 * Version:  6.2
 *
 * Copyright (C) 1999-2004  Brian Paul   All Rights Reserved.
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

/*
 * New (3.1) transformation code written by Keith Whitwell.
 */

#include <float.h>
#include <stdint.h>

/* Preserve extended-evaluation and non-SSE targets' scalar clip tests. */
#if !defined(macintosh) && !defined(__powerpc__) && \
    defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0 && \
    (defined(__SSE2__) || defined(_M_X64) || \
     (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define MESA_CLIP_SIMD 1
#else
#define MESA_CLIP_SIMD 0
#endif


/* KW: a clever asm implementation would nestle integer versions
 * of the outcode calculation underneath the division.  Gcc won't
 * do this, strangely enough, so I only do the divide in
 * the case where the cliptest passes.  This isn't essential,
 * and an asm implementation needn't replicate that behaviour.
 *
 * \param clip_vec vector of incoming clip-space coords
 * \param proj_vec vector of resultant NDC-space projected coords
 * \param clipMask resulting array of clip flags
 * \param orMask bitwise-OR of clipMask values
 * \param andMask bitwise-AND of clipMask values
 * \return proj_vec pointer
 */
static GLvector4f * _XFORMAPI TAG(cliptest_points4)(GLvector4f *clip_vec,
	GLvector4f *proj_vec,
	GLubyte clipMask[],
	GLubyte *orMask,
	GLubyte *andMask)
{
    const GLuint stride = clip_vec->stride;
    const GLfloat *from = (GLfloat *)clip_vec->start;
    const GLuint count = clip_vec->count;
    GLuint c = 0;
    GLfloat(*vProj)[4] = (GLfloat(*)[4])proj_vec->start;
    GLubyte tmpAndMask = *andMask;
    GLubyte tmpOrMask = *orMask;
    GLuint i;
    STRIDE_LOOP {
	const GLfloat cx = from[0];
	const GLfloat cy = from[1];
	const GLfloat cz = from[2];
	const GLfloat cw = from[3];
#if defined(macintosh) || defined(__powerpc__)
	/* on powerpc cliptest is 17% faster in this way. */
	GLuint mask;
	mask = (((cw < cx) << CLIP_RIGHT_SHIFT));
	mask |= (((cw < -cx) << CLIP_LEFT_SHIFT));
	mask |= (((cw < cy) << CLIP_TOP_SHIFT));
	mask |= (((cw < -cy) << CLIP_BOTTOM_SHIFT));
	mask |= (((cw < cz) << CLIP_FAR_SHIFT));
	mask |= (((cw < -cz) << CLIP_NEAR_SHIFT));
#else /* !defined(macintosh)) */
	GLubyte mask = 0;
	if (-cx + cw < 0) mask |= CLIP_RIGHT_BIT;
	if (cx + cw < 0) mask |= CLIP_LEFT_BIT;
	if (-cy + cw < 0) mask |= CLIP_TOP_BIT;
	if (cy + cw < 0) mask |= CLIP_BOTTOM_BIT;
	if (-cz + cw < 0) mask |= CLIP_FAR_BIT;
	if (cz + cw < 0) mask |= CLIP_NEAR_BIT;
#endif /* defined(macintosh) */

	clipMask[i] = mask;
	if (mask)
	{
	    c++;
	    tmpAndMask &= mask;
	    tmpOrMask |= mask;
	    vProj[i][0] = 0;
	    vProj[i][1] = 0;
	    vProj[i][2] = 0;
	    vProj[i][3] = 1;
	} else
	{
	    GLfloat oow = 1.0F / cw;
	    vProj[i][0] = cx * oow;
	    vProj[i][1] = cy * oow;
	    vProj[i][2] = cz * oow;
	    vProj[i][3] = oow;
	}
    }

    *orMask = tmpOrMask;
    *andMask = (GLubyte)(c < count ? 0 : tmpAndMask);

    proj_vec->flags |= VEC_SIZE_4;
    proj_vec->size = 4;
    proj_vec->count = clip_vec->count;
    return proj_vec;
}



#if MESA_CLIP_SIMD
/* Four interior vertices share one packed divide. The comparison keeps the
 * original rounded plane sums; replacing them with coordinate comparisons
 * would change subnormal/rounding behavior. Reject nonpositive/infinite W
 * and unordered sums from this fast path. The original function handles
 * the first mixed group and everything after it, including partial tails.
 * This bounds extra work on clipped buffers to one unsuccessful probe. */
static GLvector4f * _XFORMAPI TAG(cliptest_points4_simd)(GLvector4f *clip_vec,
        GLvector4f *proj_vec, GLubyte clipMask[],
        GLubyte *orMask, GLubyte *andMask)
{
    const GLuint count = clip_vec->count;
    const GLfloat *from = clip_vec->start;
    GLfloat *to = proj_vec->start;
    const uintptr_t source = (uintptr_t) from, dest = (uintptr_t) to;
    const size_t bytes = (size_t) count * 4 * sizeof(GLfloat);
    GLuint i = 0;
    const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0f);
    const __m128 largest = _mm_set1_ps(FLT_MAX);

    /* Contiguous input permits safe four-row loads. Exact in-place use is
     * safe too; partially overlapping streams retain sequential semantics. */
    if (clip_vec->stride != 4 * sizeof(GLfloat) ||
        (source != dest && (source < dest ? dest - source : source - dest) < bytes))
        return TAG(cliptest_points4)(clip_vec, proj_vec, clipMask, orMask, andMask);

    for (; count - i >= 4; i += 4, from += 16, to += 16) {
        __m128 x = _mm_loadu_ps(from), y = _mm_loadu_ps(from + 4);
        __m128 z = _mm_loadu_ps(from + 8), w = _mm_loadu_ps(from + 12);
        __m128 inside, inverse;
        _MM_TRANSPOSE4_PS(x, y, z, w);
        inside = _mm_and_ps(_mm_cmpgt_ps(w, zero), _mm_cmple_ps(w, largest));
        inside = _mm_and_ps(inside, _mm_cmpge_ps(_mm_sub_ps(w, x), zero));
        inside = _mm_and_ps(inside, _mm_cmpge_ps(_mm_add_ps(x, w), zero));
        inside = _mm_and_ps(inside, _mm_cmpge_ps(_mm_sub_ps(w, y), zero));
        inside = _mm_and_ps(inside, _mm_cmpge_ps(_mm_add_ps(y, w), zero));
        inside = _mm_and_ps(inside, _mm_cmpge_ps(_mm_sub_ps(w, z), zero));
        inside = _mm_and_ps(inside, _mm_cmpge_ps(_mm_add_ps(z, w), zero));
        if (_mm_movemask_ps(inside) != 15) break;
        inverse = _mm_div_ps(one, w);
        x = _mm_mul_ps(x, inverse);
        y = _mm_mul_ps(y, inverse);
        z = _mm_mul_ps(z, inverse);
        _MM_TRANSPOSE4_PS(x, y, z, inverse);
        _mm_storeu_ps(to, x);
        _mm_storeu_ps(to + 4, y);
        _mm_storeu_ps(to + 8, z);
        _mm_storeu_ps(to + 12, inverse);
        clipMask[i] = clipMask[i + 1] = clipMask[i + 2] = clipMask[i + 3] = 0;
    }
    if (!i)
        return TAG(cliptest_points4)(clip_vec, proj_vec, clipMask, orMask, andMask);
    *andMask = 0;
    if (i < count) {
        GLvector4f remaining = *clip_vec, projected = *proj_vec;
        remaining.start = (GLfloat *) from;
        remaining.count = count - i;
        projected.start = to;
        TAG(cliptest_points4)(&remaining, &projected, clipMask + i, orMask, andMask);
    }
    proj_vec->flags |= VEC_SIZE_4;
    proj_vec->size = 4;
    proj_vec->count = count;
    return proj_vec;
}
#endif

/*
 * \param clip_vec vector of incoming clip-space coords
 * \param proj_vec vector of resultant NDC-space projected coords
 * \param clipMask resulting array of clip flags
 * \param orMask bitwise-OR of clipMask values
 * \param andMask bitwise-AND of clipMask values
 * \return clip_vec pointer
 */
static GLvector4f * _XFORMAPI TAG(cliptest_np_points4)(GLvector4f *clip_vec,
	GLvector4f *proj_vec,
	GLubyte clipMask[],
	GLubyte *orMask,
	GLubyte *andMask)
{
    const GLuint stride = clip_vec->stride;
    const GLuint count = clip_vec->count;
    const GLfloat *from = (GLfloat *)clip_vec->start;
    GLuint c = 0;
    GLubyte tmpAndMask = *andMask;
    GLubyte tmpOrMask = *orMask;
    GLuint i;
    (void) proj_vec;
    STRIDE_LOOP {
	const GLfloat cx = from[0];
	const GLfloat cy = from[1];
	const GLfloat cz = from[2];
	const GLfloat cw = from[3];
#if defined(macintosh) || defined(__powerpc__)
	/* on powerpc cliptest is 17% faster in this way. */
	GLuint mask;
	mask = (((cw < cx) << CLIP_RIGHT_SHIFT));
	mask |= (((cw < -cx) << CLIP_LEFT_SHIFT));
	mask |= (((cw < cy) << CLIP_TOP_SHIFT));
	mask |= (((cw < -cy) << CLIP_BOTTOM_SHIFT));
	mask |= (((cw < cz) << CLIP_FAR_SHIFT));
	mask |= (((cw < -cz) << CLIP_NEAR_SHIFT));
#else /* !defined(macintosh)) */
	GLubyte mask = 0;
	if (-cx + cw < 0) mask |= CLIP_RIGHT_BIT;
	if (cx + cw < 0) mask |= CLIP_LEFT_BIT;
	if (-cy + cw < 0) mask |= CLIP_TOP_BIT;
	if (cy + cw < 0) mask |= CLIP_BOTTOM_BIT;
	if (-cz + cw < 0) mask |= CLIP_FAR_BIT;
	if (cz + cw < 0) mask |= CLIP_NEAR_BIT;
#endif /* defined(macintosh) */

	clipMask[i] = mask;
	if (mask)
	{
	    c++;
	    tmpAndMask &= mask;
	    tmpOrMask |= mask;
	}
    }

    *orMask = tmpOrMask;
    *andMask = (GLubyte)(c < count ? 0 : tmpAndMask);
    return clip_vec;
}


static GLvector4f * _XFORMAPI TAG(cliptest_points3)(GLvector4f *clip_vec,
	GLvector4f *proj_vec,
	GLubyte clipMask[],
	GLubyte *orMask,
	GLubyte *andMask)
{
    const GLuint stride = clip_vec->stride;
    const GLuint count = clip_vec->count;
    const GLfloat *from = (GLfloat *)clip_vec->start;
    GLubyte tmpOrMask = *orMask;
    GLubyte tmpAndMask = *andMask;
    GLuint i;
    (void) proj_vec;
    STRIDE_LOOP {
	const GLfloat cx = from[0], cy = from[1], cz = from[2];
	GLubyte mask = 0;
	if (cx >  1.0)       mask |= CLIP_RIGHT_BIT;
	else if (cx < -1.0)  mask |= CLIP_LEFT_BIT;
	if (cy >  1.0)       mask |= CLIP_TOP_BIT;
	else if (cy < -1.0)  mask |= CLIP_BOTTOM_BIT;
	if (cz >  1.0)       mask |= CLIP_FAR_BIT;
	else if (cz < -1.0)  mask |= CLIP_NEAR_BIT;
	clipMask[i] = mask;
	tmpOrMask |= mask;
	tmpAndMask &= mask;
    }

    *orMask = tmpOrMask;
    *andMask = tmpAndMask;
    return clip_vec;
}


static GLvector4f * _XFORMAPI TAG(cliptest_points2)(GLvector4f *clip_vec,
	GLvector4f *proj_vec,
	GLubyte clipMask[],
	GLubyte *orMask,
	GLubyte *andMask)
{
    const GLuint stride = clip_vec->stride;
    const GLuint count = clip_vec->count;
    const GLfloat *from = (GLfloat *)clip_vec->start;
    GLubyte tmpOrMask = *orMask;
    GLubyte tmpAndMask = *andMask;
    GLuint i;
    (void) proj_vec;
    STRIDE_LOOP {
	const GLfloat cx = from[0], cy = from[1];
	GLubyte mask = 0;
	if (cx >  1.0)       mask |= CLIP_RIGHT_BIT;
	else if (cx < -1.0)  mask |= CLIP_LEFT_BIT;
	if (cy >  1.0)       mask |= CLIP_TOP_BIT;
	else if (cy < -1.0)  mask |= CLIP_BOTTOM_BIT;
	clipMask[i] = mask;
	tmpOrMask |= mask;
	tmpAndMask &= mask;
    }

    *orMask = tmpOrMask;
    *andMask = tmpAndMask;
    return clip_vec;
}


static void TAG(init_c_cliptest)(void)
{
    _mesa_clip_tab[4] = TAG(cliptest_points4);
#if MESA_CLIP_SIMD
    _mesa_clip_tab[4] = TAG(cliptest_points4_simd);
#endif
    _mesa_clip_tab[3] = TAG(cliptest_points3);
    _mesa_clip_tab[2] = TAG(cliptest_points2);

    _mesa_clip_np_tab[4] = TAG(cliptest_np_points4);
    _mesa_clip_np_tab[3] = TAG(cliptest_points3);
    _mesa_clip_np_tab[2] = TAG(cliptest_points2);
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
