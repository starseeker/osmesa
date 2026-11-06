/* Test-build-only access to emission modes and a nested-subroutine IR. */
#include "main/context.h"
#include "shader/program.h"
#include "shader/prog_parameter.h"
#include "shader/slang/slang_emit.h"
#include "shader/slang/slang_mem.h"
#include "shader/slang/slang_alloc.h"

PUBLIC void _mesa_test_slang_phase_fail_after(GLint, GLint);

PUBLIC GLboolean
_mesa_test_slang_pool_recovery(void)
{
    GET_CURRENT_CONTEXT(ctx);
    void *saved = ctx->Shader.MemPool;
    slang_mempool *pool = _slang_new_mempool(64);
    GLboolean ok = GL_FALSE;
    unsigned char *old;
    GLint i;
    if (!pool) return GL_FALSE;
    ctx->Shader.MemPool = pool;
    old = (unsigned char *) _slang_alloc(8);
    if (!old) goto done;
    memset(old, 0x5a, 8);
    for (i = 0; i < 2; i++) {
        _mesa_test_slang_phase_fail_after(SLANG_ALLOC_POOL, i);
        if (_slang_alloc(129) != NULL) goto done;
        if (old[0] != 0x5a || old[7] != 0x5a) goto done;
    }
    _mesa_test_slang_phase_fail_after(0, -1);
    if (!_slang_alloc(129) || _slang_alloc(UINT_MAX) != NULL ||
        _slang_new_mempool(UINT_MAX) != NULL) goto done;
    ok = old[0] == 0x5a && old[7] == 0x5a;
 done:
    _mesa_test_slang_phase_fail_after(0, -1);
    ctx->Shader.MemPool = saved;
    _slang_delete_mempool(pool);
    return ok;
}

PUBLIC GLboolean
_mesa_test_slang_parameter_recovery(void)
{
    const GLfloat values[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    struct gl_program_parameter_list *list = _mesa_new_parameter_list();
    struct gl_program_parameter *parameters;
    GLfloat (*storage)[4];
    GLint i;
    GLboolean ok = GL_FALSE;
    if (!list) return GL_FALSE;
    if (_mesa_add_parameter(list, PROGRAM_UNIFORM, "old", 16,
                            GL_FLOAT_VEC4, NULL, NULL) != 0) goto done;
    parameters = list->Parameters;
    storage = list->ParameterValues;
    for (i = 0; i < 4; i++) {
        _mesa_test_slang_phase_fail_after(SLANG_ALLOC_LINK, i);
        if (_mesa_add_parameter(list, PROGRAM_UNIFORM, "new", 8,
                               GL_FLOAT_VEC4, values, NULL) != -1) goto done;
        if (list->NumParameters != 4 || list->Size != 16 ||
            list->Parameters != parameters || list->ParameterValues != storage ||
            strcmp(list->Parameters[0].Name, "old")) goto done;
        /* This list has spare capacity, so only the name allocations apply. */
        if (i == 1) break;
    }
    /* Force growth and fail each of the two arrays and two owned names. */
    list->Size = list->NumParameters;
    for (i = 0; i < 4; i++) {
        _mesa_test_slang_phase_fail_after(SLANG_ALLOC_LINK, i);
        if (_mesa_add_parameter(list, PROGRAM_UNIFORM, "new", 8,
                               GL_FLOAT_VEC4, values, NULL) != -1) goto done;
        if (list->NumParameters != 4 || list->Size != 4 ||
            list->Parameters != parameters || list->ParameterValues != storage ||
            strcmp(list->Parameters[0].Name, "old")) goto done;
    }
    _mesa_test_slang_phase_fail_after(0, -1);
    if (_mesa_add_parameter(list, PROGRAM_UNIFORM, "new", 8,
                           GL_FLOAT_VEC4, values, NULL) != 4) goto done;
    ok = list->ParameterValues[4][0] == 1 &&
         list->ParameterValues[5][3] == 8;
 done:
    _mesa_test_slang_phase_fail_after(0, -1);
    _mesa_free_parameter_list(list);
    return ok;
}

PUBLIC void
_mesa_test_slang_mode(GLint mode)
{
    GET_CURRENT_CONTEXT(ctx);
    ctx->Shader.EmitHighLevelInstructions = mode != 2;
    ctx->Shader.EmitCondCodes = mode != 1;
}

PUBLIC GLboolean
_mesa_test_slang_subroutines(void)
{
    GET_CURRENT_CONTEXT(ctx);
    slang_mempool *savedPool = (slang_mempool *) ctx->Shader.MemPool;
    slang_mempool *pool = _slang_new_mempool(65536);
    slang_var_table *vt = NULL;
    struct gl_program *program = NULL;
    slang_ir_node outer, inner, sequence, outerReturn, innerReturn;
    slang_info_log log;
    GLboolean success = GL_FALSE, pushed = GL_FALSE;
    if (!pool) return GL_FALSE;
    memset(&outer, 0, sizeof(outer));
    memset(&inner, 0, sizeof(inner));
    memset(&sequence, 0, sizeof(sequence));
    memset(&outerReturn, 0, sizeof(outerReturn));
    memset(&innerReturn, 0, sizeof(innerReturn));
    ctx->Shader.MemPool = pool;
    slang_info_log_construct(&log);
    vt = _slang_new_var_table(32);
    if (!vt || !(pushed = _slang_push_var_table(vt))) goto done;
    program = ctx->Driver.NewProgram(ctx, GL_FRAGMENT_PROGRAM_ARB, 0);
    if (!program) goto done;
    program->Parameters = _mesa_new_parameter_list();
    if (!program->Parameters) goto done;
    outer.Opcode = inner.Opcode = IR_CALL;
    outerReturn.Opcode = innerReturn.Opcode = IR_RETURN;
    sequence.Opcode = IR_SEQ;
    outer.Label = outerReturn.Label = _slang_label_new("outer");
    inner.Label = innerReturn.Label = _slang_label_new("inner");
    if (!outer.Label || !inner.Label) goto done;
    outer.Children[0] = &sequence;
    sequence.Children[0] = &inner;
    sequence.Children[1] = &outerReturn;
    inner.Children[0] = &innerReturn;
    success = _slang_emit_code(&outer, vt, program, GL_TRUE, &log);
 done:
    if (program) ctx->Driver.DeleteProgram(ctx, program);
    if (pushed) _slang_pop_var_table(vt);
    if (vt) _slang_delete_var_table(vt);
    slang_info_log_destruct(&log);
    ctx->Shader.MemPool = savedPool;
    _slang_delete_mempool(pool);
    return success;
}
