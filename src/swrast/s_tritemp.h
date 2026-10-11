/*
 * Mesa 3-D graphics library
 * Version:  7.0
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

/*
 * Triangle Rasterizer Template
 *
 * This file is #include'd to generate custom triangle rasterizers.
 *
 * The following macros may be defined to indicate what auxillary information
 * must be interpolated across the triangle:
 *    INTERP_Z        - if defined, interpolate vertex Z values
 *    INTERP_W        - if defined, interpolate vertex W values
 *    INTERP_FOG      - if defined, interpolate fog values
 *    INTERP_RGB      - if defined, interpolate RGB values
 *    INTERP_ALPHA    - if defined, interpolate Alpha values (req's INTERP_RGB)
 *    INTERP_SPEC     - if defined, interpolate specular RGB values
 *    INTERP_INDEX    - if defined, interpolate color index values
 *    INTERP_INT_TEX  - if defined, interpolate integer ST texcoords
 *                         (fast, simple 2-D texture mapping)
 *    INTERP_ATTRIBS  - if defined, interpolate arbitrary attribs (texcoords,
 *                         varying vars, etc)
 *                         NOTE:  OpenGL STRQ = Mesa STUV (R was taken for red)
 *
 * When one can directly address pixels in the color buffer the following
 * macros can be defined and used to compute pixel addresses during
 * rasterization (see pRow):
 *    PIXEL_TYPE          - the datatype of a pixel (GLubyte, GLushort, GLuint)
 *    BYTES_PER_ROW       - number of bytes per row in the color buffer
 *    PIXEL_ADDRESS(X,Y)  - returns the address of pixel at (X,Y) where
 *                          Y==0 at bottom of screen and increases upward.
 *
 * Similarly, for direct depth buffer access, this type is used for depth
 * buffer addressing:
 *    DEPTH_TYPE          - either GLushort or GLuint
 *
 * Optionally, one may provide one-time setup code per triangle:
 *    SETUP_CODE    - code which is to be executed once per triangle
 *    CLEANUP_CODE    - code to execute at end of triangle
 *    TRIANGLE_BATCH  - accept a vertex array, optional index array and
 *                      vertex/index count instead of three vertex pointers
 *                      (requires FLT_EVAL_METHOD == 0)
 *    TRIANGLE_COMPACT - batch records contain four window floats followed
 *                       by four floats per active attribute in list order
 *    TRIANGLE_PREPARED - compact X/Y contain snapped fixed coordinates,
 *                        represented exactly as floats (fixed walker only)
 *                        offset records retain raw X/Y after the window
 *                        vector, before their attribute payload
 *    TRIANGLE_OFFSET - apply filled polygon offset to depth, after coverage
 *                      rejection; requires original, unsnapped window X/Y
 *    TRIANGLE_FRAGMENT_SNAPSHOT - accept an independently captured shader
 *                      argument and use its packet flush adapter
 *    TRIANGLE_READONLY_PLANES - the span consumer leaves interpolation
 *                      planes unchanged; deferred reads use private copies;
 *                      strict float builds may retain row state there
 *
 * The following macro MUST be defined:
 *    RENDER_SPAN(span) - code to write a span of pixels.
 *
 * This code was designed for the origin to be in the lower-left corner.
 *
 * Inspired by triangle rasterizer code written by Allen Akin.  Thanks Allen!
 *
 *
 * Some notes on rasterization accuracy:
 *
 * This code uses fixed point arithmetic (the GLfixed type) to iterate
 * over the triangle edges and interpolate ancillary data (such as Z,
 * color, secondary color, etc).  The number of fractional bits in
 * GLfixed and the value of SUB_PIXEL_BITS has a direct bearing on the
 * accuracy of rasterization.
 *
 * If SUB_PIXEL_BITS=4 then we'll snap the vertices to the nearest
 * 1/16 of a pixel.  If we're walking up a long, nearly vertical edge
 * (dx=1/16, dy=1024) we'll need 4 + 10 = 14 fractional bits in
 * GLfixed to walk the edge without error.  If the maximum viewport
 * height is 4K pixels, then we'll need 4 + 12 = 16 fractional bits.
 *
 * Historically, Mesa has used 11 fractional bits in GLfixed, snaps
 * vertices to 1/16 pixel and allowed a maximum viewport height of 2K
 * pixels.  11 fractional bits is actually insufficient for accurately
 * rasterizing some triangles.  More recently, the maximum viewport
 * height was increased to 4K pixels.  Thus, Mesa should be using 16
 * fractional bits in GLfixed.  Unfortunately, there may be some issues
 * with setting FIXED_FRAC_BITS=16, such as multiplication overflow.
 * This will have to be examined in some detail...
 *
 * For now, if you find rasterization errors, particularly with tall,
 * sliver triangles, try increasing FIXED_FRAC_BITS and/or decreasing
 * SUB_PIXEL_BITS.
 */

/*
 * ColorTemp is used for intermediate color values.
 */
#if CHAN_TYPE == GL_FLOAT
#define ColorTemp GLfloat
#else
#define ColorTemp GLint  /* same as GLfixed */
#endif


/*
 * Walk triangle edges with GLfixed or GLdouble
 */
#if TRIANGLE_WALK_DOUBLE
#define GLinterp        GLdouble
#define InterpToInt(X)  ((GLint) (X))
#define INTERP_ONE      1.0
#else
#define GLinterp        GLfixed
#define InterpToInt(X)  FixedToInt(X)
#define INTERP_ONE      FIXED_ONE
#endif


/*
 * Clamp negative starting interpolant values to zero.
 *
 * The old Mesa 7.x version also had a "fix up endpoint" clause:
 *   GLfixed endVal = span.CHANNEL + (LEN) * span.CHANNELSTEP;
 *   if (endVal < 0) { span.CHANNEL -= endVal; }
 * That clause was wrong: when the *endpoint* of a span would go negative,
 * it modified the *starting* value so that the endpoint equals zero.
 * On short spans (LEN=1) with a steep colour gradient this produced
 * span.CHANNEL = -LEN * CHANNELSTEP, which frequently happened to equal
 * span.red, causing a visible "B=R" colour artifact throughout coloured
 * scenes (the blue channel of the first pixel in every affected span was
 * set to the red channel value instead of the correct interpolated colour).
 *
 * The fix: only clamp the start value when it is itself negative.
 * Per-pixel clamping in interpolate_colors handles any values that
 * drift below zero during iteration.
 */
#ifndef CLAMP_INTERPOLANT
#define CLAMP_INTERPOLANT(CHANNEL, CHANNELSTEP, LEN)		\
do {								\
   if (span.CHANNEL < 0) {					\
      span.CHANNEL = 0;						\
   }								\
} while (0)
#endif


/* Keep ordinary templates on their exact SWvertex accesses. The packed
 * shader instance changes only addressing, not coverage or arithmetic. */
#ifdef TRIANGLE_COMPACT
#define TRI_VERTEX GLfloat
#define TRI_WIN(v) (v)
#if defined(TRIANGLE_PREPARED) && defined(TRIANGLE_OFFSET)
/* Prepared offset records retain unsnapped X/Y after the window vector. */
#define TRI_WINDOW_SIZE 6
#define TRI_RAW_XY(v) ((v) + 4)
#else
#define TRI_WINDOW_SIZE 4
#define TRI_RAW_XY(v) (v)
#endif
#define TRI_ATTRIB(v, attr, a) ((v) + TRI_WINDOW_SIZE + 4 * (a))
#define TRI_STRIDE (TRI_WINDOW_SIZE + 4 * swrast->_NumActiveAttribs)
#else
#define TRI_VERTEX SWvertex
#define TRI_WIN(v) ((v)->win)
#define TRI_ATTRIB(v, attr, a) ((v)->attrib[attr])
#define TRI_STRIDE 1
#define TRI_RAW_XY(v) ((v)->win)
#endif

/* Keep the same strict float contract as packed geometry preparation. */
#if defined(TRIANGLE_FRAGMENT_PACKETS) && SWRAST_PREPARED_GEOMETRY_PACKETS && !TRIANGLE_WALK_DOUBLE
#define TRIANGLE_SINGLE_ROW 1
#endif

#ifdef TRIANGLE_OFFSET
#define TRI_DEPTH(v) (TRI_WIN(v)[2] + depthOffset)
#else
#define TRI_DEPTH(v) TRI_WIN(v)[2]
#endif

#ifdef TRIANGLE_BATCH
/* The caller supplies ordered, independently filled triangles.
 * Keep draw invariants and the rasterizer's stack frame outside the loop.
 * Rejections advance to the next triangle, never past a pending cleanup. */
static void NAME(GLcontext *ctx, const TRI_VERTEX *vertices,
                 const GLuint *elements, GLuint count
#ifdef TRIANGLE_FRAGMENT_SNAPSHOT
                 , struct gl_fragment_snapshot *snapshot
#endif
                 )
#define REJECT_TRIANGLE goto next_triangle
#else
static void NAME(GLcontext *ctx, const TRI_VERTEX *v0,
		 const TRI_VERTEX *v1,
		 const TRI_VERTEX *v2)
#define REJECT_TRIANGLE return
#endif
{
    typedef struct {
	const TRI_VERTEX *v0, *v1;   /* Y(v0) < Y(v1) */
#if TRIANGLE_WALK_DOUBLE
	GLdouble dx;	/* X(v1) - X(v0) */
	GLdouble dy;	/* Y(v1) - Y(v0) */
	GLdouble dxdy;	/* dx/dy */
	GLdouble adjy;	/* adjust from v[0]->fy to fsy, scaled */
	GLdouble fsx;	/* first sample point x coord */
	GLdouble fsy;
	GLdouble fx0;	/*X of lower endpoint */
#else
	GLfloat dx;	/* X(v1) - X(v0) */
	GLfloat dy;	/* Y(v1) - Y(v0) */
	GLfloat dxdy;	/* dx/dy */
	GLfixed fdxdy;	/* dx/dy in fixed-point */
	GLfloat adjy;	/* adjust from v[0]->fy to fsy, scaled */
	GLfixed fsx;	/* first sample point x coord */
	GLfixed fsy;
	GLfixed fx0;	/* fixed pt X of lower endpoint */
#endif
	GLint lines;	/* number of lines to be sampled on this edge */
    } EdgeT;
#define EDGET_INIT_ZERO {0}

    const SWcontext *swrast = SWRAST_CONTEXT(ctx);
#ifdef INTERP_Z
    const GLint depthBits = ctx->DrawBuffer->Visual.depthBits;
    const GLint fixedToDepthShift = depthBits <= 16 ? FIXED_SHIFT : 0;
    const GLfloat maxDepth = ctx->DrawBuffer->_DepthMaxF;
#define FixedToDepth(F)  ((F) >> fixedToDepthShift)
#endif
#ifdef TRIANGLE_OFFSET
    const GLfloat offsetUnits = ctx->Polygon.OffsetUnits * ctx->DrawBuffer->_MRD;
    const GLfloat offsetFactor = ctx->Polygon.OffsetFactor;
#endif
#ifdef TRIANGLE_BATCH
    const GLfloat backfaceSign = swrast->_BackfaceSign;
    const GLuint vertexStride = TRI_STRIDE;
#if defined(TRIANGLE_PREPARED) && SWRAST_PREPARED_GEOMETRY_PACKETS
    const GLboolean geometryPackets = !swrast->TriangleGeometryPacketsDisabled &&
                                     !swrast->EmptyTriangleCullDisabled;
    struct sw_compact_geometry_packet geometry;
    GLuint geometryEnd = 0, geometryLane = 0, geometryMask = 0;
    GLboolean geometryReady = GL_FALSE;
#endif
#ifdef TRIANGLE_FRAGMENT_PACKETS
#ifdef TRIANGLE_FRAGMENT_SNAPSHOT
    struct sw_snapshot_packet fragments;
    fragments.shader = snapshot;
    fragments.count = 0;
#else
    struct sw_fragment_packet fragments;
    _swrast_begin_fragment_packets(ctx, &fragments);
#endif
#ifdef TRIANGLE_SINGLE_ROW
    const GLboolean singleRowTriangles = !swrast->SingleRowTrianglesDisabled;
#endif
#endif
    GLuint triangle;
    count -= count % 3;
    for (triangle = 0; triangle < count; triangle += 3) {
    const TRI_VERTEX *v0, *v1, *v2;
#if defined(TRIANGLE_PREPARED) && SWRAST_PREPARED_GEOMETRY_PACKETS
    GLuint geometryIndex = 0;
    if (geometryPackets) {
        if (triangle == geometryEnd) {
            /* Only complete groups may read twelve vertices. The final
             * one to three triangles keep the original scalar setup. */
            geometryReady = count - triangle >= 12;
            geometryEnd = geometryReady ? triangle + 12 : count;
            geometryLane = 0;
            if (geometryReady) {
                geometryMask = _swrast_prepare_compact_geometry(
                    elements ? vertices : vertices + vertexStride * triangle,
                    vertexStride, elements ? elements + triangle : NULL,
                    backfaceSign, swrast->_BackfaceCullSign, &geometry);
                if (!geometryMask) {
                    triangle = geometryEnd - 3;
                    continue;
                }
            }
        }
        if (geometryReady) {
            geometryIndex = geometryLane++;
            if (!(geometryMask & 1)) {
                geometryMask >>= 1;
                continue;
            }
            geometryMask >>= 1;
        }
    }
    if (geometryReady) {
        v0 = geometry.vertex[geometryIndex][0];
        v1 = geometry.vertex[geometryIndex][1];
        v2 = geometry.vertex[geometryIndex][2];
    } else
#endif
    {
        v0 = vertices + vertexStride * (elements ? elements[triangle] : triangle);
        v1 = vertices + vertexStride * (elements ? elements[triangle + 1] : triangle + 1);
        v2 = vertices + vertexStride * (elements ? elements[triangle + 2] : triangle + 2);
    }
#endif
    EdgeT eMaj = EDGET_INIT_ZERO, eTop = EDGET_INIT_ZERO, eBot = EDGET_INIT_ZERO;
#ifdef TRIANGLE_SINGLE_ROW
    const EdgeT *singleRowEdge = NULL;
    GLint singleRowEnd = 0;
#endif
    GLfloat oneOverArea = 0.0;
    const TRI_VERTEX *vMin = NULL, *vMid = NULL, *vMax = NULL;  /* Y(vMin)<=Y(vMid)<=Y(vMax) */
#ifdef TRIANGLE_BATCH
    GLfloat bf = backfaceSign;
#else
    GLfloat bf = SWRAST_CONTEXT(ctx)->_BackfaceSign;
#endif
#if !TRIANGLE_WALK_DOUBLE && !defined(TRIANGLE_PREPARED)
    const GLint snapMask = ~((FIXED_ONE / (1 << SUB_PIXEL_BITS)) - 1); /* for x/y coord snapping */
#endif
    GLinterp vMin_fx = 0, vMin_fy = 0, vMid_fx = 0, vMid_fy = 0, vMax_fx = 0, vMax_fy = 0;

    SWspan span;
#ifdef TRIANGLE_OFFSET
    GLfloat depthOffset;
#endif

    (void) swrast;

#ifdef INTERP_Z
    (void) fixedToDepthShift;
#endif

    /*
    printf("%s()\n", __func__);
    printf("  %g, %g, %g\n", TRI_WIN(v0)[0], TRI_WIN(v0)[1], TRI_WIN(v0)[2]);
    printf("  %g, %g, %g\n", TRI_WIN(v1)[0], TRI_WIN(v1)[1], TRI_WIN(v1)[2]);
    printf("  %g, %g, %g\n", TRI_WIN(v2)[0], TRI_WIN(v2)[1], TRI_WIN(v2)[2]);
    */
    /*
    ASSERT(TRI_WIN(v0)[2] >= 0.0);
    ASSERT(TRI_WIN(v1)[2] >= 0.0);
    ASSERT(TRI_WIN(v2)[2] >= 0.0);
    */
    /* Compute fixed point x,y coords w/ half-pixel offsets and snapping.
     * And find the order of the 3 vertices along the Y axis.
     */
    {
#if defined(TRIANGLE_PREPARED) && SWRAST_PREPARED_GEOMETRY_PACKETS
        if (geometryReady) {
            const GLuint order = sw_compact_geometry_order[geometry.order[geometryIndex]];
            vMin = geometry.vertex[geometryIndex][order & 3];
            vMid = geometry.vertex[geometryIndex][(order >> 2) & 3];
            vMax = geometry.vertex[geometryIndex][order >> 4];
            vMin_fy = (GLfixed) TRI_WIN(vMin)[1];
            vMid_fy = (GLfixed) TRI_WIN(vMid)[1];
            vMax_fy = (GLfixed) TRI_WIN(vMax)[1];
        } else
#endif
        {
#if TRIANGLE_WALK_DOUBLE
	const GLdouble fy0 = TRI_WIN(v0)[1] - 0.5;
	const GLdouble fy1 = TRI_WIN(v1)[1] - 0.5;
	const GLdouble fy2 = TRI_WIN(v2)[1] - 0.5;
#elif defined(TRIANGLE_PREPARED)
	const GLfixed fy0 = (GLfixed) TRI_WIN(v0)[1];
	const GLfixed fy1 = (GLfixed) TRI_WIN(v1)[1];
	const GLfixed fy2 = (GLfixed) TRI_WIN(v2)[1];
#else
	const GLfixed fy0 = FloatToFixed(TRI_WIN(v0)[1] - 0.5F) & snapMask;
	const GLfixed fy1 = FloatToFixed(TRI_WIN(v1)[1] - 0.5F) & snapMask;
	const GLfixed fy2 = FloatToFixed(TRI_WIN(v2)[1] - 0.5F) & snapMask;
#endif
	if (fy0 <= fy1) {
	    if (fy1 <= fy2) {
		/* y0 <= y1 <= y2 */
		vMin = v0;
		vMid = v1;
		vMax = v2;
		vMin_fy = fy0;
		vMid_fy = fy1;
		vMax_fy = fy2;
	    } else if (fy2 <= fy0) {
		/* y2 <= y0 <= y1 */
		vMin = v2;
		vMid = v0;
		vMax = v1;
		vMin_fy = fy2;
		vMid_fy = fy0;
		vMax_fy = fy1;
	    } else {
		/* y0 <= y2 <= y1 */
		vMin = v0;
		vMid = v2;
		vMax = v1;
		vMin_fy = fy0;
		vMid_fy = fy2;
		vMax_fy = fy1;
		bf = -bf;
	    }
	} else {
	    if (fy0 <= fy2) {
		/* y1 <= y0 <= y2 */
		vMin = v1;
		vMid = v0;
		vMax = v2;
		vMin_fy = fy1;
		vMid_fy = fy0;
		vMax_fy = fy2;
		bf = -bf;
	    } else if (fy2 <= fy1) {
		/* y2 <= y1 <= y0 */
		vMin = v2;
		vMid = v1;
		vMax = v0;
		vMin_fy = fy2;
		vMid_fy = fy1;
		vMax_fy = fy0;
		bf = -bf;
	    } else {
		/* y1 <= y2 <= y0 */
		vMin = v1;
		vMid = v2;
		vMax = v0;
		vMin_fy = fy1;
		vMid_fy = fy2;
		vMax_fy = fy0;
	    }
	}

        }

	/* The first row is ceil(minY), while maxY is exclusive. Reject an
	 * empty row interval before X snapping, area and slope calculations.
	 * Fixed coordinates are already snapped. Unsigned subtraction gives
	 * their exact nonnegative height and distance to the next integer row
	 * without overflowing at either end of the signed coordinate range. */
#if defined(TRIANGLE_PREPARED) && SWRAST_PREPARED_GEOMETRY_PACKETS
        if (!geometryReady)
#endif
	if (!swrast->EmptyTriangleCullDisabled) {
#if TRIANGLE_WALK_DOUBLE
	    if (vMax_fy <= CEILF(vMin_fy))
		REJECT_TRIANGLE;
#else
	    const GLuint height = (GLuint) vMax_fy - (GLuint) vMin_fy;
	    const GLuint firstRow = (0u - (GLuint) vMin_fy) & FIXED_FRAC_MASK;
	    if (height <= firstRow)
		REJECT_TRIANGLE;
#endif
	}

	/* fixed point X coords */
#if TRIANGLE_WALK_DOUBLE
	vMin_fx = TRI_WIN(vMin)[0] + 0.5;
	vMid_fx = TRI_WIN(vMid)[0] + 0.5;
	vMax_fx = TRI_WIN(vMax)[0] + 0.5;
#elif defined(TRIANGLE_PREPARED)
	vMin_fx = (GLfixed) TRI_WIN(vMin)[0];
	vMid_fx = (GLfixed) TRI_WIN(vMid)[0];
	vMax_fx = (GLfixed) TRI_WIN(vMax)[0];
#else
	vMin_fx = FloatToFixed(TRI_WIN(vMin)[0] + 0.5F) & snapMask;
	vMid_fx = FloatToFixed(TRI_WIN(vMid)[0] + 0.5F) & snapMask;
	vMax_fx = FloatToFixed(TRI_WIN(vMax)[0] + 0.5F) & snapMask;
#endif
    }

    INIT_SPAN(span, GL_POLYGON, 0, 0, 0);
    span.y = 0; /* silence warnings */

    /* vertex/edge relationship */
    eMaj.v0 = vMin;
    eMaj.v1 = vMax;   /*TODO: .v1's not needed */
    eTop.v0 = vMid;
    eTop.v1 = vMax;
    eBot.v0 = vMin;
    eBot.v1 = vMid;

#if defined(TRIANGLE_PREPARED) && SWRAST_PREPARED_GEOMETRY_PACKETS
    if (geometryReady) {
        eMaj.dx = geometry.dx[0][geometryIndex];
        eMaj.dy = geometry.dy[0][geometryIndex];
        eTop.dx = geometry.dx[1][geometryIndex];
        eTop.dy = geometry.dy[1][geometryIndex];
        eBot.dx = geometry.dx[2][geometryIndex];
        eBot.dy = geometry.dy[2][geometryIndex];
        oneOverArea = geometry.inverseArea[geometryIndex];
        span.facing = geometry.facing[geometryIndex];
    } else
#endif
    {
    /* compute deltas for each edge:  vertex[upper] - vertex[lower] */
#if TRIANGLE_WALK_DOUBLE
    eMaj.dx = vMax_fx - vMin_fx;
    eMaj.dy = vMax_fy - vMin_fy;
    eTop.dx = vMax_fx - vMid_fx;
    eTop.dy = vMax_fy - vMid_fy;
    eBot.dx = vMid_fx - vMin_fx;
    eBot.dy = vMid_fy - vMin_fy;
#else
    eMaj.dx = FixedToFloat(vMax_fx - vMin_fx);
    eMaj.dy = FixedToFloat(vMax_fy - vMin_fy);
    eTop.dx = FixedToFloat(vMax_fx - vMid_fx);
    eTop.dy = FixedToFloat(vMax_fy - vMid_fy);
    eBot.dx = FixedToFloat(vMid_fx - vMin_fx);
    eBot.dy = FixedToFloat(vMid_fy - vMin_fy);
#endif

    /* compute area, oneOverArea and perform backface culling */
    {
#if TRIANGLE_WALK_DOUBLE
	const GLdouble area = eMaj.dx * eBot.dy - eBot.dx * eMaj.dy;
#else
	const GLfloat area = eMaj.dx * eBot.dy - eBot.dx * eMaj.dy;
#endif
	if (IS_INF_OR_NAN(area) || area == 0.0F)
	    REJECT_TRIANGLE;

	if (area * bf * swrast->_BackfaceCullSign < 0.0)
	    REJECT_TRIANGLE;

	oneOverArea = 1.0F / area;

	/* 0 = front, 1 = back */
	span.facing = oneOverArea * bf > 0.0F;
    }

    }

    /* Edge setup.  For a triangle strip these could be reused... */
    {
#if TRIANGLE_WALK_DOUBLE
	eMaj.fsy = CEILF(vMin_fy);
	eMaj.lines = (GLint) CEILF(vMax_fy - eMaj.fsy);
#else
	eMaj.fsy = FixedCeil(vMin_fy);
	eMaj.lines = FixedToInt(FixedCeil(vMax_fy - eMaj.fsy));
#endif
	if (eMaj.lines > 0) {
	    eMaj.dxdy = eMaj.dx / eMaj.dy;
#if TRIANGLE_WALK_DOUBLE
	    eMaj.adjy = (eMaj.fsy - vMin_fy) * FIXED_SCALE;  /* SCALED! */
	    eMaj.fx0 = vMin_fx;
	    eMaj.fsx = eMaj.fx0 + (eMaj.adjy * eMaj.dxdy) / (GLdouble) FIXED_SCALE;
#else
	    eMaj.fdxdy = SignedFloatToFixed(eMaj.dxdy);
	    eMaj.adjy = (GLfloat)(eMaj.fsy - vMin_fy);   /* SCALED! */
	    eMaj.fx0 = vMin_fx;
	    eMaj.fsx = eMaj.fx0 + (GLfixed)(eMaj.adjy * eMaj.dxdy);
#endif
	} else {
	    REJECT_TRIANGLE;  /*CULLED*/
	}

#if TRIANGLE_WALK_DOUBLE
	eTop.fsy = CEILF(vMid_fy);
	eTop.lines = (GLint) CEILF(vMax_fy - eTop.fsy);
#else
	eTop.fsy = FixedCeil(vMid_fy);
	eTop.lines = FixedToInt(FixedCeil(vMax_fy - eTop.fsy));
#endif
	if (eTop.lines > 0) {
	    eTop.dxdy = eTop.dx / eTop.dy;
#if TRIANGLE_WALK_DOUBLE
	    eTop.adjy = (eTop.fsy - vMid_fy) * FIXED_SCALE; /* SCALED! */
	    eTop.fx0 = vMid_fx;
	    eTop.fsx = eTop.fx0 + (eTop.adjy * eTop.dxdy) / (GLdouble) FIXED_SCALE;
#else
	    eTop.fdxdy = SignedFloatToFixed(eTop.dxdy);
	    eTop.adjy = (GLfloat)(eTop.fsy - vMid_fy);  /* SCALED! */
	    eTop.fx0 = vMid_fx;
	    eTop.fsx = eTop.fx0 + (GLfixed)(eTop.adjy * eTop.dxdy);
#endif
	}

#if TRIANGLE_WALK_DOUBLE
	eBot.fsy = CEILF(vMin_fy);
	eBot.lines = (GLint) CEILF(vMid_fy - eBot.fsy);
#else
	eBot.fsy = FixedCeil(vMin_fy);
	eBot.lines = FixedToInt(FixedCeil(vMid_fy - eBot.fsy));
#endif
	if (eBot.lines > 0) {
	    eBot.dxdy = eBot.dx / eBot.dy;
#if TRIANGLE_WALK_DOUBLE
	    eBot.adjy = (eBot.fsy - vMin_fy) * FIXED_SCALE;  /* SCALED! */
	    eBot.fx0 = vMin_fx;
	    eBot.fsx = eBot.fx0 + (eBot.adjy * eBot.dxdy) / (GLdouble) FIXED_SCALE;
#else
	    eBot.fdxdy = SignedFloatToFixed(eBot.dxdy);
	    eBot.adjy = (GLfloat)(eBot.fsy - vMin_fy);   /* SCALED! */
	    eBot.fx0 = vMin_fx;
	    eBot.fsx = eBot.fx0 + (GLfixed)(eBot.adjy * eBot.dxdy);
#endif
	}
    }

    /* A single-row triangle can have nonzero area but no covered sample.
     * Test the exact edge-walker endpoints before computing interpolants.
     * Its other half has zero rows, so neither edge has been stepped yet.
     * Reuse the same fixed-point bias (or double conversion) as the span
     * loop below; a geometric bounding-box test would change edge rules. */
    if (eMaj.lines == 1 && !swrast->EmptyTriangleCullDisabled) {
        const EdgeT *other = eBot.lines ? &eBot : &eTop;
        const GLboolean majorLeft = oneOverArea < 0.0F;
        GLinterp left = majorLeft ? eMaj.fsx : other->fsx;
        GLinterp right = majorLeft ? other->fsx : eMaj.fsx;
#if !TRIANGLE_WALK_DOUBLE
        left -= FIXED_EPSILON;
        right -= FIXED_EPSILON;
#endif
        if (InterpToInt(right) <= InterpToInt(left))
            REJECT_TRIANGLE;
#ifdef TRIANGLE_SINGLE_ROW
        if (singleRowTriangles) {
            const EdgeT *edge = majorLeft ? &eMaj : other;
            if (FixedToInt(edge->fsy) >= 0) {
                singleRowEdge = edge;
                singleRowEnd = InterpToInt(right);
            }
        }
#endif
    }

#if defined(TRIANGLE_FRAGMENT_PACKETS) && defined(TRIANGLE_PREPARED) && SWRAST_PREPARED_GEOMETRY_PACKETS
    /* Use the already captured culling policy. A bounded integer walk can
     * reject empty slivers before offset and interpolation setup; it
     * leaves the actual edge records and surviving arithmetic untouched. */
    if (!swrast->EmptyTriangleCullDisabled && eMaj.lines > 1 && eMaj.lines <= 7 &&
        !_swrast_short_triangle_coverage(eMaj.fsx, eMaj.fdxdy,
            eBot.fsx, eBot.fdxdy, eBot.lines,
            eTop.fsx, eTop.fdxdy, eTop.lines, oneOverArea < 0.0F))
        REJECT_TRIANGLE;
#endif

    /*
     * Conceptually, we view a triangle as two subtriangles
     * separated by a perfectly horizontal line.  The edge that is
     * intersected by this line is one with maximal absolute dy; we
     * call it a ``major'' edge.  The other two edges are the
     * ``top'' edge (for the upper subtriangle) and the ``bottom''
     * edge (for the lower subtriangle).  If either of these two
     * edges is horizontal or very close to horizontal, the
     * corresponding subtriangle might cover zero sample points;
     * we take care to handle such cases, for performance as well
     * as correctness.
     *
     * By stepping rasterization parameters along the major edge,
     * we can avoid recomputing them at the discontinuity where
     * the top and bottom edges meet.  However, this forces us to
     * be able to scan both left-to-right and right-to-left.
     * Also, we must determine whether the major edge is at the
     * left or right side of the triangle.  We do this by
     * computing the magnitude of the cross-product of the major
     * and top edges.  Since this magnitude depends on the sine of
     * the angle between the two edges, its sign tells us whether
     * we turn to the left or to the right when travelling along
     * the major edge to the top edge, and from this we infer
     * whether the major edge is on the left or the right.
     *
     * Serendipitously, this cross-product magnitude is also a
     * value we need to compute the iteration parameter
     * derivatives for the triangle, and it can be used to perform
     * backface culling because its sign tells us whether the
     * triangle is clockwise or counterclockwise.  In this code we
     * refer to it as ``area'' because it's also proportional to
     * the pixel area of the triangle.
     */

    {
	GLint scan_from_left_to_right;  /* true if scanning left-to-right */
#ifdef INTERP_INDEX
	GLfloat didx, didy;
#endif

	/*
	 * Execute user-supplied setup code
	 */
#ifdef SETUP_CODE
	SETUP_CODE
#endif

#ifdef TRIANGLE_OFFSET
        /* Match filled polygon setup in ss_tritmp.h, including its raw
         * (not snapped) XY slope and ordered negative-depth clamps. The
         * rasterizer's coverage/facing rejections do not depend on Z, so
         * rejected triangles need none of this work. Add to each vertex Z
         * before forming depth differences, just as the old temporary
         * vertex mutation does; adding only to span.z is not equivalent. */
        {
            const GLfloat ex = TRI_RAW_XY(v0)[0] - TRI_RAW_XY(v2)[0];
            const GLfloat ey = TRI_RAW_XY(v0)[1] - TRI_RAW_XY(v2)[1];
            const GLfloat fx = TRI_RAW_XY(v1)[0] - TRI_RAW_XY(v2)[0];
            const GLfloat fy = TRI_RAW_XY(v1)[1] - TRI_RAW_XY(v2)[1];
            const GLfloat cc = ex * fy - ey * fx;
            depthOffset = offsetUnits;
            if (cc * cc > 1e-16) {
                const GLfloat ez = TRI_WIN(v0)[2] - TRI_WIN(v2)[2];
                const GLfloat fz = TRI_WIN(v1)[2] - TRI_WIN(v2)[2];
                const GLfloat invArea = 1.0F / cc;
                const GLfloat dzdx = FABSF((ey * fz - ez * fy) * invArea);
                const GLfloat dzdy = FABSF((ez * fx - ex * fz) * invArea);
                depthOffset += MAX2(dzdx, dzdy) * offsetFactor;
                depthOffset = MAX2(depthOffset, -TRI_WIN(v0)[2]);
                depthOffset = MAX2(depthOffset, -TRI_WIN(v1)[2]);
                depthOffset = MAX2(depthOffset, -TRI_WIN(v2)[2]);
            }
        }
#endif

	scan_from_left_to_right = (oneOverArea < 0.0F);


	/* compute d?/dx and d?/dy derivatives */
#ifdef INTERP_Z
	span.interpMask |= SPAN_Z;
	{
	    GLfloat eMaj_dz = TRI_DEPTH(vMax) - TRI_DEPTH(vMin);
	    GLfloat eBot_dz = TRI_DEPTH(vMid) - TRI_DEPTH(vMin);
	    span.attrStepX[FRAG_ATTRIB_WPOS][2] = oneOverArea * (eMaj_dz * eBot.dy - eMaj.dy * eBot_dz);
	    if (span.attrStepX[FRAG_ATTRIB_WPOS][2] > maxDepth || span.attrStepX[FRAG_ATTRIB_WPOS][2] < -maxDepth) {
		/* probably a sliver triangle */
		span.attrStepX[FRAG_ATTRIB_WPOS][2] = 0.0;
		span.attrStepY[FRAG_ATTRIB_WPOS][2] = 0.0;
	    } else {
		span.attrStepY[FRAG_ATTRIB_WPOS][2] = oneOverArea * (eMaj.dx * eBot_dz - eMaj_dz * eBot.dx);
	    }
	    if (depthBits <= 16)
		span.zStep = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_WPOS][2]);
	    else
		span.zStep = (GLint) span.attrStepX[FRAG_ATTRIB_WPOS][2];
	}
#endif
#ifdef INTERP_W
	span.interpMask |= SPAN_W;
	{
	    const GLfloat eMaj_dw = TRI_WIN(vMax)[3] - TRI_WIN(vMin)[3];
	    const GLfloat eBot_dw = TRI_WIN(vMid)[3] - TRI_WIN(vMin)[3];
	    span.attrStepX[FRAG_ATTRIB_WPOS][3] = oneOverArea * (eMaj_dw * eBot.dy - eMaj.dy * eBot_dw);
	    span.attrStepY[FRAG_ATTRIB_WPOS][3] = oneOverArea * (eMaj.dx * eBot_dw - eMaj_dw * eBot.dx);
	}
#endif
#ifdef INTERP_FOG
	span.interpMask |= SPAN_FOG;
	{
#  ifdef INTERP_W
	    const GLfloat wMax = TRI_WIN(vMax)[3], wMin = TRI_WIN(vMin)[3], wMid = TRI_WIN(vMid)[3];
	    const GLfloat eMaj_dfog = vMax->attrib[FRAG_ATTRIB_FOGC][0] * wMax - vMin->attrib[FRAG_ATTRIB_FOGC][0] * wMin;
	    const GLfloat eBot_dfog = vMid->attrib[FRAG_ATTRIB_FOGC][0] * wMid - vMin->attrib[FRAG_ATTRIB_FOGC][0] * wMin;
#  else
	    const GLfloat eMaj_dfog = vMax->attrib[FRAG_ATTRIB_FOGC][0] - vMin->attrib[FRAG_ATTRIB_FOGC][0];
	    const GLfloat eBot_dfog = vMid->attrib[FRAG_ATTRIB_FOGC][0] - vMin->attrib[FRAG_ATTRIB_FOGC][0];
#  endif
	    span.attrStepX[FRAG_ATTRIB_FOGC][0] = oneOverArea * (eMaj_dfog * eBot.dy - eMaj.dy * eBot_dfog);
	    span.attrStepY[FRAG_ATTRIB_FOGC][0] = oneOverArea * (eMaj.dx * eBot_dfog - eMaj_dfog * eBot.dx);
	}
#endif
#ifdef INTERP_RGB
	span.interpMask |= SPAN_RGBA;
	if (ctx->Light.ShadeModel == GL_SMOOTH) {
	    GLfloat eMaj_dr = (GLfloat)((ColorTemp) vMax->color[RCOMP] - (ColorTemp) vMin->color[RCOMP]);
	    GLfloat eBot_dr = (GLfloat)((ColorTemp) vMid->color[RCOMP] - (ColorTemp) vMin->color[RCOMP]);
	    GLfloat eMaj_dg = (GLfloat)((ColorTemp) vMax->color[GCOMP] - (ColorTemp) vMin->color[GCOMP]);
	    GLfloat eBot_dg = (GLfloat)((ColorTemp) vMid->color[GCOMP] - (ColorTemp) vMin->color[GCOMP]);
	    GLfloat eMaj_db = (GLfloat)((ColorTemp) vMax->color[BCOMP] - (ColorTemp) vMin->color[BCOMP]);
	    GLfloat eBot_db = (GLfloat)((ColorTemp) vMid->color[BCOMP] - (ColorTemp) vMin->color[BCOMP]);
#  ifdef INTERP_ALPHA
	    GLfloat eMaj_da = (GLfloat)((ColorTemp) vMax->color[ACOMP] - (ColorTemp) vMin->color[ACOMP]);
	    GLfloat eBot_da = (GLfloat)((ColorTemp) vMid->color[ACOMP] - (ColorTemp) vMin->color[ACOMP]);
#  endif
	    span.attrStepX[FRAG_ATTRIB_COL0][0] = oneOverArea * (eMaj_dr * eBot.dy - eMaj.dy * eBot_dr);
	    span.attrStepY[FRAG_ATTRIB_COL0][0] = oneOverArea * (eMaj.dx * eBot_dr - eMaj_dr * eBot.dx);
	    span.attrStepX[FRAG_ATTRIB_COL0][1] = oneOverArea * (eMaj_dg * eBot.dy - eMaj.dy * eBot_dg);
	    span.attrStepY[FRAG_ATTRIB_COL0][1] = oneOverArea * (eMaj.dx * eBot_dg - eMaj_dg * eBot.dx);
	    span.attrStepX[FRAG_ATTRIB_COL0][2] = oneOverArea * (eMaj_db * eBot.dy - eMaj.dy * eBot_db);
	    span.attrStepY[FRAG_ATTRIB_COL0][2] = oneOverArea * (eMaj.dx * eBot_db - eMaj_db * eBot.dx);
#  if CHAN_TYPE == GL_FLOAT
	    span.redStep   = span.attrStepX[FRAG_ATTRIB_COL0][0];
	    span.greenStep = span.attrStepX[FRAG_ATTRIB_COL0][1];
	    span.blueStep  = span.attrStepX[FRAG_ATTRIB_COL0][2];
#  else
	    span.redStep   = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_COL0][0]);
	    span.greenStep = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_COL0][1]);
	    span.blueStep  = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_COL0][2]);
#  endif /* GL_FLOAT */
#  ifdef INTERP_ALPHA
	    span.attrStepX[FRAG_ATTRIB_COL0][3] = oneOverArea * (eMaj_da * eBot.dy - eMaj.dy * eBot_da);
	    span.attrStepY[FRAG_ATTRIB_COL0][3] = oneOverArea * (eMaj.dx * eBot_da - eMaj_da * eBot.dx);
#    if CHAN_TYPE == GL_FLOAT
	    span.alphaStep = span.attrStepX[FRAG_ATTRIB_COL0][3];
#    else
	    span.alphaStep = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_COL0][3]);
#    endif /* GL_FLOAT */
#  endif /* INTERP_ALPHA */
	} else {
	    ASSERT(ctx->Light.ShadeModel == GL_FLAT);
	    span.interpMask |= SPAN_FLAT;
	    span.attrStepX[FRAG_ATTRIB_COL0][0] = span.attrStepY[FRAG_ATTRIB_COL0][0] = 0.0F;
	    span.attrStepX[FRAG_ATTRIB_COL0][1] = span.attrStepY[FRAG_ATTRIB_COL0][1] = 0.0F;
	    span.attrStepX[FRAG_ATTRIB_COL0][2] = span.attrStepY[FRAG_ATTRIB_COL0][2] = 0.0F;
#    if CHAN_TYPE == GL_FLOAT
	    span.redStep   = 0.0F;
	    span.greenStep = 0.0F;
	    span.blueStep  = 0.0F;
#    else
	    span.redStep   = 0;
	    span.greenStep = 0;
	    span.blueStep  = 0;
#    endif /* GL_FLOAT */
#  ifdef INTERP_ALPHA
	    span.attrStepX[FRAG_ATTRIB_COL0][3] = span.attrStepY[FRAG_ATTRIB_COL0][3] = 0.0F;
#    if CHAN_TYPE == GL_FLOAT
	    span.alphaStep = 0.0F;
#    else
	    span.alphaStep = 0;
#    endif /* GL_FLOAT */
#  endif
	}
#endif /* INTERP_RGB */
#ifdef INTERP_SPEC
	span.interpMask |= SPAN_SPEC;
	if (ctx->Light.ShadeModel == GL_SMOOTH) {
	    GLfloat eMaj_dsr = (GLfloat)((ColorTemp) vMax->specular[RCOMP] - (ColorTemp) vMin->specular[RCOMP]);
	    GLfloat eBot_dsr = (GLfloat)((ColorTemp) vMid->specular[RCOMP] - (ColorTemp) vMin->specular[RCOMP]);
	    GLfloat eMaj_dsg = (GLfloat)((ColorTemp) vMax->specular[GCOMP] - (ColorTemp) vMin->specular[GCOMP]);
	    GLfloat eBot_dsg = (GLfloat)((ColorTemp) vMid->specular[GCOMP] - (ColorTemp) vMin->specular[GCOMP]);
	    GLfloat eMaj_dsb = (GLfloat)((ColorTemp) vMax->specular[BCOMP] - (ColorTemp) vMin->specular[BCOMP]);
	    GLfloat eBot_dsb = (GLfloat)((ColorTemp) vMid->specular[BCOMP] - (ColorTemp) vMin->specular[BCOMP]);
	    span.attrStepX[FRAG_ATTRIB_COL1][0] = oneOverArea * (eMaj_dsr * eBot.dy - eMaj.dy * eBot_dsr);
	    span.attrStepY[FRAG_ATTRIB_COL1][0] = oneOverArea * (eMaj.dx * eBot_dsr - eMaj_dsr * eBot.dx);
	    span.attrStepX[FRAG_ATTRIB_COL1][1] = oneOverArea * (eMaj_dsg * eBot.dy - eMaj.dy * eBot_dsg);
	    span.attrStepY[FRAG_ATTRIB_COL1][1] = oneOverArea * (eMaj.dx * eBot_dsg - eMaj_dsg * eBot.dx);
	    span.attrStepX[FRAG_ATTRIB_COL1][2] = oneOverArea * (eMaj_dsb * eBot.dy - eMaj.dy * eBot_dsb);
	    span.attrStepY[FRAG_ATTRIB_COL1][2] = oneOverArea * (eMaj.dx * eBot_dsb - eMaj_dsb * eBot.dx);
#  if CHAN_TYPE == GL_FLOAT
	    span.specRedStep   = span.attrStepX[FRAG_ATTRIB_COL1][0];
	    span.specGreenStep = span.attrStepX[FRAG_ATTRIB_COL1][1];
	    span.specBlueStep  = span.attrStepX[FRAG_ATTRIB_COL1][2];
#  else
	    span.specRedStep   = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_COL1][0]);
	    span.specGreenStep = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_COL1][1]);
	    span.specBlueStep  = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_COL1][2]);
#  endif
	} else {
	    span.attrStepX[FRAG_ATTRIB_COL1][0] = span.attrStepY[FRAG_ATTRIB_COL1][0] = 0.0F;
	    span.attrStepX[FRAG_ATTRIB_COL1][1] = span.attrStepY[FRAG_ATTRIB_COL1][1] = 0.0F;
	    span.attrStepX[FRAG_ATTRIB_COL1][2] = span.attrStepY[FRAG_ATTRIB_COL1][2] = 0.0F;
#  if CHAN_TYPE == GL_FLOAT
	    span.specRedStep   = 0.0F;
	    span.specGreenStep = 0.0F;
	    span.specBlueStep  = 0.0F;
#  else
	    span.specRedStep   = 0;
	    span.specGreenStep = 0;
	    span.specBlueStep  = 0;
#  endif
	}
#endif /* INTERP_SPEC */
#ifdef INTERP_INDEX
	span.interpMask |= SPAN_INDEX;
	if (ctx->Light.ShadeModel == GL_SMOOTH) {
	    GLfloat eMaj_di = vMax->index - vMin->index;
	    GLfloat eBot_di = vMid->index - vMin->index;
	    didx = oneOverArea * (eMaj_di * eBot.dy - eMaj.dy * eBot_di);
	    didy = oneOverArea * (eMaj.dx * eBot_di - eMaj_di * eBot.dx);
	    span.indexStep = SignedFloatToFixed(didx);
	} else {
	    span.interpMask |= SPAN_FLAT;
	    didx = didy = 0.0F;
	    span.indexStep = 0;
	}
#endif
#ifdef INTERP_INT_TEX
	span.interpMask |= SPAN_INT_TEXTURE;
	{
	    GLfloat eMaj_ds = (vMax->attrib[FRAG_ATTRIB_TEX0][0] - vMin->attrib[FRAG_ATTRIB_TEX0][0]) * S_SCALE;
	    GLfloat eBot_ds = (vMid->attrib[FRAG_ATTRIB_TEX0][0] - vMin->attrib[FRAG_ATTRIB_TEX0][0]) * S_SCALE;
	    GLfloat eMaj_dt = (vMax->attrib[FRAG_ATTRIB_TEX0][1] - vMin->attrib[FRAG_ATTRIB_TEX0][1]) * T_SCALE;
	    GLfloat eBot_dt = (vMid->attrib[FRAG_ATTRIB_TEX0][1] - vMin->attrib[FRAG_ATTRIB_TEX0][1]) * T_SCALE;
	    span.attrStepX[FRAG_ATTRIB_TEX0][0] = oneOverArea * (eMaj_ds * eBot.dy - eMaj.dy * eBot_ds);
	    span.attrStepY[FRAG_ATTRIB_TEX0][0] = oneOverArea * (eMaj.dx * eBot_ds - eMaj_ds * eBot.dx);
	    span.attrStepX[FRAG_ATTRIB_TEX0][1] = oneOverArea * (eMaj_dt * eBot.dy - eMaj.dy * eBot_dt);
	    span.attrStepY[FRAG_ATTRIB_TEX0][1] = oneOverArea * (eMaj.dx * eBot_dt - eMaj_dt * eBot.dx);
	    span.intTexStep[0] = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_TEX0][0]);
	    span.intTexStep[1] = SignedFloatToFixed(span.attrStepX[FRAG_ATTRIB_TEX0][1]);
	}
#endif
#ifdef INTERP_ATTRIBS
	span.interpMask |= (SPAN_TEXTURE | SPAN_VARYING);
	{
	    /* win[3] is 1/W */
	    const GLfloat wMax = TRI_WIN(vMax)[3], wMin = TRI_WIN(vMin)[3], wMid = TRI_WIN(vMid)[3];
	    ATTRIB_LOOP_BEGIN
	    GLfloat eMaj_ds = TRI_ATTRIB(vMax, attr, a)[0] * wMax - TRI_ATTRIB(vMin, attr, a)[0] * wMin;
	    GLfloat eBot_ds = TRI_ATTRIB(vMid, attr, a)[0] * wMid - TRI_ATTRIB(vMin, attr, a)[0] * wMin;
	    GLfloat eMaj_dt = TRI_ATTRIB(vMax, attr, a)[1] * wMax - TRI_ATTRIB(vMin, attr, a)[1] * wMin;
	    GLfloat eBot_dt = TRI_ATTRIB(vMid, attr, a)[1] * wMid - TRI_ATTRIB(vMin, attr, a)[1] * wMin;
	    GLfloat eMaj_du = TRI_ATTRIB(vMax, attr, a)[2] * wMax - TRI_ATTRIB(vMin, attr, a)[2] * wMin;
	    GLfloat eBot_du = TRI_ATTRIB(vMid, attr, a)[2] * wMid - TRI_ATTRIB(vMin, attr, a)[2] * wMin;
	    GLfloat eMaj_dv = TRI_ATTRIB(vMax, attr, a)[3] * wMax - TRI_ATTRIB(vMin, attr, a)[3] * wMin;
	    GLfloat eBot_dv = TRI_ATTRIB(vMid, attr, a)[3] * wMid - TRI_ATTRIB(vMin, attr, a)[3] * wMin;
	    span.attrStepX[attr][0] = oneOverArea * (eMaj_ds * eBot.dy - eMaj.dy * eBot_ds);
	    span.attrStepY[attr][0] = oneOverArea * (eMaj.dx * eBot_ds - eMaj_ds * eBot.dx);
	    span.attrStepX[attr][1] = oneOverArea * (eMaj_dt * eBot.dy - eMaj.dy * eBot_dt);
	    span.attrStepY[attr][1] = oneOverArea * (eMaj.dx * eBot_dt - eMaj_dt * eBot.dx);
	    span.attrStepX[attr][2] = oneOverArea * (eMaj_du * eBot.dy - eMaj.dy * eBot_du);
	    span.attrStepY[attr][2] = oneOverArea * (eMaj.dx * eBot_du - eMaj_du * eBot.dx);
	    span.attrStepX[attr][3] = oneOverArea * (eMaj_dv * eBot.dy - eMaj.dy * eBot_dv);
	    span.attrStepY[attr][3] = oneOverArea * (eMaj.dx * eBot_dv - eMaj_dv * eBot.dx);
	    ATTRIB_LOOP_END
	}
#endif

#ifdef TRIANGLE_SINGLE_ROW
        /* A one-row shader triangle needs the same initial interpolants
         * but no row-to-row stepping state. Reuse the walker's exact endpoints,
         * lower vertex and arithmetic grouping. Ordinary span submission
         * still handles all fragment-program and framebuffer effects. */
        if (singleRowEdge) {
            const TRI_VERTEX *lower = singleRowEdge->v0;
            const GLfixed adjx = FixedCeil(singleRowEdge->fsx) - singleRowEdge->fx0;
            const GLfixed adjy = (GLfixed) singleRowEdge->adjy;
            const GLfloat z0 = TRI_DEPTH(lower);
            const GLfloat invW = TRI_WIN(lower)[3];
            GLuint z;
            if (depthBits <= 16) {
                const GLfloat tmp = (z0 * FIXED_SCALE
                    + span.attrStepX[FRAG_ATTRIB_WPOS][2] * adjx
                    + span.attrStepY[FRAG_ATTRIB_WPOS][2] * adjy) + FIXED_HALF;
                const GLuint hmax = MAX_GLUINT / 2;
                z = tmp < (GLfloat) hmax ? (GLuint) (GLfixed) tmp : hmax;
            } else {
                /* Extrapolated depth can be negative before entering the
                 * triangle. Convert through a signed type wide enough for
                 * all 32-bit depths, then preserve the modular edge bits. */
                z = (GLuint) (GLint64EXT) (z0 + span.attrStepX[FRAG_ATTRIB_WPOS][2] * FixedToFloat(adjx)
                               + span.attrStepY[FRAG_ATTRIB_WPOS][2] * FixedToFloat(adjy));
            }
            span.x = FixedToInt(singleRowEdge->fsx - FIXED_EPSILON);
            span.y = FixedToInt(singleRowEdge->fsy);
            span.end = singleRowEnd - span.x;
            span.z = z;
            span.attrStart[FRAG_ATTRIB_WPOS][3] = invW +
                (span.attrStepX[FRAG_ATTRIB_WPOS][3] * adjx +
                 span.attrStepY[FRAG_ATTRIB_WPOS][3] * adjy) * (1.0F/FIXED_SCALE);
            ATTRIB_LOOP_BEGIN
            const GLfloat s0 = TRI_ATTRIB(lower, attr, a)[0] * invW;
            const GLfloat t0 = TRI_ATTRIB(lower, attr, a)[1] * invW;
            const GLfloat u0 = TRI_ATTRIB(lower, attr, a)[2] * invW;
            const GLfloat v0 = TRI_ATTRIB(lower, attr, a)[3] * invW;
            span.attrStart[attr][0] = s0 + (span.attrStepX[attr][0] * adjx + span.attrStepY[attr][0] * adjy) * (1.0F/FIXED_SCALE);
            span.attrStart[attr][1] = t0 + (span.attrStepX[attr][1] * adjx + span.attrStepY[attr][1] * adjy) * (1.0F/FIXED_SCALE);
            span.attrStart[attr][2] = u0 + (span.attrStepX[attr][2] * adjx + span.attrStepY[attr][2] * adjy) * (1.0F/FIXED_SCALE);
            span.attrStart[attr][3] = v0 + (span.attrStepX[attr][3] * adjx + span.attrStepY[attr][3] * adjy) * (1.0F/FIXED_SCALE);
            ATTRIB_LOOP_END
            RENDER_SPAN(span);
            goto triangle_done;
        }
#endif

	/*
	 * We always sample at pixel centers.  However, we avoid
	 * explicit half-pixel offsets in this code by incorporating
	 * the proper offset in each of x and y during the
	 * transformation to window coordinates.
	 *
	 * We also apply the usual rasterization rules to prevent
	 * cracks and overlaps.  A pixel is considered inside a
	 * subtriangle if it meets all of four conditions: it is on or
	 * to the right of the left edge, strictly to the left of the
	 * right edge, on or below the top edge, and strictly above
	 * the bottom edge.  (Some edges may be degenerate.)
	 *
	 * The following discussion assumes left-to-right scanning
	 * (that is, the major edge is on the left); the right-to-left
	 * case is a straightforward variation.
	 *
	 * We start by finding the half-integral y coordinate that is
	 * at or below the top of the triangle.  This gives us the
	 * first scan line that could possibly contain pixels that are
	 * inside the triangle.
	 *
	 * Next we creep down the major edge until we reach that y,
	 * and compute the corresponding x coordinate on the edge.
	 * Then we find the half-integral x that lies on or just
	 * inside the edge.  This is the first pixel that might lie in
	 * the interior of the triangle.  (We won't know for sure
	 * until we check the other edges.)
	 *
	 * As we rasterize the triangle, we'll step down the major
	 * edge.  For each step in y, we'll move an integer number
	 * of steps in x.  There are two possible x step sizes, which
	 * we'll call the ``inner'' step (guaranteed to land on the
	 * edge or inside it) and the ``outer'' step (guaranteed to
	 * land on the edge or outside it).  The inner and outer steps
	 * differ by one.  During rasterization we maintain an error
	 * term that indicates our distance from the true edge, and
	 * select either the inner step or the outer step, whichever
	 * gets us to the first pixel that falls inside the triangle.
	 *
	 * All parameters (z, red, etc.) as well as the buffer
	 * addresses for color and z have inner and outer step values,
	 * so that we can increment them appropriately.  This method
	 * eliminates the need to adjust parameters by creeping a
	 * sub-pixel amount into the triangle at each scanline.
	 */

	{
	    GLint subTriangle = 0;
	    GLinterp fxLeftEdge = 0, fxRightEdge = 0;
	    GLinterp fdxLeftEdge = 0, fdxRightEdge = 0;
	    GLinterp fError = 0, fdError = 0;
#ifdef PIXEL_ADDRESS
	    PIXEL_TYPE *pRow = NULL;
	    GLint dPRowOuter = 0, dPRowInner = 0;  /* offset in bytes */
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
	    struct gl_renderbuffer *zrb = ctx->DrawBuffer->Attachment[BUFFER_DEPTH].Renderbuffer;
	    DEPTH_TYPE *zRow = NULL;
	    GLint dZRowOuter = 0, dZRowInner = 0;  /* offset in bytes */
#  endif
	    GLuint zLeft = 0;
	    GLfixed fdzOuter = 0, fdzInner = 0;
#endif
#ifdef INTERP_W
	    GLfloat wLeft = 0, dwOuter = 0, dwInner = 0;
#endif
#ifdef INTERP_FOG
	    GLfloat fogLeft = 0, dfogOuter = 0, dfogInner = 0;
#endif
#ifdef INTERP_RGB
	    ColorTemp rLeft = 0, fdrOuter = 0, fdrInner = 0;
	    ColorTemp gLeft = 0, fdgOuter = 0, fdgInner = 0;
	    ColorTemp bLeft = 0, fdbOuter = 0, fdbInner = 0;
#endif
#ifdef INTERP_ALPHA
	    ColorTemp aLeft = 0, fdaOuter = 0, fdaInner = 0;
#endif
#ifdef INTERP_SPEC
	    ColorTemp srLeft=0, dsrOuter=0, dsrInner = 0;
	    ColorTemp sgLeft=0, dsgOuter=0, dsgInner = 0;
	    ColorTemp sbLeft=0, dsbOuter=0, dsbInner = 0;
#endif
#ifdef INTERP_INDEX
	    GLfixed iLeft=0, diOuter=0, diInner = 0;
#endif
#ifdef INTERP_INT_TEX
	    GLfixed sLeft=0, dsOuter=0, dsInner=0;
	    GLfixed tLeft=0, dtOuter=0, dtInner=0;
#endif
#ifdef INTERP_ATTRIBS
	    /* Keep each active attribute's four components together. The active
	     * list is stable for this triangle, so its dense index addresses the
	     * private step arrays while attr addresses the public span planes.
	     *
	     * Every left edge with rows initializes its active entries below.
	     * The major edge is initialized even when the bottom half has no
	     * rows; the top half either retains it or initializes a new edge.
	     * Inner steps are assigned before scanning either nonempty half.
	     * Inactive entries are never read and need no blanket clearing. */
#if defined(TRIANGLE_FRAGMENT_SNAPSHOT) || \
    (defined(TRIANGLE_READONLY_PLANES) && defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0)
#define TRIANGLE_DIRECT_ATTRIBS 1
            /* These span consumers leave interpolation planes unchanged.
             * Keep the left-edge state in its final storage so each row can
             * borrow it directly, without a second attribute copy. Row
             * advances still occur after shading, in their original order. */
#define TRI_ATTRIB_LEFT(a, attr) span.attrStart[attr]
#else
	    GLfloat attrLeft[FRAG_ATTRIB_MAX][4];
#define TRI_ATTRIB_LEFT(a, attr) attrLeft[a]
#endif
	    GLfloat attrOuter[FRAG_ATTRIB_MAX][4];
	    GLfloat attrInner[FRAG_ATTRIB_MAX][4];
#endif

	    for (subTriangle=0; subTriangle<=1; subTriangle++) {
		EdgeT *eLeft, *eRight;
		int setupLeft, setupRight;
		int lines;
		/* The major edge carries state between the two halves. Only
		 * the final nonempty half may omit its last advance, even when
		 * the other half will replace the left edge: it can still reuse
		 * the right edge. Cleanup remains outside the scan loop. */
#ifdef INTERP_ATTRIBS
		const GLboolean finishHere = !swrast->FinalRowSkipDisabled &&
		    (subTriangle == 1 || eTop.lines == 0);
#else
		/* Scalar/color-only walkers have too little stepping work to
		 * amortize an extra loop exit. Keep their original loop. */
		const GLboolean finishHere = GL_FALSE;
#endif

		if (subTriangle==0) {
		    /* bottom half */
		    if (scan_from_left_to_right) {
			eLeft = &eMaj;
			eRight = &eBot;
			lines = eRight->lines;
			setupLeft = 1;
			setupRight = 1;
		    } else {
			eLeft = &eBot;
			eRight = &eMaj;
			lines = eLeft->lines;
			setupLeft = 1;
			setupRight = 1;
		    }
		} else {
		    /* top half */
		    if (scan_from_left_to_right) {
			eLeft = &eMaj;
			eRight = &eTop;
			lines = eRight->lines;
			setupLeft = 0;
			setupRight = 1;
		    } else {
			eLeft = &eTop;
			eRight = &eMaj;
			lines = eLeft->lines;
			setupLeft = 1;
			setupRight = 0;
		    }
		    if (lines == 0)
			break;  /* Still run CLEANUP_CODE for buffered spans. */
		}

		if (setupLeft && eLeft->lines > 0) {
		    const TRI_VERTEX *vLower = eLeft->v0;
#if TRIANGLE_WALK_DOUBLE
		    const GLdouble fsy = eLeft->fsy;
		    const GLdouble fsx = eLeft->fsx;
		    const GLdouble fx = CEILF(fsx);
		    const GLdouble adjx = (fx - eLeft->fx0) * FIXED_SCALE;  /* SCALED! */
#else
		    const GLfixed fsy = eLeft->fsy;
		    const GLfixed fsx = eLeft->fsx;  /* no fractional part */
		    const GLfixed fx = FixedCeil(fsx);  /* no fractional part */
		    const GLfixed adjx = (GLinterp)(fx - eLeft->fx0);  /* SCALED! */
#endif
		    const GLinterp adjy = (GLinterp) eLeft->adjy;      /* SCALED! */
		    GLint idxOuter;
#if TRIANGLE_WALK_DOUBLE
		    GLdouble dxOuter;

		    fError = fx - fsx - 1.0;
		    fxLeftEdge = fsx;
		    fdxLeftEdge = eLeft->dxdy;
		    dxOuter = FLOORF(fdxLeftEdge);
		    fdError = dxOuter - fdxLeftEdge + 1.0;
		    idxOuter = (GLint) dxOuter;
		    span.y = (GLint) fsy;
#else
		    GLfloat dxOuter;
		    GLfixed fdxOuter;

		    fError = fx - fsx - FIXED_ONE;
		    fxLeftEdge = fsx - FIXED_EPSILON;
		    fdxLeftEdge = eLeft->fdxdy;
		    fdxOuter = FixedFloor(fdxLeftEdge - FIXED_EPSILON);
		    fdError = fdxOuter - fdxLeftEdge + FIXED_ONE;
		    idxOuter = FixedToInt(fdxOuter);
		    dxOuter = (GLfloat) idxOuter;
		    span.y = FixedToInt(fsy);
#endif

		    /* silence warnings on some compilers */
		    (void) dxOuter;
		    (void) adjx;
		    (void) adjy;
		    (void) vLower;

#ifdef PIXEL_ADDRESS
		    {
			pRow = (PIXEL_TYPE *) PIXEL_ADDRESS(InterpToInt(fxLeftEdge), span.y);
			dPRowOuter = -((int)BYTES_PER_ROW) + idxOuter * sizeof(PIXEL_TYPE);
			/* negative because Y=0 at bottom and increases upward */
		    }
#endif
		    /*
		     * Now we need the set of parameter (z, color, etc.) values at
		     * the point (fx, fsy).  This gives us properly-sampled parameter
		     * values that we can step from pixel to pixel.  Furthermore,
		     * although we might have intermediate results that overflow
		     * the normal parameter range when we step temporarily outside
		     * the triangle, we shouldn't overflow or underflow for any
		     * pixel that's actually inside the triangle.
		     */

#ifdef INTERP_Z
		    {
			GLfloat z0 = TRI_DEPTH(vLower);
			if (depthBits <= 16) {
			    /* interpolate fixed-pt values */
			    GLfloat tmp = (z0 * FIXED_SCALE
					   + span.attrStepX[FRAG_ATTRIB_WPOS][2] * adjx
					   + span.attrStepY[FRAG_ATTRIB_WPOS][2] * adjy) + FIXED_HALF;
			    GLuint hmax = MAX_GLUINT / 2;
			    if (tmp < (GLfloat)hmax)
				zLeft = (GLfixed) tmp;
			    else
				zLeft = hmax;
			    fdzOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_WPOS][2] + dxOuter * span.attrStepX[FRAG_ATTRIB_WPOS][2]);
			} else {
			    /* interpolate depth values w/out scaling */
			    /* Preserve negative extrapolated depth modulo 32 bits. */
			    zLeft = (GLuint)(GLint64EXT)(z0 + span.attrStepX[FRAG_ATTRIB_WPOS][2] * FixedToFloat(adjx)
					     + span.attrStepY[FRAG_ATTRIB_WPOS][2] * FixedToFloat(adjy));
			    fdzOuter = (GLint)(span.attrStepY[FRAG_ATTRIB_WPOS][2] + dxOuter * span.attrStepX[FRAG_ATTRIB_WPOS][2]);
			}
#  ifdef DEPTH_TYPE
			{
			    const GLint zX = InterpToInt(fxLeftEdge);
			    if (zrb && zX >= 0 && span.y >= 0 &&
				zX < (GLint)ctx->DrawBuffer->Width &&
				span.y < (GLint)ctx->DrawBuffer->Height)
				zRow = (DEPTH_TYPE *)
				    zrb->GetPointer(ctx, zrb, zX, span.y);
			    else
				zRow = NULL;
			}
			dZRowOuter = (ctx->DrawBuffer->Width + idxOuter) * sizeof(DEPTH_TYPE);
#  endif
		    }
#endif
#ifdef INTERP_W
		    wLeft = TRI_WIN(vLower)[3] + (span.attrStepX[FRAG_ATTRIB_WPOS][3] * adjx + span.attrStepY[FRAG_ATTRIB_WPOS][3] * adjy) * (1.0F/FIXED_SCALE);
		    dwOuter = span.attrStepY[FRAG_ATTRIB_WPOS][3] + dxOuter * span.attrStepX[FRAG_ATTRIB_WPOS][3];
#endif
#ifdef INTERP_FOG
#  ifdef INTERP_W
		    fogLeft = vLower->attrib[FRAG_ATTRIB_FOGC][0] * TRI_WIN(vLower)[3] + (span.attrStepX[FRAG_ATTRIB_FOGC][0] * adjx + span.attrStepY[FRAG_ATTRIB_FOGC][0] * adjy) * (1.0F/FIXED_SCALE);
#  else
		    fogLeft = vLower->attrib[FRAG_ATTRIB_FOGC][0] + (span.attrStepX[FRAG_ATTRIB_FOGC][0] * adjx + span.attrStepY[FRAG_ATTRIB_FOGC][0] * adjy) * (1.0F/FIXED_SCALE);
#  endif
		    dfogOuter = span.attrStepY[FRAG_ATTRIB_FOGC][0] + dxOuter * span.attrStepX[FRAG_ATTRIB_FOGC][0];
#endif
#ifdef INTERP_RGB
		    if (ctx->Light.ShadeModel == GL_SMOOTH) {
#  if CHAN_TYPE == GL_FLOAT
			rLeft = vLower->color[RCOMP] + (span.attrStepX[FRAG_ATTRIB_COL0][0] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][0] * adjy) * (1.0F / FIXED_SCALE);
			gLeft = vLower->color[GCOMP] + (span.attrStepX[FRAG_ATTRIB_COL0][1] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][1] * adjy) * (1.0F / FIXED_SCALE);
			bLeft = vLower->color[BCOMP] + (span.attrStepX[FRAG_ATTRIB_COL0][2] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][2] * adjy) * (1.0F / FIXED_SCALE);
			fdrOuter = span.attrStepY[FRAG_ATTRIB_COL0][0] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][0];
			fdgOuter = span.attrStepY[FRAG_ATTRIB_COL0][1] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][1];
			fdbOuter = span.attrStepY[FRAG_ATTRIB_COL0][2] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][2];
#  else
			rLeft = (GLint)(ChanToFixed(vLower->color[RCOMP]) + span.attrStepX[FRAG_ATTRIB_COL0][0] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][0] * adjy) + FIXED_HALF;
			gLeft = (GLint)(ChanToFixed(vLower->color[GCOMP]) + span.attrStepX[FRAG_ATTRIB_COL0][1] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][1] * adjy) + FIXED_HALF;
			bLeft = (GLint)(ChanToFixed(vLower->color[BCOMP]) + span.attrStepX[FRAG_ATTRIB_COL0][2] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][2] * adjy) + FIXED_HALF;
			fdrOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_COL0][0] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][0]);
			fdgOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_COL0][1] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][1]);
			fdbOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_COL0][2] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][2]);
#  endif
#  ifdef INTERP_ALPHA
#    if CHAN_TYPE == GL_FLOAT
			aLeft = vLower->color[ACOMP] + (span.attrStepX[FRAG_ATTRIB_COL0][3] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][3] * adjy) * (1.0F / FIXED_SCALE);
			fdaOuter = span.attrStepY[FRAG_ATTRIB_COL0][3] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][3];
#    else
			aLeft = (GLint)(ChanToFixed(vLower->color[ACOMP]) + span.attrStepX[FRAG_ATTRIB_COL0][3] * adjx + span.attrStepY[FRAG_ATTRIB_COL0][3] * adjy) + FIXED_HALF;
			fdaOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_COL0][3] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL0][3]);
#    endif
#  endif
		    } else {
			ASSERT(ctx->Light.ShadeModel == GL_FLAT);
#  if CHAN_TYPE == GL_FLOAT
			rLeft = v2->color[RCOMP];
			gLeft = v2->color[GCOMP];
			bLeft = v2->color[BCOMP];
			fdrOuter = fdgOuter = fdbOuter = 0.0F;
#  else
			rLeft = ChanToFixed(v2->color[RCOMP]);
			gLeft = ChanToFixed(v2->color[GCOMP]);
			bLeft = ChanToFixed(v2->color[BCOMP]);
			fdrOuter = fdgOuter = fdbOuter = 0;
#  endif
#  ifdef INTERP_ALPHA
#    if CHAN_TYPE == GL_FLOAT
			aLeft = v2->color[ACOMP];
			fdaOuter = 0.0F;
#    else
			aLeft = ChanToFixed(v2->color[ACOMP]);
			fdaOuter = 0;
#    endif
#  endif
		    }
#endif /* INTERP_RGB */


#ifdef INTERP_SPEC
		    if (ctx->Light.ShadeModel == GL_SMOOTH) {
#  if CHAN_TYPE == GL_FLOAT
			srLeft = vLower->specular[RCOMP] + (span.attrStepX[FRAG_ATTRIB_COL1][0] * adjx + span.attrStepY[FRAG_ATTRIB_COL1][0] * adjy) * (1.0F / FIXED_SCALE);
			sgLeft = vLower->specular[GCOMP] + (span.attrStepX[FRAG_ATTRIB_COL1][1] * adjx + span.attrStepY[FRAG_ATTRIB_COL1][1] * adjy) * (1.0F / FIXED_SCALE);
			sbLeft = vLower->specular[BCOMP] + (span.attrStepX[FRAG_ATTRIB_COL1][2] * adjx + span.attrStepY[FRAG_ATTRIB_COL1][2] * adjy) * (1.0F / FIXED_SCALE);
			dsrOuter = span.attrStepY[FRAG_ATTRIB_COL1][0] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL1][0];
			dsgOuter = span.attrStepY[FRAG_ATTRIB_COL1][1] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL1][1];
			dsbOuter = span.attrStepY[FRAG_ATTRIB_COL1][2] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL1][2];
#  else
			srLeft = (GLfixed)(ChanToFixed(vLower->specular[RCOMP]) + span.attrStepX[FRAG_ATTRIB_COL1][0] * adjx + span.attrStepY[FRAG_ATTRIB_COL1][0] * adjy) + FIXED_HALF;
			sgLeft = (GLfixed)(ChanToFixed(vLower->specular[GCOMP]) + span.attrStepX[FRAG_ATTRIB_COL1][1] * adjx + span.attrStepY[FRAG_ATTRIB_COL1][1] * adjy) + FIXED_HALF;
			sbLeft = (GLfixed)(ChanToFixed(vLower->specular[BCOMP]) + span.attrStepX[FRAG_ATTRIB_COL1][2] * adjx + span.attrStepY[FRAG_ATTRIB_COL1][2] * adjy) + FIXED_HALF;
			dsrOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_COL1][0] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL1][0]);
			dsgOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_COL1][1] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL1][1]);
			dsbOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_COL1][2] + dxOuter * span.attrStepX[FRAG_ATTRIB_COL1][2]);
#  endif
		    } else {
			ASSERT(ctx->Light.ShadeModel == GL_FLAT);
#if  CHAN_TYPE == GL_FLOAT
			srLeft = v2->specular[RCOMP];
			sgLeft = v2->specular[GCOMP];
			sbLeft = v2->specular[BCOMP];
			dsrOuter = dsgOuter = dsbOuter = 0.0F;
#  else
			srLeft = ChanToFixed(v2->specular[RCOMP]);
			sgLeft = ChanToFixed(v2->specular[GCOMP]);
			sbLeft = ChanToFixed(v2->specular[BCOMP]);
			dsrOuter = dsgOuter = dsbOuter = 0;
#  endif
		    }
#endif

#ifdef INTERP_INDEX
		    if (ctx->Light.ShadeModel == GL_SMOOTH) {
			iLeft = (GLfixed)(vLower->index * FIXED_SCALE
					  + didx * adjx + didy * adjy) + FIXED_HALF;
			diOuter = SignedFloatToFixed(didy + dxOuter * didx);
		    } else {
			ASSERT(ctx->Light.ShadeModel == GL_FLAT);
			iLeft = FloatToFixed(v2->index);
			diOuter = 0;
		    }
#endif
#ifdef INTERP_INT_TEX
		    {
			GLfloat s0, t0;
			s0 = vLower->attrib[FRAG_ATTRIB_TEX0][0] * S_SCALE;
			sLeft = (GLfixed)(s0 * FIXED_SCALE + span.attrStepX[FRAG_ATTRIB_TEX0][0] * adjx
					  + span.attrStepY[FRAG_ATTRIB_TEX0][0] * adjy) + FIXED_HALF;
			dsOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_TEX0][0] + dxOuter * span.attrStepX[FRAG_ATTRIB_TEX0][0]);

			t0 = vLower->attrib[FRAG_ATTRIB_TEX0][1] * T_SCALE;
			tLeft = (GLfixed)(t0 * FIXED_SCALE + span.attrStepX[FRAG_ATTRIB_TEX0][1] * adjx
					  + span.attrStepY[FRAG_ATTRIB_TEX0][1] * adjy) + FIXED_HALF;
			dtOuter = SignedFloatToFixed(span.attrStepY[FRAG_ATTRIB_TEX0][1] + dxOuter * span.attrStepX[FRAG_ATTRIB_TEX0][1]);
		    }
#endif
#ifdef INTERP_ATTRIBS
		    ATTRIB_LOOP_BEGIN
		    const GLfloat invW = TRI_WIN(vLower)[3];
		    const GLfloat s0 = TRI_ATTRIB(vLower, attr, a)[0] * invW;
		    const GLfloat t0 = TRI_ATTRIB(vLower, attr, a)[1] * invW;
		    const GLfloat u0 = TRI_ATTRIB(vLower, attr, a)[2] * invW;
		    const GLfloat v0 = TRI_ATTRIB(vLower, attr, a)[3] * invW;
		    TRI_ATTRIB_LEFT(a, attr)[0] = s0 + (span.attrStepX[attr][0] * adjx + span.attrStepY[attr][0] * adjy) * (1.0F/FIXED_SCALE);
		    TRI_ATTRIB_LEFT(a, attr)[1] = t0 + (span.attrStepX[attr][1] * adjx + span.attrStepY[attr][1] * adjy) * (1.0F/FIXED_SCALE);
		    TRI_ATTRIB_LEFT(a, attr)[2] = u0 + (span.attrStepX[attr][2] * adjx + span.attrStepY[attr][2] * adjy) * (1.0F/FIXED_SCALE);
		    TRI_ATTRIB_LEFT(a, attr)[3] = v0 + (span.attrStepX[attr][3] * adjx + span.attrStepY[attr][3] * adjy) * (1.0F/FIXED_SCALE);
		    attrOuter[a][0] = span.attrStepY[attr][0] + dxOuter * span.attrStepX[attr][0];
		    attrOuter[a][1] = span.attrStepY[attr][1] + dxOuter * span.attrStepX[attr][1];
		    attrOuter[a][2] = span.attrStepY[attr][2] + dxOuter * span.attrStepX[attr][2];
		    attrOuter[a][3] = span.attrStepY[attr][3] + dxOuter * span.attrStepX[attr][3];
		    ATTRIB_LOOP_END
#endif
		} /*if setupLeft*/


		if (setupRight && eRight->lines>0) {
#if TRIANGLE_WALK_DOUBLE
		    fxRightEdge = eRight->fsx;
		    fdxRightEdge = eRight->dxdy;
#else
		    fxRightEdge = eRight->fsx - FIXED_EPSILON;
		    fdxRightEdge = eRight->fdxdy;
#endif
		}

		if (lines==0) {
		    continue;
		}


		/* A single final row never consumes the inner step values. */
		if (lines > 1 || !finishHere) {
#ifdef PIXEL_ADDRESS
		    dPRowInner = dPRowOuter + sizeof(PIXEL_TYPE);
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
		    dZRowInner = dZRowOuter + sizeof(DEPTH_TYPE);
#  endif
		    fdzInner = fdzOuter + span.zStep;
#endif
#ifdef INTERP_W
		    dwInner = dwOuter + span.attrStepX[FRAG_ATTRIB_WPOS][3];
#endif
#ifdef INTERP_FOG
		    dfogInner = dfogOuter + span.attrStepX[FRAG_ATTRIB_FOGC][0];
#endif
#ifdef INTERP_RGB
		    fdrInner = fdrOuter + span.redStep;
		    fdgInner = fdgOuter + span.greenStep;
		    fdbInner = fdbOuter + span.blueStep;
#endif
#ifdef INTERP_ALPHA
		    fdaInner = fdaOuter + span.alphaStep;
#endif
#ifdef INTERP_SPEC
		    dsrInner = dsrOuter + span.specRedStep;
		    dsgInner = dsgOuter + span.specGreenStep;
		    dsbInner = dsbOuter + span.specBlueStep;
#endif
#ifdef INTERP_INDEX
		    diInner = diOuter + span.indexStep;
#endif
#ifdef INTERP_INT_TEX
		    dsInner = dsOuter + span.intTexStep[0];
		    dtInner = dtOuter + span.intTexStep[1];
#endif
#ifdef INTERP_ATTRIBS
		    ATTRIB_LOOP_BEGIN
		    attrInner[a][0] = attrOuter[a][0] + span.attrStepX[attr][0];
		    attrInner[a][1] = attrOuter[a][1] + span.attrStepX[attr][1];
		    attrInner[a][2] = attrOuter[a][2] + span.attrStepX[attr][2];
		    attrInner[a][3] = attrOuter[a][3] + span.attrStepX[attr][3];
		    ATTRIB_LOOP_END
#endif
		}

		while (lines > 0) {
		    /* initialize the span interpolants to the leftmost value */
		    /* ff = fixed-pt fragment */
		    const GLint right = InterpToInt(fxRightEdge);
		    span.x = InterpToInt(fxLeftEdge);
		    if (right <= span.x)
			span.end = 0;
		    else
			span.end = right - span.x;

#ifdef INTERP_Z
		    span.z = zLeft;
#endif
#ifdef INTERP_W
		    span.attrStart[FRAG_ATTRIB_WPOS][3] = wLeft;
#endif
#ifdef INTERP_FOG
		    span.attrStart[FRAG_ATTRIB_FOGC][0] = fogLeft;
#endif
#ifdef INTERP_RGB
		    span.red = rLeft;
		    span.green = gLeft;
		    span.blue = bLeft;
#endif
#ifdef INTERP_ALPHA
		    span.alpha = aLeft;
#endif
#ifdef INTERP_SPEC
		    span.specRed = srLeft;
		    span.specGreen = sgLeft;
		    span.specBlue = sbLeft;
#endif
#ifdef INTERP_INDEX
		    span.index = iLeft;
#endif
#ifdef INTERP_INT_TEX
		    span.intTex[0] = sLeft;
		    span.intTex[1] = tLeft;
#endif

#if defined(INTERP_ATTRIBS) && !defined(TRIANGLE_DIRECT_ATTRIBS)
		    ATTRIB_LOOP_BEGIN
		    span.attrStart[attr][0] = TRI_ATTRIB_LEFT(a, attr)[0];
		    span.attrStart[attr][1] = TRI_ATTRIB_LEFT(a, attr)[1];
		    span.attrStart[attr][2] = TRI_ATTRIB_LEFT(a, attr)[2];
		    span.attrStart[attr][3] = TRI_ATTRIB_LEFT(a, attr)[3];
		    ATTRIB_LOOP_END
#endif

		    /* This is where we actually generate fragments */
		    /* XXX the test for span.y > 0 _shouldn't_ be needed but
		     * it fixes a problem on 64-bit Opterons (bug 4842).
		     */
		    if (span.end > 0 && span.y >= 0) {
			const GLint len = span.end - 1;
			(void) len;
#ifdef INTERP_RGB
			CLAMP_INTERPOLANT(red, redStep, len);
			CLAMP_INTERPOLANT(green, greenStep, len);
			CLAMP_INTERPOLANT(blue, blueStep, len);
#endif
#ifdef INTERP_ALPHA
			CLAMP_INTERPOLANT(alpha, alphaStep, len);
#endif
#ifdef INTERP_SPEC
			CLAMP_INTERPOLANT(specRed, specRedStep, len);
			CLAMP_INTERPOLANT(specGreen, specGreenStep, len);
			CLAMP_INTERPOLANT(specBlue, specBlueStep, len);
#endif
#ifdef INTERP_INDEX
			CLAMP_INTERPOLANT(index, indexStep, len);
#endif
			{
			    RENDER_SPAN(span);
			}
		    }

		    /*
		     * Advance to the next scan line.  Compute the
		     * new edge coordinates, and adjust the
		     * pixel-center x coordinate so that it stays
		     * on or inside the major edge.
		     */
		    lines--;
		    if (!lines && finishHere)
			goto triangle_done;
		    span.y++;

		    fxLeftEdge += fdxLeftEdge;
		    fxRightEdge += fdxRightEdge;

		    fError += fdError;
		    if (fError >= 0) {
			fError -= INTERP_ONE;

#ifdef PIXEL_ADDRESS
			pRow = (PIXEL_TYPE *)((GLubyte *) pRow + dPRowOuter);
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
			if (zRow)
			    zRow = (DEPTH_TYPE *)((GLubyte *)zRow + dZRowOuter);
#  endif
			zLeft += fdzOuter;
#endif
#ifdef INTERP_W
			wLeft += dwOuter;
#endif
#ifdef INTERP_FOG
			fogLeft += dfogOuter;
#endif
#ifdef INTERP_RGB
			rLeft += fdrOuter;
			gLeft += fdgOuter;
			bLeft += fdbOuter;
#endif
#ifdef INTERP_ALPHA
			aLeft += fdaOuter;
#endif
#ifdef INTERP_SPEC
			srLeft += dsrOuter;
			sgLeft += dsgOuter;
			sbLeft += dsbOuter;
#endif
#ifdef INTERP_INDEX
			iLeft += diOuter;
#endif
#ifdef INTERP_INT_TEX
			sLeft += dsOuter;
			tLeft += dtOuter;
#endif
#ifdef INTERP_ATTRIBS
			ATTRIB_LOOP_BEGIN
			(void) attr;
			TRI_ATTRIB_LEFT(a, attr)[0] += attrOuter[a][0];
			TRI_ATTRIB_LEFT(a, attr)[1] += attrOuter[a][1];
			TRI_ATTRIB_LEFT(a, attr)[2] += attrOuter[a][2];
			TRI_ATTRIB_LEFT(a, attr)[3] += attrOuter[a][3];
			ATTRIB_LOOP_END
#endif
		    } else {
#ifdef PIXEL_ADDRESS
			pRow = (PIXEL_TYPE *)((GLubyte *) pRow + dPRowInner);
#endif
#ifdef INTERP_Z
#  ifdef DEPTH_TYPE
			if (zRow)
			    zRow = (DEPTH_TYPE *)((GLubyte *)zRow + dZRowInner);
#  endif
			zLeft += fdzInner;
#endif
#ifdef INTERP_W
			wLeft += dwInner;
#endif
#ifdef INTERP_FOG
			fogLeft += dfogInner;
#endif
#ifdef INTERP_RGB
			rLeft += fdrInner;
			gLeft += fdgInner;
			bLeft += fdbInner;
#endif
#ifdef INTERP_ALPHA
			aLeft += fdaInner;
#endif
#ifdef INTERP_SPEC
			srLeft += dsrInner;
			sgLeft += dsgInner;
			sbLeft += dsbInner;
#endif
#ifdef INTERP_INDEX
			iLeft += diInner;
#endif
#ifdef INTERP_INT_TEX
			sLeft += dsInner;
			tLeft += dtInner;
#endif
#ifdef INTERP_ATTRIBS
			ATTRIB_LOOP_BEGIN
			(void) attr;
			TRI_ATTRIB_LEFT(a, attr)[0] += attrInner[a][0];
			TRI_ATTRIB_LEFT(a, attr)[1] += attrInner[a][1];
			TRI_ATTRIB_LEFT(a, attr)[2] += attrInner[a][2];
			TRI_ATTRIB_LEFT(a, attr)[3] += attrInner[a][3];
			ATTRIB_LOOP_END
#endif
		    }
		} /*while lines>0*/

	    } /* for subTriangle */

	}
triangle_done:
	;
#ifdef CLEANUP_CODE
	CLEANUP_CODE
#endif
    }
#ifdef TRIANGLE_BATCH
next_triangle:
    ;
    }
#endif
#ifdef TRIANGLE_FRAGMENT_PACKETS
#ifdef TRIANGLE_FRAGMENT_SNAPSHOT
    _swrast_flush_snapshot_packet(ctx, &fragments);
#else
    _swrast_end_fragment_packets(ctx, &fragments);
#endif
#endif
}

#undef TRIANGLE_SINGLE_ROW
#undef TRIANGLE_FRAGMENT_PACKETS
#undef TRIANGLE_FRAGMENT_SNAPSHOT
#undef TRIANGLE_READONLY_PLANES
#undef TRIANGLE_DIRECT_ATTRIBS
#undef TRIANGLE_BATCH
#undef TRIANGLE_COMPACT
#undef TRIANGLE_PREPARED
#undef TRIANGLE_OFFSET
#undef TRI_VERTEX
#undef TRI_WIN
#undef TRI_RAW_XY
#undef TRI_WINDOW_SIZE
#undef TRI_DEPTH
#undef TRI_ATTRIB
#undef TRI_ATTRIB_LEFT
#undef TRI_STRIDE
#undef REJECT_TRIANGLE
#undef SETUP_CODE
#undef CLEANUP_CODE
#undef RENDER_SPAN

#undef PIXEL_TYPE
#undef BYTES_PER_ROW
#undef PIXEL_ADDRESS
#undef DEPTH_TYPE

#undef INTERP_Z
#undef INTERP_W
#undef INTERP_FOG
#undef INTERP_RGB
#undef INTERP_ALPHA
#undef INTERP_SPEC
#undef INTERP_INDEX
#undef INTERP_INT_TEX
#undef INTERP_ATTRIBS
#undef TEX_UNIT_LOOP
#undef VARYING_LOOP

#undef S_SCALE
#undef T_SCALE

#undef FixedToDepth
#undef ColorTemp
#undef GLinterp
#undef InterpToInt
#undef INTERP_ONE

#undef NAME

/*
 * Local Variables:
 * tab-width: 8
 * mode: C
 * indent-tabs-mode: t
 * c-file-style: "stroustrup"
 * End:
 * ex: shiftwidth=4 tabstop=8
 */
