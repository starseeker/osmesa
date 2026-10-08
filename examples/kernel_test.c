/* SPDX-License-Identifier: MIT
 * Direct compiler tests also exercise the portable, non-SIMD executor.
 * No GL context or host instruction set is required for these checks.
 */
#include "glheader.h"
#include "shader/prog_kernel.h"
#include "shader/prog_instruction.h"
#include "shader/prog_parameter.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; \
} } while (0)

static void
instruction(struct prog_instruction *i, gl_inst_opcode op,
            GLuint file, GLuint index, GLuint mask)
{
    GLuint s;
    memset(i, 0, sizeof(*i));
    i->Opcode = op;
    i->DstReg.File = file;
    i->DstReg.Index = index;
    i->DstReg.WriteMask = mask;
    i->DstReg.CondMask = COND_TR;
    for (s = 0; s < 3; ++s) {
        i->SrcReg[s].File = PROGRAM_INPUT;
        i->SrcReg[s].Swizzle = SWIZZLE_NOOP;
    }
}

int main(void)
{
    struct gl_program p;
    struct prog_instruction inst[5];
    struct mesa_kernel *k;
    GLfloat (*values)[4];
    GLuint i, lane;
    memset(&p, 0, sizeof(p));
    p.Target = GL_VERTEX_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 5;
    /* Copy input, overwrite xy with yx simultaneously, and add a uniform.
     * The dead multiply must not survive, nor the temporary-register MOV. */
    instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    instruction(inst + 1, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_XY);
    inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[1].SrcReg[0].Swizzle = MAKE_SWIZZLE4(1, 0, 2, 3);
    instruction(inst + 2, OPCODE_MUL, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    instruction(inst + 3, OPCODE_ADD, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
    inst[3].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[3].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 4, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    k = _mesa_kernel_create(&p);
    CHECK(k && k->count == 12 && k->uniform_count == 4);
    values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
    CHECK(values);
    for (i = 0; i < 4; ++i) p.LocalParams[0][i] = (GLfloat) i;
    _mesa_kernel_prepare(k, &p, NULL, values);
    for (i = 0; i < k->count; ++i)
        if (k->nodes[i].op == MESA_K_INPUT)
            for (lane = 0; lane < 4; ++lane)
                values[i][lane] = 10.0f * k->nodes[i].component + lane;
    _mesa_kernel_run(k, values);
    for (lane = 0; lane < 4; ++lane) {
        CHECK(values[k->output[0][0]][lane] == 10.0f + lane);
        CHECK(values[k->output[0][1]][lane] == 1.0f + lane);
        CHECK(values[k->output[0][2]][lane] == 22.0f + lane);
        CHECK(values[k->output[0][3]][lane] == 33.0f + lane);
    }
    /* Compilation must not capture mutable uniform values. */
    p.LocalParams[0][0] = 100;
    _mesa_kernel_prepare(k, &p, NULL, values);
    _mesa_kernel_run(k, values);
    CHECK(values[k->output[0][0]][2] == 112.0f);
    free(values);
    _mesa_kernel_destroy(k);

    /* Uniform-only work is evaluated by the prelude, including floor of
     * large values which must not use a range-limited integer shortcut. */
    instruction(inst, OPCODE_FLR, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
    inst[0].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    p.NumInstructions = 2;
    p.LocalParams[0][0] = -1.25f;
    p.LocalParams[0][1] = 1.0e20f;
    k = _mesa_kernel_create(&p);
    CHECK(k && k->uniform_count == k->count);
    values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
    CHECK(values);
    _mesa_kernel_prepare(k, &p, NULL, values);
    CHECK(values[k->output[0][0]][0] == -2.0f);
    CHECK(values[k->output[0][1]][0] == 1.0e20f);
    free(values);
    _mesa_kernel_destroy(k);

    inst[0].SrcReg[0].RelAddr = 1;
    CHECK(!_mesa_kernel_create(&p));
    inst[0].SrcReg[0].RelAddr = 0;
    inst[0].Opcode = OPCODE_TEX;
    CHECK(!_mesa_kernel_create(&p));
    inst[0].Opcode = OPCODE_BGNLOOP;
    inst[0].DstReg.WriteMask = 0;
    CHECK(!_mesa_kernel_create(&p));
    /* Distinct signed zeros must survive constant interning. */
    {
        struct gl_program_parameter_list params;
        GLfloat constants[1][4] = {{0.0f, -0.0f, 2.0f, 3.0f}};
        memset(&params, 0, sizeof(params));
        params.NumParameters = 1;
        params.ParameterValues = constants;
        p.Parameters = &params;
        instruction(inst, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        inst[0].SrcReg[0].File = PROGRAM_CONSTANT;
        k = _mesa_kernel_create(&p);
        CHECK(k && k->count == 4);
        CHECK(k->output[0][0] != k->output[0][1]);
        _mesa_kernel_destroy(k);
    }
    puts("Kernel compiler and portable execution passed");
    return 0;
}
