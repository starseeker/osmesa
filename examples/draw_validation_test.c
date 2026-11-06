/* Public-domain validation tests. No large draws or allocations occur. */
#include "main/api_validate.h"
#include "main/context.h"
#include "main/state.h"
#include <limits.h>
#include <stdint.h>
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)
static GLenum error;
static unsigned maps;
static GLuint elements[4] = {0, 1, 2, 3};
void _mesa_error(GLcontext *ctx, GLenum value, const char *format, ...)
{ (void) ctx; (void) format; error = value; }
void _mesa_warning(GLcontext *ctx, const char *format, ...)
{ (void) ctx; (void) format; }
void _mesa_update_state(GLcontext *ctx) { (void) ctx; }
static void *map(GLcontext *ctx, GLenum target, GLenum access,
                 struct gl_buffer_object *obj)
{
    (void) ctx; (void) target; (void) access; (void) obj;
    maps++;
    return elements;
}
static GLboolean unmap(GLcontext *ctx, GLenum target,
                       struct gl_buffer_object *obj)
{ (void) ctx; (void) target; (void) obj; return GL_TRUE; }

int main(void)
{
    static GLcontext ctx;
    struct gl_array_object arrays = {0};
    struct gl_buffer_object buffer = {0};
    unsigned mode;
    ctx.Driver.CurrentExecPrimitive = PRIM_OUTSIDE_BEGIN_END;
    ctx.Driver.MapBuffer = map;
    ctx.Driver.UnmapBuffer = unmap;
    ctx.Array.ArrayObj = &arrays;
    ctx.Array.ElementArrayBufferObj = &buffer;
    arrays.Vertex.Enabled = GL_TRUE;
    ctx.Const.CheckArrayBounds = GL_TRUE;
    ctx.Array._MaxElement = 4;
    CHECK(_mesa_validate_DrawArrays(&ctx, GL_POINTS, 3, 1));
    CHECK(!_mesa_validate_DrawArrays(&ctx, GL_POINTS, 4, 1));
    CHECK(!_mesa_validate_DrawArrays(&ctx, GL_POINTS, INT_MAX, INT_MAX));
    CHECK(!_mesa_validate_DrawArrays(&ctx, GL_POINTS, -1, 1));
    CHECK(error == GL_INVALID_VALUE);
    ctx.Array._MaxElement = UINT_MAX;
    CHECK(_mesa_validate_DrawArrays(&ctx, GL_POINTS, INT_MAX, INT_MAX));
    ctx.Array._MaxElement = 4;
    buffer.Name = 1;
    buffer.Size = sizeof(elements);
    for (mode = 0; mode < 2; mode++) {
#define DRAW(n, t, off) (mode ? \
    _mesa_validate_DrawRangeElements(&ctx, GL_POINTS, 0, 3, n, t, \
                                    (const void *) (uintptr_t) (off)) : \
    _mesa_validate_DrawElements(&ctx, GL_POINTS, n, t, \
                                (const void *) (uintptr_t) (off)))
        CHECK(DRAW(3, GL_UNSIGNED_INT, 4));
        maps = 0;
        CHECK(!DRAW(4, GL_UNSIGNED_INT, 4));
        CHECK(!DRAW(INT_MAX, GL_UNSIGNED_INT, 0));
        CHECK(!DRAW(1 << 30, GL_UNSIGNED_INT, 0));
        CHECK(!DRAW(INT_MAX, GL_UNSIGNED_SHORT, 1));
        CHECK(!DRAW(1, GL_UNSIGNED_BYTE, UINTPTR_MAX));
        CHECK(!DRAW(1, GL_UNSIGNED_BYTE, sizeof(elements)));
        CHECK(maps == 0); /* Rejected before looking at index memory. */
        buffer.Pointer = elements;
        error = GL_NO_ERROR;
        CHECK(!DRAW(1, GL_UNSIGNED_BYTE, 0));
        CHECK(error == GL_INVALID_OPERATION && maps == 0);
        buffer.Pointer = NULL;
    }
    puts("draw ranges and index-buffer offsets passed");
    return 0;
}
