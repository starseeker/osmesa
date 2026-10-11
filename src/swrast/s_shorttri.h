/* SPDX-License-Identifier: MIT */
#ifndef S_SHORTTRI_H
#define S_SHORTTRI_H

#include "mtypes.h"

/* The prepared fixed-point caller bounds total rows to two through seven
 * and requires 32-bit two's-complement coordinates. No edge is modified. */
extern GLboolean
_swrast_short_triangle_coverage(GLfixed major, GLfixed majorStep,
    GLfixed bottom, GLfixed bottomStep, GLint bottomRows,
    GLfixed top, GLfixed topStep, GLint topRows, GLboolean majorLeft);

#endif
