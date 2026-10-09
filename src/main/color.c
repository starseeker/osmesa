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
