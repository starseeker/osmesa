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

static GLuint source[129], source_count, emitted, calls, vertex_limit;
static GLuint copied, closed;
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
    copied += max_index + 1;
    for (i = 0; i < nr_prims; ++i) {
        const struct _mesa_prim *p = prims + i;
        const GLenum output_mode = mode == GL_LINE_LOOP ? GL_LINE_STRIP : mode;
        const GLuint previous = emitted;
        GLuint prefix = 0;
        if (p->mode != output_mode || p->start + p->count > ib->count)
            fail("invalid primitive range or mode");
        if (p->begin != (previous == 0))
            fail("split lost the primitive's begin flag");
        /* Continuations repeat the previous edge, or the fan's anchor and
         * previous vertex. Check those copies too, without advancing the
         * source stream twice. Triangle/quad strips must retain parity. */
        if (previous) {
            if (mode == GL_LINE_STRIP || mode == GL_LINE_LOOP) prefix = 1;
            if (mode == GL_TRIANGLE_STRIP || mode == GL_QUAD_STRIP ||
                mode == GL_TRIANGLE_FAN || mode == GL_POLYGON) prefix = 2;
            if ((mode == GL_TRIANGLE_STRIP || mode == GL_QUAD_STRIP) &&
                (previous & 1)) fail("strip restart changed primitive winding");
        }
        for (j = 0; j < p->count; ++j) {
            const GLuint index = indices[p->start + j];
            GLuint expected;
            const GLfloat *v = (const GLfloat *)
                ((const GLubyte *) arrays[0]->Ptr + index * arrays[0]->StrideB);
            if (j < prefix) {
                expected = (mode == GL_TRIANGLE_FAN || mode == GL_POLYGON) ?
                    (j ? source[previous - 1] : source[0]) :
                    source[previous - prefix + j];
            } else if (mode == GL_LINE_LOOP && emitted == source_count) {
                expected = source[0];
                if (++closed != 1) fail("line loop closed more than once");
            } else {
                if (emitted >= source_count) fail("split added a source vertex");
                expected = source[emitted++];
            }
            if (v[0] != (GLfloat) expected ||
                v[1] != -(GLfloat) expected || v[2] != .5f || v[3] != 1)
                fail("split changed an indexed vertex payload");
        }
        if (p->end != (emitted == source_count))
            fail("split lost the primitive's end flag");
    }
    ++calls;
}

int main(void)
{
    static const GLuint counts[] = {0, 1, 2, 3, 4, 5, 6, 7, 15, 16, 17,
                                    63, 64, 65, 129};
    static const GLuint limits[] = {8, 17, 64};
    static const GLenum types[] = {GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_UNSIGNED_INT};
    static const GLenum modes[] = {
        GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_TRIANGLES,
        GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN, GL_POLYGON, GL_QUADS, GL_QUAD_STRIP
    };
    GLcontext *ctx = calloc(1, sizeof(*ctx));
    struct gl_buffer_object buffer = {0};
    struct gl_client_array position = {0}, constant = {0};
    const struct gl_client_array *arrays[VERT_ATTRIB_MAX];
    GLfloat vertices[37][4];
    GLfloat current[4] = {0, 0, 0, 1};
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
    for (primitive = 0; primitive < sizeof(modes)/sizeof(modes[0]); ++primitive)
        for (l = 0; l < sizeof(limits)/sizeof(limits[0]); ++l)
            for (t = 0; t < sizeof(types)/sizeof(types[0]); ++t)
                for (c = 0; c < sizeof(counts)/sizeof(counts[0]); ++c) {
                    struct _mesa_prim prim = {0};
                    struct _mesa_index_buffer ib = {0};
                    struct split_limits limit = {0};
                    GLuint first, increment;
                    mode = modes[primitive];
                    prim.mode = mode;
                    prim.begin = prim.end = prim.indexed = GL_TRUE;
                    (void) split_prim_inplace(mode, &first, &increment);
                    if (mode == GL_LINE_LOOP) first = 2;
                    prim.count = counts[c] >= first ? counts[c] - counts[c] % increment : 0;
                    source_count = (mode == GL_TRIANGLE_FAN || mode == GL_POLYGON) &&
                        prim.count < 3 ? 0 : prim.count;
                    ib.type = types[t];
                    ib.count = prim.count;
                    ib.obj = &buffer;
                    ib.ptr = t == 0 ? (const void *) bytes :
                             t == 1 ? (const void *) shorts : (const void *) source;
                    vertex_limit = limit.max_verts = limits[l];
                    limit.max_indices = 32;
                    limit.max_vb_size = ~0u;
                    emitted = calls = copied = closed = 0;
                    vbo_split_copy(ctx, arrays, &prim, 1, &ib, check_draw, &limit);
                    if (emitted != source_count || (!calls != !source_count))
                        fail("missing vertices or unexpected empty draw");
                    if (closed != (mode == GL_LINE_LOOP && prim.count != 0))
                        fail("missing line-loop closing edge");
                    ++cases;
                }

    free(ctx);
    printf("Split ranges: %u cases passed\n", cases);
    return 0;
}
