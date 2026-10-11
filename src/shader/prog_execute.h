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

#ifndef PROG_EXECUTE_H
#define PROG_EXECUTE_H


typedef void (*FetchTexelLodFunc)(GLcontext *ctx, const GLfloat texcoord[4],
				  GLfloat lambda, GLuint unit, GLfloat color[4]);

typedef void (*FetchTexelDerivFunc)(GLcontext *ctx, const GLfloat texcoord[4],
				    const GLfloat texdx[4],
				    const GLfloat texdy[4],
				    GLfloat lodBias,
				    GLuint unit, GLfloat color[4]);

/* Active samples, compacted by the invocation adapter. Null
 * derivatives select the ordinary LOD/bias contract for each coordinate. */
#define MAX_PROGRAM_TEXTURE_BATCH 32
typedef void (*FetchTexelsFunc)(GLcontext *ctx, GLuint unit, GLuint count,
    const GLfloat texcoords[][4], const GLfloat lodBias[],
    const GLfloat *texdx, const GLfloat *texdy, GLfloat colors[][4]);


/** The larger of VERT_RESULT_MAX, FRAG_RESULT_MAX */
#define MAX_PROGRAM_OUTPUTS VERT_RESULT_MAX


/**
 * Virtual machine state used during execution of vertex/fragment programs.
 */
struct gl_program_machine {
    const struct gl_program *CurProgram;

    /** Fragment Input attributes */
    GLfloat(*Attribs)[MAX_WIDTH][4];
    GLfloat(*DerivX)[4];
    GLfloat(*DerivY)[4];
    GLuint NumDeriv; /**< Max index into DerivX/Y arrays */
    GLuint CurElement; /**< Index into Attribs arrays */

    /** Vertex Input attribs */
    GLfloat VertAttribs[VERT_ATTRIB_MAX][4];

    GLfloat Temporaries[MAX_PROGRAM_TEMPS][4];
    GLfloat Outputs[MAX_PROGRAM_OUTPUTS][4];
    GLfloat(*EnvParams)[4];  /**< Vertex or Fragment env parameters */
    GLuint CondCodes[4];  /**< COND_* value for x/y/z/w */
    GLint AddressReg[MAX_PROGRAM_ADDRESS_REGS][4];

    GLuint CallStack[MAX_PROGRAM_CALL_DEPTH]; /**< For CAL/RET instructions */
    GLuint StackDepth; /**< Index/ptr to top of CallStack[] */

    /** Texture fetch functions */
    FetchTexelLodFunc FetchTexelLod;
    FetchTexelDerivFunc FetchTexelDeriv;
    FetchTexelsFunc FetchTexels;
    /* Larger batches use separate scratch from the usual 2-4 samples. */
    FetchTexelsFunc FetchTextureSpan;
};

extern GLboolean
_mesa_execute_program(GLcontext *ctx,
		      const struct gl_program *program,
		      struct gl_program_machine *machine);

/**
 * Pre-resolved straight-line program used by the software vertex pipeline.
 * The object is intentionally opaque: it is valid only while the machine
 * passed to _mesa_create_fast_program remains at the same address.
 */
struct gl_program_fast;

extern struct gl_program_fast *
_mesa_create_fast_program(GLcontext *ctx,
			  const struct gl_program *program,
			  struct gl_program_machine *machine);

extern void
_mesa_destroy_fast_program(struct gl_program_fast *program);

extern void
_mesa_prepare_fast_program(const struct gl_program_fast *program);

/* Active input attributes after preparing this draw's uniform snapshot.
 * Reject kernels that may use a VM fallback with different input needs. */
extern GLboolean
_mesa_fast_fragment_inputs(const struct gl_program_fast *program,
                           GLbitfield *inputs);

/* Proves the complete fragment result is its unmodified primary color,
 * with no discard or depth/other outputs. Raster state remains the caller's. */
extern GLboolean
_mesa_fast_fragment_copies_primary_color(const struct gl_program_fast *program);


/* Copy a proven pass-through or uniform color shader over a masked span.
 * All raster tests and framebuffer operations remain with the caller. */
extern GLboolean
_mesa_execute_fast_fragment_span(const struct gl_program_fast *program,
    GLfloat (*attribs)[MAX_WIDTH][4], const GLubyte *mask,
    GLuint start, GLuint end);

/* Execute complete color kernels from already interpolated attributes.
 * Sampler callbacks must be prepared for this draw. Rejection occurs before
 * writing colors; quad derivatives and other outputs use their old paths. */
extern GLboolean
_mesa_kernel_fragment_span_supported(const struct gl_program_fast *program);

extern GLboolean
_mesa_execute_kernel_fragment_span(const struct gl_program_fast *program,
    GLfloat (*attribs)[MAX_WIDTH][4], GLfloat (*derivX)[4], GLfloat (*derivY)[4],
    GLfloat facing, const GLubyte *mask, GLuint start, GLuint end);

enum mesa_constant_input {
    MESA_CONSTANT_REJECT,
    MESA_CONSTANT_VALUE,
    MESA_CONSTANT_ZERO_SIGN
};

/* derivative is 0 for an input, 1 for DDX, or 2 for DDY. VALUE proves a
 * bitwise invariant input; ZERO_SIGN proves a zero whose sign may vary.
 * The latter is usable only if every sign assignment gives identical
 * output. Rejection leaves framebuffer state alone. */
typedef enum mesa_constant_input (*FetchConstantFragmentInput)(void *data,
    GLuint attribute, GLuint component, GLuint derivative, GLfloat *value);

extern GLboolean
_mesa_execute_constant_fragment(const struct gl_program_fast *program,
    FetchConstantFragmentInput fetch, void *data, GLfloat color[4]);

/* Raw perspective numerators and reciprocal-W planes for a horizontal
 * span. available names attributes whose planes the caller initialized;
 * facing supplies the GLSL boolean in FOGC.y. Built-in color, fog and
 * window-coordinate inputs retain their separate interpolation contracts. */
struct gl_fragment_span_inputs {
    const GLfloat (*start)[4];
    const GLfloat (*stepX)[4];
    const GLfloat (*stepY)[4];
    GLbitfield available;
    GLfloat facing;
};

/* Gather independent short spans into the existing four-lane scratch.
 * The draw and its prepared uniform snapshot must remain fixed until flush.
 * Only pure color kernels with generic inputs and analytic derivatives are
 * accepted; textures, spatial quads and legacy input contracts are excluded.
 * No other invocation may overwrite kernel scratch between gather and flush. */
extern GLboolean
_mesa_fragment_packet_supported(const struct gl_program_fast *program,
                                 GLbitfield available);

extern void
_mesa_gather_fragment_packet_lane(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, GLuint lane);

/* Supply column zero, one or two with the ordinary span's repeated-add
 * interpolation. Only active input components are loaded or advanced. */
extern void
_mesa_gather_fragment_packet_column(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, GLuint lane, GLuint column);

extern void
_mesa_execute_fragment_packet(const struct gl_program_fast *program,
                              GLuint count, GLfloat colors[4][4]);

/* Capture an already prepared pure-color packet program. Uniform values,
 * active input bindings and executable code survive changes to, or deletion
 * of, the source program, adapter and GL context. No live context, source
 * program or adapter pointers remain. Keep the source alive during capture.
 * Capture must not overlap preparation or mutation of the source.
 * Rejection or allocation failure returns NULL without changing the source.
 *
 * Each snapshot also owns reusable invocation scratch. Use distinct captures
 * or clones for simultaneous execution; their frozen draw state is identical.
 * Gather lanes 0..count-1 before execution, with count in [1,4]. Each span
 * must supply the captured input planes and reciprocal W. Supply the
 * floating-point environment used by the submitting draw. A live snapshot
 * can be cloned while executing: cloning reads only its frozen draw state.
 * Keep that snapshot alive until cloning and its own execution complete. */
struct gl_fragment_snapshot;
extern struct gl_fragment_snapshot *
_mesa_capture_fragment_snapshot(const struct gl_program_fast *source,
                                GLbitfield available);
extern struct gl_fragment_snapshot *
_mesa_clone_fragment_snapshot(const struct gl_fragment_snapshot *source);
extern size_t
_mesa_fragment_snapshot_size(const struct gl_fragment_snapshot *snapshot);
extern void
_mesa_destroy_fragment_snapshot(struct gl_fragment_snapshot *snapshot);
extern void
_mesa_snapshot_fragment_lane(struct gl_fragment_snapshot *snapshot,
    const struct gl_fragment_span_inputs *span, GLuint lane);

extern void
_mesa_snapshot_fragment_column(struct gl_fragment_snapshot *snapshot,
    const struct gl_fragment_span_inputs *span, GLuint lane, GLuint column);
extern void
_mesa_execute_fragment_snapshot(struct gl_fragment_snapshot *snapshot,
                                GLuint count, GLfloat colors[4][4]);
/* Contiguous spans retain the ordinary repeated-add interpolation sequence.
 * Captured admission proves the active planes; masked colors stay untouched. */
extern void
_mesa_execute_fragment_snapshot_span(struct gl_fragment_snapshot *snapshot,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4]);

/* Execute color-only kernels directly from planes, including texture stages.
 * The caller initializes the associated machine's sampler callbacks and
 * derivative planes for this span. Rejection leaves colors untouched. */
extern GLboolean
_mesa_execute_interpolated_fragment_span(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4]);

/* Directly sample bounded spans for proven texture-result kernels, with
 * the same interpolation and rejection contract as the general adapter. */
extern GLboolean
_mesa_execute_texture_fragment_span(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4]);

/* Stage several independent arithmetic/texture packets together, using
 * adapter-owned bounded scratch and the same span interpolation contract. */
extern GLboolean
_mesa_execute_texture_fragment_blocks(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4]);

/* Spatial quads include uncovered helper invocations. Lane coordinates
 * are (0,0), (1,0), (0,1), (1,1); the caller alone applies coverage when
 * storing outputs. A zero input mask means no quad adapter is needed. */
extern GLbitfield
_mesa_fast_fragment_quad_inputs(const struct gl_program_fast *program);

extern GLboolean
_mesa_execute_fast_fragment_quad(const struct gl_program_fast *program,
    const GLfloat inputs[FRAG_ATTRIB_MAX][4][4],
    GLfloat outputs[4][FRAG_RESULT_MAX][4]);

extern GLboolean
_mesa_execute_fast_program(const struct gl_program_fast *program);

/**
 * Report whether a pre-resolved fragment program can execute four fragments
 * at a time in the software rasterizer's SIMD span path.
 */
extern GLboolean
_mesa_fast_fragment_simd_supported(const struct gl_program_fast *program);

/**
 * Execute one four-fragment group from the retained fragment machine.
 *
 * columns names four active elements in machine->Attribs.  Results are
 * returned lane-major as RGBA values from FRAG_RESULT_COLR.  GL_FALSE means
 * the caller must execute the same fragments with the scalar VM.
 */
extern GLboolean
_mesa_execute_fast_fragment_program_simd(
	const struct gl_program_fast *program,
	const GLuint columns[4],
	GLfloat output[4][4]);

/* Complete outputs proven identical across this batch. Missing inputs are
 * conservatively varying. Clip positions always retain writable per-vertex
 * storage; callers must preserve the downstream contract for other outputs.
 * count determines whether scalar tails can change the arithmetic contract. */
extern GLbitfield
_mesa_fast_vertex_constant_outputs(const struct gl_program_fast *program,
    GLuint count, GLuint numInputs, const GLuint *inputAttributes,
    const GLuint *inputStrides);

/**
 * Execute the largest four-vertex prefix of a straight-line fast program.
 *
 * Input and output strides are byte strides. Zero output strides require
 * the constant-output proof above and write just one vector. The returned
 * count is the number of vertices written; callers retain the scalar path
 * for any tail or programs that cannot be executed in lockstep.
 */
extern GLuint
_mesa_execute_fast_program_batch(
	const struct gl_program_fast *program,
	GLuint count,
	GLuint numInputs,
	const GLuint *inputAttributes,
	const GLuint *inputSizes,
	const GLuint *inputStrides,
	const GLubyte *const *inputData,
	GLuint numOutputs,
	const GLuint *outputAttributes,
	GLubyte *const *outputData,
	const GLuint *outputStrides);


#endif /* PROG_EXECUTE_H */

/*
 * Local Variables:
 * tab-width: 8
 * mode: C
 * indent-tabs-mode: t
 * c-file-style: "stroustrup"
 * End:
 * ex: shiftwidth=4 tabstop=8
 */
