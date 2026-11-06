/* Public-domain regression for clipped generic pixel and polygon spans. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; \
} } while (0)
int main(void)
{
    GLubyte framebuffer[4*4*4], pixels[6][8][4], result[4][4][4], stencil[4][4];
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
    PFNGLDEPTHBOUNDSEXTPROC bounds = (PFNGLDEPTHBOUNDSEXTPROC)
        OSMesaGetProcAddress("glDepthBoundsEXT");
    int x, y;
    CHECK(ctx && bounds && OSMesaMakeCurrent(ctx, framebuffer,
                                            GL_UNSIGNED_BYTE, 4, 4));
    for (y = 0; y < 6; y++) for (x = 0; x < 8; x++) {
        pixels[y][x][0] = x * 25; pixels[y][x][1] = y * 30;
        pixels[y][x][2] = 99; pixels[y][x][3] = 255;
    }
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ZERO);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS);
    bounds(0, 1); glEnable(GL_DEPTH_BOUNDS_TEST_EXT);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 7, ~0u);
    glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
    glEnable(GL_SCISSOR_TEST); glScissor(1, 1, 2, 2);
    glWindowPos2i(-2, -1);
    glDrawPixels(8, 6, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, result);
    glReadPixels(0, 0, 4, 4, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, stencil);
    CHECK(glGetError() == GL_NO_ERROR);
    for (y = 0; y < 4; y++) for (x = 0; x < 4; x++) {
        GLboolean inside = x >= 1 && x < 3 && y >= 1 && y < 3;
        CHECK(stencil[y][x] == (inside ? 7 : 0));
        if (inside) CHECK(!memcmp(result[y][x], pixels[y+1][x+2], 4));
        else CHECK(result[y][x][0] == 0 && result[y][x][1] == 0);
    }
    glDisable(GL_STENCIL_TEST); glDisable(GL_DEPTH_TEST);
    glDisable(GL_DEPTH_BOUNDS_TEST_EXT); glDisable(GL_BLEND);
    glShadeModel(GL_SMOOTH);
    glBegin(GL_QUADS);
    glColor3f(0, 0, 0); glVertex2f(-1, -1);
    glColor3f(1, 0, 0); glVertex2f(1, -1);
    glColor3f(1, 1, 0); glVertex2f(1, 1);
    glColor3f(0, 1, 0); glVertex2f(-1, 1);
    glEnd();
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, result);
    CHECK(glGetError() == GL_NO_ERROR);
    for (y = 1; y < 3; y++) for (x = 1; x < 3; x++) {
        CHECK(abs((int) result[y][x][0] - (x * 64 + 32)) <= 1);
        CHECK(abs((int) result[y][x][1] - (y * 64 + 32)) <= 1);
    }
    OSMesaDestroyContext(ctx);
    puts("clipped pixels, depth bounds, stencil, and smooth polygons passed");
    return 0;
}
