/* SPDX-License-Identifier: MIT
 * Compare the selected clip/project routine with its original scalar
 * implementation, including exact projected bits and untouched storage.
 */
#include <fenv.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "main/glheader.h"
#include "main/macros.h"
#include "math/m_xform.h"

clip_func _mesa_clip_tab[5], _mesa_clip_np_tab[5];
#define TAG(x) x
#define STRIDE_LOOP for (i = 0; i < count; ++i, STRIDE_F(from, stride))
#include "math/m_clip_tmp.h"

static uint32_t random_state = 0x32571abdu;
static unsigned cases;

static uint32_t
random_bits(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static int
compare(unsigned iteration, unsigned stride, unsigned count, unsigned overlap)
{
    GLfloat original[256], actual[256];
    GLubyte expectedMasks[24], masks[24];
    GLubyte expectedOr = 0x80, expectedAnd = 0xff, allOr = 0x80, allAnd = 0xff;
    GLvector4f input = {0}, output = {0}, referenceInput, referenceOutput;
    unsigned i, c;
    /* Offset both streams by one float to exercise unaligned SIMD accesses.
     * Separate buffers, exact in-place projection and both overlap directions
     * must preserve the scalar routine's sequential reads and writes. */
    const unsigned source = overlap == 3 ? 9 : 5;
    const unsigned dest = overlap == 0 ? 160 : overlap == 1 ? source :
                          overlap == 2 ? source + 4 : source - 4;
    for (i = 0; i < 256; ++i) original[i] = 987.5f;
    for (i = 0; i < (stride ? count : 1); ++i) {
        GLfloat *v = original + source + i * stride;
        for (c = 0; c < 3; ++c)
            v[c] = ((GLint) (random_bits() % 2049) - 1024) / 1024.0f;
        v[3] = 1.0f;
        if (iteration % 4 == 0) {
            /* Exercise packed reciprocals with four different positive W
             * values, not just the orthographic W=1 special case. */
            v[3] = ldexpf(1.0f + (random_bits() % 16) / 16.0f,
                          (GLint) (i % 9) - 4);
            if (iteration % 16 == 0) {
                static const uint32_t weights[] = {
                    1, 0x007fffffu, 0x00800000u, 0x7f7fffffu
                };
                memcpy(v + 3, weights + i % 4, sizeof(GLfloat));
            }
            for (c = 0; c < 3; ++c) v[c] *= v[3];
            if (iteration % 8 == 0) {
                v[iteration % 3] = i % 2 ? v[3] : -v[3];
                if (i % 3 == 0)
                    v[iteration % 3] = nextafterf(v[iteration % 3], 0.0f);
            }
        }
        if (iteration % 4 == 1 && i == iteration % (count ? count : 1))
            v[iteration % 3] = 2.0f;
        if (iteration % 4 == 2) {
            /* Raw encodings exercise signed zeros, subnormals, infinities,
             * NaN payloads and finite values over the full exponent range. */
            static const uint32_t special[] = {
                0, 0x80000000u, 1, 0x80000001u, 0x007fffffu,
                0x00800000u, 0x3f800000u, 0xbf800000u,
                0x7f7fffffu, 0xff7fffffu, 0x7f800000u, 0xff800000u,
                0x7fc12345u, 0xffc54321u
            };
            for (c = 0; c < 4; ++c) {
                const uint32_t bits = special[(iteration / 4 + i + c) %
                    (sizeof(special) / sizeof(special[0]))];
                memcpy(v + c, &bits, sizeof(bits));
            }
        } else if (iteration % 4 == 3) {
            for (c = 0; c < 4; ++c) {
                const uint32_t bits = random_bits();
                memcpy(v + c, &bits, sizeof(bits));
            }
        }
    }
    memcpy(actual, original, sizeof(actual));
    memset(expectedMasks, 0xac, sizeof(expectedMasks));
    memcpy(masks, expectedMasks, sizeof(masks));
    input.start = actual + source;
    input.count = count;
    input.stride = stride * sizeof(GLfloat);
    input.size = 4;
    output.start = actual + dest;
    output.count = 91;
    output.size = 2;
    output.flags = VEC_BAD_STRIDE;
    referenceInput = input;
    referenceInput.start = original + source;
    referenceOutput = output;
    referenceOutput.start = original + dest;
    cliptest_points4(&referenceInput, &referenceOutput, expectedMasks + 1,
                     &expectedOr, &expectedAnd);
    if (_mesa_clip_tab[4](&input, &output, masks + 1, &allOr, &allAnd) != &output ||
        memcmp(actual, original, sizeof(actual)) ||
        memcmp(masks, expectedMasks, sizeof(masks)) ||
        allOr != expectedOr || allAnd != expectedAnd ||
        output.count != referenceOutput.count ||
        output.size != referenceOutput.size || output.flags != referenceOutput.flags) {
        fprintf(stderr, "clip mismatch iteration=%u stride=%u count=%u overlap=%u\n",
                iteration, stride, count, overlap);
        return 1;
    }
    ++cases;
    return 0;
}

int
main(void)
{
#if defined(FE_TONEAREST) && defined(FE_DOWNWARD) && \
    defined(FE_UPWARD) && defined(FE_TOWARDZERO)
    static const int modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
#else
    /* C permits implementations without selectable rounding directions. */
    static const int modes[] = {-1};
#endif
    static const unsigned strides[] = {0, 4, 5, 8};
    const int saved = fegetround();
    unsigned mode, stride, i, overlap, flush;
#if MESA_CLIP_SIMD
    const unsigned savedControl = _mm_getcsr();
    const unsigned flushModes = 2;
#else
    const unsigned flushModes = 1;
#endif
    init_c_cliptest();
    for (flush = 0; flush < flushModes; ++flush) {
#if MESA_CLIP_SIMD
        _mm_setcsr((savedControl & ~_MM_FLUSH_ZERO_MASK) |
                   (flush ? _MM_FLUSH_ZERO_ON : 0));
#endif
        for (mode = 0; mode < sizeof(modes) / sizeof(modes[0]); ++mode) {
            if (modes[mode] != -1 && fesetround(modes[mode])) continue;
            for (stride = 0; stride < sizeof(strides) / sizeof(strides[0]); ++stride)
                for (i = 0; i < 4096; ++i)
                    for (overlap = 0; overlap < 4; ++overlap)
                        if (compare(i, strides[stride], (i / 4) % 20, overlap)) return 1;
        }
    }
#if MESA_CLIP_SIMD
    _mm_setcsr(savedControl);
#endif
    if (saved != -1) fesetround(saved);
    if (!cases) return 1;
    printf("%u exact clip/project cases passed (%s)\n", cases,
           MESA_CLIP_SIMD ? "SSE interior batches" : "scalar fallback");
    return 0;
}
