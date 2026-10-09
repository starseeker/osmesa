/* SPDX-License-Identifier: MIT
 * Check the production splitter's draw ranges against the indices it emits.
 * Also verify that splitting preserves the ordered vertex payloads, including
 * repeated indices, cache collisions, small limits and empty draws.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "main/mtypes.h"
#include "vbo/vbo_split.h"

static GLuint source[129], emitted, calls, vertex_limit;
static GLenum mode;

static void
fail(const char *message)
{
    fprintf(stderr, "split range: %s\n", message);
    exit(1);
}

static void
check_draw(GLcontext *ctx, const struct gl_client_array **arrays,
           const struct _mesa_prim *prims, GLuint nr_prims,
           const struct _mesa_index_buffer *ib, GLuint min_index,
           GLuint max_index)
{
    const GLuint *indices = ib->ptr;
    GLuint i, j, largest = 0;
    (void) ctx;
    if (!nr_prims || !ib->count || ib->type != GL_UNSIGNED_INT)
        fail("missing emitted primitive or index data");
    for (i = 0; i < ib->count; ++i)
        if (indices[i] > largest) largest = indices[i];
    if (min_index != 0 || max_index != largest || max_index >= vertex_limit)
        fail("inclusive range contains an unemitted vertex");
    for (i = 0; i < nr_prims; ++i) {
        const struct _mesa_prim *p = prims + i;
        if (p->mode != mode || p->start + p->count > ib->count)
            fail("invalid primitive range or mode");
        for (j = 0; j < p->count; ++j) {
            const GLuint index = indices[p->start + j];
            const GLfloat *v = (const GLfloat *)
                ((const GLubyte *) arrays[0]->Ptr + index * arrays[0]->StrideB);
            if (emitted >= 129 || v[0] != (GLfloat) source[emitted] ||
                v[1] != -(GLfloat) source[emitted] || v[2] != .5f || v[3] != 1)
                fail("split changed an indexed vertex payload");
            ++emitted;
        }
    }
    ++calls;
}

int main(void)
{
    static const GLuint counts[] = {0, 1, 2, 3, 4, 5, 6, 7, 15, 16, 17,
                                    63, 64, 65, 129};
    static const GLuint limits[] = {8, 17, 64};
    static const GLenum types[] = {GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_UNSIGNED_INT};
    GLcontext *ctx = calloc(1, sizeof(*ctx));
    struct gl_buffer_object buffer = {0};
    struct gl_client_array position = {0}, constant = {0};
    const struct gl_client_array *arrays[VERT_ATTRIB_MAX];
    GLfloat vertices[37][4], current[4] = {0, 0, 0, 1};
    GLubyte bytes[129];
    GLushort shorts[129];
    GLuint i, l, t, c, primitive, cases = 0;
    if (!ctx) return 1;
    ctx->Array.NullBufferObj = &buffer;
    constant.Size = 4;
    constant.Type = GL_FLOAT;
    constant.Ptr = (const GLubyte *) current;
    constant.BufferObj = &buffer;
    for (i = 0; i < VERT_ATTRIB_MAX; ++i) arrays[i] = &constant;
    position = constant;
    position.Ptr = (const GLubyte *) vertices;
    position.StrideB = position.Stride = sizeof(vertices[0]);
    position.Enabled = GL_TRUE;
    arrays[0] = &position;
    for (i = 0; i < 37; ++i) {
        vertices[i][0] = (GLfloat) i;
        vertices[i][1] = -(GLfloat) i;
        vertices[i][2] = .5f;
        vertices[i][3] = 1;
    }
    for (i = 0; i < 129; ++i) {
        source[i] = i % 5 == 0 ? 7 : (i * 13 + 7) % 37;
        bytes[i] = (GLubyte) source[i];
        shorts[i] = (GLushort) source[i];
    }
    for (primitive = 0; primitive < 2; ++primitive)
        for (l = 0; l < sizeof(limits)/sizeof(limits[0]); ++l)
            for (t = 0; t < sizeof(types)/sizeof(types[0]); ++t)
                for (c = 0; c < sizeof(counts)/sizeof(counts[0]); ++c) {
                    struct _mesa_prim prim = {0};
                    struct _mesa_index_buffer ib = {0};
                    struct split_limits limit = {0};
                    mode = primitive ? GL_TRIANGLES : GL_POINTS;
                    prim.mode = mode;
                    prim.begin = prim.end = prim.indexed = GL_TRUE;
                    prim.count = primitive ? counts[c] - counts[c] % 3 : counts[c];
                    ib.type = types[t];
                    ib.count = prim.count;
                    ib.obj = &buffer;
                    ib.ptr = t == 0 ? (const void *) bytes :
                             t == 1 ? (const void *) shorts : (const void *) source;
                    vertex_limit = limit.max_verts = limits[l];
                    limit.max_indices = 32;
                    limit.max_vb_size = ~0u;
                    emitted = calls = 0;
                    vbo_split_copy(ctx, arrays, &prim, 1, &ib, check_draw, &limit);
                    if (emitted != prim.count || (!calls != !prim.count))
                        fail("missing vertices or unexpected empty draw");
                    ++cases;
                }
    free(ctx);
    printf("Split ranges: %u cases passed\n", cases);
    return 0;
}
