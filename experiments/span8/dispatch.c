        /* Only completely covered full packets use eight lanes. Keep
         * masked packets and tails on the existing four-lane path. Q and
         * every numerator retain exactly eight consecutive scalar adds.
         * Uniform loads broadcast the ordinary bank, so no per-packet
         * uniform copying or stale duplicated uniform state is needed. */
        if (k->native_span8 && count - base >= 8 &&
            mask[base] && mask[base + 1] && mask[base + 2] && mask[base + 3] &&
            mask[base + 4] && mask[base + 5] && mask[base + 6] && mask[base + 7]) {
            GLfloat wide_w[4];
            fast_span_four(&q, dq, 4, wide_w);
            _mm_storeu_ps(packet.inverseQ,
                _mm_div_ps(_mm_set1_ps(1.0f), _mm_loadu_ps(wide_w)));
            fast_span_four(&q, dq, 4, wide_w);
            _mm_storeu_ps(packet.inverseQ + 4,
                _mm_div_ps(_mm_set1_ps(1.0f), _mm_loadu_ps(wide_w)));
            k->native_span8(program->kernelValues, &packet, colors + base);
            base += 4;
            continue;
        }
