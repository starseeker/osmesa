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

/**
 * \file prog_execute.c
 * Software interpreter for vertex/fragment programs.
 * \author Brian Paul
 */

/*
 * NOTE: we do everything in single-precision floating point; we don't
 * currently observe the single/half/fixed-precision qualifiers.
 *
 */


#include "glheader.h"
#include "colormac.h"
#include "context.h"
#include "program.h"
#include "prog_execute.h"
#include "prog_instruction.h"
#include "prog_parameter.h"
#include "prog_print.h"
#include "slang_library_noise.h"
#include "prog_kernel.h"
#include <stddef.h>
#include <float.h>

#include "prog_execute_private.h"


/* debug predicate */
#define DEBUG_PROG 0


/**
 * Set x to positive or negative infinity.
 */
#define SET_POS_INFINITY(x)  ( x = INFINITY )
#define SET_NEG_INFINITY(x)  ( x = -INFINITY )

static const GLfloat ZeroVec[4] = { 0.0F, 0.0F, 0.0F, 0.0F };

/**
 * Return a pointer to the 4-element float vector specified by the given
 * source register.
 */
static INLINE const GLfloat *
get_register_pointer(const struct prog_src_register *source,
		     const struct gl_program_machine *machine)
{
    if (source->RelAddr) {
	const GLint reg = source->Index + machine->AddressReg[0][0];
	if (source->File == PROGRAM_ENV_PARAM)
	    if (reg < 0 || reg >= MAX_PROGRAM_ENV_PARAMS)
		return ZeroVec;
	    else
		return machine->EnvParams[reg];
	else {
	    const struct gl_program_parameter_list *params;
	    ASSERT(source->File == PROGRAM_LOCAL_PARAM ||
		   source->File == PROGRAM_STATE_VAR ||
		   source->File == PROGRAM_CONSTANT ||
		   source->File == PROGRAM_UNIFORM ||
		   source->File == PROGRAM_NAMED_PARAM);
	    params = machine->CurProgram->Parameters;
	    if (reg < 0 || (GLuint)reg >= params->NumParameters)
		return ZeroVec;
	    else
		return params->ParameterValues[reg];
	}
    }

    switch (source->File) {
	case PROGRAM_TEMPORARY:
	    ASSERT(source->Index < MAX_PROGRAM_TEMPS);
	    return machine->Temporaries[source->Index];

	case PROGRAM_INPUT:
	    if (machine->CurProgram->Target == GL_VERTEX_PROGRAM_ARB) {
		ASSERT(source->Index < VERT_ATTRIB_MAX);
		return machine->VertAttribs[source->Index];
	    } else {
		ASSERT(source->Index < FRAG_ATTRIB_MAX);
		return machine->Attribs[source->Index][machine->CurElement];
	    }

	case PROGRAM_OUTPUT:
	    ASSERT(source->Index < MAX_PROGRAM_OUTPUTS);
	    return machine->Outputs[source->Index];

	case PROGRAM_LOCAL_PARAM:
	    ASSERT(source->Index < MAX_PROGRAM_LOCAL_PARAMS);
	    return machine->CurProgram->LocalParams[source->Index];

	case PROGRAM_ENV_PARAM:
	    ASSERT(source->Index < MAX_PROGRAM_ENV_PARAMS);
	    return machine->EnvParams[source->Index];

	case PROGRAM_STATE_VAR:
	/* Fallthrough */
	case PROGRAM_CONSTANT:
	/* Fallthrough */
	case PROGRAM_UNIFORM:
	/* Fallthrough */
	case PROGRAM_NAMED_PARAM:
	    ASSERT(source->Index <
		   (GLint) machine->CurProgram->Parameters->NumParameters);
	    return machine->CurProgram->Parameters->ParameterValues[source->Index];

	default:
	    _mesa_problem(NULL,
			  "Invalid input register file %d in get_register_pointer()",
			  source->File);
	    return NULL;
    }
}

/**
 * Fetch a 4-element float vector from the given source register.
 * Apply swizzling and negating as needed.
 */
static void
fetch_vector4(const struct prog_src_register *source,
	      const struct gl_program_machine *machine, GLfloat result[4])
{
    const GLfloat *src = get_register_pointer(source, machine);
    ASSERT(src);

    if (source->Swizzle == SWIZZLE_NOOP) {
	/* no swizzling */
	COPY_4V(result, src);
    } else {
	ASSERT(GET_SWZ(source->Swizzle, 0) <= 3);
	ASSERT(GET_SWZ(source->Swizzle, 1) <= 3);
	ASSERT(GET_SWZ(source->Swizzle, 2) <= 3);
	ASSERT(GET_SWZ(source->Swizzle, 3) <= 3);
	result[0] = src[GET_SWZ(source->Swizzle, 0)];
	result[1] = src[GET_SWZ(source->Swizzle, 1)];
	result[2] = src[GET_SWZ(source->Swizzle, 2)];
	result[3] = src[GET_SWZ(source->Swizzle, 3)];
    }

    if (source->NegateBase) {
	result[0] = -result[0];
	result[1] = -result[1];
	result[2] = -result[2];
	result[3] = -result[3];
    }
    if (source->Abs) {
	result[0] = FABSF(result[0]);
	result[1] = FABSF(result[1]);
	result[2] = FABSF(result[2]);
	result[3] = FABSF(result[3]);
    }
    if (source->NegateAbs) {
	result[0] = -result[0];
	result[1] = -result[1];
	result[2] = -result[2];
	result[3] = -result[3];
    }
}


/**
 * Fetch the derivative with respect to X or Y for the given register.
 * XXX this currently only works for fragment program input attribs.
 */
static void
fetch_vector4_deriv(GLcontext * ctx,
		    const struct prog_src_register *source,
		    const struct gl_program_machine *machine,
		    char xOrY, GLfloat result[4])
{
    if (source->File == PROGRAM_INPUT && (GLuint)source->Index < machine->NumDeriv) {
	const GLint col = machine->CurElement;
	const GLfloat w = machine->Attribs[FRAG_ATTRIB_WPOS][col][3];
	const GLfloat invQ = 1.0f / w;
	const GLfloat dwdx = machine->DerivX[FRAG_ATTRIB_WPOS][3];
	const GLfloat dwdy = machine->DerivY[FRAG_ATTRIB_WPOS][3];
	GLfloat deriv[4];

	if (xOrY == 'X') {
	    deriv[0] = (machine->DerivX[source->Index][0] -
			machine->Attribs[source->Index][col][0] * dwdx) * invQ;
	    deriv[1] = (machine->DerivX[source->Index][1] -
			machine->Attribs[source->Index][col][1] * dwdx) * invQ;
	    deriv[2] = (machine->DerivX[source->Index][2] -
			machine->Attribs[source->Index][col][2] * dwdx) * invQ;
	    deriv[3] = (machine->DerivX[source->Index][3] -
			machine->Attribs[source->Index][col][3] * dwdx) * invQ;
	} else {
	    deriv[0] = (machine->DerivY[source->Index][0] -
			machine->Attribs[source->Index][col][0] * dwdy) * invQ;
	    deriv[1] = (machine->DerivY[source->Index][1] -
			machine->Attribs[source->Index][col][1] * dwdy) * invQ;
	    deriv[2] = (machine->DerivY[source->Index][2] -
			machine->Attribs[source->Index][col][2] * dwdy) * invQ;
	    deriv[3] = (machine->DerivY[source->Index][3] -
			machine->Attribs[source->Index][col][3] * dwdy) * invQ;
	}

	result[0] = deriv[GET_SWZ(source->Swizzle, 0)];
	result[1] = deriv[GET_SWZ(source->Swizzle, 1)];
	result[2] = deriv[GET_SWZ(source->Swizzle, 2)];
	result[3] = deriv[GET_SWZ(source->Swizzle, 3)];

	if (source->NegateBase) {
	    result[0] = -result[0];
	    result[1] = -result[1];
	    result[2] = -result[2];
	    result[3] = -result[3];
	}
	if (source->Abs) {
	    result[0] = FABSF(result[0]);
	    result[1] = FABSF(result[1]);
	    result[2] = FABSF(result[2]);
	    result[3] = FABSF(result[3]);
	}
	if (source->NegateAbs) {
	    result[0] = -result[0];
	    result[1] = -result[1];
	    result[2] = -result[2];
	    result[3] = -result[3];
	}
    } else {
	ASSIGN_4V(result, 0.0, 0.0, 0.0, 0.0);
    }
}


/**
 * As above, but only return result[0] element.
 */
static void
fetch_vector1(const struct prog_src_register *source,
	      const struct gl_program_machine *machine, GLfloat result[4])
{
    const GLfloat *src = get_register_pointer(source, machine);
    ASSERT(src);

    result[0] = src[GET_SWZ(source->Swizzle, 0)];

    if (source->NegateBase) {
	result[0] = -result[0];
    }
    if (source->Abs) {
	result[0] = FABSF(result[0]);
    }
    if (source->NegateAbs) {
	result[0] = -result[0];
    }
}


/**
 * Fetch texel from texture.  Use partial derivatives when possible.
 */
static INLINE void
fetch_texel(GLcontext *ctx,
	    const struct gl_program_machine *machine,
	    const struct prog_instruction *inst,
	    const GLfloat texcoord[4], GLfloat lodBias,
	    GLfloat color[4])
{
    /* Note: we only have the right derivatives for fragment input attribs.
     */
    if (machine->NumDeriv > 0 &&
	inst->SrcReg[0].File == PROGRAM_INPUT &&
	inst->SrcReg[0].Index == FRAG_ATTRIB_TEX0 + (GLint)inst->TexSrcUnit) {
	/* simple texture fetch for which we should have derivatives */
	GLuint attr = inst->SrcReg[0].Index;
	machine->FetchTexelDeriv(ctx, texcoord,
				 machine->DerivX[attr],
				 machine->DerivY[attr],
				 lodBias,
				 inst->TexSrcUnit, color);
    } else {
	machine->FetchTexelLod(ctx, texcoord, lodBias,
			       inst->TexSrcUnit, color);
    }
}


/**
 * Test value against zero and return GT, LT, EQ or UN if NaN.
 */
static INLINE GLuint
generate_cc(float value)
{
    if (value != value)
	return COND_UN;           /* NaN */
    if (value > 0.0F)
	return COND_GT;
    if (value < 0.0F)
	return COND_LT;
    return COND_EQ;
}


/**
 * Test if the ccMaskRule is satisfied by the given condition code.
 * Used to mask destination writes according to the current condition code.
 */
static INLINE GLboolean
test_cc(GLuint condCode, GLuint ccMaskRule)
{
    switch (ccMaskRule) {
	case COND_EQ:
	    return (condCode == COND_EQ);
	case COND_NE:
	    return (condCode != COND_EQ);
	case COND_LT:
	    return (condCode == COND_LT);
	case COND_GE:
	    return (condCode == COND_GT || condCode == COND_EQ);
	case COND_LE:
	    return (condCode == COND_LT || condCode == COND_EQ);
	case COND_GT:
	    return (condCode == COND_GT);
	case COND_TR:
	    return GL_TRUE;
	case COND_FL:
	    return GL_FALSE;
	default:
	    return GL_TRUE;
    }
}


/**
 * Evaluate the 4 condition codes against a predicate and return GL_TRUE
 * or GL_FALSE to indicate result.
 */
static INLINE GLboolean
eval_condition(const struct gl_program_machine *machine,
	       const struct prog_instruction *inst)
{
    const GLuint swizzle = inst->DstReg.CondSwizzle;
    const GLuint condMask = inst->DstReg.CondMask;
    if (test_cc(machine->CondCodes[GET_SWZ(swizzle, 0)], condMask) ||
	test_cc(machine->CondCodes[GET_SWZ(swizzle, 1)], condMask) ||
	test_cc(machine->CondCodes[GET_SWZ(swizzle, 2)], condMask) ||
	test_cc(machine->CondCodes[GET_SWZ(swizzle, 3)], condMask)) {
	return GL_TRUE;
    } else {
	return GL_FALSE;
    }
}



/**
 * Store 4 floats into a register.  Observe the instructions saturate and
 * set-condition-code flags.
 */
static void
store_vector4(const struct prog_instruction *inst,
	      struct gl_program_machine *machine, const GLfloat value[4])
{
    const struct prog_dst_register *dest = &(inst->DstReg);
    const GLboolean clamp = inst->SaturateMode == SATURATE_ZERO_ONE;
    GLfloat *dstReg;
    GLfloat clampedValue[4];
    GLuint writeMask = dest->WriteMask;

    switch (dest->File) {
	case PROGRAM_OUTPUT:
	    ASSERT(dest->Index < MAX_PROGRAM_OUTPUTS);
	    dstReg = machine->Outputs[dest->Index];
	    break;
	case PROGRAM_TEMPORARY:
	    ASSERT(dest->Index < MAX_PROGRAM_TEMPS);
	    dstReg = machine->Temporaries[dest->Index];
	    break;
	case PROGRAM_WRITE_ONLY:
	    return;
	default:
	    _mesa_problem(NULL, "bad register file in store_vector4(fp)");
	    return;
    }

#if 0
    if (value[0] > 1.0e10 ||
	IS_INF_OR_NAN(value[0]) ||
	IS_INF_OR_NAN(value[1]) ||
	IS_INF_OR_NAN(value[2]) || IS_INF_OR_NAN(value[3]))
	printf("store %g %g %g %g\n", value[0], value[1], value[2], value[3]);
#endif

    if (clamp) {
	clampedValue[0] = CLAMP(value[0], 0.0F, 1.0F);
	clampedValue[1] = CLAMP(value[1], 0.0F, 1.0F);
	clampedValue[2] = CLAMP(value[2], 0.0F, 1.0F);
	clampedValue[3] = CLAMP(value[3], 0.0F, 1.0F);
	value = clampedValue;
    }

    if (dest->CondMask != COND_TR) {
	/* condition codes may turn off some writes */
	if (writeMask & WRITEMASK_X) {
	    if (!test_cc(machine->CondCodes[GET_SWZ(dest->CondSwizzle, 0)],
			 dest->CondMask))
		writeMask &= ~WRITEMASK_X;
	}
	if (writeMask & WRITEMASK_Y) {
	    if (!test_cc(machine->CondCodes[GET_SWZ(dest->CondSwizzle, 1)],
			 dest->CondMask))
		writeMask &= ~WRITEMASK_Y;
	}
	if (writeMask & WRITEMASK_Z) {
	    if (!test_cc(machine->CondCodes[GET_SWZ(dest->CondSwizzle, 2)],
			 dest->CondMask))
		writeMask &= ~WRITEMASK_Z;
	}
	if (writeMask & WRITEMASK_W) {
	    if (!test_cc(machine->CondCodes[GET_SWZ(dest->CondSwizzle, 3)],
			 dest->CondMask))
		writeMask &= ~WRITEMASK_W;
	}
    }

    if (writeMask & WRITEMASK_X)
	dstReg[0] = value[0];
    if (writeMask & WRITEMASK_Y)
	dstReg[1] = value[1];
    if (writeMask & WRITEMASK_Z)
	dstReg[2] = value[2];
    if (writeMask & WRITEMASK_W)
	dstReg[3] = value[3];

    if (inst->CondUpdate) {
	if (writeMask & WRITEMASK_X)
	    machine->CondCodes[0] = generate_cc(value[0]);
	if (writeMask & WRITEMASK_Y)
	    machine->CondCodes[1] = generate_cc(value[1]);
	if (writeMask & WRITEMASK_Z)
	    machine->CondCodes[2] = generate_cc(value[2]);
	if (writeMask & WRITEMASK_W)
	    machine->CondCodes[3] = generate_cc(value[3]);
#if DEBUG_PROG
	printf("CondCodes=(%s,%s,%s,%s) for:\n",
	       _mesa_condcode_string(machine->CondCodes[0]),
	       _mesa_condcode_string(machine->CondCodes[1]),
	       _mesa_condcode_string(machine->CondCodes[2]),
	       _mesa_condcode_string(machine->CondCodes[3]));
#endif
    }
}

#if MESA_FAST_PROGRAM_SIMD
/* Four invocations are held component-major. Keep these layouts available to
 * the plan compiler so register-file addresses need not be reconstructed
 * for every operand of every packet. Offsets never capture a stack pointer. */
struct gl_fast_vertex_simd_machine {
    __m128 inputs[VERT_ATTRIB_MAX][4];
    __m128 temporaries[MAX_PROGRAM_TEMPS][4];
    __m128 outputs[MAX_PROGRAM_OUTPUTS][4];
};

struct gl_fast_fragment_simd_machine {
    __m128 inputs[FRAG_ATTRIB_MAX][4];
    __m128 temporaries[MAX_PROGRAM_TEMPS][4];
    __m128 outputs[MAX_PROGRAM_OUTPUTS][4];
    __m128 conditionValues[4];
    GLubyte temporaryValid[MAX_PROGRAM_TEMPS];
    GLubyte outputValid[MAX_PROGRAM_OUTPUTS];
};
#endif

/* Uniforms retain their live scalar pointer. Only packet register files
 * receive a byte offset into the invocation-local SIMD machine. */
static GLuint
fast_simd_source_offset(GLenum target, GLuint file, GLint index)
{
#if MESA_FAST_PROGRAM_SIMD
    const GLboolean vertex = target == GL_VERTEX_PROGRAM_ARB;
    if (index >= 0) switch (file) {
    case PROGRAM_INPUT:
        if (index < (vertex ? (GLint) VERT_ATTRIB_MAX : (GLint) FRAG_ATTRIB_MAX))
            return (vertex ? offsetof(struct gl_fast_vertex_simd_machine, inputs) :
                             offsetof(struct gl_fast_fragment_simd_machine, inputs)) +
                index * 4 * sizeof(__m128);
        break;
    case PROGRAM_TEMPORARY:
        if (index < MAX_PROGRAM_TEMPS)
            return (vertex ? offsetof(struct gl_fast_vertex_simd_machine, temporaries) :
                             offsetof(struct gl_fast_fragment_simd_machine, temporaries)) +
                index * 4 * sizeof(__m128);
        break;
    case PROGRAM_OUTPUT:
        if (index < MAX_PROGRAM_OUTPUTS)
            return (vertex ? offsetof(struct gl_fast_vertex_simd_machine, outputs) :
                             offsetof(struct gl_fast_fragment_simd_machine, outputs)) +
                index * 4 * sizeof(__m128);
        break;
    default: break;
    }
#else
    (void) target;
    (void) file;
    (void) index;
#endif
    return ~0u;
}

struct fast_span_binding {
    GLuint attribute, component;
    GLuint value[3];
};

/* Only the mapping belongs to a program. Planes, facing and invariance
 * proofs belong to the current span and must never survive its draw. */
struct fast_span_plan {
    GLuint count, facing;
    struct fast_span_binding inputs[FRAG_ATTRIB_MAX * 4];
};

/* Default bindings alias the immutable kernel. Conditional bindings own
 * compact lists refreshed from this adapter's uniform snapshot, never
 * from another context sharing the same compiled code. */
struct fast_kernel_inputs {
    const struct mesa_kernel_input *groups;
    const GLuint *values;
    GLuint groupCount, count;
    GLboolean derivatives;
};

struct gl_program_fast {
    struct gl_fast_instruction *instructions;
    struct gl_program_machine *machine;
    GLuint count;
    GLboolean batchSupported;
    GLboolean kernelVertexInputs;
    GLboolean vertexOutputPlans;
    GLboolean kernelVertexStores;
    GLboolean kernelNativeVertex;
    GLboolean fragmentSimdSupported;
    GLboolean kernelNativeSpan;
    GLboolean kernelNativeSpanTail;
    GLboolean kernelNativeSpanInit;
    GLboolean kernelNativePacketInputs;
    GLbitfield fragmentInputMask;
    const struct mesa_kernel *kernel;
    struct mesa_kernel_cache_entry *kernelCache;
    GLfloat (*kernelValues)[4];
    GLboolean kernelFragmentBatch;
    GLboolean kernelNativeFragment;
    GLboolean kernelGatherSpan;
    GLboolean kernelTextureSpan;
    struct fast_kernel_inputs kernelInputs;
    struct fast_kernel_inputs *kernelActiveInputs;
    struct fast_span_plan *kernelSpanPlan;
    GLfloat (*kernelBlockValues)[4];
    GLuint kernelBlockPackets;
    GLcontext *ctx;
    struct fast_vertex_transform_plan *vertexTransforms;
};

static INLINE const struct fast_kernel_inputs *
fast_kernel_input_bindings(const struct gl_program_fast *program)
{
    return program->kernelActiveInputs ? program->kernelActiveInputs :
                                        &program->kernelInputs;
}

static struct fast_kernel_inputs *
fast_create_input_bindings(const struct mesa_kernel *k)
{
    struct fast_kernel_inputs *plan;
    struct mesa_kernel_input *groups;
    GLuint *values, step;
    if (!k->guards) return NULL;
    for (step = 0; step < k->input_count; ++step)
        if (k->guards[k->schedule[k->uniform_count + step]] != MESA_KERNEL_NONE)
            break;
    if (step == k->input_count) return NULL;
    plan = (struct fast_kernel_inputs *) malloc(sizeof(*plan) +
        k->input_group_count * sizeof(*groups) + k->input_count * sizeof(*values));
    if (!plan) return NULL;
    groups = (struct mesa_kernel_input *) (plan + 1);
    values = (GLuint *) (groups + k->input_group_count);
    memcpy(groups, k->input_groups, k->input_group_count * sizeof(*groups));
    memcpy(values, k->schedule + k->uniform_count, k->input_count * sizeof(*values));
    plan->groups = groups;
    plan->values = values;
    plan->groupCount = k->input_group_count;
    plan->count = k->input_count;
    plan->derivatives = k->derivatives;
    return plan;
}

static void
fast_prepare_input_bindings(const struct gl_program_fast *program)
{
    const struct mesa_kernel *k = program->kernel;
    struct fast_kernel_inputs *plan = program->kernelActiveInputs;
    struct mesa_kernel_input *groups = (struct mesa_kernel_input *) (plan + 1);
    GLuint *values = (GLuint *) (groups + k->input_group_count);
    GLuint group, c, step;
    plan->count = plan->groupCount = 0;
    plan->derivatives = GL_FALSE;
    /* Test demand once per draw, not once per invocation. Input groups
     * may lose individual components or disappear entirely; retain the
     * original ordering for scalar loads and vector transposes alike. */
    for (step = 0; step < k->input_count; ++step) {
        const GLuint value = k->schedule[k->uniform_count + step];
        const GLuint guard = k->guards[value];
        if (guard == MESA_KERNEL_NONE || program->kernelValues[guard][0] != 0.0f)
            values[plan->count++] = value;
    }
    for (group = 0; group < k->input_group_count; ++group) {
        struct mesa_kernel_input input = k->input_groups[group];
        GLboolean live = GL_FALSE;
        for (c = 0; c < 4; ++c) {
            GLuint guard;
            if (input.value[c] == MESA_KERNEL_NONE) continue;
            guard = k->guards[input.value[c]];
            if (guard != MESA_KERNEL_NONE && program->kernelValues[guard][0] == 0.0f)
                input.value[c] = MESA_KERNEL_NONE;
            else
                live = GL_TRUE;
        }
        if (live) {
            groups[plan->groupCount++] = input;
            if (input.op != MESA_K_INPUT) plan->derivatives = GL_TRUE;
        }
    }
}

static GLboolean
fast_bind_span_plan(struct fast_span_plan *plan,
                    const struct fast_kernel_inputs *inputs)
{
    GLuint binding[FRAG_ATTRIB_MAX][4];
    GLuint group, c;
    plan->count = 0;
    plan->facing = MESA_KERNEL_NONE;
    memset(binding, 0xff, sizeof(binding));
    /* Preserve first-encounter order and share one numerator between an
     * input value and its analytic derivatives, just as the span binder
     * does. The adapter owns this plan and discards it on program changes. */
    for (group = 0; group < inputs->groupCount; ++group) {
        const struct mesa_kernel_input *input = inputs->groups + group;
        const GLuint attr = input->attribute;
        const GLuint kind = input->op - MESA_K_INPUT;
        if (attr >= FRAG_ATTRIB_MAX || kind > 2) return GL_FALSE;
        for (c = 0; c < 4; ++c) {
            GLuint slot;
            if (input->value[c] == MESA_KERNEL_NONE) continue;
            if (attr == FRAG_ATTRIB_FOGC && c == 1 && !kind) {
                plan->facing = input->value[c];
                continue;
            }
            if (attr < FRAG_ATTRIB_TEX0) return GL_FALSE;
            slot = binding[attr][c];
            if (slot == MESA_KERNEL_NONE) {
                struct fast_span_binding *leaf = plan->inputs + plan->count;
                slot = plan->count++;
                binding[attr][c] = slot;
                leaf->attribute = attr;
                leaf->component = c;
                memset(leaf->value, 0xff, sizeof(leaf->value));
            }
            plan->inputs[slot].value[kind] = input->value[c];
        }
    }
    return GL_TRUE;
}

static struct fast_span_plan *
fast_create_span_plan(const struct gl_program_fast *program)
{
    const struct mesa_kernel *k = program->kernel;
    struct fast_span_plan *plan;
    GLuint c;
    if (k->quad || k->output_count != 1 ||
        k->output_attributes[0] != FRAG_RESULT_COLR)
        return NULL;
    for (c = 0; c < 4; ++c)
        if (k->output[FRAG_RESULT_COLR][c] == MESA_KERNEL_NONE)
            return NULL;
    plan = (struct fast_span_plan *) malloc(sizeof(*plan));
    if (plan && !fast_bind_span_plan(plan, &program->kernelInputs)) {
        free(plan);
        return NULL;
    }
    return plan;
}

static GLboolean
fast_opcode_supported(gl_inst_opcode opcode)
{
    switch (opcode) {
	case OPCODE_ABS:
	case OPCODE_ADD:
	case OPCODE_ARL:
	case OPCODE_BGNLOOP:
	case OPCODE_BGNSUB:
	case OPCODE_BRK:
	case OPCODE_CAL:
	case OPCODE_DDX:
	case OPCODE_DDY:
	case OPCODE_DP3:
	case OPCODE_DP4:
	case OPCODE_ELSE:
	case OPCODE_END:
	case OPCODE_ENDIF:
	case OPCODE_ENDLOOP:
	case OPCODE_ENDSUB:
	case OPCODE_FLR:
	case OPCODE_FRC:
	case OPCODE_IF:
	case OPCODE_INT:
	case OPCODE_MAD:
	case OPCODE_MAX:
	case OPCODE_MIN:
	case OPCODE_MOV:
	case OPCODE_MUL:
	case OPCODE_NOP:
	case OPCODE_POW:
	case OPCODE_RCP:
	case OPCODE_RET:
	case OPCODE_RSQ:
	case OPCODE_SEQ:
	case OPCODE_SGE:
	case OPCODE_SGT:
	case OPCODE_SLE:
	case OPCODE_SLT:
	case OPCODE_SNE:
	case OPCODE_SUB:
	case OPCODE_XPD:
	    return GL_TRUE;
	default:
	    return GL_FALSE;
    }
}

/* Control flow and condition-code updates are invocation-local and therefore
 * cannot share one lockstep program counter.  Straight-line arithmetic is the
 * common generated GLSL vertex-shader case and is safe to execute four
 * vertices at a time. */
static GLboolean
fast_batch_opcode_supported(gl_inst_opcode opcode)
{
    switch (opcode) {
	case OPCODE_ABS:
	case OPCODE_ADD:
	case OPCODE_DP3:
	case OPCODE_DP4:
	case OPCODE_END:
	case OPCODE_FLR:
	case OPCODE_FRC:
	case OPCODE_MAD:
	case OPCODE_MAX:
	case OPCODE_MIN:
	case OPCODE_MOV:
	case OPCODE_MUL:
	case OPCODE_NOP:
	case OPCODE_RCP:
	case OPCODE_SEQ:
	case OPCODE_SGE:
	case OPCODE_SLT:
	case OPCODE_SNE:
	case OPCODE_SUB:
	    return GL_TRUE;
	default:
	    return GL_FALSE;
    }
}

/* This is deliberately a smaller language than the scalar fast VM.  SIMD
 * eligibility is established once, when the program is resolved, instead of
 * rediscovering it in every span.  The generated Obol directional-light
 * shaders fit this arithmetic subset with masked IF/ELSE execution;
 * programs with texture access, loops, calls or kills retain the complete
 * scalar interpreter. */
static GLboolean
fast_fragment_simd_opcode_supported(gl_inst_opcode opcode)
{
    switch (opcode) {
	case OPCODE_ABS:
	case OPCODE_ADD:
	case OPCODE_DDX:
	case OPCODE_DDY:
	case OPCODE_DP3:
	case OPCODE_DP4:
	case OPCODE_ELSE:
	case OPCODE_END:
	case OPCODE_ENDIF:
	case OPCODE_IF:
	case OPCODE_MAD:
	case OPCODE_MAX:
	case OPCODE_MIN:
	case OPCODE_MOV:
	case OPCODE_MUL:
	case OPCODE_NOP:
	case OPCODE_RCP:
	case OPCODE_RSQ:
	case OPCODE_SEQ:
	case OPCODE_SGE:
	case OPCODE_SGT:
	case OPCODE_SLE:
	case OPCODE_SLT:
	case OPCODE_SNE:
	case OPCODE_SUB:
	case OPCODE_XPD:
	    return GL_TRUE;
	default:
	    return GL_FALSE;
    }
}

static GLboolean
fast_opcode_writes_result(gl_inst_opcode opcode)
{
    switch (opcode) {
	case OPCODE_BGNSUB:
	case OPCODE_ARL:
	case OPCODE_BGNLOOP:
	case OPCODE_BRK:
	case OPCODE_CAL:
	case OPCODE_ELSE:
	case OPCODE_END:
	case OPCODE_ENDIF:
	case OPCODE_ENDLOOP:
	case OPCODE_ENDSUB:
	case OPCODE_IF:
	case OPCODE_NOP:
	case OPCODE_RET:
	    return GL_FALSE;
	default:
	    return GL_TRUE;
    }
}

static GLboolean
fast_opcode_has_branch_target(gl_inst_opcode opcode)
{
    return opcode == OPCODE_CAL ||
	opcode == OPCODE_BRK ||
	opcode == OPCODE_ELSE ||
	opcode == OPCODE_ENDLOOP ||
	opcode == OPCODE_IF;
}

static GLfloat *
fast_destination_pointer(const struct prog_dst_register *destination,
			 struct gl_program_machine *machine)
{
    switch (destination->File) {
	case PROGRAM_TEMPORARY:
	    return machine->Temporaries[destination->Index];
	case PROGRAM_OUTPUT:
	    return machine->Outputs[destination->Index];
	default:
	    return NULL;
    }
}

static GLboolean
fast_shortcut_kernel_candidate(const struct gl_program *program)
{
    GLuint pc, textures = 0;
    if (program->Target != GL_VERTEX_PROGRAM_ARB &&
        program->Target != GL_FRAGMENT_PROGRAM_ARB)
        return GL_FALSE;
    /* Avoid compiling general shaders merely to decide whether to use the
     * kernel. Admit direct moves and at most one unconditional fragment
     * sample; the component compiler must still prove a copy or complete,
     * unmodified texture result below. This also admits GLSL's temporary
     * coordinate/color moves without compiling general arithmetic. */
    for (pc = 0; pc < program->NumInstructions; ++pc) {
        const struct prog_instruction *inst = program->Instructions + pc;
        if (inst->Opcode == OPCODE_NOP || inst->Opcode == OPCODE_END)
            continue;
        if (inst->Opcode != OPCODE_MOV &&
            !(program->Target == GL_FRAGMENT_PROGRAM_ARB &&
              (inst->Opcode == OPCODE_TEX || inst->Opcode == OPCODE_TXP ||
               inst->Opcode == OPCODE_TXB) && ++textures == 1))
            return GL_FALSE;
        if (inst->CondUpdate ||
            inst->DstReg.CondMask != COND_TR ||
            inst->SaturateMode != SATURATE_OFF || inst->SrcReg[0].RelAddr ||
            inst->SrcReg[0].NegateBase || inst->SrcReg[0].Abs ||
            inst->SrcReg[0].NegateAbs)
            return GL_FALSE;
    }
    return GL_TRUE;
}

struct gl_program_fast *
_mesa_create_fast_program(GLcontext *ctx,
			  const struct gl_program *program,
			  struct gl_program_machine *machine)
{
    struct gl_program_fast *fast;
    GLuint i;
    GLboolean legacySupported = GL_TRUE;

    if (!program || !machine || !program->NumInstructions)
	return NULL;
    {
	const char *disable = getenv("OSMESA_DISABLE_FAST_PROGRAM_VM");
	if (disable && disable[0] != '\0' && disable[0] != '0')
	    return NULL;
	disable = getenv(
	    program->Target == GL_VERTEX_PROGRAM_ARB ?
	    "OSMESA_DISABLE_FAST_VERTEX_VM" :
	    "OSMESA_DISABLE_FAST_FRAGMENT_VM");
	if (disable && disable[0] != '\0' && disable[0] != '0')
	    return NULL;
    }

    fast = (struct gl_program_fast *) calloc(1, sizeof(*fast));
    if (!fast)
	return NULL;
    fast->instructions = (struct gl_fast_instruction *)
	calloc(program->NumInstructions, sizeof(*fast->instructions));
    if (!fast->instructions) {
	free(fast);
	return NULL;
    }
    fast->count = program->NumInstructions;
    fast->machine = machine;
    fast->ctx = ctx;
    /* NV vertex programs define invocation register initialization
     * differently.  Keep them on the scalar VM; GLSL and ARB vertex
     * programs use the ARB target and are safe candidates for lockstep
     * execution. */
    fast->batchSupported = program->Target == GL_VERTEX_PROGRAM_ARB;
    fast->fragmentSimdSupported =
	MESA_FAST_PROGRAM_SIMD &&
	program->Target == GL_FRAGMENT_PROGRAM_ARB;
    {
	const char *disable = getenv("OSMESA_DISABLE_FAST_VERTEX_BATCH");
	if (disable && disable[0] != '\0' && disable[0] != '0')
	    fast->batchSupported = GL_FALSE;
	disable = getenv("OSMESA_DISABLE_FAST_FRAGMENT_SIMD");
	if (disable && disable[0] != '\0' && disable[0] != '0')
	    fast->fragmentSimdSupported = GL_FALSE;
    }

    machine->CurProgram = program;
    machine->EnvParams = program->Target == GL_VERTEX_PROGRAM_ARB ?
	ctx->VertexProgram.Parameters : ctx->FragmentProgram.Parameters;
    for (i = 0; i < program->NumInstructions; ++i) {
	const struct prog_instruction *instruction = program->Instructions + i;
	struct gl_fast_instruction *out = fast->instructions + i;
	const GLuint sourceCount =
	    _mesa_num_inst_src_regs(instruction->Opcode);
	GLuint source;

	if (!fast_opcode_supported(instruction->Opcode) ||
	    instruction->SaturateMode != SATURATE_OFF ||
	    (instruction->Opcode == OPCODE_IF &&
	     instruction->SrcReg[0].File != PROGRAM_UNDEFINED) ||
	    (fast_opcode_has_branch_target(instruction->Opcode) &&
	     (instruction->BranchTarget < 0 ||
	      (GLuint) instruction->BranchTarget >=
	      program->NumInstructions)) ||
	    (fast_opcode_writes_result(instruction->Opcode) &&
	     instruction->DstReg.CondMask != COND_TR))
	    goto unsupported;

	out->opcode = instruction->Opcode;
	if (!fast_batch_opcode_supported(instruction->Opcode) ||
	    instruction->CondUpdate)
	    fast->batchSupported = GL_FALSE;
	if (!fast_fragment_simd_opcode_supported(instruction->Opcode))
	    fast->fragmentSimdSupported = GL_FALSE;
	out->destinationFile = instruction->DstReg.File;
	out->destinationIndex = instruction->DstReg.Index;
	out->condUpdate = instruction->CondUpdate;
	out->condMask = instruction->DstReg.CondMask;
	out->condSwizzle = instruction->DstReg.CondSwizzle;
	out->branchTarget = instruction->BranchTarget;
	if (fast_opcode_writes_result(instruction->Opcode)) {
	    out->destination =
		fast_destination_pointer(&instruction->DstReg, machine);
	    if (!out->destination)
		goto unsupported;
	    out->writeMask = instruction->DstReg.WriteMask;
	}
	for (source = 0; source < sourceCount; ++source) {
	    const struct prog_src_register *input =
		instruction->SrcReg + source;
	    struct gl_fast_source *resolved = out->source + source;
	    resolved->original = input;
	    resolved->file = input->File;
	    resolved->index = input->Index;
            resolved->simdOffset = fast_simd_source_offset(program->Target,
                                                         input->File, input->Index);
	    resolved->binding = input->RelAddr ?
                (input->File == PROGRAM_ENV_PARAM ? FAST_SOURCE_ENV_RELATIVE :
                 FAST_SOURCE_PARAM_RELATIVE) :
                (input->File == PROGRAM_INPUT &&
                 program->Target != GL_VERTEX_PROGRAM_ARB) ?
                FAST_SOURCE_FRAGMENT_INPUT : FAST_SOURCE_BOUND;
	    resolved->value = resolved->binding != FAST_SOURCE_BOUND ?
		NULL : get_register_pointer(input, machine);
	    if (resolved->binding == FAST_SOURCE_BOUND && !resolved->value)
		goto unsupported;
	    if (resolved->binding != FAST_SOURCE_BOUND ||
                (MESA_FAST_PROGRAM_SIMD && resolved->simdOffset == ~0u &&
                 (input->File == PROGRAM_INPUT || input->File == PROGRAM_TEMPORARY ||
                  input->File == PROGRAM_OUTPUT)))
		fast->batchSupported = GL_FALSE;
	    if (fast->fragmentSimdSupported) {
		if (input->RelAddr ||
                    ((input->File == PROGRAM_INPUT || input->File == PROGRAM_TEMPORARY ||
                      input->File == PROGRAM_OUTPUT) && resolved->simdOffset == ~0u))
		    fast->fragmentSimdSupported = GL_FALSE;
		else if (input->File == PROGRAM_INPUT) {
		    if (input->Index < 0 ||
			input->Index >= FRAG_ATTRIB_MAX)
			fast->fragmentSimdSupported = GL_FALSE;
		    else
			fast->fragmentInputMask |= 1u << input->Index;
		} else if (input->File != PROGRAM_TEMPORARY &&
			   input->File != PROGRAM_OUTPUT &&
			   input->File != PROGRAM_LOCAL_PARAM &&
			   input->File != PROGRAM_ENV_PARAM &&
			   input->File != PROGRAM_STATE_VAR &&
			   input->File != PROGRAM_CONSTANT &&
			   input->File != PROGRAM_UNIFORM &&
			   input->File != PROGRAM_NAMED_PARAM) {
		    fast->fragmentSimdSupported = GL_FALSE;
		}
	    }
	    resolved->component[0] =
		(GLubyte) GET_SWZ(input->Swizzle, 0);
	    resolved->component[1] =
		(GLubyte) GET_SWZ(input->Swizzle, 1);
	    resolved->component[2] =
		(GLubyte) GET_SWZ(input->Swizzle, 2);
	    resolved->component[3] =
		(GLubyte) GET_SWZ(input->Swizzle, 3);
	    resolved->modifiers =
		(input->NegateBase ? 1u : 0u) |
		(input->Abs ? 2u : 0u) |
		(input->NegateAbs ? 4u : 0u);
	}
	if (fast->fragmentSimdSupported &&
	    (instruction->Opcode == OPCODE_DDX ||
	     instruction->Opcode == OPCODE_DDY)) {
	    const struct prog_src_register *input = instruction->SrcReg;
	    if (input->File != PROGRAM_INPUT || input->RelAddr ||
		input->Index < 0 || input->Index >= FRAG_ATTRIB_MAX) {
		fast->fragmentSimdSupported = GL_FALSE;
	    } else {
		fast->fragmentInputMask |= 1u << FRAG_ATTRIB_WPOS;
	    }
	}
    }
compile_kernel:
    {
        const char *enable = getenv("OSMESA_SHADER_KERNEL");
        const GLboolean automatic = !enable || !strcmp(enable, "auto");
        const GLboolean requested = automatic ?
            (_mesa_kernel_native_enabled() || fast_shortcut_kernel_candidate(program)) :
            enable[0] && enable[0] != '0';
        const char *disable;
        if (requested)
            fast->kernelCache = _mesa_kernel_cache_acquire(program,
                                                           &fast->kernel);
        if (requested && getenv("OSMESA_KERNEL_DUMP")) _mesa_print_program(program);
        if (automatic && fast->kernel) {
            const struct mesa_kernel *k = fast->kernel;
            /* Native code has passed the emitter's complete support check.
             * Otherwise retain proven C copy/color and sampling shortcuts;
             * unsupported programs and failed executable allocations keep
             * the VM. Retain cached rejections to avoid recompilation. */
            const GLboolean copy = program->Target == GL_VERTEX_PROGRAM_ARB ?
                k->count == k->uniform_count + k->input_count :
                k->color_input >= 0 || k->uniform_color || k->texture_color;
            if (!copy && !k->native_code) fast->kernel = NULL;
        }
        if (fast->kernel && !fast->kernel->native_code &&
            fast->kernel->count > fast->kernel->uniform_count + fast->kernel->input_count) {
            const char *interpret = getenv("OSMESA_KERNEL_INTERPRET_LOOPS");
            if (!(interpret && interpret[0] && interpret[0] != '0')) {
                GLuint pc;
                /* Unrolling makes native loops fast, but interpreting their
                 * expanded SSA can cost more than the original VM loop.
                 * Keep that executor unless the loop folds to uniform work
                 * or the diagnostic override explicitly requests SSA.
                 */
                for (pc = 0; pc < program->NumInstructions; ++pc)
                    if (program->Instructions[pc].Opcode == OPCODE_BGNLOOP) {
                        if (getenv("OSMESA_KERNEL_STATS"))
                            fprintf(stderr, "OSMesa kernel: expanded loop retains VM without native code\n");
                        fast->kernel = NULL;
                        break;
                    }
            }
        }
        if (fast->kernel) {
            const struct mesa_kernel *k = fast->kernel;
            fast->kernelInputs.groups = k->input_groups;
            fast->kernelInputs.values = k->schedule + k->uniform_count;
            fast->kernelInputs.groupCount = k->input_group_count;
            fast->kernelInputs.count = k->input_count;
            fast->kernelInputs.derivatives = k->derivatives;
            disable = getenv("OSMESA_DISABLE_INPUT_PLANS");
            /* Optional allocation: failure retains every static input. */
            if (!(disable && disable[0] && disable[0] != '0'))
                fast->kernelActiveInputs = fast_create_input_bindings(k);
            fast->kernelValues = (GLfloat (*)[4])
                calloc(_mesa_kernel_value_count(fast->kernel), sizeof(*fast->kernelValues));
            if (!fast->kernelValues) {
                fast->kernel = NULL;
            } else if (program->Target == GL_VERTEX_PROGRAM_ARB) {
                disable = getenv("OSMESA_DISABLE_FAST_VERTEX_BATCH");
                fast->batchSupported =
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_VERTEX_INPUT_PLANS");
                fast->kernelVertexInputs =
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_VERTEX_OUTPUT_PLANS");
                fast->vertexOutputPlans =
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_VERTEX_STORE_PLANS");
                fast->kernelVertexStores =
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_NATIVE_VERTEX_BATCH");
                fast->kernelNativeVertex =
                    !(disable && disable[0] && disable[0] != '0');
            } else {
                disable = getenv("OSMESA_DISABLE_FAST_FRAGMENT_SIMD");
                fast->kernelFragmentBatch =
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_NATIVE_FRAGMENT");
                fast->kernelNativeFragment = fast->kernelFragmentBatch && k->native_fragment &&
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_NATIVE_SPANS");
                fast->kernelNativeSpan = fast->kernelFragmentBatch && k->native_span &&
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_NATIVE_SPAN_TAILS");
                fast->kernelNativeSpanTail = fast->kernelNativeSpan && k->native_span_tail &&
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_NATIVE_SPAN_INIT");
                fast->kernelNativeSpanInit = fast->kernelNativeSpan && k->native_span_init &&
                    !(disable && disable[0] && disable[0] != '0');
#if defined(FLT_EVAL_METHOD) && FLT_EVAL_METHOD == 0 && \
    !defined(__FMA__) && !defined(__FMA4__) && !defined(__FAST_MATH__) && \
    !defined(__ASSOCIATIVE_MATH__) && !defined(__RECIPROCAL_MATH__) && \
    !(defined(_MSC_VER) && (defined(__AVX2__) || defined(_M_FP_FAST)))
                {
                    GLuint input;
                    GLboolean conditional = GL_FALSE;
                    for (input = 0; input < k->input_count; ++input)
                        if (k->guards && k->guards[k->schedule[k->uniform_count + input]] != MESA_KERNEL_NONE)
                            conditional = GL_TRUE;
                    disable = getenv("OSMESA_DISABLE_NATIVE_PACKET_INPUTS");
                    /* Without draw-local pruning the C reference deliberately
                     * gathers inactive inputs too. Keep that diagnostic path. */
                    fast->kernelNativePacketInputs = fast->kernelFragmentBatch &&
                        k->native_packet_input[0] && (!conditional || fast->kernelActiveInputs) &&
                        !(disable && disable[0] && disable[0] != '0');
                }
#endif
                disable = getenv("OSMESA_DISABLE_GATHER_SPANS");
                if (fast->kernelFragmentBatch &&
                    program->Target == GL_FRAGMENT_PROGRAM_ARB &&
                    !fast->kernel->quad && fast->kernel->output_count == 1 &&
                    fast->kernel->color_input < 0 && !fast->kernel->uniform_color &&
                    fast->kernel->output_attributes[0] == FRAG_RESULT_COLR &&
                    !(disable && disable[0] && disable[0] != '0')) {
                    GLuint c;
                    fast->kernelGatherSpan = GL_TRUE;
                    for (c = 0; c < 4; ++c)
                        if (fast->kernel->output[FRAG_RESULT_COLR][c] == MESA_KERNEL_NONE)
                            fast->kernelGatherSpan = GL_FALSE;
                }
                disable = getenv("OSMESA_DISABLE_TEXTURE_SPAN");
                fast->kernelTextureSpan =
                    !(disable && disable[0] && disable[0] != '0');
                disable = getenv("OSMESA_DISABLE_SPAN_PLANS");
                /* Allocation failure retains the per-span binder. */
                if (fast->kernelFragmentBatch &&
                    !(disable && disable[0] && disable[0] != '0'))
                    fast->kernelSpanPlan = fast_create_span_plan(fast);
                disable = getenv("OSMESA_DISABLE_TEXTURE_BLOCKS");
                if (fast->kernelFragmentBatch && fast->kernel->texture_count &&
                    !fast->kernel->texture_color && !fast->kernel->quad &&
                    fast->kernel->output_count == 1 &&
                    fast->kernel->output_attributes[0] == FRAG_RESULT_COLR &&
                    !(disable && disable[0] && disable[0] != '0')) {
                    const size_t bytes = fast->kernel->count * sizeof(*fast->kernelValues);
                    GLuint c, packets = MIN2(MESA_KERNEL_BATCH_PACKETS, 65536 / bytes);
                    /* Cap each adapter at 64 KiB, reducing packet count for
                     * large programs. Allocation failure keeps the old path. */
                    for (c = 0; c < 4; ++c)
                        if (fast->kernel->output[FRAG_RESULT_COLR][c] == MESA_KERNEL_NONE)
                            packets = 0;
                    if (packets > 1) {
                        fast->kernelBlockValues = (GLfloat (*)[4]) calloc(packets, bytes);
                        if (fast->kernelBlockValues) fast->kernelBlockPackets = packets;
                    }
                }
            }
        }
    }
    if (!legacySupported && !fast->kernel) {
        _mesa_destroy_fast_program(fast);
        return NULL;
    }
#if MESA_FAST_PROGRAM_SIMD
    if (!fast->kernel && fast->batchSupported) {
        const char *disable = getenv("OSMESA_DISABLE_VERTEX_OUTPUT_PLANS");
        fast->vertexTransforms =
            _mesa_create_vertex_transforms(fast->instructions, fast->count);
        fast->vertexOutputPlans = fast->vertexTransforms &&
            !(disable && disable[0] && disable[0] != '0');
    }
#endif
    return fast;

unsupported:
    free(fast->instructions);
    fast->instructions = NULL;
    fast->batchSupported = fast->fragmentSimdSupported = GL_FALSE;
    legacySupported = GL_FALSE;
    goto compile_kernel;
}

void
_mesa_destroy_fast_program(struct gl_program_fast *program)
{
    if (!program)
	return;
    free(program->instructions);
    _mesa_kernel_cache_release(program->kernelCache);
    free(program->kernelValues);
    free(program->kernelBlockValues);
    free(program->kernelActiveInputs);
    free(program->kernelSpanPlan);
    free(program->vertexTransforms);
    free(program);
}

void
_mesa_prepare_fast_program(const struct gl_program_fast *program)
{
    if (program && program->kernel) {
        const struct mesa_kernel *k = program->kernel;
        GLuint packet, step;
        _mesa_kernel_prepare(program->kernel, program->machine->CurProgram,
            (const GLfloat (*)[4]) program->machine->EnvParams,
            program->kernelValues);
        if (program->kernelActiveInputs) {
            fast_prepare_input_bindings(program);
            if (program->kernelSpanPlan) {
                /* A subset of an already accepted plan remains valid. */
                const GLboolean bound = fast_bind_span_plan(program->kernelSpanPlan,
                                                            program->kernelActiveInputs);
                ASSERT(bound);
                (void) bound;
            }
        }
        /* Uniform expressions execute once per draw, not once per packet.
         * Copy only those leaves; varying scratch is filled by the adapter. */
        for (packet = 0; packet < program->kernelBlockPackets; ++packet)
            for (step = 0; step < k->uniform_count; ++step) {
                const GLuint value = k->schedule[step];
                memcpy(program->kernelBlockValues[packet * k->count + value],
                       program->kernelValues[value], sizeof(program->kernelValues[0]));
            }
    }
}

GLboolean
_mesa_fast_fragment_inputs(const struct gl_program_fast *program,
                           GLbitfield *inputs)
{
    const struct mesa_kernel *k = program ? program->kernel : NULL;
    const struct fast_kernel_inputs *bindings;
    GLuint group;
    /* Computed derivatives still use the original VM on points and lines.
     * Its inputs must remain available even when the kernel's active input
     * list is smaller. Ordinary scalar/packet kernels share one contract. */
    if (!k || k->quad) return GL_FALSE;
    bindings = fast_kernel_input_bindings(program);
    *inputs = 0;
    for (group = 0; group < bindings->groupCount; ++group)
        *inputs |= 1u << bindings->groups[group].attribute;
    return GL_TRUE;
}

GLboolean
_mesa_fast_fragment_copies_primary_color(const struct gl_program_fast *program)
{
    return program && program->kernel &&
        program->kernel->color_input == FRAG_ATTRIB_COL0;
}

GLboolean
_mesa_execute_fast_fragment_span(const struct gl_program_fast *program,
    GLfloat (*attribs)[MAX_WIDTH][4], const GLubyte *mask,
    GLuint start, GLuint end)
{
    const struct mesa_kernel *k = program ? program->kernel : NULL;
    GLuint i;
    if (!k) return GL_FALSE;
    /* The compiler proves that these programs only copy an input or a
     * uniform color. Depth, stencil and blending stay in the span pipeline. */
    if (k->color_input >= 0) {
        if (k->color_input != FRAG_ATTRIB_COL0)
            for (i = start; i < end; ++i)
                if (mask[i]) COPY_4V(attribs[FRAG_ATTRIB_COL0][i],
                                     attribs[k->color_input][i]);
        return GL_TRUE;
    }
    if (k->uniform_color) {
        GLfloat color[4];
        for (i = 0; i < 4; ++i)
            color[i] = program->kernelValues[k->output[FRAG_RESULT_COLR][i]][0];
        for (i = start; i < end; ++i)
            if (mask[i]) COPY_4V(attribs[FRAG_ATTRIB_COL0][i], color);
        return GL_TRUE;
    }
    return GL_FALSE;
}

/* Evaluate pure color kernels with invariant inputs. Ambiguous zero signs
 * are independent binary inputs: enumerate all assignments in SIMD lanes
 * and require bitwise identical RGBA. A bound of four ambiguous inputs
 * limits this proof to at most four packets, independently of span length.
 * Arithmetic remains with the selected C/SIMD/native kernel executor. */
GLboolean
_mesa_execute_constant_fragment(const struct gl_program_fast *program,
    FetchConstantFragmentInput fetch, void *data, GLfloat color[4])
{
    const struct mesa_kernel *k = program ? program->kernel : NULL;
    const struct fast_kernel_inputs *inputs;
    GLuint group, c, lane, base;
    GLuint zeroInputs[4], zeroCount = 0;
    if (!k || k->quad || k->texture_count || k->output_count != 1 ||
        k->output_attributes[0] != FRAG_RESULT_COLR)
        return GL_FALSE;
    for (c = 0; c < 4; ++c)
        if (k->output[FRAG_RESULT_COLR][c] == MESA_KERNEL_NONE)
            return GL_FALSE;
    inputs = fast_kernel_input_bindings(program);
    for (group = 0; group < inputs->groupCount; ++group) {
        const struct mesa_kernel_input *input = inputs->groups + group;
        const GLuint derivative = input->op == MESA_K_INPUT ? 0 :
                                  input->op == MESA_K_DDX ? 1 : 2;
        for (c = 0; c < 4; ++c) {
            GLfloat value;
            enum mesa_constant_input kind;
            if (input->value[c] == MESA_KERNEL_NONE) continue;
            kind = fetch(data, input->attribute, c, derivative, &value);
            if (kind == MESA_CONSTANT_REJECT)
                return GL_FALSE;
            if (kind == MESA_CONSTANT_ZERO_SIGN) {
                if (zeroCount == 4 || value != 0.0f) return GL_FALSE;
                zeroInputs[zeroCount++] = input->value[c];
            }
            for (lane = 0; lane < 4; ++lane)
                program->kernelValues[input->value[c]][lane] = value;
        }
    }
    for (base = 0; base < (1u << zeroCount); base += 4) {
        GLuint input;
        for (input = 0; input < zeroCount; ++input)
            for (lane = 0; lane < 4; ++lane)
                program->kernelValues[zeroInputs[input]][lane] =
                    ((base + lane) & (1u << input)) ? -0.0f : 0.0f;
        _mesa_kernel_execute(k, program->kernelValues);
        for (c = 0; c < 4; ++c) {
            const GLfloat *result =
                program->kernelValues[k->output[FRAG_RESULT_COLR][c]];
            if (!base) color[c] = result[0];
            if (zeroCount)
                for (lane = 0; lane < 4; ++lane)
                    if (memcmp(color + c, result + lane, sizeof(GLfloat)))
                        return GL_FALSE;
        }
    }
    return GL_TRUE;
}

#if MESA_FAST_PROGRAM_SIMD
/* Mesa supplies short vertex attributes as tightly packed arrays too.
 * Only a size-four attribute permits an unconditional four-float load. */
static INLINE __m128
fast_kernel_load_vertex(const GLfloat *src, GLuint size)
{
    if (size == 4) return _mm_loadu_ps(src);
    return _mm_set_ps(1.0f, size > 2 ? src[2] : 0.0f,
                     size > 1 ? src[1] : 0.0f, size ? src[0] : 0.0f);
}

static void
fast_kernel_vertex_inputs(const struct gl_program_fast *program, GLuint base,
    const GLuint *binding, const GLuint *sizes, const GLuint *strides,
    const GLubyte *const *data)
{
    const struct fast_kernel_inputs *bindings = fast_kernel_input_bindings(program);
    GLuint group, c;
    for (group = 0; group < bindings->groupCount; ++group) {
        const struct mesa_kernel_input *input = bindings->groups + group;
        GLuint slot = binding[input->attribute];
        GLuint stride = strides[slot], size = sizes[slot];
        const GLubyte *src = data[slot] + base * stride;
        __m128 v[4];
        if (!stride) {
            /* Current attributes are constant over this vertex batch. */
            const GLfloat *value = (const GLfloat *) src;
            for (c = 0; c < 4; ++c)
                if (input->value[c] != MESA_KERNEL_NONE)
                    _mm_storeu_ps(program->kernelValues[input->value[c]],
                        _mm_set1_ps(c < size ? value[c] :
                                    (c == 3 ? 1.0f : 0.0f)));
            continue;
        }
        v[0] = fast_kernel_load_vertex((const GLfloat *) src, size);
        v[1] = fast_kernel_load_vertex((const GLfloat *) (src + stride), size);
        v[2] = fast_kernel_load_vertex((const GLfloat *) (src + 2 * stride), size);
        v[3] = fast_kernel_load_vertex((const GLfloat *) (src + 3 * stride), size);
        _MM_TRANSPOSE4_PS(v[0], v[1], v[2], v[3]);
        for (c = 0; c < 4; ++c)
            if (input->value[c] != MESA_KERNEL_NONE)
                _mm_storeu_ps(program->kernelValues[input->value[c]], v[c]);
    }
}

static void
fast_kernel_fragment_inputs(const struct gl_program_fast *program,
                            const GLuint columns[4])
{
    const struct fast_kernel_inputs *bindings = fast_kernel_input_bindings(program);
    const struct gl_program_machine *machine = program->machine;
    GLuint group, c;
    __m128 inverseQ = _mm_setzero_ps();
    if (bindings->derivatives) {
        const GLfloat (*wpos)[4] = machine->Attribs[FRAG_ATTRIB_WPOS];
        inverseQ = _mm_div_ps(_mm_set1_ps(1.0f),
            _mm_set_ps(wpos[columns[3]][3], wpos[columns[2]][3],
                       wpos[columns[1]][3], wpos[columns[0]][3]));
    }
    for (group = 0; group < bindings->groupCount; ++group) {
        const struct mesa_kernel_input *input = bindings->groups + group;
        const GLfloat (*src)[4] = machine->Attribs[input->attribute];
        __m128 v[4];
        v[0] = _mm_loadu_ps(src[columns[0]]);
        v[1] = _mm_loadu_ps(src[columns[1]]);
        v[2] = _mm_loadu_ps(src[columns[2]]);
        v[3] = _mm_loadu_ps(src[columns[3]]);
        _MM_TRANSPOSE4_PS(v[0], v[1], v[2], v[3]);
        if (input->op == MESA_K_INPUT) {
            for (c = 0; c < 4; ++c)
                if (input->value[c] != MESA_KERNEL_NONE)
                    _mm_storeu_ps(program->kernelValues[input->value[c]], v[c]);
        } else {
            const GLfloat (*derivative)[4] = input->op == MESA_K_DDX ?
                (const GLfloat (*)[4]) machine->DerivX :
                (const GLfloat (*)[4]) machine->DerivY;
            __m128 dq = _mm_set1_ps(derivative[FRAG_ATTRIB_WPOS][3]);
            for (c = 0; c < 4; ++c)
                if (input->value[c] != MESA_KERNEL_NONE) {
                    /* Preserve the span interpreter's operation order. */
                    __m128 value = _mm_sub_ps(
                        _mm_set1_ps(derivative[input->attribute][c]),
                        _mm_mul_ps(v[c], dq));
                    _mm_storeu_ps(program->kernelValues[input->value[c]],
                                  _mm_mul_ps(value, inverseQ));
                }
        }
    }
}
#endif

static void
fast_kernel_store_packet(const struct gl_program_fast *program,
    const GLuint values[4], GLubyte *output, GLuint stride)
{
    GLuint lane, c;
#if MESA_FAST_PROGRAM_SIMD
    if (program->kernel->simd &&
        values[0] != MESA_KERNEL_NONE && values[1] != MESA_KERNEL_NONE &&
        values[2] != MESA_KERNEL_NONE && values[3] != MESA_KERNEL_NONE) {
        __m128 x = _mm_loadu_ps(program->kernelValues[values[0]]);
        __m128 y = _mm_loadu_ps(program->kernelValues[values[1]]);
        __m128 z = _mm_loadu_ps(program->kernelValues[values[2]]);
        __m128 w = _mm_loadu_ps(program->kernelValues[values[3]]);
        _MM_TRANSPOSE4_PS(x, y, z, w);
        _mm_storeu_ps((GLfloat *) output, x);
        _mm_storeu_ps((GLfloat *) (output + stride), y);
        _mm_storeu_ps((GLfloat *) (output + 2 * stride), z);
        _mm_storeu_ps((GLfloat *) (output + 3 * stride), w);
        return;
    }
#endif
    /* Partial outputs must leave their unwritten components untouched. */
    for (lane = 0; lane < 4; ++lane) {
        GLfloat *dst = (GLfloat *) (output + lane * stride);
        for (c = 0; c < 4; ++c)
            if (values[c] != MESA_KERNEL_NONE)
                dst[c] = program->kernelValues[values[c]][lane];
    }
}

static INLINE GLboolean
fast_span_fixed(GLfloat start, GLfloat step)
{
    const GLfloat next = start + step;
    /* Adding zero can change -0, so a zero slope alone is not a proof. */
    return step == 0.0f && !IS_INF_OR_NAN(start) &&
           memcmp(&start, &next, sizeof(start)) == 0;
}

/* Preserve the ordinary interpolator's repeated additions. Multiplying
 * the slope by a column index changes rounding. Pad a partial packet with
 * its final real sample instead of extrapolating outside the span. */
static INLINE void
fast_span_four(GLfloat *current, GLfloat step, GLuint lanes, GLfloat value[4])
{
    GLuint lane;
    value[0] = *current;
    for (lane = 1; lane < lanes; ++lane)
        value[lane] = value[lane - 1] + step;
    *current = value[lanes - 1] + step;
    for (; lane < 4; ++lane) value[lane] = value[lanes - 1];
}

static INLINE void
fast_kernel_execute_fragment(const struct gl_program_fast *program, GLuint mask);

static void
fast_kernel_sample(void *data, GLuint pc, GLuint mask,
                   const GLfloat coords[4][4], GLfloat colors[4][4]);

static void
fast_kernel_sample_block(void *data, GLuint pc, GLuint count,
                        GLfloat coords[][4], GLfloat colors[][4])
{
    const struct gl_program_fast *program = (const struct gl_program_fast *) data;
    const struct gl_program_machine *machine = program->machine;
    const struct prog_instruction *inst = machine->CurProgram->Instructions + pc;
    const GLfloat *dx = NULL, *dy = NULL;
    GLfloat bias[MAX_PROGRAM_TEXTURE_BATCH] = {0};
    GLuint i;
    ASSERT(count > 0 && count <= MAX_PROGRAM_TEXTURE_BATCH);
    if (inst->Opcode == OPCODE_TXP) {
        for (i = 0; i < count; ++i)
            if (coords[i][3] != 0.0f) {
                coords[i][0] /= coords[i][3];
                coords[i][1] /= coords[i][3];
                coords[i][2] /= coords[i][3];
            }
    } else if (inst->Opcode == OPCODE_TXB) {
        const struct gl_texture_unit *unit = program->ctx->Texture.Unit + inst->TexSrcUnit;
        for (i = 0; i < count; ++i) {
            bias[i] = unit->LodBias + coords[i][3];
            if (unit->_Current) bias[i] += unit->_Current->LodBias;
        }
    }
    if (machine->NumDeriv > 0 && inst->SrcReg[0].File == PROGRAM_INPUT &&
        inst->SrcReg[0].Index == FRAG_ATTRIB_TEX0 + (GLint) inst->TexSrcUnit) {
        dx = machine->DerivX[inst->SrcReg[0].Index];
        dy = machine->DerivY[inst->SrcReg[0].Index];
    }
    if (count > 1 && count <= 4 && machine->FetchTexels)
        machine->FetchTexels(program->ctx, inst->TexSrcUnit, count,
            (const GLfloat (*)[4]) coords, bias, dx, dy, colors);
    else
        machine->FetchTextureSpan(program->ctx, inst->TexSrcUnit, count,
            (const GLfloat (*)[4]) coords, bias, dx, dy, colors);
}

static void
fast_kernel_flush_blocks(const struct gl_program_fast *program, GLuint packets,
    const GLuint masks[], const GLuint columns[], GLfloat (*colors)[4])
{
    const struct mesa_kernel *k = program->kernel;
    struct gl_program_fast packetProgram = *program;
    GLuint packet, lane;
    if (!packets) return;
    if (packets == 1)
        _mesa_kernel_execute_textured(k, program->kernelBlockValues, masks[0],
                                     fast_kernel_sample, (void *) program);
    else
        _mesa_kernel_execute_texture_batch(k, program->kernelBlockValues,
            packets, masks, fast_kernel_sample_block, (void *) program);
    for (packet = 0; packet < packets; ++packet) {
        packetProgram.kernelValues = program->kernelBlockValues + packet * k->count;
        if (masks[packet] == 15)
            fast_kernel_store_packet(&packetProgram, k->output[FRAG_RESULT_COLR],
                (GLubyte *) (colors + columns[packet]), sizeof(colors[0]));
        else {
            GLfloat result[4][4];
            fast_kernel_store_packet(&packetProgram, k->output[FRAG_RESULT_COLR],
                                    (GLubyte *) result, sizeof(result[0]));
            for (lane = 0; lane < 4; ++lane)
                if (masks[packet] & (1u << lane))
                    COPY_4V(colors[columns[packet] + lane], result[lane]);
        }
    }
}

/* A proven texture-result kernel can feed the sampler directly, without
 * round trips through component scratch and the four-lane scheduler. Keep
 * temporary storage bounded independently of the framebuffer width. */
GLboolean
_mesa_execute_texture_fragment_span(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4])
{
    const struct mesa_kernel *k = program ? program->kernel : NULL;
    const struct gl_program_machine *machine;
    const struct mesa_kernel_texture *texture;
    const struct prog_instruction *inst;
    const GLfloat *dx = NULL, *dy = NULL;
    GLfloat current[4], step[4], q, dq, inverse = 0.0f;
    GLboolean varying[4], fixedQ;
    GLuint base, c, lane;
    if (!k || !k->texture_color || !program->kernelFragmentBatch ||
        !program->kernelTextureSpan || (k->inputs & ~span->available) ||
        !program->machine->FetchTextureSpan)
        return GL_FALSE;
    machine = program->machine;
    texture = k->textures;
    /* Validate every input before any color write. Built-in colors, fog
     * and window coordinates have separate interpolation contracts. */
    for (c = 0; c < 4; ++c) {
        const GLuint value = texture->source[c];
        const struct mesa_kernel_node *n = k->nodes + value;
        varying[c] = !n->uniform;
        if (n->uniform) current[c] = program->kernelValues[value][0];
        else if (n->index == FRAG_ATTRIB_FOGC && n->component == 1) {
            current[c] = span->facing;
            varying[c] = GL_FALSE;
        } else {
            if (n->op != MESA_K_INPUT || n->index < FRAG_ATTRIB_TEX0 ||
                n->index >= FRAG_ATTRIB_MAX) return GL_FALSE;
            current[c] = span->start[n->index][n->component];
            step[c] = span->stepX[n->index][n->component];
        }
    }
    q = span->start[FRAG_ATTRIB_WPOS][3];
    dq = span->stepX[FRAG_ATTRIB_WPOS][3];
    fixedQ = q != 0.0f && fast_span_fixed(q, dq);
    if (fixedQ) {
        inverse = 1.0f / q;
        fixedQ = !IS_INF_OR_NAN(inverse);
    }
    /* Sampler uniforms can change the instruction's unit after compilation.
     * Retain the existing direct-input analytic-LOD contract as well. */
    inst = machine->CurProgram->Instructions + texture->instruction;
    if (machine->NumDeriv > 0 && inst->SrcReg[0].File == PROGRAM_INPUT &&
        inst->SrcReg[0].Index == FRAG_ATTRIB_TEX0 + (GLint) inst->TexSrcUnit) {
        dx = machine->DerivX[inst->SrcReg[0].Index];
        dy = machine->DerivY[inst->SrcReg[0].Index];
    }
    for (base = 0; base < count; base += MAX_PROGRAM_TEXTURE_BATCH) {
        const GLuint size = MIN2(MAX_PROGRAM_TEXTURE_BATCH, count - base);
        GLfloat coords[MAX_PROGRAM_TEXTURE_BATCH][4];
        GLfloat sampled[MAX_PROGRAM_TEXTURE_BATCH][4], bias[MAX_PROGRAM_TEXTURE_BATCH] = {0};
        GLuint columns[MAX_PROGRAM_TEXTURE_BATCH], at, active = 0;
        for (at = 0; at < size; at += 4) {
            const GLuint lanes = MIN2(4, size - at);
            GLfloat w[4], reciprocal[4], components[4][4];
            GLuint covered = 0;
#if MESA_FAST_PROGRAM_SIMD
            __m128 value[4], inverseQ;
#endif
            for (lane = 0; lane < lanes; ++lane)
                covered += mask[base + at + lane] != 0;
            if (!covered) {
                /* Advance rejected pixels with the same repeated additions,
                 * but never divide their coordinates or invoke a sampler. */
                if (!fixedQ) for (lane = 0; lane < lanes; ++lane) q += dq;
                for (c = 0; c < 4; ++c)
                    if (varying[c])
                        for (lane = 0; lane < lanes; ++lane) current[c] += step[c];
                continue;
            }
            active += covered;
            if (!fixedQ) fast_span_four(&q, dq, lanes, w);
#if MESA_FAST_PROGRAM_SIMD
            if (k->simd) {
                inverseQ = fixedQ ? _mm_set1_ps(inverse) :
                    _mm_div_ps(_mm_set1_ps(1.0f), _mm_loadu_ps(w));
                for (c = 0; c < 4; ++c) {
                    if (varying[c]) {
                        fast_span_four(current + c, step[c], lanes, components[c]);
                        value[c] = _mm_mul_ps(_mm_loadu_ps(components[c]), inverseQ);
                    } else value[c] = _mm_set1_ps(current[c]);
                }
                _MM_TRANSPOSE4_PS(value[0], value[1], value[2], value[3]);
                /* The last packet may be padded, within this fixed-size
                 * block. Only its real covered pixels reach the sampler. */
                for (lane = 0; lane < 4; ++lane)
                    _mm_storeu_ps(coords[at + lane], value[lane]);
            } else
#endif
            {
                for (lane = 0; lane < lanes; ++lane)
                    reciprocal[lane] = fixedQ ? inverse : 1.0f / w[lane];
                for (c = 0; c < 4; ++c) {
                    if (varying[c]) fast_span_four(current + c, step[c], lanes, components[c]);
                    for (lane = 0; lane < lanes; ++lane)
                        coords[at + lane][c] = varying[c] ?
                            components[c][lane] * reciprocal[lane] : current[c];
                }
            }
        }
        if (!active) continue;
        if (active != size) {
            GLuint packed = 0;
            for (at = 0; at < size; ++at)
                if (mask[base + at]) {
                    if (packed != at) COPY_4V(coords[packed], coords[at]);
                    columns[packed++] = at;
                }
        }
        if (inst->Opcode == OPCODE_TXP) {
            for (at = 0; at < active; ++at)
                if (coords[at][3] != 0.0f) {
                    coords[at][0] /= coords[at][3];
                    coords[at][1] /= coords[at][3];
                    coords[at][2] /= coords[at][3];
                }
        } else if (inst->Opcode == OPCODE_TXB) {
            const struct gl_texture_unit *unit = program->ctx->Texture.Unit + inst->TexSrcUnit;
            for (at = 0; at < active; ++at) {
                bias[at] = unit->LodBias + coords[at][3];
                if (unit->_Current) bias[at] += unit->_Current->LodBias;
            }
        }
        machine->FetchTextureSpan(program->ctx, inst->TexSrcUnit, active,
            (const GLfloat (*)[4]) coords, bias, dx, dy,
            active == size ? colors + base : sampled);
        if (active != size)
            for (at = 0; at < active; ++at)
                COPY_4V(colors[base + columns[at]], sampled[at]);
    }
    return GL_TRUE;
}

#define SPAN_EXECUTE_FUNCTION fast_execute_interpolated_fragment_span
#define SPAN_EXECUTE_STORAGE static
#define SPAN_EXECUTE_BLOCKS 0
#include "prog_execute_span.h"

#if defined(OSMESA_ENABLE_SHADER_JIT) && MESA_FAST_PROGRAM_SIMD
static INLINE __m128i
fast_span_nonfinite(GLfloat current, GLfloat step, GLfloat dy)
{
    /* Integer classification preserves signaling NaNs and exception flags. */
    const __m128i bits = _mm_castps_si128(_mm_set_ps(0.0f, dy, step, current));
    const __m128i exponent = _mm_set1_epi32(0x7f800000);
    return _mm_cmpeq_epi32(_mm_and_si128(bits, exponent), exponent);
}

static GLboolean
fast_execute_native_fragment_span(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4])
{
    const struct mesa_kernel *k = program->kernel;
    const struct fast_span_plan *plan = program->kernelSpanPlan;
    struct fast_span_plan uncached;
    struct mesa_kernel_span_packet packet;
    GLfloat current[FRAG_ATTRIB_MAX][4];
    GLfloat q, dq, dqy;
    __m128i nonfinite = _mm_setzero_si128();
    GLuint input, base, lane, wide_end;

    if (!k || !program->kernelFragmentBatch || k->quad || k->output_count != 1 ||
        k->output_attributes[0] != FRAG_RESULT_COLR ||
        (k->inputs & ~span->available)) return GL_FALSE;
    for (lane = 0; lane < 4; ++lane)
        if (k->output[FRAG_RESULT_COLR][lane] == MESA_KERNEL_NONE) return GL_FALSE;

    q = span->start[FRAG_ATTRIB_WPOS][3];
    dq = span->stepX[FRAG_ATTRIB_WPOS][3];
    /* Keep the C adapter's fixed-Q proof and exceptional-value behavior.
     * Even a nonzero step can round back to the same starting value. */
    if (q != 0.0f && fast_span_fixed(q, dq)) {
        const GLfloat inverse = 1.0f / q;
        if (!IS_INF_OR_NAN(inverse))
            return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
    }
    if (!plan) {
        if (!fast_bind_span_plan(&uncached, fast_kernel_input_bindings(program)))
            return GL_FALSE;
        plan = &uncached;
    }
    if (!plan->count)
        return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
    dqy = span->stepY[FRAG_ATTRIB_WPOS][3];
    /* Preserve NaN payload selection and FP flags through the C reference.
     * Classification uses integer operations, including for signaling NaNs. */
    nonfinite = _mm_or_si128(nonfinite, fast_span_nonfinite(q, dq, dqy));
    if (_mm_movemask_ps(_mm_castsi128_ps(nonfinite)))
        return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
    packet.current = current;
    packet.stepX = span->stepX;
    packet.stepY = span->stepY;
    packet.start = span->start;
    /* A single scalar costs less to initialize here than through another
     * native call. Wider live plans amortize that call and use grouped loads. */
    if (program->kernelNativeSpanInit && plan->count > 1) {
        if (!k->native_span_init((const GLfloat (*)[4]) program->kernelValues, &packet))
            return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
    } else {
        /* Diagnostic/reference initialization shares the same packet and
         * shader entries. Only mutable numerators need private copies. */
        for (input = 0; input < plan->count; ++input) {
            const struct fast_span_binding *leaf = plan->inputs + input;
            const GLuint attr = leaf->attribute, c = leaf->component;
            current[attr][c] = span->start[attr][c];
            nonfinite = _mm_or_si128(nonfinite, fast_span_nonfinite(current[attr][c],
                span->stepX[attr][c], span->stepY[attr][c]));
        }
        if (_mm_movemask_ps(_mm_castsi128_ps(nonfinite)))
            return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
    }
    if (plan->facing != MESA_KERNEL_NONE)
        for (lane = 0; lane < 4; ++lane)
            program->kernelValues[plan->facing][lane] = span->facing;

    /* Decide once per span. Short spans pay only the predicted comparison
     * in the packet loop; masks and tails retain the original entries. */
    wide_end = k->native_span8 && count >= k->native_span8_min ? count - 7 : 0;
    for (base = 0; base < count; base += 4) {
        if (base < wide_end &&
            mask[base] && mask[base + 1] && mask[base + 2] && mask[base + 3] &&
            mask[base + 4] && mask[base + 5] && mask[base + 6] && mask[base + 7]) {
            GLfloat w[4];
            /* Preserve the scalar Q sequence and both SSE divides. The
             * generated entry advances every numerator eight times. */
            fast_span_four(&q, dq, 4, w);
            _mm_storeu_ps(packet.inverseQ,
                _mm_div_ps(_mm_set1_ps(1.0f), _mm_loadu_ps(w)));
            fast_span_four(&q, dq, 4, w);
            _mm_storeu_ps(packet.inverseQ + 4,
                _mm_div_ps(_mm_set1_ps(1.0f), _mm_loadu_ps(w)));
            k->native_span8(program->kernelValues, &packet, colors + base);
            base += 4;
            continue;
        }
        const GLuint lanes = MIN2(4, count - base);
        GLuint bits = 0;
        GLfloat w[4];
        __m128 inverseQ;
        for (lane = 0; lane < lanes; ++lane)
            if (mask[base + lane]) bits |= 1u << lane;
        if (!bits) {
            /* Rejected packets still advance each aliased numerator once,
             * in the C adapter's order and with exactly its repeated adds. */
            for (lane = 0; lane < lanes; ++lane) q += dq;
            for (input = 0; input < plan->count; ++input) {
                const struct fast_span_binding *leaf = plan->inputs + input;
                for (lane = 0; lane < lanes; ++lane)
                    current[leaf->attribute][leaf->component] +=
                        span->stepX[leaf->attribute][leaf->component];
            }
            continue;
        }
        fast_span_four(&q, dq, lanes, w);
        inverseQ = _mm_div_ps(_mm_set1_ps(1.0f), _mm_loadu_ps(w));
        if (lanes == 4 || program->kernelNativeSpanTail) {
            _mm_storeu_ps(packet.inverseQ, inverseQ);
            if (bits == 15)
                k->native_span(program->kernelValues, &packet, colors + base);
            else {
                GLfloat result[4][4];
                if (lanes == 4)
                    k->native_span(program->kernelValues, &packet, result);
                else {
                    packet.lanes = lanes;
                    k->native_span_tail(program->kernelValues, &packet, result);
                }
                for (lane = 0; lane < lanes; ++lane)
                    if (bits & (1u << lane)) COPY_4V(colors[base + lane], result[lane]);
            }
            continue;
        }
        /* Disabling native tails keeps full packets native. Supply the same
         * partial interpolation to the ordinary shader entry, without
         * restarting the span's fixed-Q proof at its advanced Q value. */
        for (input = 0; input < plan->count; ++input) {
            const struct fast_span_binding *leaf = plan->inputs + input;
            const GLuint attr = leaf->attribute, c = leaf->component;
            const GLfloat step = span->stepX[attr][c];
            GLfloat raw[4];
            __m128 value;
            fast_span_four(&current[attr][c], step, lanes, raw);
            value = _mm_mul_ps(_mm_loadu_ps(raw), inverseQ);
            if (leaf->value[0] != MESA_KERNEL_NONE)
                _mm_storeu_ps(program->kernelValues[leaf->value[0]], value);
            if (leaf->value[1] != MESA_KERNEL_NONE)
                _mm_storeu_ps(program->kernelValues[leaf->value[1]],
                    _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(step),
                        _mm_mul_ps(value, _mm_set1_ps(dq))), inverseQ));
            if (leaf->value[2] != MESA_KERNEL_NONE)
                _mm_storeu_ps(program->kernelValues[leaf->value[2]],
                    _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(span->stepY[attr][c]),
                        _mm_mul_ps(value, _mm_set1_ps(dqy))), inverseQ));
        }
        fast_kernel_execute_fragment(program, bits);
        {
            GLfloat result[4][4];
            fast_kernel_store_packet(program, k->output[FRAG_RESULT_COLR],
                (GLubyte *) result, sizeof(result[0]));
            for (lane = 0; lane < lanes; ++lane)
                if (bits & (1u << lane)) COPY_4V(colors[base + lane], result[lane]);
        }
    }
    return GL_TRUE;
}
#endif

GLboolean
_mesa_execute_interpolated_fragment_span(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4])
{
#if defined(OSMESA_ENABLE_SHADER_JIT) && MESA_FAST_PROGRAM_SIMD
    if (program && program->kernelNativeSpan && count &&
        (count >= 4 || program->kernelNativeSpanTail) &&
        !(program->kernel->inputs & ~span->available)) {
        GLuint slope;
        /* Inspect both signs of zero without adding a floating-point
         * comparison (and its possible exception) to the reference path. */
        memcpy(&slope, &span->stepX[FRAG_ATTRIB_WPOS][3], sizeof(slope));
        if (slope & 0x7fffffffu)
            return fast_execute_native_fragment_span(program, span, mask, count, colors);
    }
#endif
    return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
}

#define SPAN_EXECUTE_FUNCTION _mesa_execute_texture_fragment_blocks
#define SPAN_EXECUTE_BLOCKS 1
#include "prog_execute_span.h"


static void
fast_kernel_sample_packet(const struct gl_program_fast *program,
    const struct prog_instruction *inst, GLuint mask,
    const GLfloat coords[4][4], GLfloat colors[4][4])
{
    const struct gl_program_machine *machine = program->machine;
    const GLfloat *dx = NULL, *dy = NULL;
    const GLfloat (*packed)[4] = coords;
    GLfloat projected[4][4], sampled[4][4], bias[4] = {0};
    GLfloat (*result)[4] = mask == 15 ? colors : sampled;
    GLuint columns[4], count = 4, lane;
    /* Full ordinary packets can use the scheduler's arrays directly.
     * Projection and branch masks need temporary coordinate storage. */
    if (mask != 15 || inst->Opcode == OPCODE_TXP) {
        count = 0;
        for (lane = 0; lane < 4; ++lane) {
            GLfloat *coord = projected[count];
            if (!(mask & (1u << lane))) continue;
            COPY_4V(coord, coords[lane]);
            if (inst->Opcode == OPCODE_TXP && coord[3] != 0.0f) {
                coord[0] /= coord[3];
                coord[1] /= coord[3];
                coord[2] /= coord[3];
            }
            columns[count++] = lane;
        }
        packed = (const GLfloat (*)[4]) projected;
    }
    if (inst->Opcode == OPCODE_TXB) {
        const struct gl_texture_unit *unit = program->ctx->Texture.Unit + inst->TexSrcUnit;
        for (lane = 0; lane < count; ++lane) {
            /* Preserve the scalar path's addition order. */
            bias[lane] = unit->LodBias + packed[lane][3];
            if (unit->_Current) bias[lane] += unit->_Current->LodBias;
        }
    }
    if (machine->NumDeriv > 0 && inst->SrcReg[0].File == PROGRAM_INPUT &&
        inst->SrcReg[0].Index == FRAG_ATTRIB_TEX0 + (GLint) inst->TexSrcUnit) {
        dx = machine->DerivX[inst->SrcReg[0].Index];
        dy = machine->DerivY[inst->SrcReg[0].Index];
    }
    machine->FetchTexels(program->ctx, inst->TexSrcUnit, count,
                        packed, bias, dx, dy, result);
    if (mask != 15)
        for (lane = 0; lane < count; ++lane) COPY_4V(colors[columns[lane]], sampled[lane]);
}

/* Keep the existing sampler/LOD contract while packetizing surrounding
 * arithmetic. Sampler uniforms rewrite TexSrcUnit in place, so fetch the
 * current instruction instead of caching its resolved unit in the kernel. */
static void
fast_kernel_sample(void *data, GLuint pc, GLuint mask,
                   const GLfloat coords[4][4], GLfloat colors[4][4])
{
    const struct gl_program_fast *program = (const struct gl_program_fast *) data;
    const struct gl_program_machine *machine = program->machine;
    const struct prog_instruction *inst = machine->CurProgram->Instructions + pc;
    GLuint lane;
    if (machine->FetchTexels && (mask & (mask - 1))) {
        fast_kernel_sample_packet(program, inst, mask, coords, colors);
        return;
    }
    for (lane = 0; lane < 4; ++lane) {
        GLfloat coord[4], bias = 0.0f;
        if (!(mask & (1u << lane))) continue;
        COPY_4V(coord, coords[lane]);
        if (inst->Opcode == OPCODE_TXP && coord[3] != 0.0f) {
            coord[0] /= coord[3];
            coord[1] /= coord[3];
            coord[2] /= coord[3];
        } else if (inst->Opcode == OPCODE_TXB) {
            const struct gl_texture_unit *unit =
                program->ctx->Texture.Unit + inst->TexSrcUnit;
            bias = unit->LodBias + coord[3];
            if (unit->_Current) bias += unit->_Current->LodBias;
        }
        fetch_texel(program->ctx, machine, inst, coord, bias, colors[lane]);
    }
}

static INLINE void
fast_kernel_execute_fragment(const struct gl_program_fast *program, GLuint mask)
{
    if (program->kernel->texture_count)
        _mesa_kernel_execute_textured(program->kernel, program->kernelValues,
            mask, fast_kernel_sample, (void *) program);
    else
        _mesa_kernel_execute(program->kernel, program->kernelValues);
}

static void
fast_kernel_fragment(const struct gl_program_fast *program,
                     const GLuint columns[4], GLboolean single)
{
    const struct mesa_kernel *k = program->kernel;
    const struct fast_kernel_inputs *bindings = fast_kernel_input_bindings(program);
    const GLuint lanes = single ? 1 : 4;
    GLuint step, lane;
#if MESA_FAST_PROGRAM_SIMD
    if (k->simd && !single) {
        fast_kernel_fragment_inputs(program, columns);
        fast_kernel_execute_fragment(program, 15);
        return;
    }
#endif
    for (step = 0; step < bindings->count; ++step) {
        GLuint i = bindings->values[step];
        const struct mesa_kernel_node *n = k->nodes + i;
        for (lane = 0; lane < lanes; ++lane) {
            const struct gl_program_machine *machine = program->machine;
            GLfloat value = machine->Attribs[n->index][columns[lane]]
                                            [n->component];
            if (n->op == MESA_K_DDX || n->op == MESA_K_DDY) {
                const GLfloat (*derivative)[4] = n->op == MESA_K_DDX ?
                    (const GLfloat (*)[4]) machine->DerivX :
                    (const GLfloat (*)[4]) machine->DerivY;
                const GLfloat q =
                    machine->Attribs[FRAG_ATTRIB_WPOS][columns[lane]][3];
                value = (derivative[n->index][n->component] - value *
                         derivative[FRAG_ATTRIB_WPOS][3]) * (1.0f / q);
            }
            program->kernelValues[i][lane] = value;
        }
        /* Scalar tails still execute a packet, but input gathering and
         * derivative divisions need only be done for its one live lane. */
        if (single)
            for (lane = 1; lane < 4; ++lane)
                program->kernelValues[i][lane] = program->kernelValues[i][0];
    }
    fast_kernel_execute_fragment(program, single ? 1 : 15);
}

GLboolean
_mesa_fragment_packet_supported(const struct gl_program_fast *program,
                                 GLbitfield available)
{
    GLuint i;
    if (!program || !program->kernelGatherSpan || !program->kernelSpanPlan ||
        program->kernel->texture_count)
        return GL_FALSE;
    for (i = 0; i < program->kernelSpanPlan->count; ++i) {
        const GLuint attr = program->kernelSpanPlan->inputs[i].attribute;
        if (attr < FRAG_ATTRIB_VAR0 || !(available & (1u << attr)))
            return GL_FALSE;
    }
    return GL_TRUE;
}

static INLINE void
fast_gather_fragment_packet_lane(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, GLuint lane, GLuint column)
{
    const struct fast_span_plan *plan = program->kernelSpanPlan;
    GLfloat q = span->start[FRAG_ATTRIB_WPOS][3], inverseQ;
    GLuint i, step;
    ASSERT(lane < 4);
    ASSERT(column < 3);
    /* Match the ordinary span's repeated additions, including masked
     * columns. Multiplying a step by the column changes float rounding. */
    for (step = 0; step < column; ++step)
        q += span->stepX[FRAG_ATTRIB_WPOS][3];
    inverseQ = 1.0f / q;
    if (plan->facing != MESA_KERNEL_NONE)
        program->kernelValues[plan->facing][lane] = span->facing;
    for (i = 0; i < plan->count; ++i) {
        const struct fast_span_binding *leaf = plan->inputs + i;
        const GLuint attr = leaf->attribute, c = leaf->component;
        /* Match interpolate_varying, then the ordinary single-lane
         * analytic derivative. Each lane retains its own primitive's
         * planes; these are not spatial neighbors or helper invocations. */
        GLfloat current = span->start[attr][c], value;
        for (step = 0; step < column; ++step)
            current += span->stepX[attr][c];
        value = current * inverseQ;
        if (leaf->value[0] != MESA_KERNEL_NONE)
            program->kernelValues[leaf->value[0]][lane] = value;
        if (leaf->value[1] != MESA_KERNEL_NONE)
            program->kernelValues[leaf->value[1]][lane] =
                (span->stepX[attr][c] - value * span->stepX[FRAG_ATTRIB_WPOS][3]) * inverseQ;
        if (leaf->value[2] != MESA_KERNEL_NONE)
            program->kernelValues[leaf->value[2]][lane] =
                (span->stepY[attr][c] - value * span->stepY[FRAG_ATTRIB_WPOS][3]) * inverseQ;
    }
}

void
_mesa_gather_fragment_packet_lane(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, GLuint lane)
{
    if (program->kernelNativePacketInputs && fast_kernel_input_bindings(program)->derivatives &&
        program->kernel->native_packet_input[0](program->kernelValues, span, lane)) {
        return;
    }
    fast_gather_fragment_packet_lane(program, span, lane, 0);
}

void
_mesa_gather_fragment_packet_column(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, GLuint lane, GLuint column)
{
    if (program->kernelNativePacketInputs && fast_kernel_input_bindings(program)->derivatives && column < 3 &&
        program->kernel->native_packet_input[column](program->kernelValues, span, lane)) {
        return;
    }
    /* Constant columns let the compiler remove the advance loops from
     * every live component. Column zero keeps the established entry. */
    switch (column) {
    case 0: _mesa_gather_fragment_packet_lane(program, span, lane); break;
    case 1: fast_gather_fragment_packet_lane(program, span, lane, 1); break;
    case 2: fast_gather_fragment_packet_lane(program, span, lane, 2); break;
    default: ASSERT(0);
    }
}

void
_mesa_execute_fragment_packet(const struct gl_program_fast *program,
                              GLuint count, GLfloat colors[4][4])
{
    const struct fast_kernel_inputs *inputs = fast_kernel_input_bindings(program);
    GLuint i, lane;
    ASSERT(count > 0 && count <= 4);
    /* Match ordinary padded tails, including unused-lane arithmetic on
     * exceptional values. Uniform leaves already contain four copies. */
    for (i = 0; i < inputs->count; ++i) {
        GLfloat *value = program->kernelValues[inputs->values[i]];
        for (lane = count; lane < 4; ++lane) value[lane] = value[count - 1];
    }
    _mesa_kernel_execute(program->kernel, program->kernelValues);
    fast_kernel_store_packet(program, program->kernel->output[FRAG_RESULT_COLR],
                             (GLubyte *) colors, sizeof(colors[0]));
}

/* Containment lets the existing packet adapter supply identical arithmetic
 * and scratch cleanup. Its VM instructions, machine and context stay NULL:
 * only the independently owned pure-color packet interface is exposed. */
struct gl_fragment_snapshot {
    struct gl_program_fast program; /* First, for the ordinary destructor. */
};

size_t
_mesa_fragment_snapshot_size(const struct gl_fragment_snapshot *snapshot)
{
    const struct gl_program_fast *program = &snapshot->program;
    const struct fast_kernel_inputs *inputs = program->kernelActiveInputs;
    /* Include owned scratch and bindings, not the shared immutable kernel. */
    return sizeof(*snapshot) + _mesa_kernel_value_count(program->kernel) *
        sizeof(*program->kernelValues) +
        sizeof(*program->kernelSpanPlan) + (inputs ? sizeof(*inputs) +
        inputs->groupCount * sizeof(*inputs->groups) +
        inputs->count * sizeof(*inputs->values) : 0);
}

struct gl_fragment_snapshot *
_mesa_capture_fragment_snapshot(const struct gl_program_fast *source,
                                GLbitfield available)
{
    struct gl_fragment_snapshot *snapshot;
    struct gl_program_fast *program;
    const struct mesa_kernel *kernel;
    GLuint i;
    if (!_mesa_fragment_packet_supported(source, available) || !source->kernelCache)
        return NULL;
    snapshot = (struct gl_fragment_snapshot *) calloc(1, sizeof(*snapshot));
    if (!snapshot) return NULL;
    program = &snapshot->program;
    kernel = program->kernel = source->kernel;
    program->kernelCache = source->kernelCache;
    _mesa_kernel_cache_retain(program->kernelCache);
    program->kernelInputs = source->kernelInputs; /* Immutable kernel storage. */
    program->kernelGatherSpan = GL_TRUE;
    program->kernelFragmentBatch = GL_TRUE;
    program->kernelNativeSpan = source->kernelNativeSpan;
    program->kernelNativeSpanTail = source->kernelNativeSpanTail;
    program->kernelNativeSpanInit = source->kernelNativeSpanInit;
    program->kernelNativePacketInputs = source->kernelNativePacketInputs;
    program->kernelValues = (GLfloat (*)[4]) calloc(_mesa_kernel_value_count(kernel), sizeof(*program->kernelValues));
    program->kernelSpanPlan = (struct fast_span_plan *) malloc(sizeof(*program->kernelSpanPlan));
    if (!program->kernelValues || !program->kernelSpanPlan) goto fail;
    /* Do not copy invocation scratch: only scheduled uniform values are
     * immutable across executions, including when cloning a live snapshot. */
    for (i = 0; i < kernel->uniform_count; ++i) {
        const GLuint value = kernel->schedule[i];
        memcpy(program->kernelValues[value], source->kernelValues[value],
               sizeof(program->kernelValues[value]));
    }
    program->kernelSpanPlan->count = source->kernelSpanPlan->count;
    program->kernelSpanPlan->facing = source->kernelSpanPlan->facing;
    memcpy(program->kernelSpanPlan->inputs, source->kernelSpanPlan->inputs,
           source->kernelSpanPlan->count * sizeof(source->kernelSpanPlan->inputs[0]));
    if (source->kernelActiveInputs) {
        const struct fast_kernel_inputs *inputs = source->kernelActiveInputs;
        struct fast_kernel_inputs *copy;
        struct mesa_kernel_input *groups;
        GLuint *values;
        copy = (struct fast_kernel_inputs *) malloc(sizeof(*copy) +
            inputs->groupCount * sizeof(*groups) + inputs->count * sizeof(*values));
        if (!copy) goto fail;
        groups = (struct mesa_kernel_input *) (copy + 1);
        values = (GLuint *) (groups + inputs->groupCount);
        *copy = *inputs;
        copy->groups = groups;
        copy->values = values;
        memcpy(groups, inputs->groups, inputs->groupCount * sizeof(*groups));
        memcpy(values, inputs->values, inputs->count * sizeof(*values));
        program->kernelActiveInputs = copy;
    }
    return snapshot;
fail:
    _mesa_destroy_fast_program(program);
    return NULL;
}

struct gl_fragment_snapshot *
_mesa_clone_fragment_snapshot(const struct gl_fragment_snapshot *source)
{
    /* Admission and input availability were already checked by capture.
     * Frozen bindings cannot start reading another attribute afterward. */
    return source ? _mesa_capture_fragment_snapshot(&source->program, ~0u) : NULL;
}

void
_mesa_destroy_fragment_snapshot(struct gl_fragment_snapshot *snapshot)
{
    if (snapshot) _mesa_destroy_fast_program(&snapshot->program);
}

void
_mesa_snapshot_fragment_lane(struct gl_fragment_snapshot *snapshot,
    const struct gl_fragment_span_inputs *span, GLuint lane)
{
    _mesa_gather_fragment_packet_lane(&snapshot->program, span, lane);
}

void
_mesa_snapshot_fragment_column(struct gl_fragment_snapshot *snapshot,
    const struct gl_fragment_span_inputs *span, GLuint lane, GLuint column)
{
    _mesa_gather_fragment_packet_column(&snapshot->program, span, lane, column);
}

void
_mesa_execute_fragment_snapshot(struct gl_fragment_snapshot *snapshot,
                                GLuint count, GLfloat colors[4][4])
{
    _mesa_execute_fragment_packet(&snapshot->program, count, colors);
}

void
_mesa_execute_fragment_snapshot_span(struct gl_fragment_snapshot *snapshot,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4])
{
    struct gl_fragment_span_inputs captured = *span;
    GLboolean executed;
    /* Uniform branches may have pruned statically mentioned attributes.
     * Capture already proved the active plan against the supplied planes. */
    captured.available = ~0u;
    executed = _mesa_execute_interpolated_fragment_span(&snapshot->program,
                                                       &captured, mask, count, colors);
    ASSERT(executed);
    (void) executed;
}

GLboolean
_mesa_kernel_fragment_span_supported(const struct gl_program_fast *program)
{
    return program && program->kernelGatherSpan;
}

/* The ordinary interpolator has already supplied every attribute here,
 * including built-in colors, fog and window coordinates. Keep its gather
 * order and scalar-tail arithmetic, but validate once per span and avoid
 * resetting VM registers that compiled kernels never read. */
GLboolean
_mesa_execute_kernel_fragment_span(const struct gl_program_fast *program,
    GLfloat (*attribs)[MAX_WIDTH][4], GLfloat (*derivX)[4], GLfloat (*derivY)[4],
    GLfloat facing, const GLubyte *mask, GLuint start, GLuint end)
{
    struct gl_program_machine *machine;
    const GLuint *output;
    GLuint column = start;
    GLboolean setFacing, native;
    if (!program || !program->kernelGatherSpan) return GL_FALSE;
    native = program->kernelNativeFragment &&
        !fast_kernel_input_bindings(program)->derivatives;
    machine = program->machine;
    machine->Attribs = attribs;
    machine->DerivX = derivX;
    machine->DerivY = derivY;
    machine->NumDeriv = FRAG_ATTRIB_MAX;
    output = program->kernel->output[FRAG_RESULT_COLR];
    setFacing = program->ctx->Shader.CurrentProgram &&
                (program->kernel->inputs & FRAG_BIT_FOGC);
    while (column < end) {
        GLuint columns[4], count = 0, lane, c;
        while (column < end && count < 4) {
            if (mask[column]) {
                if (setFacing) attribs[FRAG_ATTRIB_FOGC][column][1] = facing;
                columns[count++] = column;
            }
            ++column;
        }
        if (!count) break;
        for (lane = count; lane < 4; ++lane) columns[lane] = columns[count - 1];
        if (native) {
            /* The leaf entry loads all four columns before writing colors.
             * Masked/padded packets use temporary output so only covered
             * columns are changed, including an in-place primary color. */
            if (count == 4 && columns[3] == columns[0] + 3) {
                program->kernel->native_fragment(program->kernelValues,
                    (const GLfloat (*)[MAX_WIDTH][4]) attribs, columns,
                    attribs[FRAG_ATTRIB_COL0] + columns[0]);
            } else {
                GLfloat colors[4][4];
                program->kernel->native_fragment(program->kernelValues,
                    (const GLfloat (*)[MAX_WIDTH][4]) attribs, columns, colors);
                for (lane = 0; lane < count; ++lane)
                    COPY_4V(attribs[FRAG_ATTRIB_COL0][columns[lane]], colors[lane]);
            }
            continue;
        }
        /* Preserve the established one-lane gather (and its derivative
         * rounding), even though the selected arithmetic kernel is SIMD. */
        fast_kernel_fragment(program, columns, count == 1);
        if (count == 1) {
            for (c = 0; c < 4; ++c)
                attribs[FRAG_ATTRIB_COL0][columns[0]][c] =
                    program->kernelValues[output[c]][0];
        } else if (count == 4 && columns[3] == columns[0] + 3) {
            fast_kernel_store_packet(program, output,
                (GLubyte *) attribs[FRAG_ATTRIB_COL0][columns[0]], sizeof(attribs[0][0]));
        } else {
            GLfloat colors[4][4];
            fast_kernel_store_packet(program, output, (GLubyte *) colors, sizeof(colors[0]));
            for (lane = 0; lane < count; ++lane)
                COPY_4V(attribs[FRAG_ATTRIB_COL0][columns[lane]], colors[lane]);
        }
    }
    return GL_TRUE;
}

GLbitfield
_mesa_fast_fragment_quad_inputs(const struct gl_program_fast *program)
{
    const struct mesa_kernel *k = program ? program->kernel : NULL;
    GLuint i;
    if (!k || !k->quad) return 0;
    for (i = 0; i < k->output_count; ++i)
        if (k->output_attributes[i] >= FRAG_RESULT_MAX) return 0;
    return k->inputs | FRAG_BIT_WPOS;
}

#if MESA_FAST_PROGRAM_SIMD
/* Compact quad inputs can use the same attribute grouping as horizontal
 * packets. Transpose each group once instead of gathering each component
 * separately, including the analytic derivative leaves of mixed kernels. */
static void
fast_kernel_quad_inputs(const struct gl_program_fast *program,
                        const GLfloat inputs[FRAG_ATTRIB_MAX][4][4])
{
    const struct fast_kernel_inputs *bindings = fast_kernel_input_bindings(program);
    const struct gl_program_machine *machine = program->machine;
    __m128 inverseQ = _mm_setzero_ps();
    GLuint group, c;
    if (bindings->derivatives)
        inverseQ = _mm_div_ps(_mm_set1_ps(1.0f),
            _mm_set_ps(inputs[FRAG_ATTRIB_WPOS][3][3],
                       inputs[FRAG_ATTRIB_WPOS][2][3],
                       inputs[FRAG_ATTRIB_WPOS][1][3],
                       inputs[FRAG_ATTRIB_WPOS][0][3]));
    for (group = 0; group < bindings->groupCount; ++group) {
        const struct mesa_kernel_input *input = bindings->groups + group;
        const GLfloat (*src)[4] = inputs[input->attribute];
        __m128 v[4];
        v[0] = _mm_loadu_ps(src[0]);
        v[1] = _mm_loadu_ps(src[1]);
        v[2] = _mm_loadu_ps(src[2]);
        v[3] = _mm_loadu_ps(src[3]);
        _MM_TRANSPOSE4_PS(v[0], v[1], v[2], v[3]);
        for (c = 0; c < 4; ++c) {
            if (input->value[c] == MESA_KERNEL_NONE) continue;
            if (input->op != MESA_K_INPUT) {
                const GLfloat (*derivative)[4] = input->op == MESA_K_DDX ?
                    (const GLfloat (*)[4]) machine->DerivX :
                    (const GLfloat (*)[4]) machine->DerivY;
                v[c] = _mm_mul_ps(_mm_sub_ps(
                    _mm_set1_ps(derivative[input->attribute][c]),
                    _mm_mul_ps(v[c], _mm_set1_ps(derivative[FRAG_ATTRIB_WPOS][3]))),
                    inverseQ);
            }
            _mm_storeu_ps(program->kernelValues[input->value[c]], v[c]);
        }
    }
}
#endif

GLboolean
_mesa_execute_fast_fragment_quad(const struct gl_program_fast *program,
    const GLfloat inputs[FRAG_ATTRIB_MAX][4][4],
    GLfloat outputs[4][FRAG_RESULT_MAX][4])
{
    const struct mesa_kernel *k = program ? program->kernel : NULL;
    const struct fast_kernel_inputs *bindings;
    GLuint step, lane;
    if (!_mesa_fast_fragment_quad_inputs(program)) return GL_FALSE;
    bindings = fast_kernel_input_bindings(program);
#if MESA_FAST_PROGRAM_SIMD
    if (k->simd) {
        fast_kernel_quad_inputs(program, inputs);
    } else
#endif
    {
        for (step = 0; step < bindings->count; ++step) {
            GLuint i = bindings->values[step];
            const struct mesa_kernel_node *n = k->nodes + i;
            for (lane = 0; lane < 4; ++lane) {
                GLfloat value = inputs[n->index][lane][n->component];
                if (n->op == MESA_K_DDX || n->op == MESA_K_DDY) {
                    const GLfloat (*derivative)[4] = n->op == MESA_K_DDX ?
                        (const GLfloat (*)[4]) program->machine->DerivX :
                        (const GLfloat (*)[4]) program->machine->DerivY;
                    value = (derivative[n->index][n->component] - value *
                        derivative[FRAG_ATTRIB_WPOS][3]) *
                        (1.0f / inputs[FRAG_ATTRIB_WPOS][lane][3]);
                }
                program->kernelValues[i][lane] = value;
            }
        }
    }
    fast_kernel_execute_fragment(program, 15);
    for (step = 0; step < k->output_count; ++step) {
        GLuint attr = k->output_attributes[step];
        GLuint c;
        /* Unwritten shader components are undefined, but must not turn
         * into uninitialized C reads in the framebuffer adapter. */
        for (c = 0; c < 4; ++c)
            if (k->output[attr][c] == MESA_KERNEL_NONE)
                for (lane = 0; lane < 4; ++lane) outputs[lane][attr][c] = 0;
        fast_kernel_store_packet(program, k->output[attr],
            (GLubyte *) outputs[0][attr], sizeof(outputs[0]));
    }
    return GL_TRUE;
}

static void
fast_kernel_single(const struct gl_program_fast *program)
{
    const struct mesa_kernel *k = program->kernel;
    const struct fast_kernel_inputs *bindings = fast_kernel_input_bindings(program);
    struct gl_program_machine *machine = program->machine;
    GLuint i, component, lane, step;
    if (machine->CurProgram->Target == GL_VERTEX_PROGRAM_ARB) {
        for (step = 0; step < bindings->count; ++step) {
            i = bindings->values[step];
            const struct mesa_kernel_node *n = k->nodes + i;
            for (lane = 0; lane < 4; ++lane)
                program->kernelValues[i][lane] =
                    machine->VertAttribs[n->index][n->component];
        }
        _mesa_kernel_execute(k, program->kernelValues);
    } else {
        GLuint columns[4];
        for (lane = 0; lane < 4; ++lane) columns[lane] = machine->CurElement;
        fast_kernel_fragment(program, columns, GL_TRUE);
    }
    for (step = 0; step < k->output_count; ++step) {
        i = k->output_attributes[step];
        for (component = 0; component < 4; ++component)
            if (k->output[i][component] != MESA_KERNEL_NONE)
                machine->Outputs[i][component] =
                    program->kernelValues[k->output[i][component]][0];
    }
}

GLbitfield
_mesa_fast_vertex_constant_outputs(const struct gl_program_fast *program,
    GLuint count, GLuint numInputs, const GLuint *inputAttributes,
    const GLuint *inputStrides)
{
    GLbitfield varying = ~0u, outputs = 0;
    const struct mesa_kernel *k;
    GLuint i;
    if (!program || !program->vertexOutputPlans)
        return 0;
    for (i = 0; i < numInputs; ++i)
        if (inputAttributes[i] < VERT_ATTRIB_MAX && !inputStrides[i])
            varying &= ~(1u << inputAttributes[i]);
    if (!program->kernel) {
#if MESA_FAST_PROGRAM_SIMD
        if (program->vertexTransforms)
            return _mesa_vertex_transform_constant_outputs(
                program->vertexTransforms, count, varying);
#else
        (void) count;
#endif
        return 0;
    }
    k = program->kernel;
    for (i = 0; i < k->output_count; ++i) {
        const GLuint attr = k->output_attributes[i];
        if ((k->vertex_output_candidates & (1u << attr)) &&
            !(k->vertex_output_inputs[attr] & varying))
            outputs |= 1u << attr;
    }
    return outputs & ~(1u << VERT_RESULT_HPOS);
}

/* With no varying arithmetic, SSA outputs alias inputs or the uniform
 * prelude. Resolve those bindings once and copy directly to the vertex
 * results, including short tails, without four-lane scratch packing. */
static void
fast_kernel_copy_vertices(const struct gl_program_fast *program, GLuint count,
    const GLuint *binding, const GLuint *inputSizes, const GLuint *inputStrides,
    const GLubyte *const *inputData, GLuint numOutputs,
    const GLuint *outputAttributes, GLubyte *const *outputData,
    const GLuint *outputStrides)
{
    const struct mesa_kernel *k = program->kernel;
    const GLfloat defaults[4] = {0, 0, 0, 1};
    GLuint output, vertex, c;
    for (output = 0; output < numOutputs; ++output) {
        const GLuint vertices = outputStrides[output] ? count : MIN2(count, 1);
        const GLuint *values = k->output[outputAttributes[output]];
        const GLubyte *source[4] = {NULL, NULL, NULL, NULL};
        GLuint stride[4] = {0, 0, 0, 0};
        GLuint copySlot = MESA_KERNEL_NONE;
        GLboolean copy = GL_TRUE;
        for (c = 0; c < 4; ++c) {
            const struct mesa_kernel_node *n;
            if (values[c] == MESA_KERNEL_NONE) { copy = GL_FALSE; continue; }
            n = k->nodes + values[c];
            if (n->op == MESA_K_INPUT) {
                GLuint slot = binding[n->index];
                if (!c) copySlot = slot;
                copy &= slot == copySlot && n->component == c &&
                    inputSizes[slot] == 4;
                if (n->component < inputSizes[slot]) {
                    source[c] = inputData[slot] + n->component * sizeof(GLfloat);
                    stride[c] = inputStrides[slot];
                } else {
                    source[c] = (const GLubyte *) (defaults + n->component);
                }
            } else {
                copy = GL_FALSE;
                source[c] = (const GLubyte *) program->kernelValues[values[c]];
            }
        }
        if (copy && inputStrides[copySlot] == 4 * sizeof(GLfloat) &&
            outputStrides[output] == 4 * sizeof(GLfloat)) {
            memmove(outputData[output], inputData[copySlot],
                    (size_t) count * 4 * sizeof(GLfloat));
            continue;
        }
        for (vertex = 0; vertex < vertices; ++vertex) {
            GLfloat *dst = (GLfloat *) (outputData[output] +
                vertex * outputStrides[output]);
            for (c = 0; c < 4; ++c)
                if (source[c])
                    dst[c] = *(const GLfloat *) (source[c] + vertex * stride[c]);
        }
    }
}

/* These cursors belong to one vertex batch, never to the cached program.
 * Uniform input demand has already been prepared for its current context.
 * Input nodes are immutable during execution, so current attributes and
 * implicit short-vector components need to be broadcast only once. */
struct fast_vertex_input {
    const GLubyte *data;
    GLuint stride, size, value[4];
};

static GLuint
fast_prepare_vertex_inputs(const struct gl_program_fast *program,
    const GLuint *binding, const GLuint *sizes, const GLuint *strides,
    const GLubyte *const *data, struct fast_vertex_input *plan)
{
    const struct fast_kernel_inputs *inputs = fast_kernel_input_bindings(program);
    GLuint group, count = 0, c;
    if (inputs->groupCount > VERT_ATTRIB_MAX || inputs->derivatives)
        return MESA_KERNEL_NONE;
    for (group = 0; group < inputs->groupCount; ++group) {
        const struct mesa_kernel_input *input = inputs->groups + group;
        const GLuint slot = binding[input->attribute];
        struct fast_vertex_input *dst = plan + count;
        GLboolean varying = GL_FALSE;
        dst->data = data[slot];
        dst->stride = strides[slot];
        dst->size = sizes[slot];
        for (c = 0; c < 4; ++c) {
            const GLuint value = input->value[c];
            dst->value[c] = value;
            if (value == MESA_KERNEL_NONE) continue;
            if (!dst->stride || c >= dst->size) {
                const GLfloat v = c < dst->size ?
                    ((const GLfloat *) dst->data)[c] : (c == 3 ? 1.0f : 0.0f);
                ASSIGN_4V(program->kernelValues[value], v, v, v, v);
                dst->value[c] = MESA_KERNEL_NONE;
            } else {
                varying = GL_TRUE;
            }
        }
        count += varying;
    }
    return count;
}

static void
fast_load_vertex_inputs(const struct gl_program_fast *program,
    struct fast_vertex_input *plan, GLuint count, GLboolean advance)
{
    GLuint group, c;
#if MESA_FAST_PROGRAM_SIMD
    if (program->kernel->simd) {
        for (group = 0; group < count; ++group) {
            struct fast_vertex_input *input = plan + group;
            const GLubyte *src = input->data;
            const size_t stride = input->stride;
            __m128 v[4];
            v[0] = fast_kernel_load_vertex((const GLfloat *) src, input->size);
            v[1] = fast_kernel_load_vertex((const GLfloat *) (src + stride), input->size);
            v[2] = fast_kernel_load_vertex((const GLfloat *) (src + 2 * stride), input->size);
            v[3] = fast_kernel_load_vertex((const GLfloat *) (src + 3 * stride), input->size);
            _MM_TRANSPOSE4_PS(v[0], v[1], v[2], v[3]);
            for (c = 0; c < 4; ++c)
                if (input->value[c] != MESA_KERNEL_NONE)
                    _mm_storeu_ps(program->kernelValues[input->value[c]], v[c]);
            if (advance) input->data += 4 * stride;
        }
        return;
    }
#endif
    for (group = 0; group < count; ++group) {
        struct fast_vertex_input *input = plan + group;
        const GLubyte *src = input->data;
        const size_t stride = input->stride;
        for (c = 0; c < 4; ++c) {
            GLuint lane;
            if (input->value[c] == MESA_KERNEL_NONE) continue;
            for (lane = 0; lane < 4; ++lane)
                program->kernelValues[input->value[c]][lane] =
                    ((const GLfloat *) (src + lane * stride))[c];
        }
        if (advance) input->data += 4 * stride;
    }
}

/* Resolve complete varying outputs once per batch. Their scratch addresses
 * stay fixed while the kernel replaces values; no program or context keeps
 * pointers into these caller-owned result arrays. Partial outputs retain
 * the general stores so unwritten components remain untouched. */
struct fast_vertex_output {
    const GLfloat *value[4];
    GLubyte *data;
    GLuint stride;
};

static void
fast_store_vertex_outputs(const struct fast_vertex_output *plan, GLuint count,
                          GLuint base, GLboolean simd)
{
    GLuint i, lane;
#if MESA_FAST_PROGRAM_SIMD
    if (simd) {
        for (i = 0; i < count; ++i) {
            const struct fast_vertex_output *out = plan + i;
            const size_t stride = out->stride;
            GLubyte *dest = out->data + (size_t) base * stride;
            __m128 x = _mm_loadu_ps(out->value[0]);
            __m128 y = _mm_loadu_ps(out->value[1]);
            __m128 z = _mm_loadu_ps(out->value[2]);
            __m128 w = _mm_loadu_ps(out->value[3]);
            _MM_TRANSPOSE4_PS(x, y, z, w);
            _mm_storeu_ps((GLfloat *) dest, x);
            _mm_storeu_ps((GLfloat *) (dest + stride), y);
            _mm_storeu_ps((GLfloat *) (dest + 2 * stride), z);
            _mm_storeu_ps((GLfloat *) (dest + 3 * stride), w);
        }
        return;
    }
#else
    (void) simd;
#endif
    for (i = 0; i < count; ++i) {
        const struct fast_vertex_output *out = plan + i;
        for (lane = 0; lane < 4; ++lane) {
            GLfloat *dest = (GLfloat *) (out->data +
                (size_t) (base + lane) * out->stride);
            dest[0] = out->value[0][lane];
            dest[1] = out->value[1][lane];
            dest[2] = out->value[2][lane];
            dest[3] = out->value[3][lane];
        }
    }
}

/* The generated leaf consumes these descriptors before returning. Current
 * attributes and short-vector defaults have already been broadcast; omit
 * inactive groups so no pointer from an untaken uniform arm is accessed. */
static GLboolean
fast_kernel_native_vertices(const struct gl_program_fast *program, GLuint count,
    const GLuint *binding, const GLuint *sizes, const GLuint *strides,
    const GLubyte *const *data, GLuint numOutputs, const GLuint *outputs,
    GLubyte *const *outputData, const GLuint *outputStrides)
{
    const struct fast_kernel_inputs *inputs = fast_kernel_input_bindings(program);
    struct mesa_kernel_vertex_batch batch;
    GLuint i;
    /* Generated stores follow the immutable kernel's attribute order.
     * Keep the general adapter for callers requesting another order. */
    for (i = 1; i < numOutputs; ++i)
        if (outputs[i] <= outputs[i - 1]) return GL_FALSE;
    memset(&batch, 0, sizeof(batch));
    for (i = 0; i < inputs->groupCount; ++i) {
        const GLuint attr = inputs->groups[i].attribute;
        const GLuint slot = binding[attr];
        if (!sizes[slot] || sizes[slot] > 4) return GL_FALSE;
        if (strides[slot]) {
            batch.input[attr].data = data[slot];
            batch.input[attr].stride = strides[slot];
            batch.input[attr].size = sizes[slot];
        }
    }
    for (i = 0; i < numOutputs; ++i) {
        batch.output[outputs[i]].data = outputData[i];
        batch.output[outputs[i]].stride = outputStrides[i];
    }
    program->kernel->native_vertex(program->kernelValues, count, &batch);
    return GL_TRUE;
}

static GLuint
fast_kernel_batch(const struct gl_program_fast *program, GLuint count,
                  GLuint numInputs, const GLuint *inputAttributes,
                  const GLuint *inputSizes, const GLuint *inputStrides,
                  const GLubyte *const *inputData, GLuint numOutputs,
                  const GLuint *outputAttributes,
                  GLubyte *const *outputData, const GLuint *outputStrides)
{
    const struct mesa_kernel *k = program->kernel;
    const struct fast_kernel_inputs *bindings = fast_kernel_input_bindings(program);
    GLuint binding[VERT_ATTRIB_MAX], base, i, lane, step;
    GLuint varyingOutputs[MESA_KERNEL_OUTPUTS], numVaryingOutputs = 0;
    struct fast_vertex_input inputPlan[VERT_ATTRIB_MAX];
    struct fast_vertex_output outputPlan[MESA_KERNEL_OUTPUTS];
    GLuint plannedInputs = MESA_KERNEL_NONE;
    GLboolean plannedOutputs = program->kernelVertexStores;
    const GLuint batchCount = count - count % 4;
    if (!program->batchSupported || !count || numOutputs > MESA_KERNEL_OUTPUTS ||
        (numInputs && (!inputAttributes || !inputSizes ||
                       !inputStrides || !inputData)) ||
        (numOutputs && (!outputAttributes || !outputData || !outputStrides)))
        return 0;
    memset(binding, 0xff, sizeof(binding));
    for (i = 0; i < numInputs; ++i) {
        if (inputAttributes[i] >= VERT_ATTRIB_MAX) return 0;
        binding[inputAttributes[i]] = i;
    }
    for (i = 0; i < VERT_ATTRIB_MAX; ++i)
        if ((k->inputs & (1u << i)) && binding[i] == MESA_KERNEL_NONE)
            return 0;
    for (i = 0; i < numOutputs; ++i) {
        if (outputAttributes[i] >= MESA_KERNEL_OUTPUTS) return 0;
        if (outputStrides[i]) varyingOutputs[numVaryingOutputs++] = i;
    }
    if (k->count == k->uniform_count + k->input_count) {
        fast_kernel_copy_vertices(program, count, binding, inputSizes,
            inputStrides, inputData, numOutputs, outputAttributes,
            outputData, outputStrides);
        return count;
    }
    if (batchCount && program->kernelVertexInputs)
        plannedInputs = fast_prepare_vertex_inputs(program, binding, inputSizes,
                                                   inputStrides, inputData, inputPlan);
    if (batchCount && plannedInputs != MESA_KERNEL_NONE &&
        program->kernelNativeVertex && k->native_vertex &&
        fast_kernel_native_vertices(program, batchCount, binding, inputSizes,
            inputStrides, inputData, numOutputs, outputAttributes,
            outputData, outputStrides)) goto store_constants;
    if (batchCount && plannedOutputs)
        for (step = 0; step < numVaryingOutputs; ++step) {
            struct fast_vertex_output *out = outputPlan + step;
            const GLuint output = varyingOutputs[step];
            const GLuint *values = k->output[outputAttributes[output]];
            out->data = outputData[output];
            out->stride = outputStrides[output];
            for (i = 0; i < 4; ++i) {
                if (values[i] == MESA_KERNEL_NONE) { plannedOutputs = GL_FALSE; break; }
                out->value[i] = program->kernelValues[values[i]];
            }
            if (!plannedOutputs) break;
        }
    for (base = 0; base < batchCount; base += 4) {
        /* The final element need not have trailing stride padding. Do not
         * form a cursor past its containing array after the last packet. */
        if (plannedInputs != MESA_KERNEL_NONE)
            fast_load_vertex_inputs(program, inputPlan, plannedInputs,
                                    base + 4 < batchCount);
        else {
#if MESA_FAST_PROGRAM_SIMD
            if (k->simd)
                fast_kernel_vertex_inputs(program, base, binding, inputSizes,
                                          inputStrides, inputData);
            else
#endif
            for (step = 0; step < bindings->count; ++step) {
                i = bindings->values[step];
                const struct mesa_kernel_node *n = k->nodes + i;
                GLuint slot;
                slot = binding[n->index];
                for (lane = 0; lane < 4; ++lane) {
                    const GLfloat *src = (const GLfloat *) (inputData[slot] +
                        (base + lane) * inputStrides[slot]);
                    program->kernelValues[i][lane] =
                        n->component < inputSizes[slot] ? src[n->component] :
                        (n->component == 3 ? 1.0f : 0.0f);
                }
            }
        }
        _mesa_kernel_execute(k, program->kernelValues);
        if (plannedOutputs)
            fast_store_vertex_outputs(outputPlan, numVaryingOutputs, base, k->simd);
        else for (step = 0; step < numVaryingOutputs; ++step) {
            i = varyingOutputs[step];
            fast_kernel_store_packet(program, k->output[outputAttributes[i]],
                outputData[i] + base * outputStrides[i], outputStrides[i]);
        }
    }
store_constants:
    /* Every lane and packet has the same value for proven constants. Keep
     * one vector from the final packet without transposing or replicating it.
     * With no full packet, the caller's final scalar vertex supplies it. */
    if (batchCount)
        for (i = 0; i < numOutputs; ++i)
            if (!outputStrides[i]) {
                const GLuint *values = k->output[outputAttributes[i]];
                GLfloat *dst = (GLfloat *) outputData[i];
                for (lane = 0; lane < 4; ++lane)
                    dst[lane] = program->kernelValues[values[lane]][0];
            }
    return batchCount;
}

/* Fragment input arrays can be rebound between spans, and CurElement
 * changes for each fragment. Resolve the access kind at plan creation,
 * but read both the current array and element here. Relative parameters
 * retain the reference resolver's bounds and zero-vector behavior. */
static INLINE const GLfloat *
fast_source_pointer(const struct gl_fast_source *source,
                    const struct gl_program_machine *machine)
{
    GLint index;
    const struct gl_program_parameter_list *params;
    if (source->binding == FAST_SOURCE_BOUND)
        return source->value;
    if (source->binding == FAST_SOURCE_FRAGMENT_INPUT) {
        ASSERT(source->index < FRAG_ATTRIB_MAX);
        return machine->Attribs[source->index][machine->CurElement];
    }
    index = source->index + machine->AddressReg[0][0];
    if (source->binding == FAST_SOURCE_ENV_RELATIVE)
        return index < 0 || index >= MAX_PROGRAM_ENV_PARAMS ?
            ZeroVec : machine->EnvParams[index];
    ASSERT(source->binding == FAST_SOURCE_PARAM_RELATIVE);
    ASSERT(source->file == PROGRAM_LOCAL_PARAM || source->file == PROGRAM_STATE_VAR ||
           source->file == PROGRAM_CONSTANT || source->file == PROGRAM_UNIFORM ||
           source->file == PROGRAM_NAMED_PARAM);
    params = machine->CurProgram->Parameters;
    return index < 0 || (GLuint) index >= params->NumParameters ?
        ZeroVec : params->ParameterValues[index];
}

static INLINE void
fast_fetch_vector4(const struct gl_fast_source *source,
		   const struct gl_program_machine *machine,
		   GLfloat result[4])
{
    const GLfloat *value = fast_source_pointer(source, machine);
    const GLuint modifiers = source->modifiers;

    result[0] = value[source->component[0]];
    result[1] = value[source->component[1]];
    result[2] = value[source->component[2]];
    result[3] = value[source->component[3]];
    if (!modifiers)
	return;
    if (modifiers & 1u) {
	result[0] = -result[0];
	result[1] = -result[1];
	result[2] = -result[2];
	result[3] = -result[3];
    }
    if (modifiers & 2u) {
	result[0] = FABSF(result[0]);
	result[1] = FABSF(result[1]);
	result[2] = FABSF(result[2]);
	result[3] = FABSF(result[3]);
    }
    if (modifiers & 4u) {
	result[0] = -result[0];
	result[1] = -result[1];
	result[2] = -result[2];
	result[3] = -result[3];
    }
}

static INLINE GLfloat
fast_fetch_vector1(const struct gl_fast_source *source,
		   const struct gl_program_machine *machine)
{
    const GLfloat *value = fast_source_pointer(source, machine);
    GLfloat result = value[source->component[0]];
    const GLuint modifiers = source->modifiers;
    if (modifiers & 1u)
	result = -result;
    if (modifiers & 2u)
	result = FABSF(result);
    if (modifiers & 4u)
	result = -result;
    return result;
}

static INLINE void
fast_store_vector4(const struct gl_fast_instruction *instruction,
		   struct gl_program_machine *machine,
		   const GLfloat value[4])
{
    GLfloat *destination = instruction->destination;
    const GLuint mask = instruction->writeMask;
    switch (mask) {
	case WRITEMASK_XYZW:
	    COPY_4V(destination, value);
	    break;
	case WRITEMASK_XYZ:
	    COPY_3V(destination, value);
	    break;
	case WRITEMASK_X:
	    destination[0] = value[0];
	    break;
	case WRITEMASK_Y:
	    destination[1] = value[1];
	    break;
	case WRITEMASK_Z:
	    destination[2] = value[2];
	    break;
	case WRITEMASK_W:
	    destination[3] = value[3];
	    break;
	default:
	    if (mask & WRITEMASK_X)
		destination[0] = value[0];
	    if (mask & WRITEMASK_Y)
		destination[1] = value[1];
	    if (mask & WRITEMASK_Z)
		destination[2] = value[2];
	    if (mask & WRITEMASK_W)
		destination[3] = value[3];
	    break;
    }
    if (instruction->condUpdate) {
	if (mask & WRITEMASK_X)
	    machine->CondCodes[0] = generate_cc(value[0]);
	if (mask & WRITEMASK_Y)
	    machine->CondCodes[1] = generate_cc(value[1]);
	if (mask & WRITEMASK_Z)
	    machine->CondCodes[2] = generate_cc(value[2]);
	if (mask & WRITEMASK_W)
	    machine->CondCodes[3] = generate_cc(value[3]);
    }
}

static INLINE GLboolean
fast_eval_condition(const struct gl_program_machine *machine,
		    const struct gl_fast_instruction *instruction)
{
    const GLuint swizzle = instruction->condSwizzle;
    const GLuint mask = instruction->condMask;

    return test_cc(machine->CondCodes[GET_SWZ(swizzle, 0)], mask) ||
	test_cc(machine->CondCodes[GET_SWZ(swizzle, 1)], mask) ||
	test_cc(machine->CondCodes[GET_SWZ(swizzle, 2)], mask) ||
	test_cc(machine->CondCodes[GET_SWZ(swizzle, 3)], mask);
}

GLboolean
_mesa_execute_fast_program(const struct gl_program_fast *program)
{
    struct gl_program_machine *machine = program->machine;
    const struct gl_fast_instruction *instructions, *next, *end;

    if (program->kernel && !program->kernel->quad) {
        fast_kernel_single(program);
        return GL_TRUE;
    }
    /* Kernel-only programs can still reach points/lines or other adapters
     * without spatial helper lanes. Retain the complete VM for that case. */
    if (!program->instructions)
        return _mesa_execute_program(program->ctx, machine->CurProgram, machine);

    /* The decoded array is immutable during an invocation. Keep its bounds
     * and a moving cursor locally, avoiding metadata loads and an indexed
     * address calculation after every instruction. Advance before dispatch
     * so a branch to instruction zero never forms a pointer before the array.
     * The call stack retains indices, independent of this cursor. */
    instructions = program->instructions;
    next = instructions;
    end = instructions + program->count;
    while (next < end) {
	const struct gl_fast_instruction *instruction = next++;
	GLfloat a[4], b[4], c[4], result[4];

	switch (instruction->opcode) {
	    case OPCODE_ABS:
		fast_fetch_vector4(instruction->source, machine, a);
		result[0] = FABSF(a[0]);
		result[1] = FABSF(a[1]);
		result[2] = FABSF(a[2]);
		result[3] = FABSF(a[3]);
		break;
	    case OPCODE_ADD:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = a[0] + b[0];
		result[1] = a[1] + b[1];
		result[2] = a[2] + b[2];
		result[3] = a[3] + b[3];
		break;
	    case OPCODE_ARL:
		fast_fetch_vector4(instruction->source, machine, a);
		machine->AddressReg[0][0] = (GLint) FLOORF(a[0]);
		continue;
	    case OPCODE_BGNLOOP:
	    case OPCODE_BGNSUB:
	    case OPCODE_ENDIF:
	    case OPCODE_ENDSUB:
		continue;
	    case OPCODE_BRK:
		if (fast_eval_condition(machine, instruction))
		    next = instructions + instruction->branchTarget;
		continue;
	    case OPCODE_CAL:
		if (fast_eval_condition(machine, instruction)) {
		    if (machine->StackDepth >= MAX_PROGRAM_CALL_DEPTH)
			return GL_TRUE;
		    machine->CallStack[machine->StackDepth++] = (GLuint) (next - instructions);
		    next = instructions + instruction->branchTarget;
		}
		continue;
	    case OPCODE_DP3:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = result[1] = result[2] = result[3] = DOT3(a, b);
		break;
	    case OPCODE_DP4:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = result[1] = result[2] = result[3] = DOT4(a, b);
		break;
	    case OPCODE_DDX:
		fetch_vector4_deriv(NULL, instruction->source->original,
				   machine, 'X', result);
		break;
	    case OPCODE_DDY:
		fetch_vector4_deriv(NULL, instruction->source->original,
				   machine, 'Y', result);
		break;
	    case OPCODE_END:
		return GL_TRUE;
	    case OPCODE_ELSE:
		next = instructions + instruction->branchTarget;
		continue;
	    case OPCODE_ENDLOOP:
		next = instructions + instruction->branchTarget;
		continue;
	    case OPCODE_FLR:
		fast_fetch_vector4(instruction->source, machine, a);
		result[0] = FLOORF(a[0]);
		result[1] = FLOORF(a[1]);
		result[2] = FLOORF(a[2]);
		result[3] = FLOORF(a[3]);
		break;
	    case OPCODE_FRC:
		fast_fetch_vector4(instruction->source, machine, a);
		result[0] = a[0] - FLOORF(a[0]);
		result[1] = a[1] - FLOORF(a[1]);
		result[2] = a[2] - FLOORF(a[2]);
		result[3] = a[3] - FLOORF(a[3]);
		break;
	    case OPCODE_IF:
		if (!fast_eval_condition(machine, instruction))
		    next = instructions + instruction->branchTarget;
		continue;
	    case OPCODE_INT:
		fast_fetch_vector4(instruction->source, machine, a);
		result[0] = (GLfloat)(GLint) a[0];
		result[1] = (GLfloat)(GLint) a[1];
		result[2] = (GLfloat)(GLint) a[2];
		result[3] = (GLfloat)(GLint) a[3];
		break;
	    case OPCODE_MAD:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		fast_fetch_vector4(instruction->source + 2, machine, c);
		result[0] = a[0] * b[0] + c[0];
		result[1] = a[1] * b[1] + c[1];
		result[2] = a[2] * b[2] + c[2];
		result[3] = a[3] * b[3] + c[3];
		break;
	    case OPCODE_MAX:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = MAX2(a[0], b[0]);
		result[1] = MAX2(a[1], b[1]);
		result[2] = MAX2(a[2], b[2]);
		result[3] = MAX2(a[3], b[3]);
		break;
	    case OPCODE_MIN:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = MIN2(a[0], b[0]);
		result[1] = MIN2(a[1], b[1]);
		result[2] = MIN2(a[2], b[2]);
		result[3] = MIN2(a[3], b[3]);
		break;
	    case OPCODE_MOV:
		fast_fetch_vector4(instruction->source, machine, result);
		break;
	    case OPCODE_MUL:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = a[0] * b[0];
		result[1] = a[1] * b[1];
		result[2] = a[2] * b[2];
		result[3] = a[3] * b[3];
		break;
	    case OPCODE_NOP:
		continue;
	    case OPCODE_POW: {
		/* Match the complete VM's scalar fetch and libm precision. */
		const GLfloat base = fast_fetch_vector1(instruction->source, machine);
		const GLfloat exponent = fast_fetch_vector1(instruction->source + 1, machine);
		const GLfloat power = (GLfloat) pow(base, exponent);
		result[0] = result[1] = result[2] = result[3] = power;
		break;
	    }
	    case OPCODE_RCP: {
		const GLfloat reciprocal =
		    1.0F / fast_fetch_vector1(instruction->source, machine);
		result[0] = result[1] = result[2] = result[3] = reciprocal;
		break;
	    }
	    case OPCODE_RET:
		if (fast_eval_condition(machine, instruction)) {
		    if (machine->StackDepth == 0)
			return GL_TRUE;
		    next = instructions + machine->CallStack[--machine->StackDepth];
		}
		continue;
	    case OPCODE_RSQ: {
		const GLfloat value =
		    FABSF(fast_fetch_vector1(instruction->source, machine));
		const GLfloat reciprocal = INV_SQRTF(value);
		result[0] = result[1] = result[2] = result[3] = reciprocal;
		break;
	    }
	    case OPCODE_SEQ:
	    case OPCODE_SGE:
	    case OPCODE_SGT:
	    case OPCODE_SLE:
	    case OPCODE_SLT:
	    case OPCODE_SNE: {
		GLuint component;
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		for (component = 0; component < 4; ++component) {
		    switch (instruction->opcode) {
			case OPCODE_SEQ:
			    result[component] =
				(a[component] == b[component]) ? 1.0F : 0.0F;
			    break;
			case OPCODE_SGE:
			    result[component] =
				(a[component] >= b[component]) ? 1.0F : 0.0F;
			    break;
			case OPCODE_SGT:
			    result[component] =
				(a[component] > b[component]) ? 1.0F : 0.0F;
			    break;
			case OPCODE_SLE:
			    /* Keep the ordered comparison for NaN operands. */
			    result[component] =
				(a[component] <= b[component]) ? 1.0F : 0.0F;
			    break;
			case OPCODE_SLT:
			    result[component] =
				(a[component] < b[component]) ? 1.0F : 0.0F;
			    break;
			default:
			    result[component] =
				(a[component] != b[component]) ? 1.0F : 0.0F;
			    break;
		    }
		}
		break;
	    }
	    case OPCODE_SUB:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = a[0] - b[0];
		result[1] = a[1] - b[1];
		result[2] = a[2] - b[2];
		result[3] = a[3] - b[3];
		break;
	    case OPCODE_XPD:
		fast_fetch_vector4(instruction->source, machine, a);
		fast_fetch_vector4(instruction->source + 1, machine, b);
		result[0] = a[1] * b[2] - a[2] * b[1];
		result[1] = a[2] * b[0] - a[0] * b[2];
		result[2] = a[0] * b[1] - a[1] * b[0];
		result[3] = 1.0F;
		break;
	    default:
		return GL_FALSE;
	}
	fast_store_vector4(instruction, machine, result);
    }
    return GL_TRUE;
}

#if MESA_FAST_PROGRAM_SIMD

#if defined(__GNUC__) || defined(__clang__)
#define FAST_FRAGMENT_SIMD_INLINE \
    static __inline__ __attribute__((always_inline))
#elif defined(_MSC_VER) || defined(__MSC__)
#define FAST_FRAGMENT_SIMD_INLINE static __forceinline
#else
#define FAST_FRAGMENT_SIMD_INLINE static INLINE
#endif

FAST_FRAGMENT_SIMD_INLINE __m128
fast_fragment_simd_abs(__m128 value)
{
    return _mm_andnot_ps(_mm_set1_ps(-0.0F), value);
}

FAST_FRAGMENT_SIMD_INLINE __m128
fast_fragment_simd_select(__m128 mask, __m128 ifTrue, __m128 ifFalse)
{
    return _mm_or_ps(_mm_and_ps(mask, ifTrue),
		     _mm_andnot_ps(mask, ifFalse));
}

FAST_FRAGMENT_SIMD_INLINE void
fast_fragment_simd_apply_modifiers(const struct gl_fast_source *source,
				   __m128 value[4])
{
    const __m128 sign = _mm_set1_ps(-0.0F);
    GLuint component;

    if (source->modifiers & 1u) {
	for (component = 0; component < 4; ++component)
	    value[component] = _mm_xor_ps(value[component], sign);
    }
    if (source->modifiers & 2u) {
	for (component = 0; component < 4; ++component)
	    value[component] = _mm_andnot_ps(sign, value[component]);
    }
    if (source->modifiers & 4u) {
	for (component = 0; component < 4; ++component)
	    value[component] = _mm_xor_ps(value[component], sign);
    }
}

FAST_FRAGMENT_SIMD_INLINE void
fast_fragment_simd_fetch_vector4(
    const struct gl_fast_source *source,
    const struct gl_fast_fragment_simd_machine *state,
    __m128 result[4])
{
    GLuint component;

    if (source->simdOffset != ~0u) {
        const __m128 *value = (const __m128 *)
            ((const GLubyte *) state + source->simdOffset);
        for (component = 0; component < 4; ++component)
            result[component] = value[source->component[component]];
    } else {
        for (component = 0; component < 4; ++component)
            result[component] =
                _mm_set1_ps(source->value[source->component[component]]);
    }

    fast_fragment_simd_apply_modifiers(source, result);
}

FAST_FRAGMENT_SIMD_INLINE void
fast_fragment_simd_fetch_derivative(
    const struct gl_fast_source *source,
    const struct gl_program_machine *machine,
    const struct gl_fast_fragment_simd_machine *state,
    GLboolean xDerivative,
    __m128 result[4])
{
    const GLuint input = source->index;
    GLuint component;

    if (input >= machine->NumDeriv) {
	for (component = 0; component < 4; ++component)
	    result[component] = _mm_setzero_ps();
    } else {
	const GLfloat (*derivative)[4] =
	    xDerivative ? machine->DerivX : machine->DerivY;
	const GLfloat dw = derivative[FRAG_ATTRIB_WPOS][3];
	const __m128 invQ =
	    _mm_div_ps(_mm_set1_ps(1.0F),
		       state->inputs[FRAG_ATTRIB_WPOS][3]);
	const __m128 dW = _mm_set1_ps(dw);

	for (component = 0; component < 4; ++component) {
	    const GLuint selected = source->component[component];
	    result[component] =
		_mm_mul_ps(
		    _mm_sub_ps(_mm_set1_ps(derivative[input][selected]),
			       _mm_mul_ps(
				   state->inputs[input][selected], dW)),
		    invQ);
	}
    }

    fast_fragment_simd_apply_modifiers(source, result);
}

FAST_FRAGMENT_SIMD_INLINE void
fast_fragment_simd_store_vector4(
    const struct gl_fast_instruction *instruction,
    struct gl_fast_fragment_simd_machine *state,
    const __m128 value[4],
    __m128 active)
{
    __m128 *destination;
    GLubyte *valid;
    const GLint activeBits = _mm_movemask_ps(active);
    GLuint component;

    if (!activeBits)
	return;

    if (instruction->destinationFile == PROGRAM_TEMPORARY) {
	destination = state->temporaries[instruction->destinationIndex];
	valid = state->temporaryValid + instruction->destinationIndex;
    } else {
	destination = state->outputs[instruction->destinationIndex];
	valid = state->outputValid + instruction->destinationIndex;
    }

    for (component = 0; component < 4; ++component) {
	const GLuint componentMask = 1u << component;
	if (!(instruction->writeMask & componentMask))
	    continue;
	if (activeBits == 15 || !(*valid & componentMask))
	    destination[component] = value[component];
	else
	    destination[component] = fast_fragment_simd_select(
		active, value[component], destination[component]);
	*valid |= componentMask;
    }

    if (instruction->condUpdate) {
	for (component = 0; component < 4; ++component) {
	    if (!(instruction->writeMask & (1u << component)))
		continue;
	    if (activeBits == 15)
		state->conditionValues[component] = value[component];
	    else
		state->conditionValues[component] = fast_fragment_simd_select(
		    active, value[component],
		    state->conditionValues[component]);
	}
    }
}

FAST_FRAGMENT_SIMD_INLINE __m128
fast_fragment_simd_test_condition(__m128 value, GLuint condition)
{
    const __m128 zero = _mm_setzero_ps();

    switch (condition) {
	case COND_EQ:
	    return _mm_cmpeq_ps(value, zero);
	case COND_NE:
	    return _mm_cmpneq_ps(value, zero);
	case COND_LT:
	    return _mm_cmplt_ps(value, zero);
	case COND_GE:
	    return _mm_cmpge_ps(value, zero);
	case COND_LE:
	    return _mm_cmple_ps(value, zero);
	case COND_GT:
	    return _mm_cmpgt_ps(value, zero);
	case COND_TR:
	    return _mm_castsi128_ps(_mm_set1_epi32(-1));
	case COND_FL:
	    return zero;
	default:
	    return _mm_castsi128_ps(_mm_set1_epi32(-1));
    }
}

FAST_FRAGMENT_SIMD_INLINE __m128
fast_fragment_simd_eval_condition(
    const struct gl_fast_fragment_simd_machine *state,
    const struct gl_fast_instruction *instruction)
{
    const GLuint swizzle = instruction->condSwizzle;
    const GLuint condition = instruction->condMask;
    __m128 result = fast_fragment_simd_test_condition(
	state->conditionValues[GET_SWZ(swizzle, 0)], condition);
    result = _mm_or_ps(
	result, fast_fragment_simd_test_condition(
	    state->conditionValues[GET_SWZ(swizzle, 1)], condition));
    result = _mm_or_ps(
	result, fast_fragment_simd_test_condition(
	    state->conditionValues[GET_SWZ(swizzle, 2)], condition));
    result = _mm_or_ps(
	result, fast_fragment_simd_test_condition(
	    state->conditionValues[GET_SWZ(swizzle, 3)], condition));
    return result;
}

#undef FAST_FRAGMENT_SIMD_INLINE
#endif /* MESA_FAST_PROGRAM_SIMD */

GLboolean
_mesa_fast_fragment_simd_supported(const struct gl_program_fast *program)
{
    return program && (!program->kernel || !program->kernel->quad) &&
                      (program->kernelFragmentBatch ||
                       program->fragmentSimdSupported);
}

GLboolean
_mesa_execute_fast_fragment_program_simd(
    const struct gl_program_fast *program,
    const GLuint columns[4],
    GLfloat output[4][4])
{
    if (program && program->kernel) {
        GLuint component;
        if (program->kernel->quad) return GL_FALSE;
        if (program->kernelNativeFragment &&
            !fast_kernel_input_bindings(program)->derivatives) {
            program->kernel->native_fragment(program->kernelValues,
                (const GLfloat (*)[MAX_WIDTH][4]) program->machine->Attribs,
                columns, output);
            return GL_TRUE;
        }
        for (component = 0; component < 4; ++component)
            if (program->kernel->output[FRAG_RESULT_COLR][component] ==
                MESA_KERNEL_NONE) return GL_FALSE;
        fast_kernel_fragment(program, columns, GL_FALSE);
        fast_kernel_store_packet(program,
            program->kernel->output[FRAG_RESULT_COLR], (GLubyte *) output,
            sizeof(output[0]));
        return GL_TRUE;
    }
#if MESA_FAST_PROGRAM_SIMD
    struct gl_fast_fragment_simd_machine state;
    struct {
	__m128 parent;
	__m128 condition;
    } ifStack[MAX_PROGRAM_CALL_DEPTH];
    struct gl_program_machine *machine;
    __m128 active = _mm_castsi128_ps(_mm_set1_epi32(-1));
    GLuint ifDepth = 0;
    GLuint attribute;
    GLuint pc;

    if (!program || !program->fragmentSimdSupported || !columns || !output)
	return GL_FALSE;

    machine = program->machine;
    _mesa_bzero(state.temporaryValid, sizeof(state.temporaryValid));
    _mesa_bzero(state.outputValid, sizeof(state.outputValid));
    for (attribute = 0; attribute < 4; ++attribute)
	state.conditionValues[attribute] = _mm_setzero_ps();
    for (attribute = 0; attribute < FRAG_ATTRIB_MAX; ++attribute) {
	GLuint component;
	if (!(program->fragmentInputMask & (1u << attribute)))
	    continue;
	for (component = 0; component < 4; ++component) {
	    state.inputs[attribute][component] =
		_mm_set_ps(machine->Attribs[attribute][columns[3]][component],
			   machine->Attribs[attribute][columns[2]][component],
			   machine->Attribs[attribute][columns[1]][component],
			   machine->Attribs[attribute][columns[0]][component]);
	}
    }

    for (pc = 0; pc < program->count; ++pc) {
	const struct gl_fast_instruction *instruction =
	    program->instructions + pc;
	__m128 a[4], b[4], c[4], result[4];
	GLuint component;

	switch (instruction->opcode) {
	    case OPCODE_ABS:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		for (component = 0; component < 4; ++component)
		    result[component] = fast_fragment_simd_abs(a[component]);
		break;
	    case OPCODE_ADD:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		for (component = 0; component < 4; ++component)
		    result[component] = _mm_add_ps(a[component], b[component]);
		break;
	    case OPCODE_DDX:
		fast_fragment_simd_fetch_derivative(
		    instruction->source, machine, &state, GL_TRUE, result);
		break;
	    case OPCODE_DDY:
		fast_fragment_simd_fetch_derivative(
		    instruction->source, machine, &state, GL_FALSE, result);
		break;
	    case OPCODE_DP3: {
		__m128 dot;
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		dot = _mm_add_ps(
		    _mm_add_ps(_mm_mul_ps(a[0], b[0]),
			       _mm_mul_ps(a[1], b[1])),
		    _mm_mul_ps(a[2], b[2]));
		for (component = 0; component < 4; ++component)
		    result[component] = dot;
		break;
	    }
	    case OPCODE_DP4: {
		__m128 dot;
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		dot = _mm_add_ps(
		    _mm_add_ps(_mm_mul_ps(a[0], b[0]),
			       _mm_mul_ps(a[1], b[1])),
		    _mm_add_ps(_mm_mul_ps(a[2], b[2]),
			       _mm_mul_ps(a[3], b[3])));
		for (component = 0; component < 4; ++component)
		    result[component] = dot;
		break;
	    }
	    case OPCODE_ELSE:
		if (!ifDepth)
		    return GL_FALSE;
		active = _mm_andnot_ps(ifStack[ifDepth - 1].condition,
				       ifStack[ifDepth - 1].parent);
		continue;
	    case OPCODE_END: {
		GLfloat componentValues[4];
		GLuint lane;
		if (ifDepth ||
		    state.outputValid[FRAG_RESULT_COLR] != WRITEMASK_XYZW)
		    return GL_FALSE;
		for (component = 0; component < 4; ++component) {
		    _mm_storeu_ps(componentValues,
				  state.outputs[FRAG_RESULT_COLR][component]);
		    for (lane = 0; lane < 4; ++lane)
			output[lane][component] = componentValues[lane];
		}
		return GL_TRUE;
	    }
	    case OPCODE_ENDIF:
		if (!ifDepth)
		    return GL_FALSE;
		active = ifStack[--ifDepth].parent;
		continue;
	    case OPCODE_IF:
		if (ifDepth >= MAX_PROGRAM_CALL_DEPTH)
		    return GL_FALSE;
		ifStack[ifDepth].parent = active;
		ifStack[ifDepth].condition =
		    fast_fragment_simd_eval_condition(&state, instruction);
		active = _mm_and_ps(active, ifStack[ifDepth].condition);
		++ifDepth;
		continue;
	    case OPCODE_MAD:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 2, &state, c);
		for (component = 0; component < 4; ++component)
		    result[component] =
			_mm_add_ps(_mm_mul_ps(a[component], b[component]),
				   c[component]);
		break;
	    case OPCODE_MAX:
	    case OPCODE_MIN:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		for (component = 0; component < 4; ++component) {
		    const __m128 select = instruction->opcode == OPCODE_MAX ?
			_mm_cmpgt_ps(a[component], b[component]) :
			_mm_cmplt_ps(a[component], b[component]);
		    result[component] = fast_fragment_simd_select(
			select, a[component], b[component]);
		}
		break;
	    case OPCODE_MOV:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, result);
		break;
	    case OPCODE_MUL:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		for (component = 0; component < 4; ++component)
		    result[component] = _mm_mul_ps(a[component], b[component]);
		break;
	    case OPCODE_NOP:
		continue;
	    case OPCODE_RCP: {
		__m128 reciprocal;
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		reciprocal = _mm_div_ps(_mm_set1_ps(1.0F), a[0]);
		for (component = 0; component < 4; ++component)
		    result[component] = reciprocal;
		break;
	    }
	    case OPCODE_RSQ: {
		__m128 reciprocal;
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		reciprocal =
		    _mm_div_ps(_mm_set1_ps(1.0F),
			       _mm_sqrt_ps(fast_fragment_simd_abs(a[0])));
		for (component = 0; component < 4; ++component)
		    result[component] = reciprocal;
		break;
	    }
	    case OPCODE_SEQ:
	    case OPCODE_SGE:
	    case OPCODE_SGT:
	    case OPCODE_SLE:
	    case OPCODE_SLT:
	    case OPCODE_SNE:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		for (component = 0; component < 4; ++component) {
		    __m128 condition;
		    if (instruction->opcode == OPCODE_SEQ)
			condition = _mm_cmpeq_ps(a[component], b[component]);
		    else if (instruction->opcode == OPCODE_SGE)
			condition = _mm_cmpge_ps(a[component], b[component]);
		    else if (instruction->opcode == OPCODE_SGT)
			condition = _mm_cmpgt_ps(a[component], b[component]);
		    else if (instruction->opcode == OPCODE_SLE)
                        /* Ordered comparison: unordered operands are false,
                         * just as in the scalar VM, including SLE.C branches. */
			condition = _mm_cmple_ps(a[component], b[component]);
		    else if (instruction->opcode == OPCODE_SLT)
			condition = _mm_cmplt_ps(a[component], b[component]);
		    else
			condition = _mm_cmpneq_ps(a[component], b[component]);
		    result[component] =
			_mm_and_ps(condition, _mm_set1_ps(1.0F));
		}
		break;
	    case OPCODE_SUB:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		for (component = 0; component < 4; ++component)
		    result[component] = _mm_sub_ps(a[component], b[component]);
		break;
	    case OPCODE_XPD:
		fast_fragment_simd_fetch_vector4(
		    instruction->source, &state, a);
		fast_fragment_simd_fetch_vector4(
		    instruction->source + 1, &state, b);
		result[0] =
		    _mm_sub_ps(_mm_mul_ps(a[1], b[2]),
			       _mm_mul_ps(a[2], b[1]));
		result[1] =
		    _mm_sub_ps(_mm_mul_ps(a[2], b[0]),
			       _mm_mul_ps(a[0], b[2]));
		result[2] =
		    _mm_sub_ps(_mm_mul_ps(a[0], b[1]),
			       _mm_mul_ps(a[1], b[0]));
		result[3] = _mm_set1_ps(1.0F);
		break;
	    default:
		return GL_FALSE;
	}
	fast_fragment_simd_store_vector4(
	    instruction, &state, result, active);
    }

    return GL_FALSE;
#else
    (void) program;
    (void) columns;
    (void) output;
    return GL_FALSE;
#endif
}


#if MESA_FAST_PROGRAM_SIMD

#if defined(__GNUC__) || defined(__clang__)
#define FAST_VERTEX_SIMD_INLINE \
    static __inline__ __attribute__((always_inline))
#elif defined(_MSC_VER) || defined(__MSC__)
#define FAST_VERTEX_SIMD_INLINE static __forceinline
#else
#define FAST_VERTEX_SIMD_INLINE static INLINE
#endif

FAST_VERTEX_SIMD_INLINE void
fast_vertex_simd_apply_modifiers(const struct gl_fast_source *source,
				 __m128 value[4])
{
    const __m128 sign = _mm_set1_ps(-0.0F);
    GLuint component;

    if (source->modifiers & 1u) {
	for (component = 0; component < 4; ++component)
	    value[component] = _mm_xor_ps(value[component], sign);
    }
    if (source->modifiers & 2u) {
	for (component = 0; component < 4; ++component)
	    value[component] = _mm_andnot_ps(sign, value[component]);
    }
    if (source->modifiers & 4u) {
	for (component = 0; component < 4; ++component)
	    value[component] = _mm_xor_ps(value[component], sign);
    }
}

FAST_VERTEX_SIMD_INLINE void
fast_vertex_simd_fetch_vector4(
    const struct gl_fast_source *source,
    const struct gl_fast_vertex_simd_machine *state,
    __m128 result[4])
{
    GLuint component;

    if (source->simdOffset != ~0u) {
        const __m128 *value = (const __m128 *)
            ((const GLubyte *) state + source->simdOffset);
        for (component = 0; component < 4; ++component)
            result[component] = value[source->component[component]];
    } else {
        for (component = 0; component < 4; ++component)
            result[component] =
                _mm_set1_ps(source->value[source->component[component]]);
    }
    fast_vertex_simd_apply_modifiers(source, result);
}

FAST_VERTEX_SIMD_INLINE void
fast_vertex_simd_store_vector4(
    const struct gl_fast_instruction *instruction,
    struct gl_fast_vertex_simd_machine *state,
    const __m128 value[4])
{
    __m128 *destination =
	instruction->destinationFile == PROGRAM_TEMPORARY ?
	state->temporaries[instruction->destinationIndex] :
	state->outputs[instruction->destinationIndex];
    GLuint component;

    for (component = 0; component < 4; ++component) {
	if (instruction->writeMask & (1u << component))
	    destination[component] = value[component];
    }
}

/* SSE2 has no packed floor operation.  Keep Mesa's exact FLOORF behavior
 * rather than using a range-limited float-to-int approximation; PoP snapping
 * depends on this operation at large model coordinates. */
FAST_VERTEX_SIMD_INLINE __m128
fast_vertex_simd_floor(__m128 value)
{
    GLfloat lane[4];
    _mm_storeu_ps(lane, value);
    lane[0] = FLOORF(lane[0]);
    lane[1] = FLOORF(lane[1]);
    lane[2] = FLOORF(lane[2]);
    lane[3] = FLOORF(lane[3]);
    return _mm_loadu_ps(lane);
}

/* Keep the large VM dispatch loop at a stable page offset on x86. Growth
 * in unrelated native code otherwise changes its instruction-cache
 * placement even when the VM's machine instructions are unchanged. */
#if (defined(__GNUC__) || defined(__clang__)) && \
    (defined(__i386__) || defined(__x86_64__))
__attribute__((aligned(4096)))
#endif
static GLuint
fast_program_batch_simd(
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
    const GLuint *outputStrides)
{
    struct gl_fast_vertex_simd_machine state;
    const GLuint batchCount = count - count % FAST_BATCH_WIDTH;
    GLuint base;

    if (!program || !program->batchSupported || !batchCount ||
	(numInputs && (!inputAttributes || !inputSizes || !inputStrides ||
		       !inputData)) ||
	(numOutputs && (!outputAttributes || !outputData || !outputStrides)))
	return 0;

    for (base = 0; base < batchCount; base += FAST_BATCH_WIDTH) {
	GLuint input;
	GLuint outputIndex;
	GLuint pc;

	for (input = 0; input < numInputs; ++input) {
	    const GLuint attribute = inputAttributes[input];
	    const GLuint size = MIN2(inputSizes[input], 4);
	    const GLubyte *data = inputData[input] + base * inputStrides[input];
	    GLuint component;
	    if (attribute >= VERT_ATTRIB_MAX)
		return base;
	    for (component = 0; component < 4; ++component) {
		if (component < size) {
		    state.inputs[attribute][component] =
			_mm_set_ps(
			    *(const GLfloat *)(data + 3 * inputStrides[input] +
					       component * sizeof(GLfloat)),
			    *(const GLfloat *)(data + 2 * inputStrides[input] +
					       component * sizeof(GLfloat)),
			    *(const GLfloat *)(data + inputStrides[input] +
					       component * sizeof(GLfloat)),
			    *(const GLfloat *)(data +
					       component * sizeof(GLfloat)));
		} else {
		    state.inputs[attribute][component] =
			_mm_set1_ps(component == 3 ? 1.0F : 0.0F);
		}
	    }
	}

	for (pc = 0; pc < program->count; ++pc) {
	    const struct gl_fast_instruction *instruction =
		program->instructions + pc;
	    __m128 a[4], b[4], c[4], result[4];
	    GLuint component;

	    switch (instruction->opcode) {
		case OPCODE_ABS:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    for (component = 0; component < 4; ++component)
			result[component] = fast_fragment_simd_abs(a[component]);
		    break;
		case OPCODE_ADD:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component)
			result[component] =
			    _mm_add_ps(a[component], b[component]);
		    break;
		case OPCODE_DP3: {
		    __m128 dot;
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    dot = _mm_add_ps(
			_mm_add_ps(_mm_mul_ps(a[0], b[0]),
				   _mm_mul_ps(a[1], b[1])),
			_mm_mul_ps(a[2], b[2]));
		    for (component = 0; component < 4; ++component)
			result[component] = dot;
		    break;
		}
		case OPCODE_DP4: {
		    __m128 dot;
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    dot = _mm_add_ps(
			_mm_add_ps(_mm_mul_ps(a[0], b[0]),
				   _mm_mul_ps(a[1], b[1])),
			_mm_add_ps(_mm_mul_ps(a[2], b[2]),
				   _mm_mul_ps(a[3], b[3])));
		    for (component = 0; component < 4; ++component)
			result[component] = dot;
		    break;
		}
		case OPCODE_END:
		    pc = program->count;
		    continue;
		case OPCODE_FLR:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    for (component = 0; component < 4; ++component)
			result[component] =
			    fast_vertex_simd_floor(a[component]);
		    break;
		case OPCODE_FRC:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    for (component = 0; component < 4; ++component)
			result[component] =
			    _mm_sub_ps(a[component],
				       fast_vertex_simd_floor(a[component]));
		    break;
		case OPCODE_MAD:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 2, &state, c);
		    for (component = 0; component < 4; ++component)
			result[component] =
			    _mm_add_ps(
				_mm_mul_ps(a[component], b[component]),
				c[component]);
		    break;
		case OPCODE_MAX:
		case OPCODE_MIN:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component) {
			const __m128 select =
			    instruction->opcode == OPCODE_MAX ?
			    _mm_cmpgt_ps(a[component], b[component]) :
			    _mm_cmplt_ps(a[component], b[component]);
			result[component] = fast_fragment_simd_select(
			    select, a[component], b[component]);
		    }
		    break;
		case OPCODE_MOV:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, result);
		    break;
		case OPCODE_MUL:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component)
			result[component] =
			    _mm_mul_ps(a[component], b[component]);
		    break;
		case OPCODE_NOP:
		    continue;
		case OPCODE_RCP: {
		    __m128 reciprocal;
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    reciprocal = _mm_div_ps(_mm_set1_ps(1.0F), a[0]);
		    for (component = 0; component < 4; ++component)
			result[component] = reciprocal;
		    break;
		}
		case OPCODE_SEQ:
		case OPCODE_SGE:
		case OPCODE_SLT:
		case OPCODE_SNE:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component) {
			__m128 condition;
			if (instruction->opcode == OPCODE_SEQ)
			    condition =
				_mm_cmpeq_ps(a[component], b[component]);
			else if (instruction->opcode == OPCODE_SGE)
			    condition =
				_mm_cmpge_ps(a[component], b[component]);
			else if (instruction->opcode == OPCODE_SLT)
			    condition =
				_mm_cmplt_ps(a[component], b[component]);
			else
			    condition =
				_mm_cmpneq_ps(a[component], b[component]);
			result[component] =
			    _mm_and_ps(condition, _mm_set1_ps(1.0F));
		    }
		    break;
		case OPCODE_SUB:
		    fast_vertex_simd_fetch_vector4(
			instruction->source, &state, a);
		    fast_vertex_simd_fetch_vector4(
			instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component)
			result[component] =
			    _mm_sub_ps(a[component], b[component]);
		    break;
		default:
		    return base;
	    }
	    fast_vertex_simd_store_vector4(instruction, &state, result);
	}

	for (outputIndex = 0; outputIndex < numOutputs; ++outputIndex) {
	    const GLuint attribute = outputAttributes[outputIndex];
	    GLfloat componentValues[4][FAST_BATCH_WIDTH];
	    GLuint component;
	    GLuint lane;
	    if (attribute >= MAX_PROGRAM_OUTPUTS)
		return base;
	    for (component = 0; component < 4; ++component)
		_mm_storeu_ps(componentValues[component],
			      state.outputs[attribute][component]);
	    for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane) {
		GLfloat *destination = (GLfloat *)
		    (outputData[outputIndex] +
		     (base + lane) * outputStrides[outputIndex]);
		destination[0] = componentValues[0][lane];
		destination[1] = componentValues[1][lane];
		destination[2] = componentValues[2][lane];
		destination[3] = componentValues[3][lane];
	    }
	}
    }
    return batchCount;
}

#undef FAST_VERTEX_SIMD_INLINE
#endif /* MESA_FAST_PROGRAM_SIMD */

/* Component-major storage lets the compiler operate on four independent
 * vertices with one host vector instruction.  The state is deliberately
 * local to one call: uniforms remain borrowed from the retained scalar
 * machine, while invocation-local registers never escape this function. */
struct gl_fast_batch_machine {
    GLfloat inputs[VERT_ATTRIB_MAX][4][FAST_BATCH_WIDTH];
    GLfloat temporaries[MAX_PROGRAM_TEMPS][4][FAST_BATCH_WIDTH];
    GLfloat outputs[MAX_PROGRAM_OUTPUTS][4][FAST_BATCH_WIDTH];
};

static INLINE void
fast_batch_fetch_vector4(const struct gl_fast_source *source,
			 const struct gl_fast_batch_machine *state,
			 GLfloat result[4][FAST_BATCH_WIDTH])
{
    GLuint component;
    GLuint lane;

    switch (source->file) {
	case PROGRAM_INPUT:
	    for (component = 0; component < 4; ++component) {
		const GLuint selected = source->component[component];
		for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
		    result[component][lane] =
			state->inputs[source->index][selected][lane];
	    }
	    break;
	case PROGRAM_TEMPORARY:
	    for (component = 0; component < 4; ++component) {
		const GLuint selected = source->component[component];
		for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
		    result[component][lane] =
			state->temporaries[source->index][selected][lane];
	    }
	    break;
	case PROGRAM_OUTPUT:
	    for (component = 0; component < 4; ++component) {
		const GLuint selected = source->component[component];
		for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
		    result[component][lane] =
			state->outputs[source->index][selected][lane];
	    }
	    break;
	default:
	    for (component = 0; component < 4; ++component) {
		const GLfloat value =
		    source->value[source->component[component]];
		for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
		    result[component][lane] = value;
	    }
	    break;
    }

    if (source->modifiers & 1u) {
	for (component = 0; component < 4; ++component)
	    for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
		result[component][lane] = -result[component][lane];
    }
    if (source->modifiers & 2u) {
	for (component = 0; component < 4; ++component)
	    for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
		result[component][lane] = FABSF(result[component][lane]);
    }
    if (source->modifiers & 4u) {
	for (component = 0; component < 4; ++component)
	    for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
		result[component][lane] = -result[component][lane];
    }
}

static INLINE void
fast_batch_store_vector4(const struct gl_fast_instruction *instruction,
			 struct gl_fast_batch_machine *state,
			 const GLfloat value[4][FAST_BATCH_WIDTH])
{
    GLfloat (*destination)[FAST_BATCH_WIDTH];
    GLuint component;
    GLuint lane;

    if (instruction->destinationFile == PROGRAM_TEMPORARY)
	destination = state->temporaries[instruction->destinationIndex];
    else if (instruction->destinationFile == PROGRAM_OUTPUT)
	destination = state->outputs[instruction->destinationIndex];
    else
	return;

    for (component = 0; component < 4; ++component) {
	if (!(instruction->writeMask & (1u << component)))
	    continue;
	for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
	    destination[component][lane] = value[component][lane];
    }
}

GLuint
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
    const GLuint *outputStrides)
{
    _mesa_prepare_fast_program(program);
    if (program && program->kernel)
        return fast_kernel_batch(program, count, numInputs, inputAttributes,
            inputSizes, inputStrides, inputData, numOutputs,
            outputAttributes, outputData, outputStrides);
#if MESA_FAST_PROGRAM_SIMD
    if (program && program->vertexTransforms) {
        const GLuint transformed = _mesa_vertex_transform_batch(
            program->vertexTransforms, count, numInputs, inputAttributes,
            inputSizes, inputStrides, inputData, numOutputs, outputAttributes,
            outputData, outputStrides);
        if (transformed) return transformed;
    }
    return fast_program_batch_simd(
	program, count, numInputs, inputAttributes, inputSizes, inputStrides,
	inputData, numOutputs, outputAttributes, outputData, outputStrides);
#else
    struct gl_fast_batch_machine state;
    const GLuint batchCount = count - count % FAST_BATCH_WIDTH;
    GLuint base;

    if (!program || !program->batchSupported || !batchCount ||
	(numInputs && (!inputAttributes || !inputSizes || !inputStrides ||
		       !inputData)) ||
	(numOutputs && (!outputAttributes || !outputData || !outputStrides)))
	return 0;

    for (base = 0; base < batchCount; base += FAST_BATCH_WIDTH) {
	GLuint input;
	GLuint output;
	GLuint pc;

	for (input = 0; input < numInputs; ++input) {
	    const GLuint attribute = inputAttributes[input];
	    const GLuint size = MIN2(inputSizes[input], 4);
	    GLuint lane;
	    GLuint component;
	    if (attribute >= VERT_ATTRIB_MAX)
		return base;
	    for (component = 0; component < 4; ++component) {
		for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane) {
		    const GLfloat *source = (const GLfloat *)
			(inputData[input] +
			 (base + lane) * inputStrides[input]);
		    state.inputs[attribute][component][lane] =
			component < size ? source[component] :
			(component == 3 ? 1.0F : 0.0F);
		}
	    }
	}

	for (pc = 0; pc < program->count; ++pc) {
	    const struct gl_fast_instruction *instruction =
		program->instructions + pc;
	    GLfloat a[4][FAST_BATCH_WIDTH];
	    GLfloat b[4][FAST_BATCH_WIDTH];
	    GLfloat c[4][FAST_BATCH_WIDTH];
	    GLfloat result[4][FAST_BATCH_WIDTH];
	    GLuint component;
	    GLuint lane;

	    switch (instruction->opcode) {
		case OPCODE_ABS:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				FABSF(a[component][lane]);
		    break;
		case OPCODE_ADD:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    fast_batch_fetch_vector4(instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				a[component][lane] + b[component][lane];
		    break;
		case OPCODE_DP3:
		case OPCODE_DP4: {
		    const GLuint components =
			instruction->opcode == OPCODE_DP3 ? 3 : 4;
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    fast_batch_fetch_vector4(instruction->source + 1, &state, b);
		    for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane) {
			GLfloat dot = 0.0F;
			for (component = 0; component < components; ++component)
			    dot += a[component][lane] * b[component][lane];
			for (component = 0; component < 4; ++component)
			    result[component][lane] = dot;
		    }
		    break;
		}
		case OPCODE_END:
		    pc = program->count;
		    continue;
		case OPCODE_FLR:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				FLOORF(a[component][lane]);
		    break;
		case OPCODE_FRC:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				a[component][lane] -
				FLOORF(a[component][lane]);
		    break;
		case OPCODE_MAD:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    fast_batch_fetch_vector4(instruction->source + 1, &state, b);
		    fast_batch_fetch_vector4(instruction->source + 2, &state, c);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				a[component][lane] * b[component][lane] +
				c[component][lane];
		    break;
		case OPCODE_MAX:
		case OPCODE_MIN:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    fast_batch_fetch_vector4(instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				instruction->opcode == OPCODE_MAX ?
				MAX2(a[component][lane], b[component][lane]) :
				MIN2(a[component][lane], b[component][lane]);
		    break;
		case OPCODE_MOV:
		    fast_batch_fetch_vector4(instruction->source, &state, result);
		    break;
		case OPCODE_MUL:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    fast_batch_fetch_vector4(instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				a[component][lane] * b[component][lane];
		    break;
		case OPCODE_NOP:
		    continue;
		case OPCODE_RCP:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane) {
			const GLfloat reciprocal = 1.0F / a[0][lane];
			for (component = 0; component < 4; ++component)
			    result[component][lane] = reciprocal;
		    }
		    break;
		case OPCODE_SEQ:
		case OPCODE_SGE:
		case OPCODE_SLT:
		case OPCODE_SNE:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    fast_batch_fetch_vector4(instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component) {
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane) {
			    const GLfloat av = a[component][lane];
			    const GLfloat bv = b[component][lane];
			    GLboolean condition;
			    if (instruction->opcode == OPCODE_SEQ)
				condition = av == bv;
			    else if (instruction->opcode == OPCODE_SGE)
				condition = av >= bv;
			    else if (instruction->opcode == OPCODE_SLT)
				condition = av < bv;
			    else
				condition = av != bv;
			    result[component][lane] =
				condition ? 1.0F : 0.0F;
			}
		    }
		    break;
		case OPCODE_SUB:
		    fast_batch_fetch_vector4(instruction->source, &state, a);
		    fast_batch_fetch_vector4(instruction->source + 1, &state, b);
		    for (component = 0; component < 4; ++component)
			for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane)
			    result[component][lane] =
				a[component][lane] - b[component][lane];
		    break;
		default:
		    return base;
	    }
	    fast_batch_store_vector4(instruction, &state, result);
	}

	for (output = 0; output < numOutputs; ++output) {
	    const GLuint attribute = outputAttributes[output];
	    GLuint lane;
	    if (attribute >= MAX_PROGRAM_OUTPUTS)
		return base;
	    for (lane = 0; lane < FAST_BATCH_WIDTH; ++lane) {
		GLfloat *destination = (GLfloat *)
		    (outputData[output] +
		     (base + lane) * outputStrides[output]);
		destination[0] = state.outputs[attribute][0][lane];
		destination[1] = state.outputs[attribute][1][lane];
		destination[2] = state.outputs[attribute][2][lane];
		destination[3] = state.outputs[attribute][3][lane];
	    }
	}
    }
    return batchCount;
#endif
}

#undef FAST_BATCH_WIDTH

/**
 * Execute the given vertex/fragment program.
 *
 * \param ctx  rendering context
 * \param program  the program to execute
 * \param machine  machine state (must be initialized)
 * \return GL_TRUE if program completed or GL_FALSE if program executed KIL.
 */
GLboolean
_mesa_execute_program(GLcontext * ctx,
		      const struct gl_program *program,
		      struct gl_program_machine *machine)
{
    const GLuint numInst = program->NumInstructions;
    const GLuint maxExec = 10000;
    GLuint pc;
    GLuint numExec = 0;

    machine->CurProgram = program;

    if (DEBUG_PROG) {
	printf("execute program %u --------------------\n", program->Id);
    }

    if (program->Target == GL_VERTEX_PROGRAM_ARB) {
	machine->EnvParams = ctx->VertexProgram.Parameters;
    } else {
	machine->EnvParams = ctx->FragmentProgram.Parameters;
    }

    for (pc = 0; pc < numInst; pc++) {
	const struct prog_instruction *inst = program->Instructions + pc;

	if (DEBUG_PROG) {
	    _mesa_print_instruction(inst);
	}

	switch (inst->Opcode) {
	    case OPCODE_ABS: {
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		result[0] = FABSF(a[0]);
		result[1] = FABSF(a[1]);
		result[2] = FABSF(a[2]);
		result[3] = FABSF(a[3]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_ADD: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = a[0] + b[0];
		result[1] = a[1] + b[1];
		result[2] = a[2] + b[2];
		result[3] = a[3] + b[3];
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("ADD (%g %g %g %g) = (%g %g %g %g) + (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_ARL: {
		GLfloat t[4];
		fetch_vector4(&inst->SrcReg[0], machine, t);
		machine->AddressReg[0][0] = (GLint) FLOORF(t[0]);
	    }
	    break;
	    case OPCODE_BGNLOOP:
		/* no-op */
		break;
	    case OPCODE_ENDLOOP:
		/* subtract 1 here since pc is incremented by for(pc) loop */
		pc = inst->BranchTarget - 1;   /* go to matching BNGLOOP */
		break;
	    case OPCODE_BGNSUB:      /* begin subroutine */
		break;
	    case OPCODE_ENDSUB:      /* end subroutine */
		break;
	    case OPCODE_BRA:         /* branch (conditional) */
	    /* fall-through */
	    case OPCODE_BRK:         /* break out of loop (conditional) */
	    /* fall-through */
	    case OPCODE_CONT:        /* continue loop (conditional) */
		if (eval_condition(machine, inst)) {
		    /* take branch */
		    /* Subtract 1 here since we'll do pc++ at end of for-loop */
		    pc = inst->BranchTarget - 1;
		}
		break;
	    case OPCODE_CAL:         /* Call subroutine (conditional) */
		if (eval_condition(machine, inst)) {
		    /* call the subroutine */
		    if (machine->StackDepth >= MAX_PROGRAM_CALL_DEPTH) {
			return GL_TRUE;  /* Per GL_NV_vertex_program2 spec */
		    }
		    machine->CallStack[machine->StackDepth++] = pc + 1; /* next inst */
		    /* Subtract 1 here since we'll do pc++ at end of for-loop */
		    pc = inst->BranchTarget - 1;
		}
		break;
	    case OPCODE_CMP: {
		GLfloat a[4], b[4], c[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		fetch_vector4(&inst->SrcReg[2], machine, c);
		result[0] = a[0] < 0.0F ? b[0] : c[0];
		result[1] = a[1] < 0.0F ? b[1] : c[1];
		result[2] = a[2] < 0.0F ? b[2] : c[2];
		result[3] = a[3] < 0.0F ? b[3] : c[3];
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_COS: {
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] = result[1] = result[2] = result[3]
						    = (GLfloat) cos(a[0]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_DDX: {       /* Partial derivative with respect to X */
		GLfloat result[4];
		fetch_vector4_deriv(ctx, &inst->SrcReg[0], machine,
				    'X', result);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_DDY: {       /* Partial derivative with respect to Y */
		GLfloat result[4];
		fetch_vector4_deriv(ctx, &inst->SrcReg[0], machine,
				    'Y', result);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_DP3: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = result[1] = result[2] = result[3] = DOT3(a, b);
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("DP3 %g = (%g %g %g) . (%g %g %g)\n",
			   result[0], a[0], a[1], a[2], b[0], b[1], b[2]);
		}
	    }
	    break;
	    case OPCODE_DP4: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = result[1] = result[2] = result[3] = DOT4(a, b);
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("DP4 %g = (%g, %g %g %g) . (%g, %g %g %g)\n",
			   result[0], a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_DPH: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = result[1] = result[2] = result[3] =
							a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + b[3];
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_DST: {       /* Distance vector */
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = 1.0F;
		result[1] = a[1] * b[1];
		result[2] = a[2];
		result[3] = b[3];
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_EXP: {
		GLfloat t[4], q[4], floor_t0;
		fetch_vector1(&inst->SrcReg[0], machine, t);
		floor_t0 = FLOORF(t[0]);
		if (floor_t0 > FLT_MAX_EXP) {
		    SET_POS_INFINITY(q[0]);
		    SET_POS_INFINITY(q[2]);
		} else if (floor_t0 < FLT_MIN_EXP) {
		    q[0] = 0.0F;
		    q[2] = 0.0F;
		} else {
		    q[0] = LDEXPF(1.0, (int) floor_t0);
		    /* Note: GL_NV_vertex_program expects
		     * result.z = result.x * APPX(result.y)
		     * We do what the ARB extension says.
		     */
		    q[2] = pow(2.0, t[0]);
		}
		q[1] = t[0] - floor_t0;
		q[3] = 1.0F;
		store_vector4(inst, machine, q);
	    }
	    break;
	    case OPCODE_EX2: {       /* Exponential base 2 */
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] = result[1] = result[2] = result[3] =
							(GLfloat) pow(2.0, a[0]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_FLR: {
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		result[0] = FLOORF(a[0]);
		result[1] = FLOORF(a[1]);
		result[2] = FLOORF(a[2]);
		result[3] = FLOORF(a[3]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_FRC: {
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		result[0] = a[0] - FLOORF(a[0]);
		result[1] = a[1] - FLOORF(a[1]);
		result[2] = a[2] - FLOORF(a[2]);
		result[3] = a[3] - FLOORF(a[3]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_IF: {
		GLboolean cond;
		/* eval condition */
		if (inst->SrcReg[0].File != PROGRAM_UNDEFINED) {
		    GLfloat a[4];
		    fetch_vector1(&inst->SrcReg[0], machine, a);
		    cond = (a[0] != 0.0);
		} else {
		    cond = eval_condition(machine, inst);
		}
		if (DEBUG_PROG) {
		    printf("IF: %d\n", cond);
		}
		/* do if/else */
		if (cond) {
		    /* do if-clause (just continue execution) */
		} else {
		    /* go to the instruction after ELSE or ENDIF */
		    assert(inst->BranchTarget >= 0);
		    pc = inst->BranchTarget - 1;
		}
	    }
	    break;
	    case OPCODE_ELSE:
		/* goto ENDIF */
		assert(inst->BranchTarget >= 0);
		pc = inst->BranchTarget - 1;
		break;
	    case OPCODE_ENDIF:
		/* nothing */
		break;
	    case OPCODE_INT: {       /* float to int */
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		result[0] = (GLfloat)(GLint) a[0];
		result[1] = (GLfloat)(GLint) a[1];
		result[2] = (GLfloat)(GLint) a[2];
		result[3] = (GLfloat)(GLint) a[3];
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_KIL_NV:      /* NV_f_p only (conditional) */
		if (eval_condition(machine, inst)) {
		    return GL_FALSE;
		}
		break;
	    case OPCODE_KIL: {       /* ARB_f_p only */
		GLfloat a[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		if (a[0] < 0.0F || a[1] < 0.0F || a[2] < 0.0F || a[3] < 0.0F) {
		    return GL_FALSE;
		}
	    }
	    break;
	    case OPCODE_LG2: {       /* log base 2 */
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] = result[1] = result[2] = result[3] = LOG2(a[0]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_LIT: {
		const GLfloat epsilon = 1.0F / 256.0F;      /* from NV VP spec */
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		a[0] = MAX2(a[0], 0.0F);
		a[1] = MAX2(a[1], 0.0F);
		/* XXX ARB version clamps a[3], NV version doesn't */
		a[3] = CLAMP(a[3], -(128.0F - epsilon), (128.0F - epsilon));
		result[0] = 1.0F;
		result[1] = a[0];
		/* XXX we could probably just use pow() here */
		if (a[0] > 0.0F) {
		    if (a[1] == 0.0 && a[3] == 0.0)
			result[2] = 1.0;
		    else
			result[2] = EXPF(a[3] * LOGF(a[1]));
		} else {
		    result[2] = 0.0;
		}
		result[3] = 1.0F;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("LIT (%g %g %g %g) : (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3]);
		}
	    }
	    break;
	    case OPCODE_LOG: {
		GLfloat t[4], q[4], abs_t0;
		fetch_vector1(&inst->SrcReg[0], machine, t);
		abs_t0 = FABSF(t[0]);
		if (abs_t0 != 0.0F) {
		    if (IS_INF_OR_NAN(abs_t0))
		    {
			SET_POS_INFINITY(q[0]);
			q[1] = 1.0F;
			SET_POS_INFINITY(q[2]);
		    } else {
			int exponent;
			GLfloat mantissa = FREXPF(t[0], &exponent);
			q[0] = (GLfloat)(exponent - 1);
			q[1] = (GLfloat)(2.0 * mantissa);  /* map [.5, 1) -> [1, 2) */
			q[2] = (GLfloat)(q[0] + LOG2(q[1]));
		    }
		} else {
		    SET_NEG_INFINITY(q[0]);
		    q[1] = 1.0F;
		    SET_NEG_INFINITY(q[2]);
		}
		q[3] = 1.0;
		store_vector4(inst, machine, q);
	    }
	    break;
	    case OPCODE_LRP: {
		GLfloat a[4], b[4], c[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		fetch_vector4(&inst->SrcReg[2], machine, c);
		result[0] = a[0] * b[0] + (1.0F - a[0]) * c[0];
		result[1] = a[1] * b[1] + (1.0F - a[1]) * c[1];
		result[2] = a[2] * b[2] + (1.0F - a[2]) * c[2];
		result[3] = a[3] * b[3] + (1.0F - a[3]) * c[3];
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("LRP (%g %g %g %g) = (%g %g %g %g), "
			   "(%g %g %g %g), (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3], c[0], c[1], c[2], c[3]);
		}
	    }
	    break;
	    case OPCODE_MAD: {
		GLfloat a[4], b[4], c[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		fetch_vector4(&inst->SrcReg[2], machine, c);
		result[0] = a[0] * b[0] + c[0];
		result[1] = a[1] * b[1] + c[1];
		result[2] = a[2] * b[2] + c[2];
		result[3] = a[3] * b[3] + c[3];
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("MAD (%g %g %g %g) = (%g %g %g %g) * "
			   "(%g %g %g %g) + (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3], c[0], c[1], c[2], c[3]);
		}
	    }
	    break;
	    case OPCODE_MAX: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = MAX2(a[0], b[0]);
		result[1] = MAX2(a[1], b[1]);
		result[2] = MAX2(a[2], b[2]);
		result[3] = MAX2(a[3], b[3]);
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("MAX (%g %g %g %g) = (%g %g %g %g), (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_MIN: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = MIN2(a[0], b[0]);
		result[1] = MIN2(a[1], b[1]);
		result[2] = MIN2(a[2], b[2]);
		result[3] = MIN2(a[3], b[3]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_MOV: {
		GLfloat result[4];
		fetch_vector4(&inst->SrcReg[0], machine, result);
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("MOV (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3]);
		}
	    }
	    break;
	    case OPCODE_MUL: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = a[0] * b[0];
		result[1] = a[1] * b[1];
		result[2] = a[2] * b[2];
		result[3] = a[3] * b[3];
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("MUL (%g %g %g %g) = (%g %g %g %g) * (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_NOISE1: {
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] =
		    result[1] =
			result[2] = result[3] = _slang_library_noise1(a[0]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_NOISE2: {
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		result[0] =
		    result[1] =
			result[2] = result[3] = _slang_library_noise2(a[0], a[1]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_NOISE3: {
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		result[0] =
		    result[1] =
			result[2] =
			    result[3] = _slang_library_noise3(a[0], a[1], a[2]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_NOISE4: {
		GLfloat a[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		result[0] =
		    result[1] =
			result[2] =
			    result[3] = _slang_library_noise4(a[0], a[1], a[2], a[3]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_NOP:
		break;
	    case OPCODE_PK2H: {      /* pack two 16-bit floats in one 32-bit float */
		GLfloat a[4], result[4];
		GLhalfNV hx, hy;
		GLuint *rawResult = (GLuint *) result;
		GLuint twoHalves;
		fetch_vector4(&inst->SrcReg[0], machine, a);
		hx = _mesa_float_to_half(a[0]);
		hy = _mesa_float_to_half(a[1]);
		twoHalves = hx | (hy << 16);
		rawResult[0] = rawResult[1] = rawResult[2] = rawResult[3]
					      = twoHalves;
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_PK2US: {     /* pack two GLushorts into one 32-bit float */
		GLfloat a[4], result[4];
		GLuint usx, usy, *rawResult = (GLuint *) result;
		fetch_vector4(&inst->SrcReg[0], machine, a);
		a[0] = CLAMP(a[0], 0.0F, 1.0F);
		a[1] = CLAMP(a[1], 0.0F, 1.0F);
		usx = IROUND(a[0] * 65535.0F);
		usy = IROUND(a[1] * 65535.0F);
		rawResult[0] = rawResult[1] = rawResult[2] = rawResult[3]
					      = usx | (usy << 16);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_PK4B: {      /* pack four GLbytes into one 32-bit float */
		GLfloat a[4], result[4];
		GLuint ubx, uby, ubz, ubw, *rawResult = (GLuint *) result;
		fetch_vector4(&inst->SrcReg[0], machine, a);
		a[0] = CLAMP(a[0], -128.0F / 127.0F, 1.0F);
		a[1] = CLAMP(a[1], -128.0F / 127.0F, 1.0F);
		a[2] = CLAMP(a[2], -128.0F / 127.0F, 1.0F);
		a[3] = CLAMP(a[3], -128.0F / 127.0F, 1.0F);
		ubx = IROUND(127.0F * a[0] + 128.0F);
		uby = IROUND(127.0F * a[1] + 128.0F);
		ubz = IROUND(127.0F * a[2] + 128.0F);
		ubw = IROUND(127.0F * a[3] + 128.0F);
		rawResult[0] = rawResult[1] = rawResult[2] = rawResult[3]
					      = ubx | (uby << 8) | (ubz << 16) | (ubw << 24);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_PK4UB: {     /* pack four GLubytes into one 32-bit float */
		GLfloat a[4], result[4];
		GLuint ubx, uby, ubz, ubw, *rawResult = (GLuint *) result;
		fetch_vector4(&inst->SrcReg[0], machine, a);
		a[0] = CLAMP(a[0], 0.0F, 1.0F);
		a[1] = CLAMP(a[1], 0.0F, 1.0F);
		a[2] = CLAMP(a[2], 0.0F, 1.0F);
		a[3] = CLAMP(a[3], 0.0F, 1.0F);
		ubx = IROUND(255.0F * a[0]);
		uby = IROUND(255.0F * a[1]);
		ubz = IROUND(255.0F * a[2]);
		ubw = IROUND(255.0F * a[3]);
		rawResult[0] = rawResult[1] = rawResult[2] = rawResult[3]
					      = ubx | (uby << 8) | (ubz << 16) | (ubw << 24);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_POW: {
		GLfloat a[4], b[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		fetch_vector1(&inst->SrcReg[1], machine, b);
		result[0] = result[1] = result[2] = result[3]
						    = (GLfloat) pow(a[0], b[0]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_RCP: {
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		if (DEBUG_PROG) {
		    if (a[0] == 0)
			printf("RCP(0)\n");
		    else if (IS_INF_OR_NAN(a[0]))
			printf("RCP(inf)\n");
		}
		result[0] = result[1] = result[2] = result[3] = 1.0F / a[0];
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_RET:         /* return from subroutine (conditional) */
		if (eval_condition(machine, inst)) {
		    if (machine->StackDepth == 0) {
			return GL_TRUE;  /* Per GL_NV_vertex_program2 spec */
		    }
		    /* subtract one because of pc++ in the for loop */
		    pc = machine->CallStack[--machine->StackDepth] - 1;
		}
		break;
	    case OPCODE_RFL: {       /* reflection vector */
		GLfloat axis[4], dir[4], result[4], tmpX, tmpW;
		fetch_vector4(&inst->SrcReg[0], machine, axis);
		fetch_vector4(&inst->SrcReg[1], machine, dir);
		tmpW = DOT3(axis, axis);
		tmpX = (2.0F * DOT3(axis, dir)) / tmpW;
		result[0] = tmpX * axis[0] - dir[0];
		result[1] = tmpX * axis[1] - dir[1];
		result[2] = tmpX * axis[2] - dir[2];
		/* result[3] is never written! XXX enforce in parser! */
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_RSQ: {       /* 1 / sqrt() */
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		a[0] = FABSF(a[0]);
		result[0] = result[1] = result[2] = result[3] = INV_SQRTF(a[0]);
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("RSQ %g = 1/sqrt(|%g|)\n", result[0], a[0]);
		}
	    }
	    break;
	    case OPCODE_SCS: {       /* sine and cos */
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] = (GLfloat) cos(a[0]);
		result[1] = (GLfloat) sin(a[0]);
		result[2] = 0.0;    /* undefined! */
		result[3] = 0.0;    /* undefined! */
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_SEQ: {       /* set on equal */
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = (a[0] == b[0]) ? 1.0F : 0.0F;
		result[1] = (a[1] == b[1]) ? 1.0F : 0.0F;
		result[2] = (a[2] == b[2]) ? 1.0F : 0.0F;
		result[3] = (a[3] == b[3]) ? 1.0F : 0.0F;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("SEQ (%g %g %g %g) = (%g %g %g %g) == (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_SFL: {       /* set false, operands ignored */
		static const GLfloat result[4] = { 0.0F, 0.0F, 0.0F, 0.0F };
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_SGE: {       /* set on greater or equal */
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = (a[0] >= b[0]) ? 1.0F : 0.0F;
		result[1] = (a[1] >= b[1]) ? 1.0F : 0.0F;
		result[2] = (a[2] >= b[2]) ? 1.0F : 0.0F;
		result[3] = (a[3] >= b[3]) ? 1.0F : 0.0F;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("SGE (%g %g %g %g) = (%g %g %g %g) >= (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_SGT: {       /* set on greater */
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = (a[0] > b[0]) ? 1.0F : 0.0F;
		result[1] = (a[1] > b[1]) ? 1.0F : 0.0F;
		result[2] = (a[2] > b[2]) ? 1.0F : 0.0F;
		result[3] = (a[3] > b[3]) ? 1.0F : 0.0F;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("SGT (%g %g %g %g) = (%g %g %g %g) > (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_SIN: {
		GLfloat a[4], result[4];
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] = result[1] = result[2] = result[3]
						    = (GLfloat) sin(a[0]);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_SLE: {       /* set on less or equal */
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = (a[0] <= b[0]) ? 1.0F : 0.0F;
		result[1] = (a[1] <= b[1]) ? 1.0F : 0.0F;
		result[2] = (a[2] <= b[2]) ? 1.0F : 0.0F;
		result[3] = (a[3] <= b[3]) ? 1.0F : 0.0F;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("SLE (%g %g %g %g) = (%g %g %g %g) <= (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_SLT: {       /* set on less */
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = (a[0] < b[0]) ? 1.0F : 0.0F;
		result[1] = (a[1] < b[1]) ? 1.0F : 0.0F;
		result[2] = (a[2] < b[2]) ? 1.0F : 0.0F;
		result[3] = (a[3] < b[3]) ? 1.0F : 0.0F;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("SLT (%g %g %g %g) = (%g %g %g %g) < (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_SNE: {       /* set on not equal */
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = (a[0] != b[0]) ? 1.0F : 0.0F;
		result[1] = (a[1] != b[1]) ? 1.0F : 0.0F;
		result[2] = (a[2] != b[2]) ? 1.0F : 0.0F;
		result[3] = (a[3] != b[3]) ? 1.0F : 0.0F;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("SNE (%g %g %g %g) = (%g %g %g %g) != (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3],
			   b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_STR: {       /* set true, operands ignored */
		static const GLfloat result[4] = { 1.0F, 1.0F, 1.0F, 1.0F };
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_SUB: {
		GLfloat a[4], b[4], result[4];
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = a[0] - b[0];
		result[1] = a[1] - b[1];
		result[2] = a[2] - b[2];
		result[3] = a[3] - b[3];
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("SUB (%g %g %g %g) = (%g %g %g %g) - (%g %g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
		}
	    }
	    break;
	    case OPCODE_SWZ: {       /* extended swizzle */
		const struct prog_src_register *source = &inst->SrcReg[0];
		const GLfloat *src = get_register_pointer(source, machine);
		GLfloat result[4];
		GLuint i;
		for (i = 0; i < 4; i++) {
		    const GLuint swz = GET_SWZ(source->Swizzle, i);
		    if (swz == SWIZZLE_ZERO)
			result[i] = 0.0;
		    else if (swz == SWIZZLE_ONE)
			result[i] = 1.0;
		    else {
			ASSERT(swz >= 0);
			ASSERT(swz <= 3);
			result[i] = src[swz];
		    }
		    if (source->NegateBase & (1 << i))
			result[i] = -result[i];
		}
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_TEX:         /* Both ARB and NV frag prog */
		/* Simple texel lookup */
	    {
		GLfloat texcoord[4], color[4];
		fetch_vector4(&inst->SrcReg[0], machine, texcoord);

		fetch_texel(ctx, machine, inst, texcoord, 0.0, color);

		if (DEBUG_PROG) {
		    printf("TEX (%g, %g, %g, %g) = texture[%d][%g, %g, %g, %g]\n",
			   color[0], color[1], color[2], color[3],
			   inst->TexSrcUnit,
			   texcoord[0], texcoord[1], texcoord[2], texcoord[3]);
		}
		store_vector4(inst, machine, color);
	    }
	    break;
	    case OPCODE_TXB:         /* GL_ARB_fragment_program only */
		/* Texel lookup with LOD bias */
	    {
		const struct gl_texture_unit *texUnit
			= &ctx->Texture.Unit[inst->TexSrcUnit];
		GLfloat texcoord[4], color[4], lodBias;

		fetch_vector4(&inst->SrcReg[0], machine, texcoord);

		/* texcoord[3] is the bias to add to lambda */
		lodBias = texUnit->LodBias + texcoord[3];
		if (texUnit->_Current) {
		    lodBias += texUnit->_Current->LodBias;
		}

		fetch_texel(ctx, machine, inst, texcoord, lodBias, color);

		store_vector4(inst, machine, color);
	    }
	    break;
	    case OPCODE_TXD:         /* GL_NV_fragment_program only */
		/* Texture lookup w/ partial derivatives for LOD */
	    {
		GLfloat texcoord[4], dtdx[4], dtdy[4], color[4];
		fetch_vector4(&inst->SrcReg[0], machine, texcoord);
		fetch_vector4(&inst->SrcReg[1], machine, dtdx);
		fetch_vector4(&inst->SrcReg[2], machine, dtdy);
		machine->FetchTexelDeriv(ctx, texcoord, dtdx, dtdy,
					 0.0, /* lodBias */
					 inst->TexSrcUnit, color);
		store_vector4(inst, machine, color);
	    }
	    break;
	    case OPCODE_TXP:         /* GL_ARB_fragment_program only */
		/* Texture lookup w/ projective divide */
	    {
		GLfloat texcoord[4], color[4];

		fetch_vector4(&inst->SrcReg[0], machine, texcoord);
		/* Not so sure about this test - if texcoord[3] is
		 * zero, we'd probably be fine except for an ASSERT in
		 * IROUND_POS() which gets triggered by the inf values created.
		 */
		if (texcoord[3] != 0.0) {
		    texcoord[0] /= texcoord[3];
		    texcoord[1] /= texcoord[3];
		    texcoord[2] /= texcoord[3];
		}

		fetch_texel(ctx, machine, inst, texcoord, 0.0, color);

		store_vector4(inst, machine, color);
	    }
	    break;
	    case OPCODE_TXP_NV:      /* GL_NV_fragment_program only */
		/* Texture lookup w/ projective divide, as above, but do not
		 * do the divide by w if sampling from a cube map.
		 */
	    {
		GLfloat texcoord[4], color[4];

		fetch_vector4(&inst->SrcReg[0], machine, texcoord);
		if (inst->TexSrcTarget != TEXTURE_CUBE_INDEX &&
		    texcoord[3] != 0.0) {
		    texcoord[0] /= texcoord[3];
		    texcoord[1] /= texcoord[3];
		    texcoord[2] /= texcoord[3];
		}

		fetch_texel(ctx, machine, inst, texcoord, 0.0, color);

		store_vector4(inst, machine, color);
	    }
	    break;
	    case OPCODE_UP2H: {      /* unpack two 16-bit floats */
		GLfloat a[4] = {0.0}, result[4] = {0.0};
		const GLuint *rawBits = (const GLuint *) a;
		GLhalfNV hx, hy;
		fetch_vector1(&inst->SrcReg[0], machine, a);
		hx = rawBits[0] & 0xffff;
		hy = rawBits[0] >> 16;
		result[0] = result[2] = _mesa_half_to_float(hx);
		result[1] = result[3] = _mesa_half_to_float(hy);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_UP2US: {     /* unpack two GLushorts */
		GLfloat a[4] = {0.0}, result[4] = {0.0};
		const GLuint *rawBits = (const GLuint *) a;
		GLushort usx, usy;
		fetch_vector1(&inst->SrcReg[0], machine, a);
		usx = rawBits[0] & 0xffff;
		usy = rawBits[0] >> 16;
		result[0] = result[2] = usx * (1.0f / 65535.0f);
		result[1] = result[3] = usy * (1.0f / 65535.0f);
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_UP4B: {      /* unpack four GLbytes */
		GLfloat a[4] = {0.0}, result[4] = {0.0};
		const GLuint *rawBits = (const GLuint *) a;
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] = (((rawBits[0] >> 0) & 0xff) - 128) / 127.0F;
		result[1] = (((rawBits[0] >> 8) & 0xff) - 128) / 127.0F;
		result[2] = (((rawBits[0] >> 16) & 0xff) - 128) / 127.0F;
		result[3] = (((rawBits[0] >> 24) & 0xff) - 128) / 127.0F;
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_UP4UB: {     /* unpack four GLubytes */
		GLfloat a[4] = {0.0}, result[4] = {0.0};
		const GLuint *rawBits = (const GLuint *) a;
		fetch_vector1(&inst->SrcReg[0], machine, a);
		result[0] = ((rawBits[0] >> 0) & 0xff) / 255.0F;
		result[1] = ((rawBits[0] >> 8) & 0xff) / 255.0F;
		result[2] = ((rawBits[0] >> 16) & 0xff) / 255.0F;
		result[3] = ((rawBits[0] >> 24) & 0xff) / 255.0F;
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_XPD: {       /* cross product */
		GLfloat a[4] = {0.0}, b[4] = {0.0}, result[4] = {0.0};
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		result[0] = a[1] * b[2] - a[2] * b[1];
		result[1] = a[2] * b[0] - a[0] * b[2];
		result[2] = a[0] * b[1] - a[1] * b[0];
		result[3] = 1.0;
		store_vector4(inst, machine, result);
		if (DEBUG_PROG) {
		    printf("XPD (%g %g %g %g) = (%g %g %g) X (%g %g %g)\n",
			   result[0], result[1], result[2], result[3],
			   a[0], a[1], a[2], b[0], b[1], b[2]);
		}
	    }
	    break;
	    case OPCODE_X2D: {       /* 2-D matrix transform */
		GLfloat a[4] = {0.0}, b[4] = {0.0}, c[4] = {0.0}, result[4] = {0.0};
		fetch_vector4(&inst->SrcReg[0], machine, a);
		fetch_vector4(&inst->SrcReg[1], machine, b);
		fetch_vector4(&inst->SrcReg[2], machine, c);
		result[0] = a[0] + b[0] * c[0] + b[1] * c[1];
		result[1] = a[1] + b[0] * c[2] + b[1] * c[3];
		result[2] = a[2] + b[0] * c[0] + b[1] * c[1];
		result[3] = a[3] + b[0] * c[2] + b[1] * c[3];
		store_vector4(inst, machine, result);
	    }
	    break;
	    case OPCODE_PRINT: {
		 GLfloat a[4] = {0.0};
		 fetch_vector4(&inst->SrcReg[0], machine, a);
		 _mesa_printf("%s%g, %g, %g, %g\n", (const char *) inst->Data,
				 a[0], a[1], a[2], a[3]);
	    }
	    break;
	    case OPCODE_END:
		return GL_TRUE;
	    default:
		_mesa_problem(ctx, "Bad opcode %d in _mesa_execute_program",
			      inst->Opcode);
		assert(0);
		return GL_TRUE;        /* return value doesn't matter */

	}

	numExec++;
	if (numExec > maxExec) {
	    _mesa_problem(ctx, "Infinite loop detected in fragment program");
	    return GL_TRUE;
	}

    } /* for pc */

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
