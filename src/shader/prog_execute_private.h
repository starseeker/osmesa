/* SPDX-License-Identifier: MIT
 * Internal decoded operand layouts shared by the VM and vertex plans.
 */
#ifndef PROG_EXECUTE_PRIVATE_H
#define PROG_EXECUTE_PRIVATE_H
#include "mtypes.h"
#include "prog_instruction.h"

#if defined(__SSE2__) || defined(_M_X64) || \
    (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define MESA_FAST_PROGRAM_SIMD 1
#else
#define MESA_FAST_PROGRAM_SIMD 0
#endif

#define FAST_BATCH_WIDTH 4

enum gl_fast_source_binding {
    FAST_SOURCE_BOUND,
    FAST_SOURCE_ENV_RELATIVE,
    FAST_SOURCE_PARAM_RELATIVE,
    FAST_SOURCE_FRAGMENT_INPUT
};

/*
 * The general interpreter accepts the full ARB/NV/GLSL program model.
 * Software shaders spend much of their time repeatedly resolving that
 * model's register files, however. Straight-line GLSL emitted by slang is a
 * much smaller problem: resolve its source and destination registers once per
 * context adapter, retaining access kinds, swizzles and write masks in the
 * hot loop. Fragment input arrays and relative parameters remain live.
 */
struct gl_fast_source {
    const GLfloat *value;
    const struct prog_src_register *original;
    GLubyte component[4];
    GLubyte modifiers;
    GLubyte file;
    GLubyte binding; /* enum gl_fast_source_binding */
    GLint index;
    GLuint simdOffset;
};

struct gl_fast_instruction {
    gl_inst_opcode opcode;
    struct gl_fast_source source[3];
    GLfloat *destination;
    GLuint writeMask;
    GLubyte destinationFile;
    GLint destinationIndex;
    GLuint condUpdate;
    GLuint condMask;
    GLuint condSwizzle;
    GLuint branchTarget;
};

struct fast_vertex_transform_plan;
/* The caller has validated these decoded ARB vertex instructions for packet
 * execution, including unconditional destinations and no saturation. */
struct fast_vertex_transform_plan *
_mesa_create_vertex_transforms(const struct gl_fast_instruction *instructions,
                               GLuint count);
GLbitfield
_mesa_vertex_transform_constant_outputs(
    const struct fast_vertex_transform_plan *plan, GLuint count,
    GLbitfield varyingInputs);
GLuint
_mesa_vertex_transform_batch(
    const struct fast_vertex_transform_plan *plan, GLuint count,
    GLuint numInputs, const GLuint *inputAttributes, const GLuint *inputSizes,
    const GLuint *inputStrides, const GLubyte *const *inputData,
    GLuint numOutputs, const GLuint *outputAttributes,
    GLubyte *const *outputData, const GLuint *outputStrides);

#endif
