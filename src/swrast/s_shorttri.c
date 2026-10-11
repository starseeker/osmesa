/* SPDX-License-Identifier: MIT */
#include "s_shorttri.h"

/* Test the walker's biased integer endpoints before interpolant setup.
 * The major edge carries through both halves; the minor edge restarts at
 * the middle vertex. Unsigned advances preserve fixed edge bits without
 * signed overflow. Surviving triangles keep their original interpolation.
 * Keep one independently compiled copy, outside classic raster code. */
GLboolean
_swrast_short_triangle_coverage(GLfixed major, GLfixed majorStep,
    GLfixed bottom, GLfixed bottomStep, GLint bottomRows,
    GLfixed top, GLfixed topStep, GLint topRows, GLboolean majorLeft)
{
    GLuint longEdge = (GLuint) major - FIXED_EPSILON;
    GLuint shortEdge = (GLuint) bottom - FIXED_EPSILON;
    GLuint shortStep = (GLuint) bottomStep;
    GLint rows = bottomRows;
    GLuint half;
    for (half = 0; half < 2; ++half) {
        for (; rows > 0; --rows) {
            const GLint a = (GLint) longEdge >> FIXED_SHIFT;
            const GLint b = (GLint) shortEdge >> FIXED_SHIFT;
            if (majorLeft ? b > a : a > b) return GL_TRUE;
            longEdge += (GLuint) majorStep;
            shortEdge += shortStep;
        }
        shortEdge = (GLuint) top - FIXED_EPSILON;
        shortStep = (GLuint) topStep;
        rows = topRows;
    }
    return GL_FALSE;
}
