/* SPDX-License-Identifier: MIT
 * Compare the ordered worker candidate list with its previous integer-row
 * filter. Include exact band boundaries, negative and extreme prepared Y,
 * repeated indices, padded records, empty triangles and short batches.
 */
#include <fenv.h>
#include <float.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "swrast/s_raster_filter.h"
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <xmmintrin.h>
#define TEST_RASTER_FILTER_SSE 1
#else
#define TEST_RASTER_FILTER_SSE 0
#endif

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

/* Only the representation matters here: comparisons and power-of-two
 * scaling are exact even with wider C intermediates. Test the helper on
 * those builds too, independently of the full rasterizer's precision gate. */
#if FLT_RADIX == 2 && INT_MAX == 2147483647 && INT_MIN == (-2147483647 - 1) && \
    FIXED_SHIFT >= SUB_PIXEL_BITS && \
    FLT_MANT_DIG >= 31 - FIXED_SHIFT + SUB_PIXEL_BITS
#define TEST_PREPARED_RASTER_FILTER 1
#else
#define TEST_PREPARED_RASTER_FILTER 0
#endif

#if TEST_PREPARED_RASTER_FILTER
static uint32_t random_state = UINT32_C(0x728f41ad);

static uint32_t
random_bits(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static GLint
reference_row(GLfloat y)
{
    const GLint fixed = (GLint) y;
    return fixed / FIXED_ONE + (fixed % FIXED_ONE > 0);
}

static GLuint
reference_filter(const GLfloat *vertices, GLuint stride,
    const GLuint *elements, GLuint count, GLint firstRow, GLint endRow,
    GLuint *selected)
{
    GLuint i, used = 0;
    for (i = 0; i < count; i += 3) {
        const GLuint a = elements ? elements[i] : i;
        const GLuint b = elements ? elements[i+1] : i+1;
        const GLuint c = elements ? elements[i+2] : i+2;
        const GLfloat y0 = vertices[(size_t) a * stride + 1];
        const GLfloat y1 = vertices[(size_t) b * stride + 1];
        const GLfloat y2 = vertices[(size_t) c * stride + 1];
        const GLint lo = reference_row(MIN2(MIN2(y0,y1),y2));
        const GLint hi = reference_row(MAX2(MAX2(y0,y1),y2));
        if (hi > firstRow && lo < endRow) {
            selected[used++] = a;
            selected[used++] = b;
            selected[used++] = c;
        }
    }
    return used;
}

static int
compare(GLuint iteration, GLuint *seen)
{
    static const GLuint counts[] = {0, 3, 6, 9, 12, 15, 24, 39, 96};
    static const GLuint strides[] = {4, 6, 10, 18};
    const GLuint count = counts[iteration % ARRAY_SIZE(counts)];
    const GLuint stride = strides[(iteration / ARRAY_SIZE(counts)) % ARRAY_SIZE(strides)];
    const GLint snapMask = ~((FIXED_ONE / (1 << SUB_PIXEL_BITS)) - 1);
    GLfloat storage[1 + 96 * 18], saved[1 + 96 * 18];
    GLfloat *vertices = storage + 1; /* Float-aligned, not vector-aligned. */
    GLuint indices[96], savedIndices[96], output[2][98], lengths[2];
    const GLuint *elements = iteration & 1 ? indices : NULL;
    GLint firstRow = random_bits() % MAX_HEIGHT;
    GLint endRow = firstRow + 1 + random_bits() % (MAX_HEIGHT - firstRow);
    GLuint i, side;
    int flags[2];
    if (iteration % 4 == 0) { firstRow = 0; endRow = 1; }
    if (iteration % 4 == 1) { firstRow = MAX_HEIGHT - 1; endRow = MAX_HEIGHT; }
    if (iteration % 4 == 2) { firstRow = 0; endRow = MAX_HEIGHT; }
    memset(storage, 0xcd, sizeof(storage));
    memset(output, 0xcd, sizeof(output));
    for (i = 0; i < 96; ++i) {
        GLint fixed;
        uint32_t bits = random_bits() & (uint32_t) snapMask;
        const GLint step = FIXED_ONE / (1 << SUB_PIXEL_BITS);
        const GLint row = i & 1 ? firstRow : endRow - 1;
        const int64_t boundary = (int64_t) row * FIXED_ONE;
        memcpy(&fixed, &bits, sizeof(fixed));
        switch ((i + iteration) % 10) {
        case 0: fixed = INT_MIN; break;
        case 1: fixed = INT_MAX & snapMask; break;
        case 2: fixed = (GLint) MIN2(boundary, INT_MAX & snapMask); break;
        case 3: fixed = (GLint) MIN2(boundary - step, INT_MAX & snapMask); break;
        case 4: fixed = (GLint) MIN2(boundary + step, INT_MAX & snapMask); break;
        case 5: fixed = -step; break;
        case 6: fixed = 0; break;
        default: break;
        }
        vertices[i * stride + 1] = (GLfloat) fixed;
        if (i && iteration % 7 == 0)
            vertices[i * stride + 1] = vertices[1];
        if (iteration % 11 == 0) vertices[i * stride + 1] = -0.0f;
        indices[i] = iteration % 3 ? random_bits() % 96 : i / 3;
    }
    memcpy(saved, storage, sizeof(storage));
    memcpy(savedIndices, indices, sizeof(indices));
    for (side = 0; side < 2; ++side) {
        feclearexcept(FE_ALL_EXCEPT);
        feraiseexcept(FE_DIVBYZERO); /* Existing flags must survive too. */
        lengths[side] = side ? sw_filter_raster_band(vertices, stride, elements,
            count, firstRow, endRow, output[side] + 1) :
            reference_filter(vertices, stride, elements, count,
                firstRow, endRow, output[side] + 1);
        flags[side] = fetestexcept(FE_ALL_EXCEPT);
    }
    if (lengths[0] != lengths[1] || memcmp(output[0], output[1], sizeof(output[0])) ||
        memcmp(storage, saved, sizeof(storage)) || memcmp(indices, savedIndices, sizeof(indices)) ||
        flags[0] != flags[1] || !(flags[1] & FE_DIVBYZERO)) {
        fprintf(stderr, "band filter mismatch: case %u, count %u, stride %u, rows %d/%d, flags %x/%x\n",
            iteration, count, stride, firstRow, endRow, flags[0], flags[1]);
        return 1;
    }
    *seen |= lengths[1] ? 1 : 2;
    *seen |= lengths[1] == count ? 4 : 8;
    return 0;
}
#endif

int main(void)
{
#if TEST_PREPARED_RASTER_FILTER
    static const int rounds[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    fenv_t saved;
    GLuint r, ftz, i, seen = 0;
#if TEST_RASTER_FILTER_SSE
    const unsigned savedCSR = _mm_getcsr();
#endif
    if (fegetenv(&saved)) return 1;
    for (r = 0; r < ARRAY_SIZE(rounds); ++r) for (ftz = 0; ftz < 2; ++ftz) {
        if (fesetround(rounds[r])) return 1;
#if TEST_RASTER_FILTER_SSE
        _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
#endif
        for (i = 0; i < 65536; ++i)
            if (compare(i, &seen)) return 1;
    }
    if (fesetenv(&saved)) return 1;
#if TEST_RASTER_FILTER_SSE
    _mm_setcsr(savedCSR);
#endif
    if (seen != 15) return 1;
    puts("524288 ordered band filters match integer-row reference and FP flags");
#else
    puts("Prepared compact coordinates unavailable; worker filter unused");
#endif
    return 0;
}
