/*
 * Mesa 3-D graphics library
 * Version:  7.0.2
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
#include "api_validate.h"
#include "context.h"
#include "imports.h"
#include "mtypes.h"
#include "state.h"


/* Validate the complete index range before mapping or reading it.  The
 * count and offset are untrusted API values: neither count * width nor
 * offset + bytes may be evaluated before proving that it fits.
 */
static GLboolean
index_buffer_range_good(GLcontext *ctx, GLsizei count, GLenum type,
                        const GLvoid *indices, const char *caller)
{
    const struct gl_buffer_object *obj = ctx->Array.ElementArrayBufferObj;
    const uintptr_t offset = (uintptr_t) indices;
    const GLuint width = type == GL_UNSIGNED_INT ? sizeof(GLuint) :
                         type == GL_UNSIGNED_SHORT ? sizeof(GLushort) : 1;

    if (!obj->Name)
        return indices != NULL;
    if (obj->Pointer) {
        _mesa_error(ctx, GL_INVALID_OPERATION, "%s(mapped index buffer)", caller);
        return GL_FALSE;
    }
    if (offset > (uintptr_t) obj->Size ||
        (uintptr_t) count > ((uintptr_t) obj->Size - offset) / width) {
        _mesa_warning(ctx, "%s index out of buffer bounds", caller);
        return GL_FALSE;
    }
    return GL_TRUE;
}


/**
 * Find the max index in the given element/index buffer
 */
static GLuint
max_buffer_index(GLcontext *ctx, GLuint count, GLenum type,
		 const void *indices,
		 struct gl_buffer_object *elementBuf)
{
    const GLubyte *map = NULL;
    GLuint max = 0;
    GLuint i;

    if (elementBuf->Name) {
	/* elements are in a user-defined buffer object.  need to map it */
	map = (const GLubyte *)ctx->Driver.MapBuffer(ctx,
				    GL_ELEMENT_ARRAY_BUFFER_ARB,
				    GL_READ_ONLY,
				    elementBuf);
        if (!map)
            return UINT_MAX;
	/* Actual address is the sum of pointers */
	indices = (const GLvoid *) ADD_POINTERS(map, (const GLubyte *) indices);
    }

    if (type == GL_UNSIGNED_INT) {
	for (i = 0; i < count; i++)
	    if (((GLuint *) indices)[i] > max)
		max = ((GLuint *) indices)[i];
    } else if (type == GL_UNSIGNED_SHORT) {
	for (i = 0; i < count; i++)
	    if (((GLushort *) indices)[i] > max)
		max = ((GLushort *) indices)[i];
    } else {
	ASSERT(type == GL_UNSIGNED_BYTE);
	for (i = 0; i < count; i++)
	    if (((GLubyte *) indices)[i] > max)
		max = ((GLubyte *) indices)[i];
    }

    if (map) {
	ctx->Driver.UnmapBuffer(ctx,
				GL_ELEMENT_ARRAY_BUFFER_ARB,
				ctx->Array.ElementArrayBufferObj);
    }

    return max;
}


GLboolean
_mesa_validate_DrawElements(GLcontext *ctx,
			    GLenum mode, GLsizei count, GLenum type,
			    const GLvoid *indices)
{
    ASSERT_OUTSIDE_BEGIN_END_WITH_RETVAL(ctx,  GL_FALSE);

    if (count <= 0) {
	if (count < 0)
	    _mesa_error(ctx, GL_INVALID_VALUE, "glDrawElements(count)");
	return GL_FALSE;
    }

    if (mode > GL_POLYGON) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glDrawElements(mode)");
	return GL_FALSE;
    }

    if (type != GL_UNSIGNED_INT &&
	type != GL_UNSIGNED_BYTE &&
	type != GL_UNSIGNED_SHORT) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glDrawElements(type)");
	return GL_FALSE;
    }

    if (ctx->NewState)
	_mesa_update_state(ctx);

    /* Always need vertex positions.  Accept either the legacy vertex array
     * (Vertex.Enabled) or generic attribute 0 when a vertex program is
     * active.  Use _Current rather than _Enabled: _Enabled is only set by
     * glEnable(GL_VERTEX_PROGRAM_ARB), whereas _Current is non-NULL for both
     * ARB/NV assembly vertex programs and GLSL programs activated via
     * glUseProgramObjectARB / glUseProgram.  The old test against _Enabled
     * silently rejected every GLSL + VBO draw call. */
    if (!ctx->Array.ArrayObj->Vertex.Enabled
	&& !(ctx->VertexProgram._Current
	     && ctx->Array.ArrayObj->VertexAttrib[0].Enabled))
	return GL_FALSE;

    if (!index_buffer_range_good(ctx, count, type, indices, "glDrawElements"))
        return GL_FALSE;

    if (ctx->Const.CheckArrayBounds) {
	/* find max array index */
	GLuint max = max_buffer_index(ctx, count, type, indices,
				      ctx->Array.ElementArrayBufferObj);
	if (max >= ctx->Array._MaxElement) {
	    /* the max element is out of bounds of one or more enabled arrays */
	    return GL_FALSE;
	}
    }

    return GL_TRUE;
}


GLboolean
_mesa_validate_DrawRangeElements(GLcontext *ctx, GLenum mode,
				 GLuint start, GLuint end,
				 GLsizei count, GLenum type,
				 const GLvoid *indices)
{
    ASSERT_OUTSIDE_BEGIN_END_WITH_RETVAL(ctx, GL_FALSE);

    if (count <= 0) {
	if (count < 0)
	    _mesa_error(ctx, GL_INVALID_VALUE, "glDrawRangeElements(count)");
	return GL_FALSE;
    }

    if (mode > GL_POLYGON) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glDrawRangeElements(mode)");
	return GL_FALSE;
    }

    if (end < start) {
	_mesa_error(ctx, GL_INVALID_VALUE, "glDrawRangeElements(end<start)");
	return GL_FALSE;
    }

    if (type != GL_UNSIGNED_INT &&
	type != GL_UNSIGNED_BYTE &&
	type != GL_UNSIGNED_SHORT) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glDrawRangeElements(type)");
	return GL_FALSE;
    }

    if (ctx->NewState)
	_mesa_update_state(ctx);

    /* Always need vertex positions.  See comment in _mesa_validate_DrawElements
     * for why _Current is tested rather than _Enabled. */
    if (!ctx->Array.ArrayObj->Vertex.Enabled
	&& !(ctx->VertexProgram._Current
	     && ctx->Array.ArrayObj->VertexAttrib[0].Enabled))
	return GL_FALSE;

    if (!index_buffer_range_good(ctx, count, type, indices, "glDrawRangeElements"))
        return GL_FALSE;

    if (ctx->Const.CheckArrayBounds) {
	GLuint max = max_buffer_index(ctx, count, type, indices,
				      ctx->Array.ElementArrayBufferObj);
	if (max >= ctx->Array._MaxElement) {
	    /* the max element is out of bounds of one or more enabled arrays */
	    return GL_FALSE;
	}
    }

    return GL_TRUE;
}


/**
 * Called from the tnl module to error check the function parameters and
 * verify that we really can draw something.
 */
GLboolean
_mesa_validate_DrawArrays(GLcontext *ctx,
			  GLenum mode, GLint start, GLsizei count)
{
    ASSERT_OUTSIDE_BEGIN_END_WITH_RETVAL(ctx, GL_FALSE);

    if (count <= 0) {
	if (count < 0)
	    _mesa_error(ctx, GL_INVALID_VALUE, "glDrawArrays(count)");
	return GL_FALSE;
    }

    if (start < 0) {
        _mesa_error(ctx, GL_INVALID_VALUE, "glDrawArrays(start < 0)");
        return GL_FALSE;
    }

    if (mode > GL_POLYGON) {
	_mesa_error(ctx, GL_INVALID_ENUM, "glDrawArrays(mode)");
	return GL_FALSE;
    }

    if (ctx->NewState)
	_mesa_update_state(ctx);

    /* Always need vertex positions */
    if (!ctx->Array.ArrayObj->Vertex.Enabled
	&& !ctx->Array.ArrayObj->VertexAttrib[0].Enabled)
	return GL_FALSE;

    if (ctx->Const.CheckArrayBounds) {
	if ((GLuint) start > ctx->Array._MaxElement ||
            (GLuint) count > ctx->Array._MaxElement - (GLuint) start)
	    return GL_FALSE;
    }

    return GL_TRUE;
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
