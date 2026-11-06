/* Small context/array lifetimes; no allocation stress or memory limits. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#ifdef OSMESA_TEST_ALLOCATIONS
GLAPI GLint _mesa_test_live_buffers(void);
GLAPI GLint _mesa_test_buffer_refcount(GLuint);
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); return 1; } } while (0)

static PFNGLGENVERTEXARRAYSAPPLEPROC gen_arrays;
static PFNGLBINDVERTEXARRAYAPPLEPROC bind_array;
static PFNGLDELETEVERTEXARRAYSAPPLEPROC delete_arrays;
static PFNGLISVERTEXARRAYAPPLEPROC is_array;

int main(void)
{
    OSMesaContext observer;
    GLubyte pixels[64], other[64];
    GLfloat vertices[8] = {-1,-1, 1,-1, 1,1, -1,1};
    unsigned pass, i;
#ifdef OSMESA_TEST_ALLOCATIONS
    GLint baseline = _mesa_test_live_buffers();
#endif
    observer = OSMesaCreateContextExt(OSMESA_RGBA,0,0,0,NULL);
    CHECK(observer && OSMesaMakeCurrent(observer,pixels,GL_UNSIGNED_BYTE,4,4));
    gen_arrays=(PFNGLGENVERTEXARRAYSAPPLEPROC)OSMesaGetProcAddress("glGenVertexArraysAPPLE");
    bind_array=(PFNGLBINDVERTEXARRAYAPPLEPROC)OSMesaGetProcAddress("glBindVertexArrayAPPLE");
    delete_arrays=(PFNGLDELETEVERTEXARRAYSAPPLEPROC)OSMesaGetProcAddress("glDeleteVertexArraysAPPLE");
    is_array=(PFNGLISVERTEXARRAYAPPLEPROC)OSMesaGetProcAddress("glIsVertexArrayAPPLE");
    CHECK(gen_arrays && bind_array && delete_arrays && is_array);
    /* Deleting a batch must process every entry, including buffer refs. */
    {
        GLuint arrays[3];
        gen_arrays(3,arrays);
        for (i=0;i<3;i++) bind_array(arrays[i]);
        delete_arrays(3,arrays);
        for (i=0;i<3;i++) CHECK(!is_array(arrays[i]));
    }
    for (pass=0;pass<16;pass++) {
        GLuint buffers[2], arrays[3];
        OSMesaContext victim = OSMesaCreateContextExt(OSMESA_RGBA,0,0,0,observer);
        CHECK(victim && OSMesaMakeCurrent(victim,other,GL_UNSIGNED_BYTE,4,4));
        glGenBuffers(2,buffers);
        glBindBuffer(GL_ARRAY_BUFFER,buffers[0]);
        glBufferData(GL_ARRAY_BUFFER,sizeof(vertices),vertices,GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,buffers[0]);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,buffers[0]);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,buffers[0]);
        glVertexPointer(2,GL_FLOAT,0,NULL);
        glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT|GL_CLIENT_PIXEL_STORE_BIT);
        glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT|GL_CLIENT_PIXEL_STORE_BIT);
        gen_arrays(3,arrays);
        for (i=0;i<3;i++) {
            bind_array(arrays[i]);
            glBindBuffer(GL_ARRAY_BUFFER,buffers[1]);
            if (!i) glBufferData(GL_ARRAY_BUFFER,sizeof(vertices),vertices,GL_STATIC_DRAW);
            glVertexPointer(2,GL_FLOAT,0,NULL);
        }
        glDeleteBuffers(2,buffers);
        CHECK(glGetError()==GL_NO_ERROR);
        /* Exercise destruction both current and with another context current. */
        if (pass&1) CHECK(OSMesaMakeCurrent(observer,pixels,GL_UNSIGNED_BYTE,4,4));
        OSMesaDestroyContext(victim);
        CHECK(OSMesaMakeCurrent(observer,pixels,GL_UNSIGNED_BYTE,4,4));
#ifdef OSMESA_TEST_ALLOCATIONS
        CHECK(_mesa_test_live_buffers()==baseline+1); /* Only shared arrays. */
#endif
        for (i=0;i<3;i++) {
            GLint size=0;
            bind_array(arrays[i]);
            glBindBuffer(GL_ARRAY_BUFFER,0);
            /* Defaults in the shared array must survive its creator. */
            glVertexPointer(2,GL_FLOAT,0,vertices);
            glGetIntegerv(GL_VERTEX_ARRAY_SIZE,&size);
            CHECK(size==2);
        }
        delete_arrays(3,arrays);
        CHECK(glGetError()==GL_NO_ERROR);
#ifdef OSMESA_TEST_ALLOCATIONS
        CHECK(_mesa_test_live_buffers()==baseline);
#endif
    }
    /* Last-share teardown must release orphaned shared-array storage too. */
    {
        GLuint buffer,array;
        glGenBuffers(1,&buffer);glBindBuffer(GL_ARRAY_BUFFER,buffer);
        glBufferData(GL_ARRAY_BUFFER,sizeof(vertices),vertices,GL_STATIC_DRAW);
        gen_arrays(1,&array);bind_array(array);
        glVertexPointer(2,GL_FLOAT,0,NULL);glDeleteBuffers(1,&buffer);
        glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    }
    OSMesaDestroyContext(observer);
#ifdef OSMESA_TEST_ALLOCATIONS
    CHECK(_mesa_test_live_buffers()==baseline);
#endif
    puts("Context teardown, unpopped client state, shared arrays, and deleted buffers passed");
    return 0;
}
