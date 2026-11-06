/* Public-domain pixel transfer regressions. Large strides touch two pages. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdint.h>
#include <limits.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; \
} } while (0)
static const GLubyte colors[8] = {255,0,0,255,0,255,0,255};

static int large_stride(void)
{
#ifndef _WIN32
    if (sizeof(void *) > 4) {
        size_t stride = (size_t) UINT64_C(4294967296);
        size_t page = (size_t) sysconf(_SC_PAGESIZE);
        GLubyte *data = (GLubyte *) mmap(NULL, stride + page, PROT_NONE,
                                        MAP_PRIVATE | MAP_ANON, -1, 0);
        GLubyte result[8];
        GLuint tex;
        if (data == MAP_FAILED) {
            puts("large-stride transfer skipped: no virtual address range");
            return 0;
        }
        CHECK(!mprotect(data, page, PROT_READ | PROT_WRITE));
        CHECK(!mprotect(data + stride, page, PROT_READ | PROT_WRITE));
        memcpy(data, colors, 4);
        memcpy(data + stride, colors + 4, 4);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 1 << 30);
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 2, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, data);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, result);
        CHECK(glGetError() == GL_NO_ERROR && !memcmp(result, colors, 8));
        glRasterPos2f(-1, -1);
        glDrawPixels(1, 2, GL_RGBA, GL_UNSIGNED_BYTE, data);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glReadPixels(0, 0, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, result);
        CHECK(glGetError() == GL_NO_ERROR && !memcmp(result, colors, 8));
        memset(data, 0, 4);
        memset(data + stride, 0, 4);
        glPixelStorei(GL_PACK_ROW_LENGTH, 1 << 30);
        glReadPixels(0, 0, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, data);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        CHECK(glGetError() == GL_NO_ERROR && !memcmp(data, colors, 4) &&
              !memcmp(data + stride, colors + 4, 4));
        glDeleteTextures(1, &tex);
        munmap(data, stride + page);
        puts("4GB-stride texture, draw, and read transfers passed (two pages)");
    }
#endif
    return 0;
}

int main(void)
{
    GLubyte framebuffer[2*2*4], result[8];
    GLuint buffer;
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
    CHECK(ctx && OSMesaMakeCurrent(ctx, framebuffer, GL_UNSIGNED_BYTE, 2, 2));
    CHECK(!large_stride());
    glRasterPos2f(-1, -1);
    glDrawPixels(1, 2, GL_RGBA, GL_UNSIGNED_BYTE, colors);
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
    glBufferData(GL_PIXEL_PACK_BUFFER, 4, NULL, GL_STREAM_READ);
    glPixelStorei(GL_PACK_INVERT_MESA, GL_TRUE);
    glReadPixels(0, 0, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    glBufferData(GL_PIXEL_PACK_BUFFER, 8, NULL, GL_STREAM_READ);
    glReadPixels(0, 0, 1, 2, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, 8, result);
    CHECK(glGetError() == GL_NO_ERROR && !memcmp(result, colors + 4, 4) &&
          !memcmp(result + 4, colors, 4));
    glPixelStorei(GL_PACK_INVERT_MESA, GL_FALSE);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
    glBufferData(GL_PIXEL_UNPACK_BUFFER, 1, colors, GL_STREAM_DRAW);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 7);
    glBitmap(2, 1, 0, 0, 0, 0, NULL);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 1, 1);
    glClearStencil(1);
    glClear(GL_STENCIL_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_INVERT_MESA, GL_TRUE);
    glBufferData(GL_PIXEL_PACK_BUFFER, 1, NULL, GL_STREAM_READ);
    glReadPixels(0, 0, 1, 2, GL_STENCIL_INDEX, GL_BITMAP, NULL);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    glBufferData(GL_PIXEL_PACK_BUFFER, 2, NULL, GL_STREAM_READ);
    glReadPixels(0, 0, 1, 2, GL_STENCIL_INDEX, GL_BITMAP, NULL);
    glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, 2, result);
    CHECK(glGetError() == GL_NO_ERROR && result[0] == 0 && result[1] == 0x80);
    glPixelStorei(GL_PACK_INVERT_MESA, GL_FALSE);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glDeleteBuffers(1, &buffer);
    {
        GLuint tex;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_3D, tex);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, INT_MAX);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, INT_MAX);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, INT_MAX);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA, 1, 1, 1, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, colors);
        CHECK(glGetError() == GL_INVALID_OPERATION);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA, 1, 1, 1, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, colors);
        glGetTexImage(GL_TEXTURE_3D, 0, GL_RGBA, GL_UNSIGNED_BYTE, result);
        CHECK(glGetError() == GL_NO_ERROR && !memcmp(result, colors, 4));
        glDeleteTextures(1, &tex);
    }
    OSMesaDestroyContext(ctx);
    puts("inverted PBO bounds and partial bitmap byte passed");
    return 0;
}
