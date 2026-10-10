/*
 * Mesa 3-D graphics library
 * Version:  6.5.3
 *
 * Copyright (C) 1999-2006  Brian Paul   All Rights Reserved.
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


#ifndef S_FRAGPROG_H
#define S_FRAGPROG_H


#include "s_context.h"
#include "s_span.h"

/* At most one raw row is retained, and only within its source triangle.
 * Its arrays are shared scratch; no interpolated array data is retained. */
struct sw_fragment_rows {
    SWspan pending;
    struct gl_program_fast *program;
    GLbitfield inputs;
    GLuint attributeCount;
    GLubyte attributes[FRAG_ATTRIB_MAX];
};

/* A triangle batch owns this queue. Inputs live in the prepared kernel's
 * scratch, while only tested pixel coordinates survive span-array reuse. */
struct sw_fragment_packet {
    struct gl_program_fast *program;
    GLuint count;
    GLint x[4], y[4];
};

extern void
_swrast_begin_fragment_packets(GLcontext *ctx, struct sw_fragment_packet *packet);

extern void
_swrast_add_fragment_packet_span(GLcontext *ctx, struct sw_fragment_packet *packet,
                                 SWspan *span);

extern void
_swrast_end_fragment_packets(GLcontext *ctx, struct sw_fragment_packet *packet);

/* Call after validating state parameters, before preparing vertices. */
extern GLboolean
_swrast_fragment_program_inputs(GLcontext *ctx, GLbitfield *inputs);

extern GLboolean
_swrast_fragment_tiles_supported(GLcontext *ctx);

extern GLboolean
_swrast_shade_kernel_span(GLcontext *ctx, SWspan *span);

/* True when primary byte colors can remain in their existing storage.
 * The caller must still interpolate them and apply framebuffer operations. */
extern GLboolean
_swrast_fragment_color_passthrough(GLcontext *ctx, const SWspan *span);

/* Complete immutable output proof for choosing color-only raster setup.
 * The current fragment program must exist; adapter state is refreshed. */
extern GLboolean
_swrast_fragment_copies_primary_color(GLcontext *ctx);

/* Draw-state part of byte passthrough eligibility. A current fragment
 * program is required; channel type and coverage remain span checks. */
extern GLboolean
_swrast_prepare_color_passthrough(GLcontext *ctx);

extern void
_swrast_begin_fragment_tiles(GLcontext *ctx, struct sw_fragment_rows *rows);

extern void
_swrast_add_fragment_tile_row(GLcontext *ctx, struct sw_fragment_rows *rows,
                            SWspan *span);

extern void
_swrast_end_fragment_tiles(GLcontext *ctx, struct sw_fragment_rows *rows);


extern void
_swrast_exec_fragment_program(GLcontext *ctx, SWspan *span);


#endif /* S_FRAGPROG_H */


/*
 * Local Variables:
 * tab-width: 8
 * mode: C
 * indent-tabs-mode: t
 * c-file-style: "stroustrup"
 * End:
 * ex: shiftwidth=4 tabstop=8
 */
