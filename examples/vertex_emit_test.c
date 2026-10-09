/* SPDX-License-Identifier: MIT
 * Compare complete vertex records and source cursors with the generic
 * emitter. Tight input arrays and output canaries expose overreads and
 * writes hidden by framebuffer conversion or clipping.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "main/glheader.h"
#include "main/context.h"
#include "tnl/t_context.h"
#include "tnl/t_vertex.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

GLfloat _mesa_ubyte_to_float_color_tab[256];

void _mesa_exit(int status)
{
    fprintf(stderr, "unexpected vertex conversion exit: %d\n", status);
    exit(status ? status : 1);
}

static void
disable_fast(int disable)
{
#ifdef _WIN32
    _putenv_s("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", disable ? "1" : "0");
#else
    setenv("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", disable ? "1" : "0", 1);
#endif
}

static int
compare(GLcontext *ctx[2], GLuint attributes, GLuint count, GLuint layout,
        GLuint strideMode, GLuint positionSize, GLuint alias)
{
    static const uint32_t values[] = {
        0x00000000, 0x80000000, 0x3f800000, 0xbf000000, 0x7f800000,
        0xff800000, 0x7fc12345, 0x00000001, 0x00800000, 0x7f7fffff
    };
    GLfloat viewport[16] = {0};
    GLubyte *source[_TNL_ATTRIB_MAX] = {0}, *buffers[2] = {0};
    GLubyte *initial[2][_TNL_ATTRIB_MAX];
    const GLuint vertexSize = attributes * 24 + 16;
    const GLuint outputOffset = 4 + (alias == 3 ? vertexSize : 0);
    const size_t bytes = (count + 1) * vertexSize + 32;
    GLuint j, n, c, side;
    int ok = 0;
    GLboolean eligible = positionSize == 4 && layout < 2;
    if (attributes == 1) eligible = positionSize == 4;
    viewport[0] = 32.75f; viewport[5] = -12.5f; viewport[10] = .125f;
    viewport[12] = .1f; viewport[13] = 23.3f; viewport[14] = -.2f;
    for (side = 0; side < 2; ++side) {
        struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx[side]);
        memset(vtx, 0, sizeof(*vtx));
        vtx->attr_count = attributes;
        vtx->vertex_size = vertexSize;
        buffers[side] = malloc(bytes);
        if (!buffers[side]) goto cleanup;
        memset(buffers[side], 0xcd, bytes);
    }
    for (j = 0; j < attributes; ++j) {
        GLenum format = j ? EMIT_4F : EMIT_4F_VIEWPORT;
        GLuint size = j ? 4 : positionSize;
        GLuint stride;
        size_t inputBytes;
        if (j && layout == 1 && j % 3 == 1) {
            format = EMIT_1F;
            size = j % 4 + 1;
        } else if (j && layout == 2) {
            size = j % 3 + 1; /* Four-float outputs need (0,0,1) defaults. */
        } else if (j && layout == 3) {
            format = EMIT_4CHAN_4F_RGBA;
        }
        stride = strideMode == 0 ? size * sizeof(GLfloat) :
                 strideMode == 1 ? 0 : 7 * sizeof(GLfloat);
        inputBytes = count && stride ? count * stride : size * sizeof(GLfloat);
        source[j] = malloc(inputBytes);
        if (!source[j]) goto cleanup;
        memset(source[j], 0xa5, inputBytes);
        for (n = 0; n < (stride && count ? count : 1); ++n) {
            GLfloat *v = (GLfloat *) (source[j] + n * stride);
            for (c = 0; c < size; ++c) {
                if (!j) v[c] = ((int) ((n + c) % 13) - 6) / 7.0f;
                else if (format == EMIT_4CHAN_4F_RGBA) v[c] = ((n + c) % 17) / 16.0f;
                else memcpy(v + c, values + (n + j + c) % ARRAY_SIZE(values), sizeof(GLfloat));
            }
        }
        for (side = 0; side < 2; ++side) {
            struct tnl_clipspace_attr *a = (GET_VERTEX_STATE(ctx[side]))->attr + j;
            a->attrib = j;
            a->format = format;
            a->vertoffset = j * 24;
            a->vertattrsize = _tnl_format_info[format].attrsize;
            a->inputsize = size;
            a->inputstride = alias ? vertexSize : stride;
            a->inputptr = count ? source[j] : NULL;
            if (count && alias) {
                /* Both overlap directions within a record, then a layout
                 * whose reads depend on writes to the preceding vertex.
                 * The latter catches attribute-major loop reordering. */
                GLuint offset = alias == 3 ? 4 + (j ? 0 : 24) :
                                (alias == 1 ? 8 : 0) + j * 24;
                a->inputptr = buffers[side] + offset;
            }
            a->insert = _tnl_format_info[format].insert;
            a->extract = _tnl_format_info[format].extract;
            a->emit = a->insert[size - 1];
            a->vp = viewport;
            initial[side][j] = a->inputptr;
        }
    }
    /* A disabled eligible format must actually choose the old adapter. */
    disable_fast(1);
    _tnl_generate_hardwired_emit(ctx[1]);
    if (eligible && (GET_VERTEX_STATE(ctx[1]))->emit) goto cleanup;
    disable_fast(0);
    _tnl_generate_hardwired_emit(ctx[1]);
    if (eligible && !(GET_VERTEX_STATE(ctx[1]))->emit) goto cleanup;
    for (side = 0; side < 2; ++side) {
        struct tnl_clipspace *vtx = GET_VERTEX_STATE(ctx[side]);
        tnl_emit_func emit = side && vtx->emit ? vtx->emit : _tnl_generic_emit;
        GLuint first = count / 2;
        /* Reuse the selected function across batches and viewport changes.
         * A four-byte prefix makes the destination unaligned to 16 bytes. */
        emit(ctx[side], first, buffers[side] + outputOffset);
        viewport[12] = .7f;
        emit(ctx[side], count - first, buffers[side] + outputOffset + first * vertexSize);
        viewport[12] = .1f;
        for (j = 0; j < attributes; ++j) {
            GLubyte *want = count ? initial[side][j] + count * vtx->attr[j].inputstride : NULL;
            if (vtx->attr[j].inputptr != want) goto cleanup;
        }
    }
    ok = memcmp(buffers[0], buffers[1], bytes) == 0;
cleanup:
    if (!ok)
        fprintf(stderr, "vertex emission mismatch: attrs=%u count=%u layout=%u stride=%u size=%u alias=%u\n",
                attributes, count, layout, strideMode, positionSize, alias);
    for (j = 0; j < attributes; ++j) free(source[j]);
    free(buffers[0]); free(buffers[1]);
    return ok;
}

int main(void)
{
    static const GLuint counts[] = {0, 1, 2, 3, 4, 7, 16, 37};
    static const GLuint attributes[] = {1, 2, 3, 4, 5, 6, 17, 31};
    GLcontext *ctx[2] = {calloc(1, sizeof(GLcontext)), calloc(1, sizeof(GLcontext))};
    GLuint a, n, layout, stride, size, side, alias, comparisons = 0;
    int ok = 1;
    for (side = 0; side < 2; ++side) {
        if (!ctx[side]) return 1;
        ctx[side]->swtnl_context = calloc(1, sizeof(TNLcontext));
        if (!ctx[side]->swtnl_context) return 1;
    }
    for (n = 0; n < 256; ++n) _mesa_ubyte_to_float_color_tab[n] = n / 255.0f;
    for (a = 0; a < ARRAY_SIZE(attributes); ++a)
        for (n = 0; n < ARRAY_SIZE(counts); ++n)
            for (layout = 0; layout < 4; ++layout)
                for (stride = 0; stride < 3; ++stride)
                    for (size = 1; size <= 4; ++size) {
                        ok &= compare(ctx, attributes[a], counts[n], layout, stride, size, 0);
                        ++comparisons;
                    }
    /* Cover every specialized all-vector layout, plus scalar mixtures and
     * the larger fallback, with reads dependent on preceding writes. */
    for (a = 2; a <= 6; ++a)
        for (layout = 0; layout < 2; ++layout)
            for (alias = 1; alias <= 3; ++alias)
                for (n = 0; n < ARRAY_SIZE(counts); ++n) {
                    ok &= compare(ctx, a, counts[n], layout, 0, 4, alias);
                    ++comparisons;
                }
    for (side = 0; side < 2; ++side) {
        free(ctx[side]->swtnl_context);
        free(ctx[side]);
    }
    if (ok) printf("%u exact vertex-layout comparisons passed\n", comparisons);
    return !ok;
}
