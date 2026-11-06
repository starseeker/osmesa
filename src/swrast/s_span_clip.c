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
 */

#include "glheader.h"
#include "s_span.h"

static void
shift_attribute(SWspan *span, GLuint attr, GLuint left)
{
    memmove(span->array->attribs[attr], span->array->attribs[attr] + left,
            span->end * sizeof(span->array->attribs[attr][0]));
}

static void
advance_attribute(SWspan *span, GLuint attr, GLuint components, GLuint left)
{
    GLuint c;
    for (c = 0; c < components; c++)
        span->attrStart[attr][c] += left * span->attrStepX[attr][c];
}

/* Fixed interpolants include unsigned depth values in signed storage.
 * Preserve their modular representation without signed overflow. */
#define ADVANCE_FIXED(member) \
    span->member = (GLfixed) ((GLuint) span->member + \
                              left * (GLuint) span->member##Step)
#if CHAN_TYPE == GL_FLOAT
#define ADVANCE_COLOR(member) \
    span->member += left * span->member##Step
#else
#define ADVANCE_COLOR(member) ADVANCE_FIXED(member)
#endif

static void
clip_left(const GLcontext *ctx, SWspan *span, GLuint left)
{
    GLuint unit;
    if (span->interpMask & SPAN_Z) ADVANCE_FIXED(z);
    if (!(span->interpMask & SPAN_FLAT)) {
        if (span->interpMask & SPAN_RGBA) {
            ADVANCE_COLOR(red); ADVANCE_COLOR(green);
            ADVANCE_COLOR(blue); ADVANCE_COLOR(alpha);
        }
        if (span->interpMask & SPAN_SPEC) {
            ADVANCE_COLOR(specRed); ADVANCE_COLOR(specGreen);
            ADVANCE_COLOR(specBlue);
        }
        if (span->interpMask & SPAN_INDEX) ADVANCE_FIXED(index);
    }
    if (span->interpMask & SPAN_INT_TEXTURE) {
        for (unit = 0; unit < 2; unit++)
            span->intTex[unit] = (GLfixed) ((GLuint) span->intTex[unit] +
                                 left * (GLuint) span->intTexStep[unit]);
    }
    if (span->interpMask & SPAN_W)
        span->attrStart[FRAG_ATTRIB_WPOS][3] +=
            left * span->attrStepX[FRAG_ATTRIB_WPOS][3];
    if (span->interpMask & SPAN_FOG)
        advance_attribute(span, FRAG_ATTRIB_FOGC, 1, left);

#define SHIFT(member) memmove(span->array->member, span->array->member + left, \
                              span->end * sizeof(span->array->member[0]))
    SHIFT(mask);
    if (span->arrayMask & SPAN_Z) SHIFT(z);
    if (span->arrayMask & SPAN_INDEX) SHIFT(index);
    if (span->arrayMask & SPAN_COVERAGE) SHIFT(coverage);
    if (span->arrayMask & SPAN_W) shift_attribute(span, FRAG_ATTRIB_WPOS, left);
    if (span->arrayMask & SPAN_FOG) shift_attribute(span, FRAG_ATTRIB_FOGC, left);
    if (span->arrayMask & SPAN_RGBA) {
        if (span->array->ChanType == GL_FLOAT)
            shift_attribute(span, FRAG_ATTRIB_COL0, left);
        else if (span->array->ChanType == GL_UNSIGNED_BYTE) { SHIFT(color.sz1.rgba); }
        else { SHIFT(color.sz2.rgba); }
    }
    if (span->arrayMask & SPAN_SPEC) {
        if (span->array->ChanType == GL_FLOAT)
            shift_attribute(span, FRAG_ATTRIB_COL1, left);
        else if (span->array->ChanType == GL_UNSIGNED_BYTE) { SHIFT(color.sz1.spec); }
        else { SHIFT(color.sz2.spec); }
    }
    for (unit = 0; unit < MAX_TEXTURE_COORD_UNITS; unit++) {
        if (ctx->Texture._EnabledCoordUnits & (1u << unit)) {
            GLuint attr = FRAG_ATTRIB_TEX0 + unit;
            if (span->interpMask & SPAN_TEXTURE)
                advance_attribute(span, attr, 4, left);
            if (span->arrayMask & SPAN_TEXTURE)
                shift_attribute(span, attr, left);
            if (span->arrayMask & SPAN_LAMBDA) { SHIFT(lambda[unit]); }
        }
    }
    if (ctx->FragmentProgram._Current) {
        GLuint var;
        GLbitfield inputs = ctx->FragmentProgram._Current->Base.InputsRead;
        for (var = 0; var < MAX_VARYING; var++) {
            if (inputs & FRAG_BIT_VAR(var)) {
                GLuint attr = FRAG_ATTRIB_VAR0 + var;
                if (span->interpMask & SPAN_VARYING)
                    advance_attribute(span, attr, 4, left);
                if (span->arrayMask & SPAN_VARYING)
                    shift_attribute(span, attr, left);
            }
        }
    }
#undef SHIFT
}

GLboolean
_swrast_clip_span(const GLcontext *ctx, SWspan *span)
{
    const GLframebuffer *fb = ctx->DrawBuffer;
    if (span->end > MAX_WIDTH)
        return GL_FALSE;
    if (span->arrayMask & SPAN_XY) {
        GLuint i;
        for (i = 0; i < span->end; i++) {
            GLboolean inside = span->array->x[i] >= fb->_Xmin &&
                span->array->x[i] < fb->_Xmax &&
                span->array->y[i] >= fb->_Ymin &&
                span->array->y[i] < fb->_Ymax;
            if (span->arrayMask & SPAN_MASK) span->array->mask[i] &= inside;
            else span->array->mask[i] = inside;
        }
        span->writeAll = GL_FALSE;
    } else {
        int64_t right = (int64_t) span->x + span->end;
        if (span->y < fb->_Ymin || span->y >= fb->_Ymax ||
            right <= fb->_Xmin || span->x >= fb->_Xmax) {
            span->end = 0;
            return GL_FALSE;
        }
        if (right > fb->_Xmax)
            span->end = (GLuint) ((int64_t) fb->_Xmax - span->x);
        if (span->x < fb->_Xmin) {
            GLuint left = (GLuint) ((int64_t) fb->_Xmin - span->x);
            span->end -= left;
            span->x = fb->_Xmin;
            clip_left(ctx, span, left);
        }
    }
    return GL_TRUE;
}
