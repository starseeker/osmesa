/*
 * Mesa 3-D graphics library
 * Version:  7.0.3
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
#include "context.h"
#include "prog_instruction.h"

#include "s_fragprog.h"
#include "s_span.h"
#include "s_texfilter.h"
#include <fenv.h>
#include <float.h>
#if defined(__SSE__) || defined(_M_X64) || \
    (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define SWRAST_SSE_ROUNDING 1
#else
#define SWRAST_SSE_ROUNDING 0
#endif


static INLINE GLboolean
texture_needs_lod(const SWcontext *swrast, const struct gl_texture_object *texObj)
{
    /* The sampler chooser selects a base-level sampler when minification
     * and magnification use the same filter. Those samplers ignore LOD,
     * including bias and clamp, so derivative work cannot affect a color.
     * Read current texture state: sampler bindings and filters can change
     * while the shader kernel remains cached. */
    return swrast->FragProgTextureLodForced || !texObj ||
           texObj->MinFilter != texObj->MagFilter;
}


/**
 * Fetch a texel.
 */
static void
fetch_texel(GLcontext *ctx, const GLfloat texcoord[4], GLfloat lambda,
	    GLuint unit, GLfloat color[4])
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_texture_object *texObj = ctx->Texture.Unit[unit]._Current;

    if (texObj && texture_needs_lod(swrast, texObj))
	lambda = CLAMP(lambda, texObj->MinLod, texObj->MaxLod);

    if (texObj && texObj->Image[0][texObj->BaseLevel] &&
	texObj->Image[0][texObj->BaseLevel]->TexFormat->DataType == GL_FLOAT &&
	swrast->TextureSampleF[unit]) {
	/* Use float-valued sampler to preserve HDR precision */
	swrast->TextureSampleF[unit](ctx, texObj, 1,
				     (const GLfloat(*)[4]) texcoord,
				     &lambda, (GLfloat(*)[4]) color);
    } else {
	GLchan rgba[4];
	swrast->TextureSample[unit](ctx, texObj, 1,
				    (const GLfloat(*)[4]) texcoord,
				    &lambda, &rgba);
	color[0] = CHAN_TO_FLOAT(rgba[0]);
	color[1] = CHAN_TO_FLOAT(rgba[1]);
	color[2] = CHAN_TO_FLOAT(rgba[2]);
	color[3] = CHAN_TO_FLOAT(rgba[3]);
    }
}


/**
 * Fetch a texel with the given partial derivatives to compute a level
 * of detail in the mipmap.
 */
static void
fetch_texel_deriv(GLcontext *ctx, const GLfloat texcoord[4],
		  const GLfloat texdx[4], const GLfloat texdy[4],
		  GLfloat lodBias, GLuint unit, GLfloat color[4])
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_texture_object *texObj = ctx->Texture.Unit[unit]._Current;
    GLfloat lambda = 0.0F;

    if (texObj && texture_needs_lod(swrast, texObj)) {
	const struct gl_texture_image *texImg = texObj->Image[0][texObj->BaseLevel];
	const GLfloat texW = (GLfloat) texImg->WidthScale;
	const GLfloat texH = (GLfloat) texImg->HeightScale;

	lambda = _swrast_compute_lambda(texdx[0], texdy[0], /* ds/dx, ds/dy */
					texdx[1], texdy[1], /* dt/dx, dt/dy */
					texdx[3], texdy[2], /* dq/dx, dq/dy */
					texW, texH,
					texcoord[0], texcoord[1], texcoord[3],
					1.0F / texcoord[3]) + lodBias;

	lambda = CLAMP(lambda, texObj->MinLod, texObj->MaxLod);
    }

    if (texObj && texObj->Image[0][texObj->BaseLevel] &&
	texObj->Image[0][texObj->BaseLevel]->TexFormat->DataType == GL_FLOAT &&
	swrast->TextureSampleF[unit]) {
	swrast->TextureSampleF[unit](ctx, texObj, 1,
				     (const GLfloat(*)[4]) texcoord,
				     &lambda, (GLfloat(*)[4]) color);
    } else {
	GLchan rgba[4];
	swrast->TextureSample[unit](ctx, texObj, 1, (const GLfloat(*)[4]) texcoord,
				    &lambda, &rgba);
	color[0] = CHAN_TO_FLOAT(rgba[0]);
	color[1] = CHAN_TO_FLOAT(rgba[1]);
	color[2] = CHAN_TO_FLOAT(rgba[2]);
	color[3] = CHAN_TO_FLOAT(rgba[3]);
    }
}


#define TEXTURE_BATCH_FUNCTION fetch_texels
#define TEXTURE_BATCH_CAPACITY 4
#define TEXTURE_BATCH_MINIMUM 2
#include "s_fragprog_texels.h"

#define TEXTURE_BATCH_FUNCTION fetch_texture_span
#define TEXTURE_BATCH_CAPACITY MAX_PROGRAM_TEXTURE_BATCH
#define TEXTURE_BATCH_MINIMUM 1
#include "s_fragprog_texels.h"


/**
 * Initialize the virtual fragment program machine state prior to running
 * fragment program on a fragment.  This involves initializing the input
 * registers, condition codes, etc.
 * \param machine  the virtual machine state to init
 * \param program  the fragment program we're about to run
 * \param span  the span of pixels we'll operate on
 * \param col  which element (column) of the span we'll operate on
 */
static void
init_machine(GLcontext *ctx, struct gl_program_machine *machine,
	     const struct gl_fragment_program *program,
	     const SWspan *span, GLuint col)
{
    if (program->Base.Target == GL_FRAGMENT_PROGRAM_NV) {
	/* Clear temporary registers (undefined for ARB_f_p) */
	_mesa_bzero(machine->Temporaries,
		    MAX_PROGRAM_TEMPS * 4 * sizeof(GLfloat));
    }

    /* Setup pointer to input attributes */
    machine->Attribs = span->array->attribs;

    machine->DerivX = (GLfloat(*)[4]) span->attrStepX;
    machine->DerivY = (GLfloat(*)[4]) span->attrStepY;
    machine->NumDeriv = FRAG_ATTRIB_MAX;

    if (ctx->Shader.CurrentProgram) {
	/* Store front/back facing value in register FOGC.Y */
	machine->Attribs[FRAG_ATTRIB_FOGC][col][1] = 1.0 - span->facing;
    }

    machine->CurElement = col;

    /* init condition codes */
    machine->CondCodes[0] = COND_EQ;
    machine->CondCodes[1] = COND_EQ;
    machine->CondCodes[2] = COND_EQ;
    machine->CondCodes[3] = COND_EQ;

    /* init call stack */
    machine->StackDepth = 0;
}


/* The scalar and spatial-quad adapters share the same output contract.
 * Helper lanes are never passed here, so depth, MRT and blending continue
 * to observe only the rasterizer's covered fragments. */
static void
store_fragment_output(GLcontext *ctx, SWspan *span,
                      GLbitfield outputsWritten, GLuint column,
                      const GLfloat outputs[][4])
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    if (outputsWritten & (1u << FRAG_RESULT_COLR)) {
        COPY_4V(span->array->attribs[FRAG_ATTRIB_COL0][column],
                outputs[FRAG_RESULT_COLR]);
    } else {
        GLuint output;
        for (output = 0; output < swrast->_NumColorOutputs; ++output)
            if (outputsWritten & (1u << (FRAG_RESULT_DATA0 + output)))
                COPY_4V(span->array->attribs[FRAG_ATTRIB_COL0 + output][column],
                        outputs[FRAG_RESULT_DATA0 + output]);
    }
    if (outputsWritten & (1u << FRAG_RESULT_DEPR)) {
        const GLfloat depth = outputs[FRAG_RESULT_DEPR][2];
        if (depth <= 0.0f) span->array->z[column] = 0;
        else if (depth >= 1.0f)
            span->array->z[column] = ctx->DrawBuffer->_DepthMax;
        else span->array->z[column] = IROUND(depth * ctx->DrawBuffer->_DepthMaxF);
    }
}

/** Execute and commit one fragment through the complete scalar path. */
static void
run_scalar_fragment(GLcontext *ctx, SWspan *span,
                    const struct gl_fragment_program *program,
                    struct gl_program_fast *fast,
                    struct gl_program_machine *machine,
                    GLbitfield outputsWritten, GLuint column)
{
    init_machine(ctx, machine, program, span, column);
    if (fast ? _mesa_execute_fast_program(fast) :
        _mesa_execute_program(ctx, &program->Base, machine)) {
        store_fragment_output(ctx, span, outputsWritten, column,
                              (const GLfloat (*)[4]) machine->Outputs);
    } else {
        span->array->mask[column] = GL_FALSE;
        span->writeAll = GL_FALSE;
    }
}

/* Complete a spatial quad from one of its covered samples. The caller
 * supplies every covered lane first, preserving each row's interpolation
 * rounding. Only missing lanes are extrapolated from this primitive. */
static void
quad_helper_inputs(GLcontext *ctx, const SWspan *span, GLbitfield attributes,
                   GLuint anchor, GLuint coverage,
                   GLfloat inputs[FRAG_ATTRIB_MAX][4][4])
{
    const GLfloat q = inputs[FRAG_ATTRIB_WPOS][anchor][3];
    const GLfloat depthScale = 1.0f / ctx->DrawBuffer->_DepthMaxF;
    GLuint lane, attr, c;
    for (lane = 0; lane < 4; ++lane) {
        const GLfloat dx = (GLint) (lane & 1) - (GLint) (anchor & 1);
        const GLfloat dy = (GLint) (lane >> 1) - (GLint) (anchor >> 1);
        const GLfloat laneQ = q + dx * span->attrStepX[FRAG_ATTRIB_WPOS][3] +
                                  dy * span->attrStepY[FRAG_ATTRIB_WPOS][3];
        if (coverage & (1u << lane)) continue;
        for (attr = 0; attr < FRAG_ATTRIB_MAX; ++attr) {
            const GLfloat *base = inputs[attr][anchor];
            if (!(attributes & (1u << attr))) continue;
            for (c = 0; c < 4; ++c) {
                GLfloat value;
                if (attr == FRAG_ATTRIB_WPOS) {
                    if (c == 0) value = base[c] + dx;
                    else if (c == 1) value = base[c] + dy;
                    else if (c == 3) value = laneQ;
                    else value = base[c] + depthScale *
                        (dx * span->attrStepX[attr][c] +
                         dy * span->attrStepY[attr][c]);
                } else if (attr == FRAG_ATTRIB_FOGC && c != 0) {
                    value = c == 1 ? 1.0f - span->facing : 0.0f;
                } else if (attr == FRAG_ATTRIB_COL1 && c == 3) {
                    value = base[c];
                } else {
                    const GLfloat delta = dx * span->attrStepX[attr][c] +
                                          dy * span->attrStepY[attr][c];
                    if (attr == FRAG_ATTRIB_COL0 || attr == FRAG_ATTRIB_COL1)
                        value = base[c] + delta * (1.0f / CHAN_MAXF);
                    else value = (base[c] * q + delta) / laneQ;
                }
                inputs[attr][lane][c] = value;
            }
        }
    }
}

static void
quad_inputs(GLcontext *ctx, const SWspan *span, GLbitfield attributes,
            GLuint anchor, GLuint end, GLfloat inputs[FRAG_ATTRIB_MAX][4][4])
{
    GLuint column, attr, coverage = 0;
    for (column = anchor; column < end; ++column) {
        GLuint lane = 2 * (span->y & 1) + ((span->x + column) & 1);
        if (!span->array->mask[column]) continue;
        coverage |= 1u << lane;
        for (attr = 0; attr < FRAG_ATTRIB_MAX; ++attr) {
            if (!(attributes & (1u << attr))) continue;
            if (attr == FRAG_ATTRIB_FOGC) {
                inputs[attr][lane][0] = span->array->attribs[attr][column][0];
                inputs[attr][lane][1] = 1.0f - span->facing;
                inputs[attr][lane][2] = inputs[attr][lane][3] = 0.0f;
            } else {
                COPY_4V(inputs[attr][lane], span->array->attribs[attr][column]);
            }
        }
    }
    quad_helper_inputs(ctx, span, attributes,
        2 * (span->y & 1) + ((span->x + anchor) & 1), coverage, inputs);
}

/* Fallback for unpaired rows and the diagnostic single-row path. Each
 * row also executes its adjacent helper row to retain quad semantics. */
static GLboolean
run_quad_span(GLcontext *ctx, SWspan *span,
              const struct gl_fragment_program *program,
              struct gl_program_fast *fast, GLuint start, GLuint end)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct gl_program_machine *machine = &swrast->FragProgMachine;
    const GLbitfield attributes = _mesa_fast_fragment_quad_inputs(fast);
    GLfloat inputs[FRAG_ATTRIB_MAX][4][4];
    GLfloat outputs[4][FRAG_RESULT_MAX][4];
    GLuint i = start;
    /* Only triangle spans currently provide all interpolation planes.
     * Points, lines and pixel rectangles retain the previous VM path. */
    if (!attributes || span->primitive != GL_POLYGON ||
        (span->arrayMask & SPAN_XY) || !(span->interpMask & SPAN_W))
        return GL_FALSE;
    while (i < end) {
        GLuint next, column;
        if (!span->array->mask[i]) { ++i; continue; }
        next = MIN2(end, i + 2 - ((span->x + i) & 1));
        init_machine(ctx, machine, program, span, i);
        quad_inputs(ctx, span, attributes, i, next, inputs);
        if (_mesa_execute_fast_fragment_quad(fast,
                (const GLfloat (*)[4][4]) inputs, outputs)) {
            if (swrast->FragProgStatsEnabled) ++swrast->FragProgQuadGroups;
            for (column = i; column < next; ++column) {
                GLuint lane = 2 * (span->y & 1) + ((span->x + column) & 1);
                if (!span->array->mask[column]) continue;
                store_fragment_output(ctx, span, program->Base.OutputsWritten,
                    column, (const GLfloat (*)[4]) outputs[lane]);
                if (swrast->FragProgStatsEnabled)
                    ++swrast->FragProgQuadFragments;
            }
        } else {
            for (column = i; column < next; ++column)
                if (span->array->mask[column])
                    run_scalar_fragment(ctx, span, program, fast, machine,
                                        program->Base.OutputsWritten, column);
        }
        i = next;
    }
    return GL_TRUE;
}


/* The span and tile adapters share program lifetime and uniform snapshots. */
static struct gl_program_fast *
prepare_fragment_program(GLcontext *ctx)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_fragment_program *program = ctx->FragmentProgram._Current;
    struct gl_program_machine *machine = &swrast->FragProgMachine;
    if (swrast->FragProgFastSource != &program->Base ||
	swrast->FragProgFastSerial != program->Base.Serial ||
	swrast->FragProgFastInstructions != program->Base.Instructions ||
	swrast->FragProgFastInstructionCount !=
	    program->Base.NumInstructions) {
	_mesa_destroy_fast_program(swrast->FragProgFast);
	swrast->FragProgFast = _mesa_create_fast_program(
	    ctx, &program->Base, machine);
        swrast->FragProgGatherSpan =
            _mesa_kernel_fragment_span_supported(swrast->FragProgFast);
        swrast->FragProgColorPassthrough =
            !swrast->FragProgColorPassthroughDisabled &&
            _mesa_fast_fragment_copies_primary_color(swrast->FragProgFast);
	swrast->FragProgFastSource = &program->Base;
	swrast->FragProgFastInstructions = program->Base.Instructions;
	swrast->FragProgFastInstructionCount =
	    program->Base.NumInstructions;
        swrast->FragProgFastSerial = program->Base.Serial;
        swrast->FragProgUniformsDirty = GL_TRUE;
    }

    if (swrast->FragProgUniformsDirty) {
        /* Callback selection is draw state. The callbacks themselves still
         * resolve current textures, filters and sampler units when invoked.
         * Scalar VM fallbacks share these callbacks with compiled kernels. */
        machine->FetchTexelLod = fetch_texel;
        machine->FetchTexelDeriv = fetch_texel_deriv;
        machine->FetchTexels = swrast->FragProgTextureBatchDisabled ? NULL : fetch_texels;
        machine->FetchTextureSpan = swrast->FragProgTextureBatchDisabled ? NULL : fetch_texture_span;
        _mesa_prepare_fast_program(swrast->FragProgFast);
        swrast->FragProgUniformsDirty = GL_FALSE;
    }
    return swrast->FragProgFast;
}


GLboolean
_swrast_fragment_program_inputs(GLcontext *ctx, GLbitfield *inputs)
{
    return _mesa_fast_fragment_inputs(prepare_fragment_program(ctx), inputs);
}

void
_swrast_begin_fragment_packets(GLcontext *ctx, struct sw_fragment_packet *packet)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct gl_program_fast *program;
    packet->program = NULL;
    packet->count = 0;
    /* Batched rasterizers already exclude extended float evaluation.
     * Keep the original early-test proof and single color-buffer contract.
     * No draw state or uniform snapshot may change before the final flush. */
    if (swrast->FragProgPacketsDisabled || !ctx->Shader.CurrentProgram ||
        !ctx->FragmentProgram._Current || ctx->Color.AlphaEnabled ||
        swrast->_FogEnabled || swrast->_NumColorOutputs != 1 ||
        ctx->DrawBuffer->_NumColorDrawBuffers[0] != 1)
        return;
    program = prepare_fragment_program(ctx);
    if (_mesa_fragment_packet_supported(program, swrast->_FragmentInputsRead))
        packet->program = program;
}

void
_swrast_end_fragment_packets(GLcontext *ctx, struct sw_fragment_packet *packet)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    SWspan span;
    GLfloat colors[4][4];
    GLenum oldType;
    GLuint i;
    if (!packet->count) return;
    _mesa_execute_fragment_packet(packet->program, packet->count, colors);
    INIT_SPAN(span, GL_POLYGON, packet->count, 0,
              SPAN_RGBA | SPAN_MASK | SPAN_XY | SPAN_SHADED | SPAN_TESTED);
    span.x = span.y = 0;
    oldType = span.array->ChanType;
    span.array->ChanType = GL_FLOAT;
    for (i = 0; i < packet->count; ++i) {
        span.array->x[i] = packet->x[i];
        span.array->y[i] = packet->y[i];
        span.array->mask[i] = 1;
        COPY_4V(span.array->attribs[FRAG_ATTRIB_COL0][i], colors[i]);
    }
    /* All coordinates are distinct. Blend/logic-op/color-mask reads can
     * therefore share one pixel array without observing an earlier lane's
     * write. Coverage, stencil, depth and queries have already run once. */
    _swrast_write_rgba_span(ctx, &span);
    span.array->ChanType = oldType;
    if (swrast->FragProgStatsEnabled) {
        ++swrast->FragProgPackets;
        swrast->FragProgPacketFragments += packet->count;
    }
    packet->count = 0;
}

void
_swrast_add_fragment_packet_span(GLcontext *ctx, struct sw_fragment_packet *packet,
                                 SWspan *span)
{
    const GLbitfield originalInterp = span->interpMask;
    const GLbitfield originalArray = span->arrayMask;
    struct gl_fragment_span_inputs planes;
    GLubyte mask[4];
    GLuint i, column;
    GLboolean passed;
    /* Flush before any ordinary invocation can overwrite kernel scratch
     * or observe queued colors. Longer rows keep their existing adapters. */
    if (!span->end || span->end > 3 || !(span->interpMask & SPAN_W) || span->arrayMask) {
        _swrast_end_fragment_packets(ctx, packet);
        _swrast_write_rgba_span(ctx, span);
        return;
    }
    span->array->mask[0] = 1;
    if (span->end > 1) memset(span->array->mask + 1, 1, 2);
    span->arrayMask |= SPAN_MASK;
    passed = _swrast_test_fragment_span(ctx, span);
    span->interpMask = originalInterp;
    span->arrayMask = originalArray;
    if (!passed || !*((const GLuint *) ctx->Color.ColorMask)) return;
    planes.start = span->attrStart;
    planes.stepX = span->attrStepX;
    planes.stepY = span->attrStepY;
    planes.available = SWRAST_CONTEXT(ctx)->_FragmentInputsRead;
    planes.facing = 1.0f - span->facing;
    if (span->end == 1) {
        for (i = 0; i < packet->count; ++i)
            if (packet->x[i] == span->x && packet->y[i] == span->y) {
                _swrast_end_fragment_packets(ctx, packet);
                break;
            }
        _mesa_gather_fragment_packet_lane(packet->program, &planes, packet->count);
        packet->x[packet->count] = span->x;
        packet->y[packet->count] = span->y;
        if (++packet->count == 4) _swrast_end_fragment_packets(ctx, packet);
        return;
    }
    /* Packet flushes reuse the shared span arrays. Preserve this row's
     * tested mask before a full packet overwrites it mid-row. The shared
     * array always has at least four entries, even on a shorter row. */
    memcpy(mask, span->array->mask, sizeof(mask));
    for (column = 0; column < span->end; ++column) {
        const GLint x = span->x + column;
        if (!mask[column]) continue;
        /* A repeated coordinate would make vector blend reads stale.
         * Depth/stencil tests may precede the flush: these pure kernels
         * cannot affect them. Preserve the original covered-pixel order. */
        for (i = 0; i < packet->count; ++i)
            if (packet->x[i] == x && packet->y[i] == span->y) {
                _swrast_end_fragment_packets(ctx, packet);
                break;
            }
        _mesa_gather_fragment_packet_column(packet->program, &planes, packet->count, column);
        packet->x[packet->count] = x;
        packet->y[packet->count] = span->y;
        if (++packet->count == 4) _swrast_end_fragment_packets(ctx, packet);
    }
}

GLboolean
_swrast_fragment_copies_primary_color(GLcontext *ctx)
{
    return _mesa_fast_fragment_copies_primary_color(prepare_fragment_program(ctx));
}


GLboolean
_swrast_prepare_color_passthrough(GLcontext *ctx)
{
#ifdef FE_TONEAREST
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_framebuffer *fb = ctx->DrawBuffer;
    /* Byte -> normalized float -> byte is exact with round-to-nearest.
     * Retain the byte colors only when no intervening operation needs
     * float precision. In particular, byte alpha testing rounds its reference differently,
     * and fog/coverage before quantization can produce different colors.
     * Other channel or framebuffer types keep their established conversion.
     */
    if (swrast->FragProgColorPassthroughDisabled ||
        ctx->Color.AlphaEnabled || swrast->_FogEnabled ||
        fb->_NumColorDrawBuffers[0] != 1 ||
        fb->_ColorDrawBuffers[0][0]->DataType != GL_UNSIGNED_BYTE)
        return GL_FALSE;
    prepare_fragment_program(ctx);
    if (!swrast->FragProgColorPassthrough || fegetround() != FE_TONEAREST)
        return GL_FALSE;
#if SWRAST_SSE_ROUNDING
    /* The 32-bit START_FAST_MATH block changes x87 rounding without
     * changing MXCSR. Applications can also change them independently;
     * fegetround alone need not describe the converter's SSE arithmetic. */
    if ((_mm_getcsr() & _MM_ROUND_MASK) != _MM_ROUND_NEAREST)
        return GL_FALSE;
#endif
    return GL_TRUE;
#else
    (void) ctx;
    return GL_FALSE;
#endif
}


GLboolean
_swrast_fragment_color_passthrough(GLcontext *ctx, const SWspan *span)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    GLuint i;
    /* Channel type and coverage belong to the individual span. The other
     * conditions can be reused only within a validated TNL render batch;
     * pixel operations and flushed points keep checking current state. */
    if (span->array->ChanType != GL_UNSIGNED_BYTE ||
        (span->arrayMask & SPAN_COVERAGE) ||
        (!swrast->FragProgColorBatch && !_swrast_prepare_color_passthrough(ctx)))
        return GL_FALSE;
    /* Eligibility is derived from the complete compiled program, including
     * its output contract. Depth, stencil, blending, logic operations,
     * masks and occlusion queries continue through the ordinary span path.
     */
    if (swrast->FragProgStatsEnabled) {
        ++swrast->FragProgColorPassthroughSpans;
        for (i = 0; i < span->end; ++i)
            swrast->FragProgKernelCopyFragments += span->array->mask[i] != 0;
    }
    return GL_TRUE;
}


struct constant_span_inputs {
    const SWspan *span;
    GLfloat inverseQ;
};

/* For a zero step, repeated addition preserves all finite nonzero values.
 * Test the first addition bitwise too: -0 + +0 changes the sign of zero. */
static GLboolean
constant_interpolant(GLfloat start, GLfloat step)
{
    const GLfloat next = start + step;
    return step == 0.0f && !IS_INF_OR_NAN(start) &&
           memcmp(&start, &next, sizeof(start)) == 0;
}

static enum mesa_constant_input
constant_fragment_input(void *data, GLuint attr, GLuint c,
                        GLuint derivative, GLfloat *result)
{
    const struct constant_span_inputs *inputs =
        (const struct constant_span_inputs *) data;
    const SWspan *span = inputs->span;
    GLfloat start, step, value;
    GLboolean constant, zeroSigns = GL_FALSE;
    if (attr == FRAG_ATTRIB_FOGC && c == 1 && !derivative) {
        *result = 1.0f - span->facing;
        return MESA_CONSTANT_VALUE;
    }
    /* Start with generic GLSL varyings. Built-in colors, fog and window
     * coordinates have distinct interpolation/quantization contracts. */
    if (attr < FRAG_ATTRIB_VAR0 || !(span->interpMask & SPAN_VARYING))
        return MESA_CONSTANT_REJECT;
    start = span->attrStart[attr][c];
    step = span->attrStepX[attr][c];
    constant = constant_interpolant(start, step);
    value = start * inputs->inverseQ;
    if (!derivative) {
        if (!constant || IS_INF_OR_NAN(value)) return MESA_CONSTANT_REJECT;
        *result = value;
    } else {
        const GLfloat (*plane)[4] = derivative == 1 ?
            span->attrStepX : span->attrStepY;
        const GLfloat dq = plane[FRAG_ATTRIB_WPOS][3];
        const GLfloat d = plane[attr][c];
        if (!constant) {
            double bound;
            /* With constant Q and a zero Q derivative, this leaf reduces
             * to d/Q. Zero planes may change sign as the varying crosses
             * zero. The executor must prove all sign assignments give
             * identical output before accepting the span. */
            if (dq != 0.0f || IS_INF_OR_NAN(start) ||
                IS_INF_OR_NAN(step) || IS_INF_OR_NAN(d))
                return MESA_CONSTANT_REJECT;
            /* A loose bound prevents intermediate overflow in the normal
             * repeated-addition interpolator. At MAX_WIDTH=4096, rounding
             * error is far below the factor-of-four margin retained here. */
            bound = fabs((double) start) + span->end * fabs((double) step);
            if (bound > FLT_MAX / 4.0 ||
                bound * fabs((double) inputs->inverseQ) > FLT_MAX / 4.0)
                return MESA_CONSTANT_REJECT;
            zeroSigns = d == 0.0f;
        }
        {
            /* Match the packed input adapter's separate mul/sub/mul even
             * when the host compiler permits fused multiply-adds. */
            volatile GLfloat product = value * dq;
            volatile GLfloat difference = d - product;
            *result = difference * inputs->inverseQ;
        }
        if (IS_INF_OR_NAN(*result)) return MESA_CONSTANT_REJECT;
    }
    return zeroSigns ? MESA_CONSTANT_ZERO_SIGN : MESA_CONSTANT_VALUE;
}

static void
store_constant_span_color(GLcontext *ctx, SWspan *span, const GLfloat color[4])
{
    GLuint i;
#if CHAN_BITS == 8
    const SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_framebuffer *fb = ctx->DrawBuffer;
    GLboolean bytes = !ctx->Color.AlphaEnabled && !swrast->_FogEnabled &&
        !(span->arrayMask & SPAN_COVERAGE) &&
        fb->_NumColorDrawBuffers[0] == 1 &&
        fb->_ColorDrawBuffers[0][0]->DataType == GL_UNSIGNED_BYTE;
    GLuint c;
    for (c = 0; bytes && c < 4; ++c)
        bytes = color[c] >= 0.0f && color[c] <= 1.0f;
    if (bytes) {
        GLubyte packed[4];
        /* No remaining operation consumes float shader colors. Convert
         * once with the same rule as _mesa_convert_colors, then retain the
         * usual byte blending, masking and framebuffer storage. Alpha
         * testing, fog, coverage and non-byte buffers keep float colors. */
        for (c = 0; c < 4; ++c)
            UNCLAMPED_FLOAT_TO_UBYTE(packed[c], color[c]);
        for (i = 0; i < span->end; ++i)
            if (span->array->mask[i])
                COPY_4UBV(span->array->color.sz1.rgba[i], packed);
        span->array->ChanType = GL_UNSIGNED_BYTE;
        return;
    }
#else
    (void) ctx;
#endif
    for (i = 0; i < span->end; ++i)
        if (span->array->mask[i])
            COPY_4V(span->array->attribs[FRAG_ATTRIB_COL0][i], color);
    span->array->ChanType = GL_FLOAT;
}

/* Pure color kernels cannot discard or write depth. Reuse an invariant
 * result when possible, then try interpolating live inputs straight into
 * kernel scratch. Both paths precede attribute-array interpolation and
 * retain the ordinary alpha/depth/stencil/blend/color pipeline. */
GLboolean
_swrast_shade_kernel_span(GLcontext *ctx, SWspan *span)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct gl_program_fast *program;
    struct constant_span_inputs inputs;
    struct gl_fragment_span_inputs planes;
    GLfloat color[4], q;
    GLboolean constant = GL_FALSE;
    GLuint i;
    if (!ctx->Shader.CurrentProgram ||
        (swrast->FragProgConstantDisabled && swrast->FragProgDirectDisabled) ||
        span->primitive != GL_POLYGON || !(span->interpMask & SPAN_W) ||
        (span->arrayMask & ~(SPAN_Z | SPAN_MASK)))
        return GL_FALSE;
    program = prepare_fragment_program(ctx);
    q = span->attrStart[FRAG_ATTRIB_WPOS][3];
    if (!swrast->FragProgConstantDisabled && q != 0.0f &&
        constant_interpolant(q, span->attrStepX[FRAG_ATTRIB_WPOS][3])) {
        inputs.span = span;
        inputs.inverseQ = 1.0f / q;
        constant = !IS_INF_OR_NAN(inputs.inverseQ) &&
            _mesa_execute_constant_fragment(program, constant_fragment_input,
                                            &inputs, color);
    }
    if (constant) {
        store_constant_span_color(ctx, span, color);
    } else {
        if (swrast->FragProgDirectDisabled) return GL_FALSE;
        planes.start = span->attrStart;
        planes.stepX = span->attrStepX;
        planes.stepY = span->attrStepY;
        planes.facing = 1.0f - span->facing;
        planes.available = FRAG_BIT_FOGC;
        if (span->interpMask & SPAN_VARYING)
            for (i = FRAG_ATTRIB_VAR0; i < FRAG_ATTRIB_MAX; ++i)
                planes.available |= 1u << i;
        if (span->interpMask & SPAN_TEXTURE)
            planes.available |= ctx->Texture._EnabledCoordUnits << FRAG_ATTRIB_TEX0;
        /* Direct texture stages use the draw's sampler callbacks and the
         * original derivative planes, but no interpolated attribute arrays.
         * Initialize once per span instead of once per gathered packet. */
        init_machine(ctx, &swrast->FragProgMachine,
                     ctx->FragmentProgram._Current, span, 0);
        if (!_mesa_execute_texture_fragment_span(program, &planes,
                span->array->mask, span->end, span->array->attribs[FRAG_ATTRIB_COL0]) &&
            !_mesa_execute_texture_fragment_blocks(program, &planes,
                span->array->mask, span->end, span->array->attribs[FRAG_ATTRIB_COL0]) &&
            !_mesa_execute_interpolated_fragment_span(program, &planes,
                span->array->mask, span->end, span->array->attribs[FRAG_ATTRIB_COL0]))
            return GL_FALSE;
        span->array->ChanType = GL_FLOAT;
    }
    span->interpMask &= ~SPAN_RGBA;
    span->arrayMask |= SPAN_RGBA;
    if (swrast->FragProgStatsEnabled) {
        unsigned long long fragments = 0;
        for (i = 0; i < span->end; ++i)
            fragments += span->array->mask[i] != 0;
        if (constant) {
            ++swrast->FragProgConstantSpans;
            swrast->FragProgConstantFragments += fragments;
        } else {
            ++swrast->FragProgDirectSpans;
            swrast->FragProgDirectFragments += fragments;
        }
    }
    return GL_TRUE;
}


/* Keep the working set bounded independently of framebuffer width. The
 * two rows occupy disjoint slices of the existing span arrays until each
 * is submitted to the framebuffer pipeline. */
#define FRAGMENT_TILE_WIDTH 32

struct quad_row_cursor {
    const SWspan *span;
    GLint x;
    GLuint z;
    GLfloat q;
    GLfloat value[FRAG_ATTRIB_MAX][4];
    GLfloat specStep[3];
#if CHAN_TYPE == GL_FLOAT
    GLfloat color[4], colorStep[4];
#else
    GLfixed color[4], colorStep[4];
#endif
};

static void
init_quad_row(struct quad_row_cursor *cursor, const SWspan *span,
              const struct sw_fragment_rows *rows)
{
    GLuint i;
    cursor->span = span;
    cursor->x = span->x;
    cursor->z = (GLuint) span->z;
    cursor->q = span->attrStart[FRAG_ATTRIB_WPOS][3];
    for (i = 0; i < rows->attributeCount; ++i) {
        const GLuint attr = rows->attributes[i];
        if (attr >= FRAG_ATTRIB_TEX0)
            COPY_4V(cursor->value[attr], span->attrStart[attr]);
        else if (attr == FRAG_ATTRIB_FOGC)
            cursor->value[attr][0] = span->attrStart[attr][0];
    }
    if (rows->inputs & FRAG_BIT_COL0) {
        ASSIGN_4V(cursor->color, span->red, span->green, span->blue, span->alpha);
        if (span->interpMask & SPAN_FLAT)
            ASSIGN_4V(cursor->colorStep, 0, 0, 0, 0);
        else
            ASSIGN_4V(cursor->colorStep, span->redStep, span->greenStep,
                      span->blueStep, span->alphaStep);
    }
    if (rows->inputs & FRAG_BIT_COL1) {
        /* Match interpolate_specular's signed fixed-point conversion. */
#if CHAN_BITS <= 16
#define SPEC_FLOAT(v) (FixedToFloat(v) * (1.0f / CHAN_MAXF))
#else
#define SPEC_FLOAT(v) (v)
#endif
        cursor->value[FRAG_ATTRIB_COL1][0] = SPEC_FLOAT(span->specRed);
        cursor->value[FRAG_ATTRIB_COL1][1] = SPEC_FLOAT(span->specGreen);
        cursor->value[FRAG_ATTRIB_COL1][2] = SPEC_FLOAT(span->specBlue);
        cursor->specStep[0] = SPEC_FLOAT(span->specRedStep);
        cursor->specStep[1] = SPEC_FLOAT(span->specGreenStep);
        cursor->specStep[2] = SPEC_FLOAT(span->specBlueStep);
#undef SPEC_FLOAT
        if (span->interpMask & SPAN_FLAT)
            cursor->specStep[0] = cursor->specStep[1] = cursor->specStep[2] = 0;
    }
}

/* Advance each covered row with the same additions and depth quantization
 * as the span interpolators. Restarting a plane at each tile with x * step
 * would change floating-point rounding and could break depth equality. */
static GLuint
sample_quad_row(GLcontext *ctx, struct quad_row_cursor *cursor,
                const struct sw_fragment_rows *rows, GLuint lane,
                GLfloat inputs[FRAG_ATTRIB_MAX][4][4])
{
    const SWspan *span = cursor->span;
    const GLuint depth = ctx->DrawBuffer->Visual.depthBits <= 16 ?
        (GLuint) FixedToInt((GLfixed) cursor->z) : cursor->z;
    const GLfloat invQ = 1.0f / cursor->q;
    GLuint i, c;
    inputs[FRAG_ATTRIB_WPOS][lane][0] = (GLfloat) cursor->x;
    inputs[FRAG_ATTRIB_WPOS][lane][1] = (GLfloat) span->y;
    inputs[FRAG_ATTRIB_WPOS][lane][2] = (GLfloat) depth *
        (1.0f / ctx->DrawBuffer->_DepthMaxF);
    inputs[FRAG_ATTRIB_WPOS][lane][3] = cursor->q;
    for (i = 0; i < rows->attributeCount; ++i) {
        const GLuint attr = rows->attributes[i];
        if (attr == FRAG_ATTRIB_COL0) {
            for (c = 0; c < 4; ++c) {
#if CHAN_TYPE == GL_FLOAT
                inputs[attr][lane][c] = cursor->color[c];
#else
                inputs[attr][lane][c] = CHAN_TO_FLOAT((GLchan)
                    CLAMP(FixedToChan(cursor->color[c]), 0, CHAN_MAX));
#endif
                cursor->color[c] += cursor->colorStep[c];
            }
        } else if (attr == FRAG_ATTRIB_COL1) {
            for (c = 0; c < 3; ++c) {
                inputs[attr][lane][c] = cursor->value[attr][c];
                cursor->value[attr][c] += cursor->specStep[c];
            }
            inputs[attr][lane][3] = 0.0f;
        } else if (attr == FRAG_ATTRIB_FOGC) {
            inputs[attr][lane][0] = cursor->value[attr][0] / cursor->q;
            inputs[attr][lane][1] = 1.0f - span->facing;
            inputs[attr][lane][2] = inputs[attr][lane][3] = 0.0f;
            cursor->value[attr][0] += span->attrStepX[attr][0];
        } else {
            for (c = 0; c < 4; ++c) {
                inputs[attr][lane][c] = cursor->value[attr][c] * invQ;
                cursor->value[attr][c] += span->attrStepX[attr][c];
            }
        }
    }
    ++cursor->x;
    cursor->z += (GLuint) span->zStep;
    cursor->q += span->attrStepX[FRAG_ATTRIB_WPOS][3];
    return depth;
}

/* Rejected quads still advance interpolation to the next live quad. Keep
 * the floating-point additions in row order, but omit perspective divides
 * and packet packing. Integer color/depth steps can advance in one step. */
static void
advance_quad_row(struct quad_row_cursor *cursor,
                 const struct sw_fragment_rows *rows, GLint end)
{
    const SWspan *span = cursor->span;
    const GLint limit = MIN2(end, span->x + (GLint) span->end);
    GLuint count, i, c, step;
    if (limit <= cursor->x) return;
    count = limit - cursor->x;
    cursor->z += count * (GLuint) span->zStep;
    cursor->x = limit;
    for (step = 0; step < count; ++step)
        cursor->q += span->attrStepX[FRAG_ATTRIB_WPOS][3];
    for (i = 0; i < rows->attributeCount; ++i) {
        const GLuint attr = rows->attributes[i];
        if (attr == FRAG_ATTRIB_COL0) {
#if CHAN_TYPE == GL_FLOAT
            for (step = 0; step < count; ++step)
                for (c = 0; c < 4; ++c)
                    cursor->color[c] += cursor->colorStep[c];
#else
            for (c = 0; c < 4; ++c)
                cursor->color[c] = (GLfixed) ((GLuint) cursor->color[c] +
                                           count * (GLuint) cursor->colorStep[c]);
#endif
        } else if (attr == FRAG_ATTRIB_COL1) {
            for (step = 0; step < count; ++step)
                for (c = 0; c < 3; ++c)
                    cursor->value[attr][c] += cursor->specStep[c];
        } else if (attr == FRAG_ATTRIB_FOGC) {
            for (step = 0; step < count; ++step)
                cursor->value[attr][0] += span->attrStepX[attr][0];
        } else {
            for (step = 0; step < count; ++step)
                for (c = 0; c < 4; ++c)
                    cursor->value[attr][c] += span->attrStepX[attr][c];
        }
    }
}

/* Test each row through the standard framebuffer code before shading.
 * Only masks need temporary storage: shader inputs retain the original
 * primitive planes and incoming depth, including rejected helper lanes. */
static GLboolean
test_fragment_tile(GLcontext *ctx, const SWspan *even, const SWspan *odd,
                   GLint x, GLuint width, GLuint rowEnds[2])
{
    const SWspan *source[2] = {even, odd};
    GLubyte masks[2][FRAGMENT_TILE_WIDTH] = {{0}};
    SWspan span;
    GLuint row, i;
    GLboolean live = GL_FALSE;
    for (row = 0; row < 2; ++row) {
        const SWspan *s = source[row];
        rowEnds[row] = 0;
        INIT_SPAN(span, GL_POLYGON, width, 0, SPAN_Z | SPAN_MASK);
        span.x = x;
        span.y = s->y;
        span.facing = s->facing;
        for (i = 0; i < width; ++i) {
            const GLint column = x + (GLint) i - s->x;
            const GLuint z = (GLuint) s->z + (GLuint) column * (GLuint) s->zStep;
            span.array->mask[i] = column >= 0 && column < (GLint) s->end;
            span.array->z[i] = ctx->DrawBuffer->Visual.depthBits <= 16 ?
                (GLuint) FixedToInt((GLfixed) z) : z;
        }
        if (_swrast_test_fragment_span(ctx, &span)) {
            /* Clipping can shorten end without clearing the discarded
             * suffix. The zeroed temporary prevents reviving that suffix. */
            memcpy(masks[row], span.array->mask, span.end);
            rowEnds[row] = span.end;
            live = GL_TRUE;
        }
    }
    memcpy(span.array->mask, masks, sizeof(masks));
    return live;
}

static void
render_fragment_rows(GLcontext *ctx, const struct sw_fragment_rows *rows,
                     const SWspan *even, const SWspan *odd)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_fragment_program *program = ctx->FragmentProgram._Current;
    const GLbitfield outputsWritten = program->Base.OutputsWritten;
    /* Even a depth-only framebuffer can run color clamping. Initialize its
     * otherwise undefined primary output rather than reading stale scratch. */
    const GLuint colorCount = outputsWritten & (1u << FRAG_RESULT_COLR) ?
        1 : MAX2(1, swrast->_NumColorOutputs);
    const GLenum chanType = swrast->SpanArrays->ChanType;
    const GLuint colorMask = *((const GLuint *) ctx->Color.ColorMask);
    const GLboolean earlyTests = !ctx->Color.AlphaEnabled &&
        !(outputsWritten & (1u << FRAG_RESULT_DEPR)) &&
        (ctx->Depth.Test || ctx->Stencil.Enabled || ctx->Polygon.StippleFlag ||
         (swrast->_RasterMask & CLIP_BIT) || ctx->Query.CurrentOcclusionObject ||
         !colorMask);
    struct quad_row_cursor cursor[2];
    GLfloat inputs[FRAG_ATTRIB_MAX][4][4];
    GLfloat outputs[4][FRAG_RESULT_MAX][4];
    const GLint ends[2] = {even->x + even->end, odd->x + odd->end};
    /* The last quad may have an odd-width row. Do not extend the submitted
     * span past it: a renderbuffer may read masked destination pixels too. */
    const GLint end = MAX2(ends[0], ends[1]);
    GLint tileX;
    SWspan span;
    GLuint row, output;

    init_quad_row(&cursor[0], even, rows);
    init_quad_row(&cursor[1], odd, rows);
    init_machine(ctx, &swrast->FragProgMachine, program, even, 0);
    span.array = swrast->SpanArrays;
    for (tileX = MIN2(even->x, odd->x) & ~1; tileX < end;
         tileX += FRAGMENT_TILE_WIDTH) {
        const GLuint width = MIN2(FRAGMENT_TILE_WIDTH, end - tileX);
        GLuint rowEnds[2] = {width, width};
        GLuint column;
        if (earlyTests) {
            const GLboolean live = test_fragment_tile(ctx, even, odd,
                                                      tileX, width, rowEnds);
            if (!live || !colorMask) {
                advance_quad_row(&cursor[0], rows, tileX + width);
                advance_quad_row(&cursor[1], rows, tileX + width);
                continue;
            }
        } else {
            memset(span.array->mask, 0, 2 * FRAGMENT_TILE_WIDTH);
        }
        memset(span.array->z, 0, 2 * FRAGMENT_TILE_WIDTH * sizeof(GLuint));
        for (output = 0; output < colorCount; ++output)
            memset(span.array->attribs[FRAG_ATTRIB_COL0 + output], 0,
                   2 * FRAGMENT_TILE_WIDTH * 4 * sizeof(GLfloat));
        ctx->_CurrentProgram = GL_FRAGMENT_PROGRAM_ARB;
        for (column = 0; column < width; column += 2) {
            GLuint lane, coverage = 0, anchor = 0;
            GLboolean executed;
            if (earlyTests && !span.array->mask[column] &&
                !span.array->mask[column + 1] &&
                !span.array->mask[FRAGMENT_TILE_WIDTH + column] &&
                !span.array->mask[FRAGMENT_TILE_WIDTH + column + 1]) {
                advance_quad_row(&cursor[0], rows, tileX + column + 2);
                advance_quad_row(&cursor[1], rows, tileX + column + 2);
                continue;
            }
            for (lane = 0; lane < 4; ++lane) {
                const GLint x = tileX + column + (lane & 1);
                const GLuint r = lane >> 1;
                const GLuint index = r * FRAGMENT_TILE_WIDTH + column + (lane & 1);
                if (x < cursor[r].span->x || x >= ends[r]) continue;
                ASSERT(x == cursor[r].x);
                span.array->z[index] = sample_quad_row(ctx, &cursor[r], rows,
                                                       lane, inputs);
                if (!earlyTests) span.array->mask[index] = 1;
                coverage |= 1u << lane;
                anchor = lane;
            }
            if (!coverage) continue;
            if (coverage != 15)
                quad_helper_inputs(ctx, cursor[anchor >> 1].span, rows->inputs,
                                   anchor, coverage, inputs);
            executed = _mesa_execute_fast_fragment_quad(rows->program,
                (const GLfloat (*)[4][4]) inputs, outputs);
            /* Eligibility depends only on the immutable kernel selected
             * before rasterization; execution cannot reject individual quads. */
            ASSERT(executed);
            (void) executed;
            if (swrast->FragProgStatsEnabled) ++swrast->FragProgQuadGroups;
            for (lane = 0; lane < 4; ++lane) {
                const GLuint index = (lane >> 1) * FRAGMENT_TILE_WIDTH +
                                     column + (lane & 1);
                if (!span.array->mask[index]) continue;
                store_fragment_output(ctx, &span, outputsWritten, index,
                                      (const GLfloat (*)[4]) outputs[lane]);
                if (swrast->FragProgStatsEnabled)
                    ++swrast->FragProgQuadFragments;
            }
        }
        ctx->_CurrentProgram = 0;
        /* Early-tested masks carry all depth/stencil/query side effects.
         * Alpha testing and shader-written depth keep the late-test path.
         * Both paths submit only surviving lanes for color operations. */
        for (row = 0; row < 2; ++row) {
            if (!rowEnds[row]) continue;
            if (row) {
                memcpy(span.array->mask, span.array->mask + FRAGMENT_TILE_WIDTH, width);
                memcpy(span.array->z, span.array->z + FRAGMENT_TILE_WIDTH,
                       width * sizeof(GLuint));
                for (output = 0; output < colorCount; ++output)
                    memcpy(span.array->attribs[FRAG_ATTRIB_COL0 + output],
                           span.array->attribs[FRAG_ATTRIB_COL0 + output] +
                               FRAGMENT_TILE_WIDTH,
                           width * 4 * sizeof(GLfloat));
            }
            INIT_SPAN(span, GL_POLYGON, rowEnds[row], 0,
                      SPAN_RGBA | SPAN_Z | SPAN_MASK | SPAN_SHADED |
                          (earlyTests ? SPAN_TESTED : 0));
            span.x = tileX;
            span.y = even->y + row;
            span.facing = even->facing;
            span.array->ChanType = GL_FLOAT;
            _swrast_write_rgba_span(ctx, &span);
        }
    }
    span.array->ChanType = chanType;
}

GLboolean
_swrast_fragment_tiles_supported(GLcontext *ctx)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    if (!ctx->FragmentProgram._Current || swrast->FragProgTilesDisabled ||
        swrast->_FogEnabled)
        return GL_FALSE;
    return _mesa_fast_fragment_quad_inputs(prepare_fragment_program(ctx)) != 0;
}

void
_swrast_begin_fragment_tiles(GLcontext *ctx, struct sw_fragment_rows *rows)
{
    GLuint attr;
    rows->pending.end = 0;
    rows->program = prepare_fragment_program(ctx);
    rows->inputs = _mesa_fast_fragment_quad_inputs(rows->program);
    rows->attributeCount = 0;
    /* WPOS is filled separately, and also supplies perspective correction. */
    for (attr = 1; attr < FRAG_ATTRIB_MAX; ++attr)
        if (rows->inputs & (1u << attr))
            rows->attributes[rows->attributeCount++] = attr;
}

void
_swrast_end_fragment_tiles(GLcontext *ctx, struct sw_fragment_rows *rows)
{
    if (rows->pending.end) {
        _swrast_write_rgba_span(ctx, &rows->pending);
        rows->pending.end = 0;
    }
}

void
_swrast_add_fragment_tile_row(GLcontext *ctx, struct sw_fragment_rows *rows,
                             SWspan *span)
{
    if (rows->pending.end && span->y == rows->pending.y + 1) {
        render_fragment_rows(ctx, rows, &rows->pending, span);
        rows->pending.end = 0;
    } else {
        _swrast_end_fragment_tiles(ctx, rows);
        if (span->y & 1)
            _swrast_write_rgba_span(ctx, span);
        else
            rows->pending = *span;
    }
}


/**
 * Run fragment program on the pixels in span from 'start' to 'end' - 1.
 */
static void
run_program(GLcontext *ctx, SWspan *span, GLuint start, GLuint end)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_fragment_program *program = ctx->FragmentProgram._Current;
    const GLbitfield outputsWritten = program->Base.OutputsWritten;
    struct gl_program_machine *machine = &swrast->FragProgMachine;
    struct gl_program_fast *fast;
    GLuint columns[4];
    GLuint columnCount = 0;
    GLboolean useSimd;
    GLuint i;

    fast = prepare_fragment_program(ctx);
    /* Eligibility is immutable until this adapter is replaced. In
     * particular, scalar/quad fallbacks need no extra per-span call. */
    if (swrast->FragProgGatherSpan &&
        _mesa_execute_kernel_fragment_span(fast, span->array->attribs,
            span->attrStepX, span->attrStepY, 1.0f - span->facing,
            span->array->mask, start, end)) {
        if (swrast->FragProgStatsEnabled) {
            ++swrast->FragProgGatherSpans;
            for (i = start; i < end; ++i)
                swrast->FragProgGatherFragments += span->array->mask[i] != 0;
        }
        return;
    }
    if (_mesa_execute_fast_fragment_span(fast, span->array->attribs,
                                         span->array->mask, start, end)) {
        if (swrast->FragProgStatsEnabled)
            for (i = start; i < end; ++i)
                swrast->FragProgKernelCopyFragments +=
                    span->array->mask[i] != 0;
        return;
    }
    /* Avoid setting up the quad adapter's scratch frame for the common
     * horizontal-packet path. Its lane contract needs no helper row. */
    if (_mesa_fast_fragment_quad_inputs(fast) &&
        run_quad_span(ctx, span, program, fast, start, end)) return;
    useSimd =
	outputsWritten == (1u << FRAG_RESULT_COLR) &&
	_mesa_fast_fragment_simd_supported(fast);
    if (useSimd && swrast->FragProgStatsEnabled)
	++swrast->FragProgSimdEligibleSpans;

    for (i = start; i < end; i++) {
	if (!span->array->mask[i])
	    continue;

	if (!useSimd) {
	    if (swrast->FragProgStatsEnabled)
		++swrast->FragProgScalarFragments;
	    run_scalar_fragment(ctx, span, program, fast, machine,
				outputsWritten, i);
	    continue;
	}

	columns[columnCount++] = i;
	if (columnCount == 4) {
	    GLfloat colors[4][4];
	    GLuint lane;

	    /* init_machine establishes span pointers and invocation defaults.
	     * The draw has already prepared texture callbacks. Facing is a
	     * fragment input, so initialize all four gathered columns before
	     * the SIMD executor loads its component-major state. */
	    if (ctx->Shader.CurrentProgram) {
		machine->Attribs = span->array->attribs;
		for (lane = 0; lane < 4; ++lane)
		    machine->Attribs[FRAG_ATTRIB_FOGC][columns[lane]][1] =
			1.0F - span->facing;
	    }
	    init_machine(ctx, machine, program, span, columns[0]);

	    if (_mesa_execute_fast_fragment_program_simd(
		    fast, columns, colors)) {
		if (swrast->FragProgStatsEnabled)
		{
		    ++swrast->FragProgSimdGroups;
		    swrast->FragProgSimdFragments += 4;
		}
		for (lane = 0; lane < 4; ++lane)
		    COPY_4V(
			span->array->attribs[FRAG_ATTRIB_COL0][columns[lane]],
			colors[lane]);
	    } else {
		if (swrast->FragProgStatsEnabled) {
		    ++swrast->FragProgSimdFallbacks;
		    swrast->FragProgScalarFragments += 4;
		}
		/* Eligibility is conservative, but retaining this fallback makes
		 * a rejected SIMD execution observationally identical to the
		 * established scalar path. */
		for (lane = 0; lane < 4; ++lane)
		    run_scalar_fragment(ctx, span, program, fast, machine,
					outputsWritten, columns[lane]);
	    }
	    columnCount = 0;
	}
    }

    if (useSimd && columnCount >= 2) {
	GLfloat colors[4][4];
	const GLuint actualCount = columnCount;
	GLuint lane;

	/* A two- or three-fragment tail is still cheaper as one SIMD program
	 * invocation than as independent scalar interpreter runs.  Duplicate
	 * the final source column into inactive lanes; only actual lanes are
	 * committed, so derivatives and framebuffer ordering are unchanged. */
	while (columnCount < 4) {
	    columns[columnCount] = columns[actualCount - 1];
	    ++columnCount;
	}
	if (ctx->Shader.CurrentProgram) {
	    machine->Attribs = span->array->attribs;
	    for (lane = 0; lane < actualCount; ++lane)
		machine->Attribs[FRAG_ATTRIB_FOGC][columns[lane]][1] =
		    1.0F - span->facing;
	}
	init_machine(ctx, machine, program, span, columns[0]);
	if (_mesa_execute_fast_fragment_program_simd(fast, columns, colors)) {
	    if (swrast->FragProgStatsEnabled) {
		++swrast->FragProgSimdGroups;
		swrast->FragProgSimdFragments += actualCount;
		if (actualCount == 2)
		    ++swrast->FragProgSimdTwoTails;
		else
		    ++swrast->FragProgSimdThreeTails;
	    }
	    for (lane = 0; lane < actualCount; ++lane)
		COPY_4V(
		    span->array->attribs[FRAG_ATTRIB_COL0][columns[lane]],
		    colors[lane]);
	} else {
	    if (swrast->FragProgStatsEnabled) {
		++swrast->FragProgSimdFallbacks;
		swrast->FragProgScalarFragments += actualCount;
	    }
	    for (lane = 0; lane < actualCount; ++lane)
		run_scalar_fragment(ctx, span, program, fast, machine,
				    outputsWritten, columns[lane]);
	}
    } else {
	for (i = 0; i < columnCount; ++i) {
	    if (swrast->FragProgStatsEnabled) {
		++swrast->FragProgScalarFragments;
		if (useSimd)
		    ++swrast->FragProgScalarSingleTails;
	    }
	    run_scalar_fragment(ctx, span, program, fast, machine,
				outputsWritten, columns[i]);
	}
    }
}


/**
 * Execute the current fragment program for all the fragments
 * in the given span.
 */
void
_swrast_exec_fragment_program(GLcontext *ctx, SWspan *span)
{
    const struct gl_fragment_program *program = ctx->FragmentProgram._Current;

    /* incoming colors should be floats */
    if (program->Base.InputsRead & FRAG_BIT_COL0) {
	ASSERT(span->array->ChanType == GL_FLOAT);
    }

    ctx->_CurrentProgram = GL_FRAGMENT_PROGRAM_ARB; /* or NV, doesn't matter */

    run_program(ctx, span, 0, span->end);

    /* gl_FragData[] writes are color outputs too.  Without marking the span
     * as carrying shader-produced RGBA here, the generic span path restores
     * the interpolated fixed-function color over gl_FragData[0]. */
    if ((program->Base.OutputsWritten & (1 << FRAG_RESULT_COLR)) ||
	(program->Base.OutputsWritten >> FRAG_RESULT_DATA0)) {
	span->interpMask &= ~SPAN_RGBA;
	span->arrayMask |= SPAN_RGBA;
    }

    if (program->Base.OutputsWritten & (1 << FRAG_RESULT_DEPR)) {
	span->interpMask &= ~SPAN_Z;
	span->arrayMask |= SPAN_Z;
    }

    ctx->_CurrentProgram = 0;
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
