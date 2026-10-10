/* SPDX-License-Identifier: MIT
 * Resolve common linear vertex programs without instruction dispatch.
 * Compile this specialization separately to limit interactions with the
 * large VM's optimizer decisions and hot function placement.
 */
#include "glheader.h"
#include "prog_execute_private.h"
#include "prog_execute.h"

/* Resolved output expressions for linear vertex programs. Uniform
 * pointers belong to this context's decoded adapter, never a shared kernel.
 * size is 0 for undefined, 1 for uniform, 2 for input, or 3..6 for a sum
 * of one to four products. Keep both product and addition operand order. */
struct fast_vertex_transform_value {
    const GLfloat *uniform[4];
    GLubyte size, input, component[4], uniformFirst, balanced, reverseAdds;
};

struct fast_vertex_transform_plan {
    struct fast_vertex_transform_value output[MAX_PROGRAM_OUTPUTS][4];
    GLbitfield complete, copies;
    GLbitfield inputs[MAX_PROGRAM_OUTPUTS];
    GLubyte canonical[MAX_PROGRAM_OUTPUTS][4];
};

#if MESA_FAST_PROGRAM_SIMD
static GLboolean
fast_transform_equal(const struct fast_vertex_transform_value *a,
                     const struct fast_vertex_transform_value *b)
{
    GLuint term;
    if (a->size != b->size) return GL_FALSE;
    if (a->size == 1) return a->uniform[0] == b->uniform[0];
    if (a->input != b->input) return GL_FALSE;
    if (a->size == 2) return a->component[0] == b->component[0];
    if (a->uniformFirst != b->uniformFirst || a->balanced != b->balanced ||
        a->reverseAdds != b->reverseAdds) return GL_FALSE;
    for (term = 0; term < a->size - 2u; ++term)
        if (a->component[term] != b->component[term] ||
            a->uniform[term] != b->uniform[term]) return GL_FALSE;
    return GL_TRUE;
}

static struct fast_vertex_transform_value
fast_transform_source(const struct gl_fast_source *source, GLuint component,
                      const struct fast_vertex_transform_value (*temps)[4],
                      const struct fast_vertex_transform_plan *plan)
{
    struct fast_vertex_transform_value value;
    const GLuint c = source->component[component];
    memset(&value, 0, sizeof(value));
    if (source->binding != FAST_SOURCE_BOUND || source->modifiers ||
        c >= 4 || source->index < 0)
        return value;
    switch (source->file) {
    case PROGRAM_TEMPORARY:
        if (source->index < MAX_PROGRAM_TEMPS) return temps[source->index][c];
        break;
    case PROGRAM_OUTPUT:
        if (source->index < MAX_PROGRAM_OUTPUTS) return plan->output[source->index][c];
        break;
    case PROGRAM_INPUT:
        if (source->index < VERT_ATTRIB_MAX) {
            value.size = 2;
            value.input = source->index;
            value.component[0] = c;
        }
        break;
    case PROGRAM_LOCAL_PARAM:
    case PROGRAM_ENV_PARAM:
    case PROGRAM_STATE_VAR:
    case PROGRAM_CONSTANT:
    case PROGRAM_UNIFORM:
    case PROGRAM_NAMED_PARAM:
        if (source->value) {
            value.size = 1;
            value.uniform[0] = source->value + c;
        }
        break;
    default: break;
    }
    return value;
}

struct fast_vertex_transform_plan *
_mesa_create_vertex_transforms(const struct gl_fast_instruction *instructions,
                               GLuint count)
{
    struct fast_vertex_transform_plan *plan;
    struct fast_vertex_transform_value (*temps)[4];
    const char *disable = getenv("OSMESA_DISABLE_VERTEX_TRANSFORMS");
    GLubyte unique[MAX_PROGRAM_OUTPUTS * 4];
    GLuint pc, c, numUnique = 0;
    GLboolean hasArithmetic = GL_FALSE;
    if (disable && disable[0] && disable[0] != '0') return NULL;
    /* Reject general arithmetic before allocating symbolic register files.
     * Copies may carry partial writes, swizzles and reads of prior outputs.
     * Resolve those in instruction order; do not depend on a frontend's
     * particular matrix-lowering sequence. */
    for (pc = 0; pc < count; ++pc) {
        const struct gl_fast_instruction *inst = instructions + pc;
        if (inst->opcode == OPCODE_END) break;
        if (inst->opcode != OPCODE_MOV && inst->opcode != OPCODE_DP3 &&
            inst->opcode != OPCODE_DP4 && inst->opcode != OPCODE_NOP &&
            inst->opcode != OPCODE_MUL && inst->opcode != OPCODE_MAD)
            return NULL;
        if (inst->condUpdate) return NULL;
        hasArithmetic |= inst->opcode == OPCODE_DP3 || inst->opcode == OPCODE_DP4 ||
                         inst->opcode == OPCODE_MUL || inst->opcode == OPCODE_MAD;
    }
    if (!hasArithmetic) return NULL;
    plan = (struct fast_vertex_transform_plan *) calloc(1, sizeof(*plan));
    temps = (struct fast_vertex_transform_value (*)[4])
        calloc(MAX_PROGRAM_TEMPS, sizeof(*temps));
    if (!plan || !temps) goto reject;
    for (pc = 0; pc < count; ++pc) {
        const struct gl_fast_instruction *inst = instructions + pc;
        struct fast_vertex_transform_value result[4], *destination;
        if (inst->opcode == OPCODE_END) break;
        if (inst->opcode == OPCODE_NOP) continue;
        if (inst->destinationIndex < 0) goto reject;
        if (inst->destinationFile == PROGRAM_TEMPORARY &&
            inst->destinationIndex < MAX_PROGRAM_TEMPS)
            destination = temps[inst->destinationIndex];
        else if (inst->destinationFile == PROGRAM_OUTPUT &&
                 inst->destinationIndex < MAX_PROGRAM_OUTPUTS)
            destination = plan->output[inst->destinationIndex];
        else goto reject;
        if (inst->opcode == OPCODE_MOV) {
            for (c = 0; c < 4; ++c)
                result[c] = fast_transform_source(inst->source, c, temps, plan);
        } else if (inst->opcode == OPCODE_MUL || inst->opcode == OPCODE_MAD) {
            for (c = 0; c < 4; ++c) {
                struct fast_vertex_transform_value a, b, value;
                GLboolean uniformFirst;
                GLuint term;
                memset(&result[c], 0, sizeof(result[c]));
                if (!(inst->writeMask & (1u << c))) continue;
                a = fast_transform_source(inst->source, c, temps, plan);
                b = fast_transform_source(inst->source + 1, c, temps, plan);
                uniformFirst = a.size == 1;
                if (uniformFirst) {
                    struct fast_vertex_transform_value swap = a;
                    a = b; b = swap;
                }
                if (a.size != 2 || b.size != 1) goto reject;
                memset(&value, 0, sizeof(value));
                value.size = 3;
                if (inst->opcode == OPCODE_MAD) {
                    value = fast_transform_source(inst->source + 2, c, temps, plan);
                    if (value.size < 3 || value.size >= 6 ||
                        (value.size > 3 && !value.reverseAdds) ||
                        value.input != a.input || value.uniformFirst != uniformFirst)
                        goto reject;
                    ++value.size;
                    value.reverseAdds = GL_TRUE;
                }
                term = value.size - 3;
                value.input = a.input;
                value.uniformFirst = uniformFirst;
                value.component[term] = a.component[0];
                value.uniform[term] = b.uniform[0];
                result[c] = value;
            }
        } else {
            struct fast_vertex_transform_value dot;
            memset(&dot, 0, sizeof(dot));
            dot.size = inst->opcode == OPCODE_DP3 ? 5 : 6;
            dot.balanced = inst->opcode == OPCODE_DP4;
            for (c = 0; c < dot.size - 2u; ++c) {
                struct fast_vertex_transform_value a =
                    fast_transform_source(inst->source, c, temps, plan);
                struct fast_vertex_transform_value b =
                    fast_transform_source(inst->source + 1, c, temps, plan);
                const GLboolean uniformFirst = a.size == 1;
                if (uniformFirst) {
                    struct fast_vertex_transform_value swap = a;
                    a = b; b = swap;
                }
                /* Each dot must use one input attribute and live uniform
                 * coefficients. Nested or input-dependent coefficients
                 * retain the VM, as do mixed input attributes. */
                if (a.size != 2 || b.size != 1 ||
                    (c && (a.input != dot.input || uniformFirst != dot.uniformFirst)))
                    goto reject;
                dot.input = a.input;
                dot.uniformFirst = uniformFirst;
                dot.component[c] = a.component[0];
                dot.uniform[c] = b.uniform[0];
            }
            for (c = 0; c < 4; ++c) result[c] = dot;
        }
        /* Complete the reads before writing, including a self-swizzled MOV. */
        for (c = 0; c < 4; ++c)
            if (inst->writeMask & (1u << c)) destination[c] = result[c];
    }
    /* Record dependencies once, but decide invariance from this batch's
     * actual array strides. Arithmetic can be invariant within packets yet
     * differ in scalar tails, so retain a separate mask for direct copies. */
    for (pc = 0; pc < MAX_PROGRAM_OUTPUTS; ++pc) {
        GLboolean complete = GL_TRUE, copy = GL_TRUE;
        for (c = 0; c < 4; ++c) {
            const struct fast_vertex_transform_value *v = &plan->output[pc][c];
            GLuint j;
            if (!v->size) complete = GL_FALSE;
            if (v->size >= 2) plan->inputs[pc] |= 1u << v->input;
            if (v->size >= 3) copy = GL_FALSE;
            if (!v->size) continue;
            /* Compare bindings, not current uniform values: coefficients
             * can change independently while this adapter remains live.
             * Arithmetic order is part of the expression's identity. */
            for (j = 0; j < numUnique; ++j) {
                const GLuint first = unique[j];
                if (fast_transform_equal(v, &plan->output[first / 4][first % 4]))
                    break;
            }
            if (j == numUnique) unique[numUnique++] = (GLubyte) (pc * 4 + c);
            plan->canonical[pc][c] = unique[j];
        }
        if (complete) plan->complete |= 1u << pc;
        if (complete && copy) plan->copies |= 1u << pc;
    }
    free(temps);
    return plan;
reject:
    free(temps);
    free(plan);
    return NULL;
}

GLbitfield
_mesa_vertex_transform_constant_outputs(
    const struct fast_vertex_transform_plan *plan, GLuint count,
    GLbitfield varyingInputs)
{
    GLbitfield candidates = plan->complete, outputs = 0;
    GLuint attr;
    /* Only copies are proven safe across both executors. In particular,
     * DP4 uses a balanced sum in SSE2 packets and a left-associated sum in
     * scalar tails. Broadcasting a packet result to those tails is wrong,
     * even when every input attribute has zero stride. */
    if (count < FAST_BATCH_WIDTH || count % FAST_BATCH_WIDTH)
        candidates &= plan->copies;
    for (attr = 0; attr < MAX_PROGRAM_OUTPUTS; ++attr)
        if ((candidates & (1u << attr)) && !(plan->inputs[attr] & varyingInputs))
            outputs |= 1u << attr;
    /* Clipping and perspective division require writable position arrays. */
    return outputs & ~(1u << VERT_RESULT_HPOS);
}

GLuint
_mesa_vertex_transform_batch(
    const struct fast_vertex_transform_plan *plan, GLuint count,
    GLuint numInputs, const GLuint *inputAttributes, const GLuint *inputSizes,
    const GLuint *inputStrides, const GLubyte *const *inputData,
    GLuint numOutputs, const GLuint *outputAttributes,
    GLubyte *const *outputData, const GLuint *outputStrides)
{
    __m128 inputs[VERT_ATTRIB_MAX][4], values[MAX_PROGRAM_OUTPUTS * 4];
    const struct fast_vertex_transform_value *expressions[MAX_PROGRAM_OUTPUTS * 4];
    GLubyte slots[MAX_PROGRAM_OUTPUTS * 4], exports[MAX_PROGRAM_OUTPUTS][4];
    GLboolean present[VERT_ATTRIB_MAX] = {0};
    const GLuint batchCount = count - count % FAST_BATCH_WIDTH;
    GLuint i, c, base, numExpressions = 0;
    if (!batchCount || numOutputs > MAX_PROGRAM_OUTPUTS ||
        (numInputs && (!inputAttributes || !inputSizes || !inputStrides || !inputData)) ||
        (numOutputs && (!outputAttributes || !outputData || !outputStrides)))
        return 0;
    for (i = 0; i < numInputs; ++i) {
        if (inputAttributes[i] >= VERT_ATTRIB_MAX || !inputData[i]) return 0;
        present[inputAttributes[i]] = GL_TRUE;
    }
    /* A requested output must be completely defined. In particular, a
     * partial point-size/fog output must retain the original executor if
     * its remaining components were never written. Reject before stores. */
    memset(slots, 0xff, sizeof(slots));
    for (i = 0; i < numOutputs; ++i) {
        if (outputAttributes[i] >= MAX_PROGRAM_OUTPUTS || !outputData[i]) return 0;
        for (c = 0; c < 4; ++c) {
            const struct fast_vertex_transform_value *v =
                &plan->output[outputAttributes[i]][c];
            const GLuint first = plan->canonical[outputAttributes[i]][c];
            if (!v->size || (v->size >= 2 && !present[v->input])) return 0;
            /* Resolve only requested exports and evaluate each expression
             * once per packet, even when its first defining output is not
             * requested. Keep the caller's store order independent of this
             * compact list so overlapping output arrays retain semantics. */
            if (slots[first] == 0xff) {
                slots[first] = (GLubyte) numExpressions;
                expressions[numExpressions++] = v;
            }
            exports[i][c] = slots[first];
        }
    }
    for (base = 0; base < batchCount; base += FAST_BATCH_WIDTH) {
        /* Snapshot the whole input packet and compute every output before
         * storing. This preserves the VM's behavior for overlapping input
         * and output arrays, including overlap across packet boundaries.
         * Uniforms are read anew for each packet and never cached in a plan. */
        for (i = 0; i < numInputs; ++i) {
            const GLuint attr = inputAttributes[i], stride = inputStrides[i];
            const GLubyte *data = inputData[i] + (size_t) base * stride;
            for (c = 0; c < 4; ++c) {
                if (c < inputSizes[i])
                    inputs[attr][c] = _mm_set_ps(
                        *(const GLfloat *)(data + 3 * (size_t) stride + c * sizeof(GLfloat)),
                        *(const GLfloat *)(data + 2 * (size_t) stride + c * sizeof(GLfloat)),
                        *(const GLfloat *)(data + stride + c * sizeof(GLfloat)),
                        *(const GLfloat *)(data + c * sizeof(GLfloat)));
                else inputs[attr][c] = _mm_set1_ps(c == 3 ? 1.0f : 0.0f);
            }
        }
        for (i = 0; i < numExpressions; ++i) {
            const struct fast_vertex_transform_value *v = expressions[i];
            __m128 p[4];
            GLuint term;
            if (v->size == 1) {
                values[i] = _mm_set1_ps(*v->uniform[0]);
                continue;
            }
            if (v->size == 2) {
                values[i] = inputs[v->input][v->component[0]];
                continue;
            }
            for (term = 0; term < v->size - 2u; ++term) {
                const __m128 a = inputs[v->input][v->component[term]];
                const __m128 b = _mm_set1_ps(*v->uniform[term]);
                p[term] = v->uniformFirst ? _mm_mul_ps(b, a) : _mm_mul_ps(a, b);
            }
            /* Match the decoded SSE2 DP4's balanced sum exactly. The
             * component compiler's left-associated sum is a different
             * contract. Scalar tails still use their existing executor. */
            if (v->balanced)
                values[i] = _mm_add_ps(_mm_add_ps(p[0], p[1]),
                                       _mm_add_ps(p[2], p[3]));
            else {
                __m128 sum = p[0];
                for (term = 1; term < v->size - 2u; ++term)
                    sum = v->reverseAdds ? _mm_add_ps(p[term], sum) :
                                           _mm_add_ps(sum, p[term]);
                values[i] = sum;
            }
        }
        for (i = 0; i < numOutputs; ++i) {
            __m128 x = values[exports[i][0]], y = values[exports[i][1]];
            __m128 z = values[exports[i][2]], w = values[exports[i][3]];
            const GLuint stride = outputStrides[i];
            GLubyte *data = outputData[i] + (size_t) base * stride;
            _MM_TRANSPOSE4_PS(x, y, z, w);
            _mm_storeu_ps((GLfloat *) data, x);
            _mm_storeu_ps((GLfloat *) (data + stride), y);
            _mm_storeu_ps((GLfloat *) (data + 2 * (size_t) stride), z);
            _mm_storeu_ps((GLfloat *) (data + 3 * (size_t) stride), w);
        }
    }
    return batchCount;
}

#endif /* MESA_FAST_PROGRAM_SIMD */
