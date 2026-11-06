/* Public-domain buffer API regression: only sixteen bytes are allocated. */
#define GL_GLEXT_PROTOTYPES
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)
int main(void)
{
    GLubyte pixels[4 * 4 * 4], data[16] = {1,2,3,4}, out[16];
    const GLintptr offsets[] = {INTPTR_MAX, INTPTR_MAX - 3, 17, -1, 16};
    const GLsizeiptr sizes[] = {INTPTR_MAX, 8, 0, 1, 1};
    GLuint buffer;
    unsigned i;
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    CHECK(ctx && OSMesaMakeCurrent(ctx, pixels, GL_UNSIGNED_BYTE, 4, 4));
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STATIC_DRAW);
    for (i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
        glBufferSubData(GL_ARRAY_BUFFER, offsets[i], sizes[i], data);
        CHECK(glGetError() == GL_INVALID_VALUE);
        memset(out, 0x5a, sizeof(out));
        glGetBufferSubData(GL_ARRAY_BUFFER, offsets[i], sizes[i], out);
        CHECK(glGetError() == GL_INVALID_VALUE && out[0] == 0x5a);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 16, 0, NULL);
    glGetBufferSubData(GL_ARRAY_BUFFER, 16, 0, NULL);
    CHECK(glGetError() == GL_NO_ERROR);
    glBufferSubData(GL_ARRAY_BUFFER, 15, 1, data);
    glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(out), out);
    CHECK(glGetError() == GL_NO_ERROR && out[15] == 1 && out[0] == 1);
    /* These offsets must not overflow while recording array bounds. */
    glVertexPointer(2, GL_FLOAT, 0, (void *) (uintptr_t) UINTPTR_MAX);
    glVertexPointer(2, GL_FLOAT, 0, (void *) (uintptr_t) INTPTR_MAX);
    CHECK(glGetError() == GL_NO_ERROR);
    glDeleteBuffers(1, &buffer);
    OSMesaDestroyContext(ctx);
    puts("buffer subdata boundaries and extreme offsets passed");
    return 0;
}
