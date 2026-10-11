/*
 * Mesa 3-D graphics library
 * Version:  6.5.3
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
 *
 * Authors:
 *    Keith Whitwell <keith@tungstengraphics.com>
 */

#include "glheader.h"
#include <stddef.h>
#include "imports.h"
#include "colormac.h"
#include "ss_context.h"
#include "ss_triangle.h"
#include "swrast_setup.h"
#include "swrast/s_context.h"
#include "swrast/s_raster.h"
#include "tnl/tnl.h"
#include "tnl/t_context.h"
#include "tnl/t_pipeline.h"
#include "tnl/t_vertex.h"

/* Need to check lighting state and vertex program state to know
 * if two-sided lighting is in effect.
 */
#define _SWSETUP_NEW_RENDERINDEX (_NEW_POLYGON|_NEW_LIGHT|_NEW_PROGRAM)


#define VARYING_EMIT_STYLE  EMIT_4F


GLboolean
_swsetup_CreateContext(GLcontext *ctx)
{
    SScontext *swsetup = (SScontext *)calloc(1,sizeof(SScontext));
    const char *disabled = getenv("OSMESA_DISABLE_FUSED_PREPARED_EMIT");

    if (!swsetup)
	return GL_FALSE;

    ctx->swsetup_context = swsetup;

    swsetup->NewState = ~0u;
    swsetup->FusedPreparedEmitDisabled = disabled && disabled[0] && disabled[0] != '0';
    _swsetup_trifuncs_init(ctx);

    _tnl_init_vertices(ctx, ctx->Const.MaxArrayLockSize + 12,
		       sizeof(SWvertex));


    return GL_TRUE;
}

void
_swsetup_DestroyContext(GLcontext *ctx)
{
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);

    if (swsetup) {
	free(swsetup);
	ctx->swsetup_context = 0;
    }

    _tnl_free_vertices(ctx);
}

static void
_swsetup_RenderPrimitive(GLcontext *ctx, GLenum mode)
{
    SWSETUP_CONTEXT(ctx)->render_prim = mode;
    _swrast_render_primitive(ctx, mode);
}


/**
 * Helper macros for setup_vertex_format()
 */
#define EMIT_ATTR( ATTR, STYLE, MEMBER )	\
do {						\
   map[e].attrib = (ATTR);			\
   map[e].format = (enum tnl_attr_format)(STYLE);			\
   map[e].offset = offsetof(SWvertex, MEMBER);	\
   e++;						\
} while (0)

/* Keep runtime array indices outside offsetof, whose member offset is
 * constant. The sizeof operand is unevaluated and does not access an object. */
#define EMIT_VARYING( ATTR, STYLE, INDEX ) \
do { \
   EMIT_ATTR(ATTR, STYLE, attrib); \
   map[e - 1].offset += (INDEX) * sizeof(((SWvertex *)0)->attrib[0]); \
} while (0)


/* Compact records are consumed only by the shader batch rasterizer. Decide
 * once before emission, after render_start has prepared input liveness.
 * Clipping and the other primitive/setup callbacks still index SWvertex
 * arrays, so a buffer that can reach any of them keeps the ordinary format.
 */
static GLboolean
setup_compact_vertex_format(GLcontext *ctx, GLboolean prepare)
{
    TNLcontext *tnl = TNL_CONTEXT(ctx);
    const struct vertex_buffer *VB = &tnl->vb;
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);
    const SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct tnl_attr_map map[_TNL_ATTRIB_MAX];
    DECLARE_RENDERINPUTS(inputs);
    GLuint i, count;
    const GLuint extra = prepare && ctx->Polygon.OffsetFill ? 2 : 0;

    if (swsetup->CompactVerticesDisabled || VB->ClipOrMask ||
        !ctx->Shader.CurrentProgram || !ctx->FragmentProgram._Current ||
        ctx->RenderMode != GL_RENDER ||
        tnl->Driver.Render.PrimTabVerts != swsetup->prim_tab_verts ||
        tnl->Driver.Render.PrimTabElts != swsetup->prim_tab_elts)
        return GL_FALSE;
    for (i = 0; i < VB->PrimitiveCount; ++i)
        if (VB->Primitive[i].mode != GL_TRIANGLES)
            return GL_FALSE;

    RENDERINPUTS_ZERO(inputs);
    RENDERINPUTS_SET(inputs, _TNL_ATTRIB_POS);
    map[0].attrib = _TNL_ATTRIB_POS;
    map[0].format = EMIT_4F_VIEWPORT;
    map[0].offset = 0;
    count = swrast->_NumActiveAttribs + 1;
    for (i = 1; i < count; ++i) {
        const GLuint attr = swrast->_ActiveAttribs[i - 1];
        GLuint source;
        if (attr >= FRAG_ATTRIB_VAR0 && attr < FRAG_ATTRIB_MAX)
            source = _TNL_ATTRIB_GENERIC(attr - FRAG_ATTRIB_VAR0);
        else if (attr >= FRAG_ATTRIB_TEX0 && attr < FRAG_ATTRIB_VAR0)
            source = _TNL_ATTRIB_TEX(attr - FRAG_ATTRIB_TEX0);
        else
            return GL_FALSE;
        if (!RENDERINPUTS_TEST(tnl->render_inputs_bitset, source))
            return GL_FALSE;
        RENDERINPUTS_SET(inputs, source);
        map[i].attrib = source;
        map[i].format = EMIT_4F;
        map[i].offset = (i * 4 + extra) * sizeof(GLfloat);
    }
    if (!_swrast_PrepareCompactTriangles(ctx))
        return GL_FALSE;

    /* The active set can change with uniforms, even without NewState or a
     * change to the vertex program's exports. Cache the actual packed map. */
    if (!swsetup->CompactVertices ||
        tnl->clipspace.vertex_size != (count * 4 + extra) * sizeof(GLfloat) ||
        !RENDERINPUTS_EQUAL(inputs, swsetup->last_index_bitset)) {
        _tnl_install_attrs(ctx, map, count, ctx->Viewport._WindowMap.m,
                           (count * 4 + extra) * sizeof(GLfloat));
        RENDERINPUTS_COPY(swsetup->last_index_bitset, inputs);
    }
    swsetup->CompactVertices = GL_TRUE;
    return GL_TRUE;
}


/**
 * Tell the tnl module how to build vertex records for swrast.
 * We'll build the map[] array with that info and pass it to
 * _tnl_install_attrs().
 */
static void
setup_vertex_format(GLcontext *ctx, GLboolean prepare)
{
    TNLcontext *tnl = TNL_CONTEXT(ctx);
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);
    const SWcontext *swrast = SWRAST_CONTEXT(ctx);
    DECLARE_RENDERINPUTS(index_bitset);
    GLuint varying;

    if (setup_compact_vertex_format(ctx, prepare))
        return;

    RENDERINPUTS_COPY(index_bitset, tnl->render_inputs_bitset);
    if (swrast->_FragmentInputsPruned)
        for (varying = 0; varying < MAX_VARYING; ++varying)
            if (!(swrast->_FragmentInputsRead & FRAG_BIT_VAR(varying)))
                RENDERINPUTS_CLEAR(index_bitset, _TNL_ATTRIB_GENERIC(varying));

    if (swsetup->CompactVertices ||
        !RENDERINPUTS_EQUAL(index_bitset, swsetup->last_index_bitset)) {
	struct tnl_attr_map map[_TNL_ATTRIB_MAX];
	int e = 0;
	GLuint i;

	EMIT_ATTR(_TNL_ATTRIB_POS, EMIT_4F_VIEWPORT, win);

	if (RENDERINPUTS_TEST(index_bitset, _TNL_ATTRIB_COLOR0))
	    EMIT_ATTR(_TNL_ATTRIB_COLOR0, EMIT_4CHAN_4F_RGBA, color);

	if (RENDERINPUTS_TEST(index_bitset, _TNL_ATTRIB_COLOR1))
	    EMIT_ATTR(_TNL_ATTRIB_COLOR1, EMIT_4CHAN_4F_RGBA, specular);

	if (RENDERINPUTS_TEST(index_bitset, _TNL_ATTRIB_COLOR_INDEX))
	    EMIT_ATTR(_TNL_ATTRIB_COLOR_INDEX, EMIT_1F, index);

	if (RENDERINPUTS_TEST(index_bitset, _TNL_ATTRIB_FOG)) {
	    const GLint emit = ctx->FragmentProgram._Current ? EMIT_4F : EMIT_1F;
	    EMIT_VARYING(_TNL_ATTRIB_FOG, emit, FRAG_ATTRIB_FOGC);
	}

	if (RENDERINPUTS_TEST_RANGE(index_bitset, _TNL_FIRST_TEX, _TNL_LAST_TEX)) {
	    for (i = 0; i < MAX_TEXTURE_COORD_UNITS; i++) {
		if (RENDERINPUTS_TEST(index_bitset, _TNL_ATTRIB_TEX(i))) {
		    EMIT_VARYING(_TNL_ATTRIB_TEX(i), EMIT_4F,
			         FRAG_ATTRIB_TEX0 + i);
		}
	    }
	}

	/* shader varying vars */
	if (RENDERINPUTS_TEST_RANGE(index_bitset,
				    _TNL_FIRST_GENERIC, _TNL_LAST_GENERIC)) {
	    for (i = 0; i < ctx->Const.MaxVarying; i++) {
		if (RENDERINPUTS_TEST(index_bitset, _TNL_ATTRIB_GENERIC(i))) {
		    EMIT_VARYING(_TNL_ATTRIB_GENERIC(i), VARYING_EMIT_STYLE,
			         FRAG_ATTRIB_VAR0 + i);
		}
	    }
	}

	if (RENDERINPUTS_TEST(index_bitset, _TNL_ATTRIB_POINTSIZE))
	    EMIT_ATTR(_TNL_ATTRIB_POINTSIZE, EMIT_1F, pointSize);

	_tnl_install_attrs(ctx, map, e,
			   ctx->Viewport._WindowMap.m,
			   sizeof(SWvertex));

	RENDERINPUTS_COPY(swsetup->last_index_bitset, index_bitset);
    }
    swsetup->CompactVertices = GL_FALSE;
}


/* The ordinary emitter always recreates unsnapped coordinates, including
 * after an input-layout change or a switch back from a fallback draw. */
static void
build_prepared_vertices(GLcontext *ctx, GLuint start, GLuint end, GLuint newinputs)
{
    TNLcontext *tnl = TNL_CONTEXT(ctx);
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);
    GLfloat *vertices;
    if (!swsetup->FusedPreparedEmitDisabled) {
        if (_tnl_build_prepared_vertices(ctx, start, end, ctx->Polygon.OffsetFill)) {
            swsetup->PreparedVertices = GL_TRUE;
            ++swsetup->FusedPreparedEmitBatches;
            return;
        }
    } else {
        _tnl_build_vertices(ctx, start, end, newinputs);
    }
    vertices = (GLfloat *)(tnl->clipspace.vertex_buf +
                           start * tnl->clipspace.vertex_size);
    SWSETUP_CONTEXT(ctx)->PreparedVertices =
        _swrast_PrepareCompactCoordinates(ctx, vertices, end - start);
}

/* Amortize the preparation pass only when indices reuse emitted vertices.
 * Count references without overflow, once per buffer rather than triangle. */
static GLboolean
prepare_reused_vertices(const struct vertex_buffer *VB)
{
    GLuint i, needed;
    if (!VB->Elts || !VB->Count || VB->Count > ~0u / 2)
        return GL_FALSE;
    needed = 2 * VB->Count;
    for (i = 0; i < VB->PrimitiveCount; ++i) {
        if (VB->Primitive[i].count >= needed)
            return GL_TRUE;
        needed -= VB->Primitive[i].count;
    }
    return GL_FALSE;
}

/**
 * Prepare to render a vertex buffer.
 * Called via tnl->Driver.Render.Start.
 */
static void
_swsetup_RenderStart(GLcontext *ctx)
{
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);
    TNLcontext *tnl = TNL_CONTEXT(ctx);
    struct vertex_buffer *VB = &tnl->vb;
    GLboolean prepare;

    if (swsetup->NewState & _SWSETUP_NEW_RENDERINDEX) {
	_swsetup_choose_trifuncs(ctx);
    }

    swsetup->NewState = 0;

    /* This will change if drawing unfilled tris */
    _swrast_SetFacing(ctx, 0);

    _swrast_render_start(ctx);

    /* Important */
    VB->AttribPtr[VERT_ATTRIB_POS] = VB->NdcPtr;

    /* Offset preparation needs reserved raw X/Y words. Decide before
     * installing the layout, including the same portability guard used by
     * the preparation pass. A disabled or unreused draw keeps four words. */
    prepare = ctx->Shader.CurrentProgram && !swsetup->PreparedVerticesDisabled &&
        prepare_reused_vertices(VB) && _swrast_CanPrepareCompactCoordinates();
    setup_vertex_format(ctx, prepare);
    swsetup->PreparedVertices = GL_FALSE;
    tnl->Driver.Render.BuildVertices = _tnl_build_vertices;
    if (swsetup->CompactVertices && prepare)
        tnl->Driver.Render.BuildVertices = build_prepared_vertices;

    /* Only the proven compact adapter can consume this exact-size buffer.
     * Keep the reusable SWvertex allocation for every fallback and restore
     * it at render finish. All groups emit before any group is submitted. */
    ASSERT(!swsetup->SavedVertexBuffer);
    if (swsetup->CompactVertices && prepare && !tnl->Driver.Render.Multipass &&
        SWRAST_CONTEXT(ctx)->RasterQueueEnabled) {
        GLfloat *vertices = _swrast_alloc_raster_vertices(ctx, VB->Count,
                                                        tnl->clipspace.vertex_size);
        if (vertices) {
            swsetup->SavedVertexBuffer = tnl->clipspace.vertex_buf;
            tnl->clipspace.vertex_buf = (GLubyte *) vertices;
        }
    }
}


/*
 * We patch this function into tnl->Driver.Render.Finish.
 * It's called when we finish rendering a vertex buffer.
 */
static void
_swsetup_RenderFinish(GLcontext *ctx)
{
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);
    _swrast_render_finish(ctx);
    if (swsetup->SavedVertexBuffer) {
        TNL_CONTEXT(ctx)->clipspace.vertex_buf = swsetup->SavedVertexBuffer;
        swsetup->SavedVertexBuffer = NULL;
        _swrast_release_raster_vertices(ctx);
    }
}

void
_swsetup_InvalidateState(GLcontext *ctx, GLuint new_state)
{
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);
    swsetup->NewState |= new_state;
    _tnl_invalidate_vertex_state(ctx, new_state);
}


void
_swsetup_Wakeup(GLcontext *ctx)
{
    TNLcontext *tnl = TNL_CONTEXT(ctx);
    SScontext *swsetup = SWSETUP_CONTEXT(ctx);

    tnl->Driver.Render.Start = _swsetup_RenderStart;
    tnl->Driver.Render.Finish = _swsetup_RenderFinish;
    tnl->Driver.Render.PrimitiveNotify = _swsetup_RenderPrimitive;
    tnl->Driver.Render.Interp = _tnl_interp;
    tnl->Driver.Render.CopyPV = _tnl_copy_pv;
    tnl->Driver.Render.ClippedPolygon = _tnl_RenderClippedPolygon; /* new */
    tnl->Driver.Render.ClippedLine = _tnl_RenderClippedLine; /* new */
    /* points */
    /* line */
    /* triangle */
    /* quad */
    tnl->Driver.Render.PrimTabVerts = _tnl_render_tab_verts;
    tnl->Driver.Render.PrimTabElts = _tnl_render_tab_elts;
    tnl->Driver.Render.ResetLineStipple = _swrast_ResetLineStipple;
    tnl->Driver.Render.BuildVertices = _tnl_build_vertices;
    tnl->Driver.Render.Multipass = 0;

    _tnl_invalidate_vertices(ctx, ~0u);
    _tnl_need_projected_coords(ctx, GL_TRUE);
    _swsetup_InvalidateState(ctx, ~0u);

    swsetup->verts = (SWvertex *)tnl->clipspace.vertex_buf;
    RENDERINPUTS_ZERO(swsetup->last_index_bitset);
}


/**
 * Populate a swrast SWvertex from an attrib-style vertex.
 */
void
_swsetup_Translate(GLcontext *ctx, const void *vertex, SWvertex *dest)
{
    const GLfloat *m = ctx->Viewport._WindowMap.m;
    GLfloat tmp[4];
    GLuint i;

    _tnl_get_attr(ctx, vertex, _TNL_ATTRIB_POS, tmp);

    dest->win[0] = m[0]  * tmp[0] + m[12];
    dest->win[1] = m[5]  * tmp[1] + m[13];
    dest->win[2] = m[10] * tmp[2] + m[14];
    dest->win[3] =         tmp[3];

    /** XXX try to limit these loops someday */
    for (i = 0 ; i < ctx->Const.MaxTextureCoordUnits ; i++)
	_tnl_get_attr(ctx, vertex, _TNL_ATTRIB_TEX0+i,
		      dest->attrib[FRAG_ATTRIB_TEX0 + i]);

    for (i = 0 ; i < ctx->Const.MaxVarying ; i++)
	_tnl_get_attr(ctx, vertex, _TNL_ATTRIB_GENERIC0+i,
		      dest->attrib[FRAG_ATTRIB_VAR0 + i]);

    _tnl_get_attr(ctx, vertex, _TNL_ATTRIB_COLOR0, tmp);
    UNCLAMPED_FLOAT_TO_RGBA_CHAN(dest->color, tmp);

    _tnl_get_attr(ctx, vertex, _TNL_ATTRIB_COLOR1, tmp);
    UNCLAMPED_FLOAT_TO_RGBA_CHAN(dest->specular, tmp);

    _tnl_get_attr(ctx, vertex, _TNL_ATTRIB_FOG, tmp);
    dest->attrib[FRAG_ATTRIB_FOGC][0] = tmp[0];

    _tnl_get_attr(ctx, vertex, _TNL_ATTRIB_COLOR_INDEX, tmp);
    dest->index = tmp[0];

    /* XXX See _tnl_get_attr about pointsize ... */
    _tnl_get_attr(ctx, vertex, _TNL_ATTRIB_POINTSIZE, tmp);
    dest->pointSize = tmp[0];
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
