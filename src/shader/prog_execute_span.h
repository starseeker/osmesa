/* SPDX-License-Identifier: MIT
 * Shared direct interpolation for a single packet and a bounded packet
 * block. Compile separate adapters so the ordinary path has no queue or
 * large-batch branches. Included as needed; intentionally no include guard.
 */

#ifndef SPAN_EXECUTE_NATIVE
#define SPAN_EXECUTE_NATIVE 0
#endif
#ifndef SPAN_EXECUTE_STORAGE
#define SPAN_EXECUTE_STORAGE
#endif

#if SPAN_EXECUTE_BLOCKS
#define SPAN_SCRATCH scratch
#else
#define SPAN_SCRATCH program->kernelValues
#endif

SPAN_EXECUTE_STORAGE GLboolean
SPAN_EXECUTE_FUNCTION(const struct gl_program_fast *program,
    const struct gl_fragment_span_inputs *span, const GLubyte *mask,
    GLuint count, GLfloat (*colors)[4])
{
    const struct mesa_kernel *k = program ? program->kernel : NULL;
    const struct fast_kernel_inputs *inputBindings;
    struct mesa_kernel_span_interpolant inputs[FRAG_ATTRIB_MAX * 4];
    GLuint binding[FRAG_ATTRIB_MAX][4];
    GLuint inputCount = 0, group, c, base, lane;
    GLuint facing = MESA_KERNEL_NONE;
    GLfloat q, dq, reciprocal[4] = {0.0f};
    GLboolean fixedQ, firstPacket;
#if SPAN_EXECUTE_NATIVE
    struct mesa_kernel_span_packet nativePacket;
    __m128i nonfinite = _mm_setzero_si128();
#endif
#if SPAN_EXECUTE_BLOCKS
    GLuint queued = 0, masks[MESA_KERNEL_BATCH_PACKETS], columns[MESA_KERNEL_BATCH_PACKETS];
    const GLuint capacity = program ? program->kernelBlockPackets : 0;
    if (capacity < 2 || count <= 4 || !program->machine->FetchTextureSpan)
        return GL_FALSE;
#endif
    if (!k || !program->kernelFragmentBatch || k->quad || k->output_count != 1 ||
        k->output_attributes[0] != FRAG_RESULT_COLR ||
        (k->inputs & ~span->available))
        return GL_FALSE;
    for (c = 0; c < 4; ++c)
        if (k->output[FRAG_RESULT_COLR][c] == MESA_KERNEL_NONE)
            return GL_FALSE;

    inputBindings = fast_kernel_input_bindings(program);
    q = span->start[FRAG_ATTRIB_WPOS][3];
    dq = span->stepX[FRAG_ATTRIB_WPOS][3];
    fixedQ = q != 0.0f && fast_span_fixed(q, dq);
    if (fixedQ) {
        const GLfloat inverse = 1.0f / q;
        fixedQ = !IS_INF_OR_NAN(inverse);
        for (lane = 0; lane < 4; ++lane) reciprocal[lane] = inverse;
    }
    /* Every fixed leaf requires fixedQ. Otherwise no invariant can be
     * removed, so omit the first-packet descriptor compaction entirely. */
#if SPAN_EXECUTE_NATIVE
    if (fixedQ)
        return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
#endif
    firstPacket = fixedQ;
    if (program->kernelSpanPlan) {
        const struct fast_span_plan *plan = program->kernelSpanPlan;
        inputCount = plan->count;
        facing = plan->facing;
        for (group = 0; group < inputCount; ++group) {
            const struct fast_span_binding *leaf = plan->inputs + group;
            struct mesa_kernel_span_interpolant *dst = inputs + group;
            dst->current = span->start[leaf->attribute][leaf->component];
            dst->step = span->stepX[leaf->attribute][leaf->component];
            dst->dy = span->stepY[leaf->attribute][leaf->component];
            dst->fixed = fixedQ && fast_span_fixed(dst->current, dst->step);
            /* Copy the fixed-size mapping inline. A fortified memcpy here
             * can require a checked call for every dynamically indexed leaf. */
            dst->value[0] = leaf->value[0];
            dst->value[1] = leaf->value[1];
            dst->value[2] = leaf->value[2];
#if SPAN_EXECUTE_NATIVE
            nativePacket.inputs[leaf->attribute][leaf->component] = dst;
            nonfinite = _mm_or_si128(nonfinite,
                fast_span_nonfinite(dst->current, dst->step, dst->dy));
#endif
        }
    } else {
        /* Validate and bind every leaf before writing colors. The small plan
         * is bounded by the attribute/component count, not framebuffer width.
         * One numerator can feed its value and both analytic derivatives. */
        memset(binding, 0xff, sizeof(binding));
        for (group = 0; group < inputBindings->groupCount; ++group) {
            const struct mesa_kernel_input *input = inputBindings->groups + group;
            const GLuint attr = input->attribute;
            const GLuint kind = input->op - MESA_K_INPUT;
            if (attr >= FRAG_ATTRIB_MAX || kind > 2) return GL_FALSE;
            for (c = 0; c < 4; ++c) {
                GLuint slot;
                if (input->value[c] == MESA_KERNEL_NONE) continue;
                if (attr == FRAG_ATTRIB_FOGC && c == 1 && !kind) {
                    facing = input->value[c];
                    continue;
                }
                if (attr < FRAG_ATTRIB_TEX0) return GL_FALSE;
                slot = binding[attr][c];
                if (slot == MESA_KERNEL_NONE) {
                    slot = inputCount++;
                    binding[attr][c] = slot;
                    inputs[slot].current = span->start[attr][c];
                    inputs[slot].step = span->stepX[attr][c];
                    inputs[slot].dy = span->stepY[attr][c];
                    inputs[slot].fixed = fixedQ &&
                        fast_span_fixed(inputs[slot].current, inputs[slot].step);
                    memset(inputs[slot].value, 0xff, sizeof(inputs[slot].value));
#if SPAN_EXECUTE_NATIVE
                    nativePacket.inputs[attr][c] = inputs + slot;
                    nonfinite = _mm_or_si128(nonfinite,
                        fast_span_nonfinite(inputs[slot].current,
                                            inputs[slot].step, inputs[slot].dy));
#endif
                }
                inputs[slot].value[kind] = input->value[c];
            }
        }
    }
#if SPAN_EXECUTE_NATIVE
    if (!inputCount)
        return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
    nativePacket.dq = dq;
    nativePacket.dqy = span->stepY[FRAG_ATTRIB_WPOS][3];
    /* Compilers may commute C operands, changing the winning NaN payload
     * even between a complete packet and its C tail. Keep uncommon nonfinite
     * planes on the original C adapter, including its repeated additions. */
    nonfinite = _mm_or_si128(nonfinite, fast_span_nonfinite(q, dq, nativePacket.dqy));
    if (_mm_movemask_ps(_mm_castsi128_ps(nonfinite)))
        return fast_execute_interpolated_fragment_span(program, span, mask, count, colors);
#endif
    if (facing != MESA_KERNEL_NONE) {
        for (lane = 0; lane < 4; ++lane)
            program->kernelValues[facing][lane] = span->facing;
#if SPAN_EXECUTE_BLOCKS
        {
            GLuint packet;
            for (packet = 0; packet < capacity; ++packet)
                memcpy(program->kernelBlockValues[packet * k->count + facing],
                       program->kernelValues[facing], sizeof(program->kernelValues[0]));
        }
#endif
    }
    for (base = 0; base < count; base += 4) {
        const GLuint lanes = MIN2(4, count - base);
        GLuint bits = 0, input;
        GLfloat w[4];
#if SPAN_EXECUTE_BLOCKS
        GLfloat (*scratch)[4] = program->kernelBlockValues + queued * k->count;
#endif
#if MESA_FAST_PROGRAM_SIMD
        __m128 inverseQ = _mm_setzero_ps();
#endif
        for (lane = 0; lane < lanes; ++lane)
            if (mask[base + lane]) bits |= 1u << lane;
        if (!bits) {
            /* Rejected fragments still advance the exact interpolation
             * sequence, but require no divides or shader invocations. */
            if (!fixedQ)
                for (lane = 0; lane < lanes; ++lane) q += dq;
            for (input = 0; input < inputCount; ++input)
                if (!inputs[input].fixed)
                    for (lane = 0; lane < lanes; ++lane)
                        inputs[input].current += inputs[input].step;
            continue;
        }
        if (inputCount) {
            if (!fixedQ) fast_span_four(&q, dq, lanes, w);
#if MESA_FAST_PROGRAM_SIMD
            if (k->simd)
                inverseQ = fixedQ ? _mm_set1_ps(reciprocal[0]) :
                    _mm_div_ps(_mm_set1_ps(1.0f), _mm_loadu_ps(w));
            else
#endif
            if (!fixedQ)
                for (lane = 0; lane < 4; ++lane) reciprocal[lane] = 1.0f / w[lane];
        }
#if SPAN_EXECUTE_NATIVE
        if (lanes == 4 || program->kernelNativeSpanTail) {
            _mm_storeu_ps(nativePacket.inverseQ, inverseQ);
            if (bits == 15)
                k->native_span(program->kernelValues, &nativePacket, colors + base);
            else {
                GLfloat result[4][4];
                if (lanes == 4)
                    k->native_span(program->kernelValues, &nativePacket, result);
                else {
                    nativePacket.lanes = lanes;
                    k->native_span_tail(program->kernelValues, &nativePacket, result);
                }
                for (lane = 0; lane < 4; ++lane)
                    if (bits & (1u << lane)) COPY_4V(colors[base + lane], result[lane]);
            }
            continue;
        }
#endif
        for (input = 0; input < inputCount; ++input) {
            struct mesa_kernel_span_interpolant *src = inputs + input;
            GLfloat raw[4];
            fast_span_four(&src->current, src->step, lanes, raw);
#if MESA_FAST_PROGRAM_SIMD
            if (k->simd) {
                const __m128 value = _mm_mul_ps(_mm_loadu_ps(raw), inverseQ);
                if (src->value[0] != MESA_KERNEL_NONE)
                    _mm_storeu_ps(SPAN_SCRATCH[src->value[0]], value);
                if (src->value[1] != MESA_KERNEL_NONE)
                    _mm_storeu_ps(SPAN_SCRATCH[src->value[1]],
                        _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(src->step),
                            _mm_mul_ps(value, _mm_set1_ps(dq))), inverseQ));
                if (src->value[2] != MESA_KERNEL_NONE)
                    _mm_storeu_ps(SPAN_SCRATCH[src->value[2]],
                        _mm_mul_ps(_mm_sub_ps(_mm_set1_ps(src->dy),
                            _mm_mul_ps(value, _mm_set1_ps(
                                span->stepY[FRAG_ATTRIB_WPOS][3]))), inverseQ));
            } else
#endif
            {
                for (lane = 0; lane < 4; ++lane) {
                    const GLfloat value = raw[lane] * reciprocal[lane];
                    if (src->value[0] != MESA_KERNEL_NONE)
                        SPAN_SCRATCH[src->value[0]][lane] = value;
                    if (src->value[1] != MESA_KERNEL_NONE) {
                        volatile GLfloat product = value * dq;
                        volatile GLfloat difference = src->step - product;
                        SPAN_SCRATCH[src->value[1]][lane] =
                            difference * reciprocal[lane];
                    }
                    if (src->value[2] != MESA_KERNEL_NONE) {
                        volatile GLfloat product =
                            value * span->stepY[FRAG_ATTRIB_WPOS][3];
                        volatile GLfloat difference = src->dy - product;
                        SPAN_SCRATCH[src->value[2]][lane] =
                            difference * reciprocal[lane];
                    }
                }
            }
        }
        if (firstPacket) {
            GLuint varying = 0;
            /* Keep exact invariant leaves in scratch after their first
             * evaluation. The kernel never overwrites its input nodes. */
            for (input = 0; input < inputCount; ++input)
                if (!inputs[input].fixed) inputs[varying++] = inputs[input];
#if SPAN_EXECUTE_BLOCKS
                else {
                    GLuint packet, kind;
                    /* Invariant leaves are initialized once for every slot,
                     * then survive later blocks without repeated arithmetic. */
                    for (packet = 1; packet < capacity; ++packet)
                        for (kind = 0; kind < 3; ++kind) {
                            const GLuint value = inputs[input].value[kind];
                            if (value != MESA_KERNEL_NONE)
                                memcpy(program->kernelBlockValues[packet * k->count + value],
                                       scratch[value], sizeof(scratch[0]));
                        }
                }
#endif
            inputCount = varying;
            firstPacket = GL_FALSE;
        }
#if SPAN_EXECUTE_BLOCKS
        masks[queued] = bits;
        columns[queued++] = base;
        if (queued == capacity) {
            fast_kernel_flush_blocks(program, queued, masks, columns, colors);
            queued = 0;
        }
#else
        /* Texture stages share the same interpolated leaves. Pass actual
         * coverage so rejected fragments and padded tails never sample. */
        fast_kernel_execute_fragment(program, bits);
        if (bits == 15) {
            fast_kernel_store_packet(program, k->output[FRAG_RESULT_COLR],
                (GLubyte *) (colors + base), sizeof(colors[0]));
        } else {
            GLfloat result[4][4];
            fast_kernel_store_packet(program, k->output[FRAG_RESULT_COLR],
                (GLubyte *) result, sizeof(result[0]));
            for (lane = 0; lane < lanes; ++lane)
                if (bits & (1u << lane)) COPY_4V(colors[base + lane], result[lane]);
        }
#endif
    }
#if SPAN_EXECUTE_BLOCKS
    fast_kernel_flush_blocks(program, queued, masks, columns, colors);
#endif
    return GL_TRUE;
}

#undef SPAN_SCRATCH
#undef SPAN_EXECUTE_FUNCTION
#undef SPAN_EXECUTE_BLOCKS

#undef SPAN_EXECUTE_NATIVE
#undef SPAN_EXECUTE_STORAGE
