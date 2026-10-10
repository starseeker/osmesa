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

#define GRID 128
#define SOURCE_CAPACITY (GRID * GRID * 6)
static GLuint source[SOURCE_CAPACITY], source_count, emitted, calls, vertex_limit;
static GLuint copied, closed, index_limit;
static GLubyte tags[(GRID + 1) * (GRID + 1)][5];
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
    if (!nr_prims || !ib->count || ib->count > index_limit ||
        ib->type != GL_UNSIGNED_INT)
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
            GLfloat v[4];
            const GLubyte *tag = (const GLubyte *) arrays[1]->Ptr +
                index * arrays[1]->StrideB;
            /* Packing the byte attribute leaves later positions unaligned. */
            memcpy(v, (const GLubyte *) arrays[0]->Ptr +
                   index * arrays[0]->StrideB, sizeof(v));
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
            if (memcmp(tag, tags[expected] + 1, 3))
                fail("split changed a padded byte attribute");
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
    static const GLuint index_limits[] = {8, 17, 32};
    static const GLenum types[] = {GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_UNSIGNED_INT};
    static const GLenum modes[] = {
        GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_TRIANGLES,
        GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN, GL_POLYGON, GL_QUADS, GL_QUAD_STRIP
    };
    GLcontext *ctx = calloc(1, sizeof(*ctx));
    struct gl_buffer_object buffer = {0};
    struct gl_client_array position = {0}, tag = {0}, constant = {0};
    const struct gl_client_array *arrays[VERT_ATTRIB_MAX];
    GLfloat (*vertices)[4] = malloc((GRID + 1) * (GRID + 1) * sizeof(*vertices));
    GLfloat current[4] = {0, 0, 0, 1};
    GLubyte bytes[129];
    GLushort shorts[129];
    GLuint i, l, t, c, primitive, pattern, e, v, cases = 0;
    if (!ctx || !vertices) return 1;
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
    tag = constant;
    tag.Size = 3;
    tag.Type = GL_UNSIGNED_BYTE;
    tag.Ptr = tags[0] + 1;
    tag.StrideB = tag.Stride = sizeof(tags[0]);
    tag.Enabled = GL_TRUE;
    tag.Normalized = GL_TRUE;
    arrays[1] = &tag;
    for (i = 0; i < (GRID + 1) * (GRID + 1); ++i) {
        vertices[i][0] = (GLfloat) i;
        vertices[i][1] = -(GLfloat) i;
        vertices[i][2] = .5f;
        vertices[i][3] = 1;
        tags[i][0] = tags[i][4] = 0xcd;
        tags[i][1] = (GLubyte) i;
        tags[i][2] = (GLubyte) (i >> 8);
        tags[i][3] = (GLubyte) (i ^ 0xa5);
    }
    /* Cover cache hits, misses and mixed reuse with independent limits. */
    for (pattern = 0; pattern < 3; ++pattern) {
        for (i = 0; i < 129; ++i) {
            source[i] = pattern == 0 ? i % 3 : pattern == 1 ? i :
                (i % 5 == 0 ? 7 : (i * 13 + 7) % 37);
            bytes[i] = (GLubyte) source[i];
            shorts[i] = (GLushort) source[i];
        }
        for (primitive = 0; primitive < sizeof(modes)/sizeof(modes[0]); ++primitive)
        for (e = 0; e < sizeof(index_limits)/sizeof(index_limits[0]); ++e)
        for (v = 0; v < 2; ++v)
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
            index_limit = limit.max_indices = index_limits[e];
            /* Independently limit the packed vertex bytes, including
             * the second attribute, as well as vertex/index counts. */
            limit.max_vb_size = v ? 12 * (sizeof(vertices[0]) + 3) : ~0u;
            if (v && vertex_limit > 12) vertex_limit = 12;
            emitted = calls = copied = closed = 0;
            vbo_split_copy(ctx, arrays, &prim, 1, &ib, check_draw, &limit);
            if (emitted != source_count || (!calls != !source_count))
                fail("missing vertices or unexpected empty draw");
            if (closed != (mode == GL_LINE_LOOP && prim.count != 0))
                fail("missing line-loop closing edge");
            ++cases;
        }
    }

    /* A regular indexed mesh should reuse nearby rows instead of copying
     * each shared vertex several times because its index shares low bits
     * with a neighbor. The bound permits batch seams and hash collisions;
     * it does not prescribe a cache size or a particular hash function. */
    {
        struct _mesa_prim prim = {0};
        struct _mesa_index_buffer ib = {0};
        struct split_limits limit = {0};
        GLuint x, y, n = 0;
        for (y = 0; y < GRID; ++y)
            for (x = 0; x < GRID; ++x) {
                const GLuint a = y * (GRID + 1) + x;
                source[n++] = a;
                source[n++] = a + 1;
                source[n++] = a + GRID + 2;
                source[n++] = a;
                source[n++] = a + GRID + 2;
                source[n++] = a + GRID + 1;
            }
        source_count = prim.count = ib.count = n;
        mode = prim.mode = GL_TRIANGLES;
        prim.begin = prim.end = prim.indexed = GL_TRUE;
        ib.type = GL_UNSIGNED_INT;
        ib.obj = &buffer;
        ib.ptr = source;
        vertex_limit = limit.max_verts = 3000;
        index_limit = limit.max_indices = 65536;
        limit.max_vb_size = ~0u;
        emitted = calls = copied = closed = 0;
        vbo_split_copy(ctx, arrays, &prim, 1, &ib, check_draw, &limit);
        if (emitted != n || copied > 20000 || calls > 8)
            fail("indexed mesh lost vertices or repeatedly copied nearby rows");
        printf("Split mesh: %u indices, %u copied vertices, %u draws\n", n, copied, calls);
        ++cases;
    }
    free(vertices);
    free(ctx);
    printf("Split ranges: %u cases passed\n", cases);
    return 0;
}
