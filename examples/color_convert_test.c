/* SPDX-License-Identifier: MIT
 * Exercise the real internal converter with disjoint and identical buffers.
 * Reference pixels use the established scalar macros, but always read from
 * an immutable copy, independently of the converter's traversal direction.
 */
#include "glheader.h"
#include "colormac.h"
#include "image.h"
#include "imports.h"
#include <fenv.h>

GLfloat _mesa_ubyte_to_float_color_tab[256];

void
_mesa_problem(const GLcontext *ctx, const char *format, ...)
{
    va_list args;
    (void) ctx;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    abort();
}

static unsigned
channel_size(GLenum type)
{
    return type == GL_UNSIGNED_BYTE ? sizeof(GLubyte) :
           type == GL_UNSIGNED_SHORT ? sizeof(GLushort) : sizeof(GLfloat);
}

static void
reference(GLenum srcType, const GLubyte *src, GLenum dstType,
          GLubyte *dst, unsigned count, const GLubyte *mask)
{
    unsigned i, c, srcSize = channel_size(srcType), dstSize = channel_size(dstType);
    for (i = 0; i < count; ++i) {
        if (mask && !mask[i]) continue;
        for (c = 0; c < 4; ++c) {
            GLubyte b;
            GLushort s;
            GLfloat f;
            const GLubyte *in = src + (4*i+c)*srcSize;
            GLubyte *out = dst + (4*i+c)*dstSize;
            if (srcType == GL_UNSIGNED_BYTE) {
                memcpy(&b, in, sizeof(b));
                if (dstType == GL_UNSIGNED_SHORT) {
                    s = UBYTE_TO_USHORT(b);
                    memcpy(out, &s, sizeof(s));
                } else {
                    f = UBYTE_TO_FLOAT(b);
                    memcpy(out, &f, sizeof(f));
                }
            } else if (srcType == GL_UNSIGNED_SHORT) {
                memcpy(&s, in, sizeof(s));
                if (dstType == GL_UNSIGNED_BYTE) {
                    b = USHORT_TO_UBYTE(s);
                    memcpy(out, &b, sizeof(b));
                } else {
                    f = USHORT_TO_FLOAT(s);
                    memcpy(out, &f, sizeof(f));
                }
            } else {
                memcpy(&f, in, sizeof(f));
                if (dstType == GL_UNSIGNED_BYTE) {
                    UNCLAMPED_FLOAT_TO_UBYTE(b, f);
                    memcpy(out, &b, sizeof(b));
                } else {
                    UNCLAMPED_FLOAT_TO_USHORT(s, f);
                    memcpy(out, &s, sizeof(s));
                }
            }
        }
    }
}

static int
check(GLenum srcType, GLenum dstType, unsigned count, unsigned offset,
      unsigned pattern, int inplace)
{
    const size_t srcBytes = count*4*channel_size(srcType);
    const size_t dstBytes = count*4*channel_size(dstType);
    const size_t storage = (inplace && srcBytes > dstBytes ? srcBytes : dstBytes);
    /* Exact allocation ends expose vector overreads/writes under ASan.
     * Offset also covers unaligned input/output and prefix preservation. */
    GLubyte *src = (GLubyte *) malloc(offset+srcBytes);
    GLubyte *actual = (GLubyte *) malloc(offset+storage);
    GLubyte *expected = (GLubyte *) malloc(offset+storage);
    GLubyte *mask = (GLubyte *) malloc(count);
    unsigned i;
    int failed = 0;
    if (!src || !actual || !expected || !mask) abort();
    memset(src, 0x73, offset+srcBytes);
    memset(actual, 0x5a, offset+storage);
    for (i = 0; i < count*4; ++i) {
        /* Visit integer endpoints and varied fractional/clamped floats. */
        GLushort s = (GLushort) (i*317+pattern*255);
        GLfloat f = (GLfloat) ((int) (i*991 % 8192)-2048) / 4096.0f;
        GLubyte b = (GLubyte) (i*79+pattern*51);
        const void *value = srcType == GL_FLOAT ? (const void *) &f :
                            srcType == GL_UNSIGNED_SHORT ? (const void *) &s : &b;
        memcpy(src+offset+i*channel_size(srcType), value, channel_size(srcType));
    }
    for (i = 0; i < count; ++i)
        mask[i] = pattern == 1 ? 0 : pattern == 2 ? 1 :
                  pattern == 3 ? (i&1) : pattern == 4 ? (i%7 == 0) : 255;
    if (inplace) memcpy(actual+offset, src+offset, srcBytes);
    memcpy(expected, actual, offset+storage);
    reference(srcType, src+offset, dstType, expected+offset, count, pattern ? mask : NULL);
    _mesa_convert_colors(srcType, inplace ? actual+offset : src+offset,
                         dstType, actual+offset, count, pattern ? mask : NULL);
    if (memcmp(actual, expected, offset+storage)) {
        fprintf(stderr, "conversion %x -> %x count=%u offset=%u mask=%u inplace=%d\n",
                srcType, dstType, count, offset, pattern, inplace);
        failed = 1;
    }
    free(mask);
    free(expected);
    free(actual);
    free(src);
    return failed;
}

/* Test rounding and exceptional encodings independently of normal drawing
 * inputs. A small odd-sized batch exercises both the last pixel and mixed
 * channels. Scalar macros remain the oracle, including for DEBUG builds. */
#define FLOAT_PIXELS 127
static int
float_batch(const GLuint bits[FLOAT_PIXELS*4], unsigned round)
{
    GLubyte input[FLOAT_PIXELS*16+1], actual[FLOAT_PIXELS*16+1];
    GLubyte expected[FLOAT_PIXELS*16+1], mask[FLOAT_PIXELS];
    unsigned i, mode;
    memcpy(input+1, bits, FLOAT_PIXELS*16);
    for (mode = 0; mode < 3; ++mode) {
        const GLubyte *active = mode ? mask : NULL;
        for (i = 0; i < FLOAT_PIXELS; ++i) mask[i] = (i%3) ? 255 : 0;
        memset(actual, 0x5a, sizeof(actual));
        if (mode == 2) memcpy(actual+1, input+1, FLOAT_PIXELS*16);
        memcpy(expected, actual, sizeof(actual));
        reference(GL_FLOAT, input+1, GL_UNSIGNED_BYTE, expected+1, FLOAT_PIXELS, active);
#if defined(USE_IEEE) && !defined(DEBUG) && defined(FE_ALL_EXCEPT)
        feclearexcept(FE_ALL_EXCEPT);
#endif
        _mesa_convert_colors(GL_FLOAT, mode == 2 ? actual+1 : input+1,
                             GL_UNSIGNED_BYTE, actual+1, FLOAT_PIXELS, active);
#if defined(USE_IEEE) && !defined(DEBUG) && defined(FE_INVALID) && defined(FE_OVERFLOW)
        if (fetestexcept(FE_INVALID | FE_OVERFLOW)) {
            fprintf(stderr, "unexpected conversion exception, round=%u mode=%u\n", round, mode);
            return 1;
        }
#endif
        if (memcmp(actual, expected, sizeof(actual))) {
            fprintf(stderr, "float bit-pattern conversion, round=%u mode=%u\n", round, mode);
            for (i = 0; i < FLOAT_PIXELS*4; ++i) {
                if (actual[i+1] != expected[i+1]) {
                    fprintf(stderr, "channel=%u bits=%08x expected=%u actual=%u\n",
                            i, bits[i], expected[i+1], actual[i+1]);
                    break;
                }
            }
            return 1;
        }
    }
    return 0;
}

static int
float_patterns(unsigned round)
{
    static const GLuint edges[] = {
        0x00000000u, 0x007fffffu, 0x00800000u, 0x3f7effffu,
        0x3f7f0000u, 0x3f7f0001u, 0x3f7fffffu, 0x3f800000u,
        0x7f7fffffu, 0x7f800000u, 0x7f800001u, 0x7fc00000u,
        0x7fffffffu, 0x80000000u, 0xff800000u, 0xff800001u,
        0xffc00000u, 0xffffffffu
    };
    GLuint bits[FLOAT_PIXELS*4], state = 0x91234567u;
    unsigned i, batch, value;
    /* DEBUG has a different scalar rule; NaN-to-integer casts in that
     * existing rule are undefined, so its samples are finite and bounded. */
    for (batch = 0; batch < 1024; ++batch) {
        for (i = 0; i < FLOAT_PIXELS*4; ++i) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            bits[i] = i < sizeof(edges)/sizeof(edges[0]) ? edges[i] : state;
#if !defined(USE_IEEE) || defined(DEBUG)
            bits[i] %= 0x40000000u;
#endif
        }
        if (float_batch(bits, round)) return 1;
    }
    /* Every ideal half-step and its neighbors at single-precision ULP
     * spacing: multiplication precision can move the actual transition. */
    for (value = 0; value < 255; ++value) {
        fi_type midpoint;
        midpoint.f = ((GLfloat) value + 0.5f) / 255.0f;
        for (i = 0; i < FLOAT_PIXELS*4; ++i)
            bits[i] = (GLuint) midpoint.i + i - FLOAT_PIXELS*2;
        if (float_batch(bits, round)) return 1;
    }
    return 0;
}

int
main(void)
{
    static const GLenum types[] = {GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_FLOAT};
    static const unsigned counts[] = {1, 2, 3, 4, 5, 15, 16, 17, 31, 127, MAX_WIDTH};
    unsigned s, d, n, offset, mask, inplace, cases = 0;
    for (n = 0; n < 256; ++n)
        _mesa_ubyte_to_float_color_tab[n] = (GLfloat) n / 255.0f;
    for (s = 0; s < 3; ++s) {
        for (d = 0; d < 3; ++d) {
            if (s == d) continue;
            _mesa_convert_colors(types[s], NULL, types[d], NULL, 0, NULL);
            for (n = 0; n < sizeof(counts)/sizeof(counts[0]); ++n)
                for (offset = 1; offset <= 4; ++offset)
                    for (mask = 0; mask < 6; ++mask)
                        for (inplace = 0; inplace < 2; ++inplace) {
                            if (check(types[s], types[d], counts[n], offset, mask, inplace))
                                return 1;
                            ++cases;
                        }
        }
    }
    if (float_patterns(0)) return 1;
    /* Preserve the caller's rounding mode, rather than assuming nearest.
     * Platforms without the optional modes still run the ordinary suite. */
#if defined(FE_TONEAREST) && defined(FE_UPWARD) && defined(FE_DOWNWARD) && defined(FE_TOWARDZERO)
    {
        static const int rounds[] = {FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
        int saved = fegetround();
        for (n = 0; n < sizeof(rounds)/sizeof(rounds[0]); ++n) {
            if (fesetround(rounds[n]) == 0 && float_patterns(n+1)) return 1;
        }
        if (saved != -1) fesetround(saved);
    }
#endif
    printf("%u color conversion cases passed\n", cases);
    return 0;
}
