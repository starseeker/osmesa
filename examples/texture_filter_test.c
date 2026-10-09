/* SPDX-License-Identifier: MIT
 * Compare raw RGBA reads with the callback sampler, including layouts that
 * public texture uploads normally hide (row padding and fetch overrides).
 * Compile the real sampler privately; no internal library symbols escape.
 */
#include "glheader.h"
#include "imports.h"
#include "macros.h"
#include "texformat.h"
#include "swrast/s_context.h"
#include "swrast/s_texfilter.h"

#define SAMPLES 129
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; \
} } while (0)

static unsigned long long fetches;

static void
fetch_rgba(const struct gl_texture_image *img, GLint i, GLint j, GLint k,
           GLchan *color)
{
    const GLchan *data = (const GLchan *) img->Data;
    unsigned c;
    if (i < 0 || i >= img->Width || j < 0 || j >= img->Height || k) {
        fprintf(stderr, "Out-of-range fetch (%d,%d,%d), image %dx%d, border %d\n",
                i, j, k, img->Width, img->Height, img->Border);
        abort();
    }
    ++fetches;
    for (c = 0; c < 4; ++c) color[c] = data[4*(img->RowStride*j+i)+c];
}

static void
fetch_override(const struct gl_texture_image *img, GLint i, GLint j, GLint k,
               GLchan *color)
{
    unsigned c;
    fetch_rgba(img, i, j, k, color);
    for (c = 0; c < 4; ++c) color[c] = CHAN_MAX - color[c];
}

static void
fetch_float(const struct gl_texture_image *img, GLint i, GLint j, GLint k,
            GLfloat *color)
{
    GLchan rgba[4];
    unsigned c;
    fetch_rgba(img, i, j, k, rgba);
    for (c = 0; c < 4; ++c) color[c] = (GLfloat) rgba[c] / CHAN_MAXF;
}

/* Stand in for the canonical format's storage callback so the test can
 * count dispatches. The separate public GL tests use the real format. */
const struct gl_texture_format _mesa_texformat_rgba = {
    MESA_FORMAT_RGBA, GL_RGBA, GL_UNSIGNED_NORMALIZED_ARB,
    CHAN_BITS, CHAN_BITS, CHAN_BITS, CHAN_BITS, 0, 0, 0, 0, 0,
    4*sizeof(GLchan), NULL, NULL, fetch_rgba, NULL,
    NULL, NULL, NULL, NULL
};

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

static int
compare(GLcontext *ctx, struct gl_texture_object *obj, texture_sample_func sample,
        const GLfloat coords[SAMPLES][4], const GLfloat lod[SAMPLES],
        GLuint count, int variant)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    GLchan reference[SAMPLES+2][4], actual[SAMPLES+2][4];
    unsigned long long expectedFetches;
    memset(reference, 0x5a, sizeof(reference));
    memset(actual, 0x5a, sizeof(actual));
    swrast->TextureDirectDisabled = GL_TRUE;
    fetches = 0;
    sample(ctx, obj, count, coords, lod, reference + 1);
    expectedFetches = fetches;
    if (count == SAMPLES) CHECK(expectedFetches > 0);
    swrast->TextureDirectDisabled = GL_FALSE;
    fetches = 0;
    sample(ctx, obj, count, coords, lod, actual + 1);
    CHECK(memcmp(reference, actual, sizeof(reference)) == 0);
    /* A matching image alone could hide a silently unused optimization.
     * Overrides must still execute, including at individual mip levels. */
    if (variant == 0) CHECK(fetches == 0);
    else if (variant == 1 || variant == 2) CHECK(fetches == expectedFetches);
    else CHECK(fetches <= expectedFetches);
    CHECK(((const GLubyte *) actual)[0] == 0x5a);
    CHECK(((const GLubyte *) (actual + count + 1))[0] == 0x5a);
    return 0;
}

static int
fixture(GLcontext *ctx, GLint width, GLint height, GLint border, GLint padding,
        GLint base, unsigned long long *comparisons)
{
    static const GLenum wraps[] = {
        GL_REPEAT, GL_CLAMP, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_BORDER,
        GL_MIRRORED_REPEAT, GL_MIRROR_CLAMP_EXT, GL_MIRROR_CLAMP_TO_EDGE_EXT,
        GL_MIRROR_CLAMP_TO_BORDER_EXT
    };
    static const GLenum filters[] = {
        GL_LINEAR, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR
    };
    static const GLuint counts[] = {0, 1, 2, 3, 4, 7, 37, SAMPLES};
    struct gl_texture_object obj;
    struct gl_texture_image images[4];
    struct gl_texture_format alternate = _mesa_texformat_rgba;
    GLfloat coords[SAMPLES][4], lod[SAMPLES];
    unsigned s, t, f, n, variant, i, c, level, levels = 0, random = 1;
    int result = 1;
    memset(&obj, 0, sizeof(obj));
    memset(images, 0, sizeof(images));
    obj.Complete = GL_TRUE;
    obj.Target = GL_TEXTURE_2D;
    obj.BaseLevel = base;
    for (c = 0; c < 4; ++c) obj._BorderChan[c] = (GLchan) (CHAN_MAX * (.1f + .2f*c));
    do {
        struct gl_texture_image *img = images + levels;
        GLchan *data;
        img->Width2 = width;
        img->Height2 = height;
        img->Border = border;
        img->Width = width + 2*border;
        img->Height = height + 2*border;
        img->RowStride = img->Width + padding;
        img->_IsPowerOfTwo = !(width & (width-1)) && !(height & (height-1));
        data = (GLchan *) malloc(img->RowStride * img->Height * 4 * sizeof(GLchan));
        if (!data) goto cleanup;
        img->Data = data;
        for (i = 0; i < (unsigned) (img->RowStride * img->Height * 4); ++i) {
            random = random*1664525u + 1013904223u;
            data[i] = (GLchan) ((random >> 16) * (CHAN_MAXF / 65535.0f));
        }
        obj.Image[0][base+levels] = img;
        ++levels;
        if (width == 1 && height == 1) break;
        width = MAX2(1, width/2);
        height = MAX2(1, height/2);
    } while (levels < 4);
    obj._MaxLevel = base + levels - 1;
    obj._MaxLambda = (GLfloat) (levels - 1);
    for (i = 0; i < SAMPLES; ++i) {
        random = random*1664525u + 1013904223u;
        coords[i][0] = (GLfloat) (random & 65535) / 8192.0f - 4.0f;
        random = random*1664525u + 1013904223u;
        coords[i][1] = (GLfloat) (random & 65535) / 8192.0f - 4.0f;
        coords[i][2] = 0;
        coords[i][3] = 1;
        lod[i] = -1.0f + 5.0f*i/(SAMPLES-1); /* span samplers require ordered LODs */
    }
    /* Include exact texel boundaries, their neighbors, signed zero, and
     * negative/repeated coordinates. Remaining samples are deterministic. */
    for (i = 0; i < 21; ++i) {
        const GLfloat boundary = (GLfloat) ((int) i/3 - 3) * .5f;
        const GLfloat value = i % 3 == 0 ? nextafterf(boundary, -INFINITY) :
                              i % 3 == 1 ? boundary : nextafterf(boundary, INFINITY);
        coords[i][0] = value / images[0].Width2;
        coords[i][1] = value / images[0].Height2;
    }
    coords[21][0] = coords[21][1] = -0.0f;
    coords[22][0] = -4096.125f;
    coords[22][1] = 4096.875f;
    for (s = 0; s < sizeof(wraps)/sizeof(wraps[0]); ++s)
        for (t = 0; t < sizeof(wraps)/sizeof(wraps[0]); ++t)
            for (f = 0; f < sizeof(filters)/sizeof(filters[0]); ++f) {
                texture_sample_func sample;
                obj.WrapS = wraps[s]; obj.WrapT = wraps[t];
                obj.MinFilter = filters[f]; obj.MagFilter = GL_LINEAR;
                images[0].TexFormat = &_mesa_texformat_rgba;
                sample = _swrast_choose_texture_sample_func(ctx, &obj);
                for (variant = 0; variant < 4; ++variant) {
                    /* Reuse the chosen sampler while image layouts and
                     * fetch functions change, as after a texture redefinition. */
                    for (level = 0; level < levels; ++level) {
                        images[level].TexFormat = variant == 2 ? &alternate : &_mesa_texformat_rgba;
                        images[level].FetchTexelc = variant == 1 || (variant == 3 && level == 1) ?
                            fetch_override : fetch_rgba;
                    }
                    for (n = 0; n < sizeof(counts)/sizeof(counts[0]); ++n) {
                        if (compare(ctx, &obj, sample, coords, lod, counts[n], variant)) {
                            fprintf(stderr, "size=%dx%d border=%d padding=%d base=%d wrap=%x/%x filter=%x variant=%u count=%u\n",
                                images[0].Width2, images[0].Height2, border, padding, base,
                                wraps[s], wraps[t], filters[f], variant, counts[n]);
                            goto cleanup;
                        }
                        ++*comparisons;
                    }
                }
            }
    result = 0;
cleanup:
    for (level = 0; level < levels; ++level) free(images[level].Data);
    return result;
}

/* An unused neighbor beyond a stored border must not be fetched, even in
 * the separate float-output sampler. Give the stored border and constant
 * border color different values so the edge's expected result is explicit. */
static int
float_border(GLcontext *ctx)
{
    struct gl_texture_object obj;
    struct gl_texture_image img;
    GLchan data[4*4*4];
    const GLfloat coords[4][4] = {{-4,-4,0,1}, {-4,4,0,1}, {4,-4,0,1}, {4,4,0,1}};
    const GLfloat lod[4] = {0,0,0,0};
    GLfloat result[4][4];
    unsigned mode, i, c;
    const GLchan stored = (GLchan) (CHAN_MAX / 4);
    memset(&obj, 0, sizeof(obj));
    memset(&img, 0, sizeof(img));
    for (i = 0; i < 4*4*4; ++i) data[i] = stored;
    obj.Complete = GL_TRUE;
    obj.Target = GL_TEXTURE_2D;
    obj.MinFilter = obj.MagFilter = GL_LINEAR;
    obj.Image[0][0] = &img;
    for (c = 0; c < 4; ++c) obj.BorderColor[c] = .75f;
    img.Width = img.Height = img.RowStride = 4;
    img.Width2 = img.Height2 = 2;
    img.Border = 1;
    img._IsPowerOfTwo = GL_TRUE;
    img.Data = data;
    img.TexFormat = &_mesa_texformat_rgba;
    img.FetchTexelf = fetch_float;
    for (mode = 0; mode < 2; ++mode) {
        obj.WrapS = obj.WrapT = mode ? GL_MIRROR_CLAMP_TO_BORDER_EXT : GL_CLAMP_TO_BORDER;
        _swrast_choose_texture_sample_func_f(ctx, &obj)(ctx, &obj, 4, coords, lod, result);
        for (i = 0; i < 4; ++i)
            for (c = 0; c < 4; ++c) CHECK(result[i][c] == (GLfloat) stored / CHAN_MAXF);
    }
    return 0;
}

int
main(void)
{
    GLcontext *ctx = (GLcontext *) calloc(1, sizeof(*ctx));
    SWcontext *swrast = (SWcontext *) calloc(1, sizeof(*swrast));
    static const GLint sizes[][2] = {{8,4}, {7,5}, {1,1}};
    unsigned size, border, padding, base;
    unsigned long long comparisons = 0;
    CHECK(ctx && swrast);
    ctx->swrast_context = swrast;
    CHECK(!float_border(ctx));
    for (size = 0; size < sizeof(sizes)/sizeof(sizes[0]); ++size)
        for (border = 0; border < 2; ++border)
            for (padding = 0; padding < 2; ++padding)
                for (base = 0; base < 2; ++base)
                    CHECK(!fixture(ctx, sizes[size][0], sizes[size][1], border,
                                   padding*7, base, &comparisons));
    free(swrast);
    free(ctx);
    printf("Bilinear RGBA (%d-bit channels): %llu comparisons passed\n", CHAN_BITS, comparisons);
    return 0;
}
