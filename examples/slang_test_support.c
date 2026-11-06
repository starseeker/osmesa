/* Test-build-only access to emission modes and a nested-subroutine IR. */
#include "main/context.h"
#include "shader/program.h"
#include "shader/prog_parameter.h"
#include "shader/slang/slang_emit.h"
#include "shader/slang/slang_mem.h"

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
