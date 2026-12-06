/* Inactive attributes must not retain display-list vertex storage.  Check
 * while the list is still alive so failure does not depend on freed memory
 * being recycled in a particular way. */
#include <stdio.h>

#include "OSMesa/gl.h"
#include "OSMesa/osmesa.h"
#include "main/mtypes.h"
#include "vbo/vbo_context.h"

enum { ImageSide = 32, Channels = 4, Cycles = 3, ListCount = 2 };

static void
compile_lines(GLuint list, int with_normal)
{
    /* More vertices than a store can hold forces several store lifetimes. */
    const int vertex_count = VBO_SAVE_BUFFER_SIZE;
    int i;
    glNewList(list, GL_COMPILE);
    glBegin(GL_LINE_STRIP);
    for (i = 0; i < vertex_count; i++) {
        if (with_normal)
            glNormal3f((i & 1) ? 0.5f : 0, 0, 1);
        glVertex3f((i & 1) ? 0.5f : -0.5f, 0, 0);
    }
    glEnd();
    glEndList();
}

int
main(void)
{
    unsigned char pixels[ImageSide * ImageSide * Channels];
    OSMesaContext context = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    struct vbo_context *vbo;
    GLuint list;
    int cycle, result = 0;
    if (!context)
        return 1;
    if (!OSMesaMakeCurrent(context, pixels, GL_UNSIGNED_BYTE,
                          ImageSide, ImageSide)) {
        OSMesaDestroyContext(context);
        return 1;
    }
    /* GLcontext is the first member of OSMesa's private context structure. */
    vbo = vbo_context((GLcontext *)context);
    glViewport(0, 0, ImageSide, ImageSide);
    list = glGenLists(ListCount);
    if (!list) {
        OSMesaDestroyContext(context);
        return 1;
    }
    for (cycle = 0; cycle < Cycles; cycle++) {
        compile_lines(list, 1);
        glCallList(list);
        compile_lines(list + 1, 0);
        glCallList(list + 1);
        /* Without a vertex program, generic14 aliases the legacy normal. */
        if (vbo->save.arrays[VERT_ATTRIB_GENERIC14].BufferObj !=
            vbo->currval[VBO_ATTRIB_NORMAL].BufferObj) {
            fprintf(stderr, "Inactive aliased normal retained geometry storage\n");
            result = 1;
        }
        glDeleteLists(list, ListCount);
        if (result)
            break;
    }
    glFinish();
    if (glGetError() != GL_NO_ERROR)
        result = 1;
    OSMesaDestroyContext(context);
    return result;
}
