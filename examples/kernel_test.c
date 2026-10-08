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
    /* Differential arithmetic coverage, including values outside the
     * range of SSE float-to-int conversions and unordered comparisons. */
    {
        static const gl_inst_opcode ops[] = {
            OPCODE_ADD, OPCODE_SUB, OPCODE_MUL, OPCODE_MAD,
            OPCODE_MIN, OPCODE_MAX, OPCODE_ABS, OPCODE_FLR, OPCODE_FRC,
            OPCODE_RCP, OPCODE_RSQ, OPCODE_DP3, OPCODE_DP4, OPCODE_XPD,
            OPCODE_SEQ, OPCODE_SNE, OPCODE_SLT, OPCODE_SLE,
            OPCODE_SGT, OPCODE_SGE
        };
        GLfloat sample[9] = {
            -1.25f, 0.0f, -0.0f, 1.0e20f, -1.0e20f, 0.25f
        };
        const GLuint exceptional[3] = {
            0x7f800000u, 0xff800000u, 0x7fc00000u
        };
        GLuint op, c;
        /* Supply infinities and a quiet NaN without depending on the
         * platform C library's NAN/INFINITY macro availability. */
        memcpy(sample + 6, exceptional, sizeof(exceptional));
        p.Parameters = NULL;
        for (op = 0; op < sizeof(ops) / sizeof(ops[0]); ++op) {
            GLfloat expected[4][4];
            instruction(inst, ops[op], PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
            inst[0].SrcReg[1].Index = 1;
            inst[0].SrcReg[2].Index = 2;
            k = _mesa_kernel_create(&p);
            CHECK(k);
            values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
            CHECK(values);
            _mesa_kernel_prepare(k, &p, NULL, values);
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT)
                    for (lane = 0; lane < 4; ++lane)
                        values[i][lane] = sample[(lane +
                            k->nodes[i].index + k->nodes[i].component) % 9];
            _mesa_kernel_run(k, values);
            for (c = 0; c < 4; ++c)
                memcpy(expected[c], values[k->output[0][c]],
                       sizeof(expected[c]));
            /* Native kernels store outputs and spills, not every SSA
             * intermediate. Clear old results to catch missing stores. */
            for (i = k->uniform_count + k->input_count; i < k->count; ++i)
                memset(values[k->schedule[i]], 0, sizeof(*values));
            _mesa_kernel_execute(k, values);
            for (c = 0; c < 4; ++c)
                for (lane = 0; lane < 4; ++lane) {
                    GLfloat actual = values[k->output[0][c]][lane];
                    GLfloat want = expected[c][lane];
                    CHECK((actual != actual && want != want) ||
                          memcmp(&actual, &want, sizeof(actual)) == 0);
                }
            free(values);
            _mesa_kernel_destroy(k);
        }
    }
    /* Divergent lanes must merge values using the saved IF predicate,
     * even when the then body changes the condition register. */
    {
        struct prog_instruction branch[7];
        GLuint c;
        p.Instructions = branch;
        p.NumInstructions = 7;
        instruction(branch, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
        branch[0].CondUpdate = 1;
        instruction(branch + 1, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
        branch[1].SrcReg[0].File = PROGRAM_UNDEFINED;
        branch[1].DstReg.CondMask = COND_GT;
        branch[1].DstReg.CondSwizzle = SWIZZLE_XXXX;
        branch[1].BranchTarget = 4;
        instruction(branch + 2, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        branch[2].SrcReg[0].Index = 1;
        branch[2].CondUpdate = 1;
        instruction(branch + 3, OPCODE_ELSE, PROGRAM_UNDEFINED, 0, 0);
        branch[3].BranchTarget = 6;
        instruction(branch + 4, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        branch[4].SrcReg[0].Index = 2;
        instruction(branch + 5, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
        instruction(branch + 6, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        k = _mesa_kernel_create(&p);
        CHECK(k);
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = k->nodes[i].index ?
                        (GLfloat) (10 * k->nodes[i].index + lane) :
                        (GLfloat) lane - 1.0f;
        _mesa_kernel_execute(k, values);
        for (c = 0; c < 4; ++c)
            for (lane = 0; lane < 4; ++lane)
                CHECK(values[k->output[0][c]][lane] ==
                      (GLfloat) (lane > 1 ? 10 + lane : 20 + lane));
        free(values);
        _mesa_kernel_destroy(k);
        branch[3].BranchTarget = 5;
        CHECK(!_mesa_kernel_create(&p));
    }
    /* Keep twenty independent varying values live before summing them.
     * This exceeds the native allocator's ten resident registers. */
    {
        struct prog_instruction pressure[41];
        p.Instructions = pressure;
        p.NumInstructions = 41;
        for (i = 0; i < 20; ++i) {
            instruction(pressure + i, OPCODE_ADD, PROGRAM_TEMPORARY,
                        i, WRITEMASK_X);
            pressure[i].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
            pressure[i].SrcReg[1].Index = i;
            p.LocalParams[i][0] = (GLfloat) i;
        }
        instruction(pressure + 20, OPCODE_MOV, PROGRAM_OUTPUT, 0,
                    WRITEMASK_X);
        pressure[20].SrcReg[0].File = PROGRAM_TEMPORARY;
        for (i = 1; i < 20; ++i) {
            instruction(pressure + 20 + i, OPCODE_ADD, PROGRAM_OUTPUT, 0,
                        WRITEMASK_X);
            pressure[20 + i].SrcReg[0].File = PROGRAM_OUTPUT;
            pressure[20 + i].SrcReg[1].File = PROGRAM_TEMPORARY;
            pressure[20 + i].SrcReg[1].Index = i;
        }
        instruction(pressure + 40, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        k = _mesa_kernel_create(&p);
        CHECK(k);
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = (GLfloat) lane;
        _mesa_kernel_execute(k, values);
        for (lane = 0; lane < 4; ++lane)
            CHECK(values[k->output[0][0]][lane] == 190.0f + 20.0f * lane);
        printf("Register pressure check passed (%s backend)\n",
               k->native ? "native" : (k->simd ? "SSE2" : "portable"));
        free(values);
        _mesa_kernel_destroy(k);
    }
    /* Inline a function with a lane-dependent early return. Lanes that
     * returned in the IF must not execute the later assignment. */
    {
        struct prog_instruction sub[12];
        GLuint c;
        p.Instructions = sub;
        p.NumInstructions = 12;
        instruction(sub, OPCODE_CAL, PROGRAM_UNDEFINED, 0, 0);
        sub[0].BranchTarget = 3;
        instruction(sub + 1, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        sub[1].SrcReg[0].File = PROGRAM_TEMPORARY;
        sub[1].SrcReg[0].Index = 1;
        instruction(sub + 2, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 3, OPCODE_BGNSUB, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 4, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
        sub[4].CondUpdate = 1;
        instruction(sub + 5, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
        sub[5].SrcReg[0].File = PROGRAM_UNDEFINED;
        sub[5].DstReg.CondMask = COND_GT;
        sub[5].DstReg.CondSwizzle = SWIZZLE_XXXX;
        sub[5].BranchTarget = 8;
        instruction(sub + 6, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
        sub[6].SrcReg[0].Index = 1;
        instruction(sub + 7, OPCODE_RET, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 8, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 9, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
        sub[9].SrcReg[0].Index = 2;
        instruction(sub + 10, OPCODE_RET, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 11, OPCODE_ENDSUB, PROGRAM_UNDEFINED, 0, 0);
        k = _mesa_kernel_create(&p);
        CHECK(k);
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = k->nodes[i].index ?
                        (GLfloat) (10 * k->nodes[i].index + lane) :
                        (GLfloat) lane - 1.0f;
        _mesa_kernel_execute(k, values);
        for (c = 0; c < 4; ++c)
            for (lane = 0; lane < 4; ++lane)
                CHECK(values[k->output[0][c]][lane] ==
                      (GLfloat) (lane > 1 ? 10 + lane : 20 + lane));
        free(values);
        _mesa_kernel_destroy(k);
        instruction(sub + 9, OPCODE_CAL, PROGRAM_UNDEFINED, 0, 0);
        sub[9].BranchTarget = 3;
        CHECK(!_mesa_kernel_create(&p));
    }
    puts("Kernel compiler, portable and SIMD execution passed");
    return 0;
}
