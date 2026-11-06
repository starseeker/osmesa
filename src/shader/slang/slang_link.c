/*
 * Mesa 3-D graphics library
 * Version:  6.5.3
 *
 * Copyright (C) 2007  Brian Paul   All Rights Reserved.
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
 * \file slang_link.c
 * GLSL linker
 * \author Brian Paul
 */

#include "imports.h"
#include "context.h"
#include "hash.h"
#include "macros.h"
#include "program.h"
#include "prog_instruction.h"
#include "prog_parameter.h"
#include "prog_print.h"
#include "prog_statevars.h"
#include "shader_api.h"
#include "slang_link.h"

#include "slang_alloc.h"

static void link_error(struct gl_shader_program *, const char *);




static void _slang_count_temporaries(struct gl_program *prog);

static GLboolean
same_varying_declaration(const struct gl_program_parameter *a,
                         const struct gl_program_parameter *b)
{
    return a->Size == b->Size && a->DataType == b->DataType &&
           a->ArraySize == b->ArraySize;
}

static GLboolean
link_varying_vars(GLcontext *ctx, struct gl_shader_program *shProg,
                  struct gl_program *prog)
{
    struct varying_map {
        enum register_file File;
        GLuint Index, First, Length;
    } *map;
    const GLboolean vertex = prog->Target == GL_VERTEX_PROGRAM_ARB;
    const GLuint firstVarying = vertex ? VERT_RESULT_VAR0 : FRAG_ATTRIB_VAR0;
    GLuint i, k, count = prog->Varying->NumParameters;
    GLbitfield varsWritten = 0, varsRead = 0;

    map = count && _slang_allocation_allowed(SLANG_ALLOC_LINK)
        ? (struct varying_map *) calloc(count, sizeof(*map)) : NULL;
    if (count && !map) return GL_FALSE;
    if (vertex) _slang_count_temporaries(prog);

    for (i = 0; i < count;) {
        const struct gl_program_parameter *var = prog->Varying->Parameters + i;
        GLuint length = (var->Size + 3) / 4;
        GLint j;
        GLboolean used = GL_FALSE;
        enum register_file file;
        GLuint index;
        if (!length || length > count - i) goto invalid_varying;

        if (vertex && shProg->FragmentProgram) {
            /* Declaration types must match even if neither stage uses them. */
            const struct gl_program_parameter_list *fragment =
                shProg->FragmentProgram->Base.Varying;
            j = _mesa_lookup_parameter_index(fragment, -1, var->Name);
            if (j >= 0 && !same_varying_declaration(var, fragment->Parameters + j)) {
                link_error(shProg, "Varying declarations have different types or array lengths\n");
                free(map); return GL_FALSE;
            }
        }
        {
            GLuint instruction, operand;
            for (instruction = 0; instruction < prog->NumInstructions; instruction++) {
                const struct prog_instruction *inst = prog->Instructions + instruction;
                if (vertex && inst->DstReg.File == PROGRAM_VARYING &&
                    inst->DstReg.Index >= i && inst->DstReg.Index - i < length)
                    used = GL_TRUE;
                for (operand = 0; operand < _mesa_num_inst_src_regs(inst->Opcode); operand++) {
                    const struct prog_src_register *src = &inst->SrcReg[operand];
                    if (src->File == PROGRAM_VARYING && src->Index >= 0 &&
                        (GLuint) src->Index >= i && (GLuint) src->Index - i < length)
                        used = GL_TRUE;
                }
            }
        }
        /* Dead declarations need neither interpolators nor vertex temporaries. */
        if (!used) { i += length; continue; }

        j = _mesa_lookup_parameter_index(shProg->Varying, -1, var->Name);
        if (j >= 0) {
            if (!same_varying_declaration(var, shProg->Varying->Parameters + j)) {
                link_error(shProg, "Varying declarations have different types or array lengths\n");
                free(map); return GL_FALSE;
            }
        } else if (!vertex) {
            if (length > ctx->Const.MaxVarying ||
                shProg->Varying->NumParameters > ctx->Const.MaxVarying - length) {
                link_error(shProg, "Too many active varying registers\n");
                free(map); return GL_FALSE;
            }
            j = _mesa_add_varying(shProg->Varying, var->Name, var->Size,
                                  var->DataType, var->ArraySize);
            if (j < 0) { free(map); return GL_FALSE; }
        }
        if (j >= 0) {
            file = vertex ? PROGRAM_OUTPUT : PROGRAM_INPUT;
            index = firstVarying + j;
        } else {
            /* Keep VS reads/writes of unused outputs local to the vertex.
             * Their data must survive until the vertex shader finishes. */
            if (length > ctx->Const.VertexProgram.MaxTemps ||
                prog->NumTemporaries > ctx->Const.VertexProgram.MaxTemps - length) {
                link_error(shProg, "Too many temporaries for unused vertex varyings\n");
                free(map); return GL_FALSE;
            }
            file = PROGRAM_TEMPORARY;
            index = prog->NumTemporaries;
            prog->NumTemporaries += length;
        }
        for (k = 0; k < length; k++) {
            map[i+k].File = file;
            map[i+k].Index = index + k;
            map[i+k].First = i;
            map[i+k].Length = length;
        }
        i += length;
    }

    for (i = 0; i < prog->NumInstructions; i++) {
        struct prog_instruction *inst = prog->Instructions + i;
        if (inst->DstReg.File == PROGRAM_VARYING) {
            GLuint old = inst->DstReg.Index;
            if (old >= count || !map[old].Length) goto invalid_varying;
            inst->DstReg.File = map[old].File;
            inst->DstReg.Index = map[old].Index;
            if (map[old].File == PROGRAM_OUTPUT)
                varsWritten |= 1u << map[old].Index;
        }
        for (k = 0; k < 3; k++) {
            struct prog_src_register *src = &inst->SrcReg[k];
            if (src->File == PROGRAM_VARYING) {
                GLuint old = src->Index;
                if (old >= count || !map[old].Length) goto invalid_varying;
                src->File = map[old].File;
                src->Index = map[old].Index;
                if (map[old].File == PROGRAM_INPUT) {
                    if (src->RelAddr) {
                        GLuint start = map[old].First, offset;
                        for (offset = 0; offset < map[old].Length; offset++)
                            varsRead |= 1u << map[start+offset].Index;
                    } else {
                        varsRead |= 1u << map[old].Index;
                    }
                }
            }
        }
    }
    if (vertex) prog->OutputsWritten |= varsWritten;
    else prog->InputsRead |= varsRead;
    free(map);
    return GL_TRUE;
 invalid_varying:
    free(map);
    link_error(shProg, "Varying register has no matching declaration\n");
    return GL_FALSE;
}


static GLboolean
is_uniform(GLuint file)
{
    return (file == PROGRAM_ENV_PARAM ||
	    file == PROGRAM_STATE_VAR ||
	    file == PROGRAM_NAMED_PARAM ||
	    file == PROGRAM_CONSTANT ||
	    file == PROGRAM_SAMPLER ||
	    file == PROGRAM_UNIFORM);
}


static GLboolean
link_uniform_vars(struct gl_shader_program *shProg, struct gl_program *prog)
{
    GLuint *map, i;

#if 0
    printf("================ pre link uniforms ===============\n");
    _mesa_print_parameter_list(shProg->Uniforms);
#endif

    map = prog->Parameters->NumParameters &&
          _slang_allocation_allowed(SLANG_ALLOC_LINK)
        ? (GLuint *) malloc((size_t) prog->Parameters->NumParameters * sizeof(GLuint)) : NULL;
    if (prog->Parameters->NumParameters && !map)
	return GL_FALSE;

    for (i = 0; i < prog->Parameters->NumParameters; /* incr below*/) {
	/* see if this uniform is in the linked uniform list */
	const struct gl_program_parameter *p = prog->Parameters->Parameters + i;
	const GLfloat *pVals = prog->Parameters->ParameterValues[i];
	GLint j;
	GLint size;

	/* sanity check */
	assert(is_uniform(p->Type));

	if (p->Name) {
	    j = _mesa_lookup_parameter_index(shProg->Uniforms, -1, p->Name);
	} else {
	    /*GLuint swizzle;*/
	    ASSERT(p->Type == PROGRAM_CONSTANT);
	    if (_mesa_lookup_parameter_constant(shProg->Uniforms, pVals,
						p->Size, &j, NULL)) {
		assert(j >= 0);
	    } else {
		j = -1;
	    }
	}

	if (j >= 0) {
            const struct gl_program_parameter *other = shProg->Uniforms->Parameters + j;
            if ((p->Type == PROGRAM_UNIFORM || p->Type == PROGRAM_SAMPLER) &&
                (p->Type != other->Type || p->Size != other->Size ||
                 p->DataType != other->DataType || p->ArraySize != other->ArraySize)) {
                link_error(shProg, "Uniform declarations have different types or array lengths\n");
                free(map);
                return GL_FALSE;
            }
	} else {
	    /* not already in linked list */
	    switch (p->Type) {
		case PROGRAM_ENV_PARAM:
		    j = _mesa_add_named_parameter(shProg->Uniforms, p->Name, pVals);
		    break;
		case PROGRAM_CONSTANT:
		    j = _mesa_add_named_constant(shProg->Uniforms, p->Name, pVals, p->Size);
		    break;
		case PROGRAM_STATE_VAR:
		    j = _mesa_add_state_reference(shProg->Uniforms, p->StateIndexes);
		    break;
		case PROGRAM_UNIFORM:
		    if (!p->Name) {
			_mesa_problem(NULL, "bad p->Name in link_uniform_vars()");
			if (map)
			    free(map);
			return GL_FALSE;
		    }
		    j = _mesa_add_uniform(shProg->Uniforms, p->Name, p->Size, p->DataType, p->ArraySize);
		    break;
		case PROGRAM_SAMPLER:
		    if (!p->Name) {
			_mesa_problem(NULL, "bad p->Name in link_uniform_vars()");
			if (map)
			    free(map);
			return GL_FALSE;
		    }
		    j = _mesa_add_sampler(shProg->Uniforms, p->Name, p->DataType, p->ArraySize);
		    break;
		default:
		    _mesa_problem(NULL, "bad parameter type in link_uniform_vars()");
		    if (map)
			free(map);
		    return GL_FALSE;
	    }
	}

        if (j < 0) {
            free(map);
            return GL_FALSE;
        }

	size = p->Size;
	while (size > 0) {
	    map[i] = j;
	    i++;
	    j++;
	    size -= 4;
	}

    }

#if 0
    printf("================ post link uniforms ===============\n");
    _mesa_print_parameter_list(shProg->Uniforms);
#endif

#if 0
    {
	GLuint i;
	for (i = 0; i < prog->Parameters->NumParameters; i++) {
	    printf("map[%d] = %d\n", i, map[i]);
	}
	_mesa_print_parameter_list(shProg->Uniforms);
    }
#endif

    /* OK, now scan the program/shader instructions looking for uniform vars,
     * replacing the old index with the new index.
     */
    for (i = 0; i < prog->NumInstructions; i++) {
	struct prog_instruction *inst = prog->Instructions + i;
	GLuint j;

	if (is_uniform(inst->DstReg.File)) {
	    inst->DstReg.Index = map[ inst->DstReg.Index ];
	}

	for (j = 0; j < 3; j++) {
	    if (is_uniform(inst->SrcReg[j].File)) {
		inst->SrcReg[j].Index = map[ inst->SrcReg[j].Index ];
	    }
	}

	if (inst->Opcode == OPCODE_TEX ||
	    inst->Opcode == OPCODE_TXB ||
	    inst->Opcode == OPCODE_TXP) {
	    /*
	    printf("====== remap sampler from %d to %d\n",
	           inst->Sampler, map[ inst->Sampler ]);
	    */
	    inst->Sampler = map[ inst->Sampler ];
	}
    }

    free(map);

    return GL_TRUE;
}


/**
 * Resolve binding of generic vertex attributes.
 * For example, if the vertex shader declared "attribute vec4 foobar" we'll
 * allocate a generic vertex attribute for "foobar" and plug that value into
 * the vertex program instructions.
 */
static GLboolean
_slang_resolve_attributes(struct gl_shader_program *shProg,
			  struct gl_program *prog)
{
    GLuint i, j;
    GLbitfield usedAttributes;
    GLint size = 4; /* XXX fix */

    assert(prog->Target == GL_VERTEX_PROGRAM_ARB);

    if (!shProg->Attributes)
	shProg->Attributes = _mesa_new_parameter_list();
    if (!shProg->Attributes)
        return GL_FALSE;

    /* Build a bitmask indicating which attribute indexes have been
     * explicitly bound by the user with glBindAttributeLocation().
     */
    usedAttributes = 0x0;
    for (i = 0; i < shProg->Attributes->NumParameters; i++) {
	GLint attr = shProg->Attributes->Parameters[i].StateIndexes[0];
	usedAttributes |= 1u << attr;
    }

    /*
     * Scan program for generic attribute references
     */
    for (i = 0; i < prog->NumInstructions; i++) {
	struct prog_instruction *inst = prog->Instructions + i;
	for (j = 0; j < 3; j++) {
	    if (inst->SrcReg[j].File == PROGRAM_INPUT &&
		inst->SrcReg[j].Index >= VERT_ATTRIB_GENERIC0) {
		/* this is a generic attrib */
		const GLint k = inst->SrcReg[j].Index - VERT_ATTRIB_GENERIC0;
		const char *name = prog->Attributes->Parameters[k].Name;
		/* See if this attrib name is in the program's attribute list
		 * (i.e. was bound by the user).
		 */
		GLint index = _mesa_lookup_parameter_index(shProg->Attributes,
			      -1, name);
		GLint attr;
		if (index >= 0) {
		    /* found, user must have specified a binding */
		    attr = shProg->Attributes->Parameters[index].StateIndexes[0];
		} else {
		    /* Not found, choose our own attribute number.
		     * Start at 1 since generic attribute 0 always aliases
		     * glVertex/position.
		     */
		    for (attr = 1; attr < MAX_VERTEX_ATTRIBS; attr++) {
			if (((1 << attr) & usedAttributes) == 0) {
			    usedAttributes |= (1 << attr);
			    break;
			}
		    }
		    if (attr == MAX_VERTEX_ATTRIBS) {
			/* too many!  XXX record error log */
			return GL_FALSE;
		    }
                    if (_mesa_add_attribute(shProg->Attributes, name, size, attr) < 0)
                        return GL_FALSE;

		    /* set the attribute as used */
		    usedAttributes |= 1<<attr;
		}

		inst->SrcReg[j].Index = VERT_ATTRIB_GENERIC0 + attr;
	    }
	}
    }
    return GL_TRUE;
}


/**
 * Scan program instructions to update the program's NumTemporaries field.
 * Note: this implemenation relies on the code generator allocating
 * temps in increasing order (0, 1, 2, ... ).
 */
static void
_slang_count_temporaries(struct gl_program *prog)
{
    GLuint i, j;
    GLint maxIndex = -1;

    for (i = 0; i < prog->NumInstructions; i++) {
	const struct prog_instruction *inst = prog->Instructions + i;
	const GLuint numSrc = _mesa_num_inst_src_regs(inst->Opcode);
	for (j = 0; j < numSrc; j++) {
	    if (inst->SrcReg[j].File == PROGRAM_TEMPORARY) {
		if (maxIndex < (GLint)inst->SrcReg[j].Index)
		    maxIndex = inst->SrcReg[j].Index;
	    }
	    if (inst->DstReg.File == PROGRAM_TEMPORARY) {
		if (maxIndex < (GLint)inst->DstReg.Index)
		    maxIndex = inst->DstReg.Index;
	    }
	}
    }

    prog->NumTemporaries = (GLuint)(maxIndex + 1);
}


/**
 * Scan program instructions to update the program's InputsRead and
 * OutputsWritten fields.
 */
static void
_slang_update_inputs_outputs(struct gl_program *prog)
{
    GLuint i, j;

    /* A relative input read needs every register of its varying span.
     * The linker computed that range before remapping the source registers. */
    prog->InputsRead = prog->Target == GL_FRAGMENT_PROGRAM_ARB
        ? prog->InputsRead & (((1u << MAX_VARYING) - 1) << FRAG_ATTRIB_VAR0) : 0;
    prog->OutputsWritten = 0x0;

    for (i = 0; i < prog->NumInstructions; i++) {
	const struct prog_instruction *inst = prog->Instructions + i;
	const GLuint numSrc = _mesa_num_inst_src_regs(inst->Opcode);
	for (j = 0; j < numSrc; j++) {
	    if (inst->SrcReg[j].File == PROGRAM_INPUT) {
		prog->InputsRead |= 1u << inst->SrcReg[j].Index;
	    }
	}
	if (inst->DstReg.File == PROGRAM_OUTPUT) {
	    prog->OutputsWritten |= 1u << inst->DstReg.Index;
	}
    }
}


/**
 * Scan a vertex program looking for instances of
 * (PROGRAM_INPUT, VERT_ATTRIB_GENERIC0 + oldAttrib) and replace with
 * (PROGRAM_INPUT, VERT_ATTRIB_GENERIC0 + newAttrib).
 * This is used when the user calls glBindAttribLocation on an already linked
 * shader program.
 */
void
_slang_remap_attribute(struct gl_program *prog, GLuint oldAttrib, GLuint newAttrib)
{
    GLuint i, j;

    assert(prog->Target == GL_VERTEX_PROGRAM_ARB);

    for (i = 0; i < prog->NumInstructions; i++) {
	struct prog_instruction *inst = prog->Instructions + i;
	for (j = 0; j < 3; j++) {
	    if (inst->SrcReg[j].File == PROGRAM_INPUT) {
		if ((GLuint)inst->SrcReg[j].Index == VERT_ATTRIB_GENERIC0 + oldAttrib) {
		    inst->SrcReg[j].Index = VERT_ATTRIB_GENERIC0 + newAttrib;
		}
	    }
	}
    }

    _slang_update_inputs_outputs(prog);
}



/**
 * Scan program for texture instructions, lookup sampler/uniform's value
 * to determine which texture unit to use.
 * Also, update the program's TexturesUsed[] array.
 */
void
_slang_resolve_samplers(struct gl_shader_program *shProg,
			struct gl_program *prog)
{
    GLuint i;

    for (i = 0; i < MAX_TEXTURE_IMAGE_UNITS; i++)
	prog->TexturesUsed[i] = 0;

    for (i = 0; i < prog->NumInstructions; i++) {
	struct prog_instruction *inst = prog->Instructions + i;
	if (inst->Opcode == OPCODE_TEX ||
	    inst->Opcode == OPCODE_TXB ||
	    inst->Opcode == OPCODE_TXP) {
	    GLint sampleUnit = (GLint) shProg->Uniforms->ParameterValues[inst->Sampler][0];
	    assert(sampleUnit < MAX_TEXTURE_IMAGE_UNITS);
	    inst->TexSrcUnit = sampleUnit;

	    prog->TexturesUsed[inst->TexSrcUnit] |= (1 << inst->TexSrcTarget);
	}
    }
}



/** cast wrapper */
static struct gl_vertex_program *
vertex_program(struct gl_program *prog)
{
    assert(!prog || prog->Target == GL_VERTEX_PROGRAM_ARB);
    return (struct gl_vertex_program *) prog;
}


/** cast wrapper */
static struct gl_fragment_program *
fragment_program(struct gl_program *prog)
{
    assert(!prog || prog->Target == GL_FRAGMENT_PROGRAM_ARB);
    return (struct gl_fragment_program *) prog;
}


/**
 * Record a linking error.
 */
static void
link_error(struct gl_shader_program *shProg, const char *msg)
{
    if (shProg->InfoLog) {
	free(shProg->InfoLog);
    }
    shProg->InfoLog = _mesa_strdup(msg);
    shProg->LinkStatus = GL_FALSE;
}



/**
 * Shader linker.  Currently:
 *
 * 1. The last attached vertex shader and fragment shader are linked.
 * 2. Varying vars in the two shaders are combined so their locations
 *    agree between the vertex and fragment stages.  They're treated as
 *    vertex program output attribs and as fragment program input attribs.
 * 3. Uniform vars (including state references, constants, etc) from the
 *    vertex and fragment shaders are merged into one group.  Recall that
 *    GLSL uniforms are shared by all linked shaders.
 * 4. The vertex and fragment programs are cloned and modified to update
 *    src/dst register references so they use the new, linked uniform/
 *    varying storage locations.
 */
static GLboolean
uniform_declarations_match(struct gl_shader_program *shProg,
                           const struct gl_program *vertex,
                           const struct gl_program *fragment)
{
    GLuint i, j;
    if (!vertex || !fragment) return GL_TRUE;
    for (i = 0; i < vertex->Parameters->NumParameters; i++) {
        const char *a = vertex->Parameters->Parameters[i].UniformDeclaration;
        size_t length;
        if (!a) continue;
        length = strcspn(a, ".");
        for (j = 0; j < fragment->Parameters->NumParameters; j++) {
            const char *b = fragment->Parameters->Parameters[j].UniformDeclaration;
            if (b && strcspn(b, ".") == length && !strncmp(a, b, length) && strcmp(a, b)) {
                link_error(shProg, "Uniform declarations have different types or array lengths\n");
                return GL_FALSE;
            }
        }
    }
    return GL_TRUE;
}

static GLboolean
link_candidate(GLcontext *ctx,
	    GLhandleARB programObj,
	    struct gl_shader_program *shProg)
{
    const struct gl_vertex_program *vertProg;
    const struct gl_fragment_program *fragProg;
    GLuint i;


    /* check that all programs compiled successfully */
    for (i = 0; i < shProg->NumShaders; i++) {
	if (!shProg->Shaders[i]->CompileStatus) {
	    link_error(shProg, "linking with uncompiled shader\n");
	    return GL_FALSE;
	}
    }

    shProg->Uniforms = _mesa_new_parameter_list();
    shProg->Varying = _mesa_new_parameter_list();
    if (!shProg->Uniforms || !shProg->Varying)
        goto allocation_failed;

    /**
     * Find attached vertex shader, fragment shader
     */
    vertProg = NULL;
    fragProg = NULL;
    for (i = 0; i < shProg->NumShaders; i++) {
	if (shProg->Shaders[i]->Type == GL_VERTEX_SHADER)
	    vertProg = vertex_program(shProg->Shaders[i]->Programs[0]);
	else if (shProg->Shaders[i]->Type == GL_FRAGMENT_SHADER)
	    fragProg = fragment_program(shProg->Shaders[i]->Programs[0]);
	else
	    _mesa_problem(ctx, "unexpected shader target in slang_link()");
    }

    if (!uniform_declarations_match(shProg, vertProg ? &vertProg->Base : NULL,
                                     fragProg ? &fragProg->Base : NULL))
        return GL_FALSE;

    /*
     * Make copies of the vertex/fragment programs now since we'll be
     * changing src/dst registers after merging the uniforms and varying vars.
     */
    if (vertProg) {
	shProg->VertexProgram
	    = vertex_program(_mesa_clone_program(ctx, &vertProg->Base));
    } else {
	shProg->VertexProgram = NULL;
    }

    if (fragProg) {
	shProg->FragmentProgram
	    = fragment_program(_mesa_clone_program(ctx, &fragProg->Base));
    } else {
	shProg->FragmentProgram = NULL;
    }

    if ((vertProg && !shProg->VertexProgram) ||
        (fragProg && !shProg->FragmentProgram))
        goto allocation_failed;
    if ((shProg->FragmentProgram &&
         !link_varying_vars(ctx, shProg, &shProg->FragmentProgram->Base)) ||
        (shProg->VertexProgram &&
         !link_varying_vars(ctx, shProg, &shProg->VertexProgram->Base)) ||
        (shProg->VertexProgram &&
         !link_uniform_vars(shProg, &shProg->VertexProgram->Base)) ||
        (shProg->FragmentProgram &&
         !link_uniform_vars(shProg, &shProg->FragmentProgram->Base)))
        goto allocation_failed;

    /* The vertex and fragment programs share a common set of uniforms now */
    if (shProg->VertexProgram) {
	_mesa_free_parameter_list(shProg->VertexProgram->Base.Parameters);
	shProg->VertexProgram->Base.Parameters = shProg->Uniforms;
    }
    if (shProg->FragmentProgram) {
	_mesa_free_parameter_list(shProg->FragmentProgram->Base.Parameters);
	shProg->FragmentProgram->Base.Parameters = shProg->Uniforms;
    }

    if (shProg->VertexProgram) {
	_slang_resolve_samplers(shProg, &shProg->VertexProgram->Base);
    }
    if (shProg->FragmentProgram) {
	_slang_resolve_samplers(shProg, &shProg->FragmentProgram->Base);
    }

    if (shProg->VertexProgram) {
	if (!_slang_resolve_attributes(shProg, &shProg->VertexProgram->Base)) {
            goto allocation_failed;
	}
    }

    if (shProg->VertexProgram) {
	_slang_update_inputs_outputs(&shProg->VertexProgram->Base);
	_slang_count_temporaries(&shProg->VertexProgram->Base);
	if (!(shProg->VertexProgram->Base.OutputsWritten & (1 << VERT_RESULT_HPOS))) {
	    /* the vertex program did not compute a vertex position */
	    link_error(shProg,
		       "gl_Position was not written by vertex shader\n");
	    return GL_FALSE;
	}
    }
    if (shProg->FragmentProgram) {
	_slang_update_inputs_outputs(&shProg->FragmentProgram->Base);
	_slang_count_temporaries(&shProg->FragmentProgram->Base);
    }

    /* Check that all the varying vars needed by the fragment shader are
     * actually produced by the vertex shader.
     */
    if (shProg->FragmentProgram) {
	const GLbitfield varyingRead
	    = shProg->FragmentProgram->Base.InputsRead >> FRAG_ATTRIB_VAR0;
	const GLbitfield varyingWritten = shProg->VertexProgram ?
					  shProg->VertexProgram->Base.OutputsWritten >> VERT_RESULT_VAR0 : 0x0;
	if ((varyingRead & varyingWritten) != varyingRead) {
	    link_error(shProg,
		       "Fragment program using varying vars not written by vertex shader\n");
	    return GL_FALSE;
	}
    }


    if (fragProg && shProg->FragmentProgram) {
	/* notify driver that a new fragment program has been compiled/linked */
	ctx->Driver.ProgramStringNotify(ctx, GL_FRAGMENT_PROGRAM_ARB,
					&shProg->FragmentProgram->Base);
#if 0
	printf("************** original fragment program\n");
	_mesa_print_program(&fragProg->Base);
	_mesa_print_program_parameters(ctx, &fragProg->Base);
#endif
#if 0
	printf("************** linked fragment prog\n");
	_mesa_print_program(&shProg->FragmentProgram->Base);
	_mesa_print_program_parameters(ctx, &shProg->FragmentProgram->Base);
#endif
    }

    if (vertProg && shProg->VertexProgram) {
	/* notify driver that a new vertex program has been compiled/linked */
	ctx->Driver.ProgramStringNotify(ctx, GL_VERTEX_PROGRAM_ARB,
					&shProg->VertexProgram->Base);
#if 0
	printf("************** original vertex program\n");
	_mesa_print_program(&vertProg->Base);
	_mesa_print_program_parameters(ctx, &vertProg->Base);
#endif
#if 0
	printf("************** linked vertex prog\n");
	_mesa_print_program(&shProg->VertexProgram->Base);
	_mesa_print_program_parameters(ctx, &shProg->VertexProgram->Base);
#endif
    }

    shProg->LinkStatus = (shProg->VertexProgram || shProg->FragmentProgram);
    return shProg->LinkStatus;
 allocation_failed:
    if (!shProg->InfoLog)
        link_error(shProg, "Out of memory while linking shader program\n");
    return GL_FALSE;
}

/* Keep the installed executable and bindings valid until a complete
 * candidate has linked. Failed relinks only replace status and diagnostics. */
void
_slang_link(GLcontext *ctx, GLhandleARB programObj,
            struct gl_shader_program *shProg)
{
    struct gl_shader_program candidate = *shProg;
    GLboolean success;
    candidate.VertexProgram = NULL;
    candidate.FragmentProgram = NULL;
    candidate.Uniforms = NULL;
    candidate.Varying = NULL;
    candidate.InfoLog = NULL;
    candidate.Attributes = shProg->Attributes
        ? _mesa_clone_parameter_list(shProg->Attributes)
        : _mesa_new_parameter_list();
    if (!candidate.Attributes) {
        link_error(&candidate, "Out of memory copying attribute bindings\n");
        success = GL_FALSE;
    } else {
        success = link_candidate(ctx, programObj, &candidate);
    }
    if (shProg->InfoLog)
        free(shProg->InfoLog);
    shProg->InfoLog = candidate.InfoLog;
    shProg->LinkStatus = success;
    if (success) {
        _mesa_clear_shader_program_data(ctx, shProg);
        if (shProg->Attributes)
            _mesa_free_parameter_list(shProg->Attributes);
        shProg->VertexProgram = candidate.VertexProgram;
        shProg->FragmentProgram = candidate.FragmentProgram;
        shProg->Uniforms = candidate.Uniforms;
        shProg->Varying = candidate.Varying;
        shProg->Attributes = candidate.Attributes;
    } else {
        _mesa_clear_shader_program_data(ctx, &candidate);
        if (candidate.Attributes)
            _mesa_free_parameter_list(candidate.Attributes);
    }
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
