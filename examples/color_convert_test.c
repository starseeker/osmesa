/* SPDX-License-Identifier: MIT
 * Exercise the real internal converter with disjoint and identical buffers.
 * Reference pixels use the established scalar macros, but always read from
 * an immutable copy, independently of the converter's traversal direction.
 */
#include "glheader.h"
#include "colormac.h"
#include "image.h"
#include "imports.h"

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
    printf("%u color conversion cases passed\n", cases);
    return 0;
}
