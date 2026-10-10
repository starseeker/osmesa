/* SPDX-License-Identifier: MIT */
#ifndef S_RASTER_FILTER_H
#define S_RASTER_FILTER_H

#include "glheader.h"
#include "macros.h"
#include "mtypes.h"

/* Filter prepared compact triangles into a nonempty framebuffer row band.
 * Their Y words are exact signed fixed-point integers represented as floats.
 * For integer rows L/H, ceil(Y / FIXED_ONE) > L iff Y > L * FIXED_ONE,
 * and ceil(Y / FIXED_ONE) < H iff Y <= (H - 1) * FIXED_ONE. Framebuffer
 * row limits fit exactly, so these two products add no rounding or FP flags.
 * Bind the limits once instead of converting two Y bounds for every triangle.
 * Keep the original coarse candidates and index order; the existing walker
 * still rejects empty triangles and decides exact coverage within the band.
 * The caller supplies complete triangles and disjoint output index storage. */
static INLINE GLuint
sw_filter_raster_band(const GLfloat *vertices, GLuint stride,
    const GLuint *elements, GLuint count, GLint firstRow, GLint endRow,
    GLuint *selected)
{
    const GLfloat bottom = (GLfloat) firstRow * FIXED_ONE;
    const GLfloat last = (GLfloat) (endRow - 1) * FIXED_ONE;
    GLuint i, used = 0;
    for (i = 0; i < count; i += 3) {
        const GLuint a = elements ? elements[i] : i;
        const GLuint b = elements ? elements[i+1] : i+1;
        const GLuint c = elements ? elements[i+2] : i+2;
        const GLfloat y0 = vertices[(size_t) a * stride + 1];
        const GLfloat y1 = vertices[(size_t) b * stride + 1];
        const GLfloat y2 = vertices[(size_t) c * stride + 1];
        const GLfloat lo = MIN2(MIN2(y0,y1),y2);
        const GLfloat hi = MAX2(MAX2(y0,y1),y2);
        if (hi > bottom && lo <= last) {
            selected[used++] = a;
            selected[used++] = b;
            selected[used++] = c;
        }
    }
    return used;
}

#endif
