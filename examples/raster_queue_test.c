/* SPDX-License-Identifier: MIT
 * Public rendering comparisons plus private dispatch counters: require real
 * deferral across draws, then check barriers before reads/resource changes.
 * The shared span fixture covers captured state, derivatives and fallbacks.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include "glheader.h"
#include "s_context.h"
#include "s_compact.h"
#include "OSMesa/osmesa.h"
#include "vbo/vbo_context.h"
#include "tnl/t_context.h"
#include "swrast_setup/ss_context.h"

static unsigned long long queued_batches;
static unsigned peak_batches;
static unsigned long long parallel_drains, parallel_jobs;
static unsigned long long owned_vertex_batches;
static unsigned long long fused_prepared_batches;
#ifndef RASTER_REQUIRE_WORKERS
#define RASTER_REQUIRE_WORKERS 0
#endif

static void checked_destroy(OSMesaContext osmesa)
{
    const GLcontext *context = (const GLcontext *) osmesa;
    const SWcontext *sw = SWRAST_CONTEXT(context);
    queued_batches += sw->RasterQueuedBatches;
    parallel_drains += sw->RasterParallelDrains;
    parallel_jobs += sw->RasterParallelJobs;
    owned_vertex_batches += sw->RasterOwnedVertexBatches;
    fused_prepared_batches += SWSETUP_CONTEXT(context)->FusedPreparedEmitBatches;
    if (SWSETUP_CONTEXT(context)->FusedPreparedEmitDisabled &&
        SWSETUP_CONTEXT(context)->FusedPreparedEmitBatches) abort();
    if (sw->RasterVertexStorage) abort();
    if (sw->RasterQueuePeak > peak_batches) peak_batches = sw->RasterQueuePeak;
    OSMesaDestroyContext(osmesa);
}

#define PACKET_WIDE_EDGE 41.25f
/* Reading after every draw would hide a queue which never defers any work. */
#define PACKET_DRAW_FINGERPRINTS 0
#define OSMesaDestroyContext checked_destroy
#define main span_test_main
#include "shader_span_test.c"
#undef main
#undef OSMesaDestroyContext

enum barrier {
    FINISH, FLUSH, READ, COLOR_POINTER, DEPTH_POINTER, CLEAR, CLASSIC,
    LINE, POINT, DISCARD, ROW_LENGTH, ROW_ALIAS, Y_UP, UNBIND, SWITCH, REBIND, SEPARATE, END_QUERY,
    BEGIN_QUERY, DESTROY, CAPACITY, COPY_PIXELS, DRAW_PIXELS, BITMAP,
    TEX_READ, TEX_SUBIMAGE, TEX_REPLACE, TEX_DELETE, RB_STORAGE, RB_DELETE,
    FB_DETACH, FB_DELETE, FB_BIND, MIPMAP, BLIT, FB_DESTROY, BARRIER_COUNT
};
static const char *barrier_names[] = {
    "finish", "flush", "read", "color pointer", "depth pointer", "clear",
    "classic triangle", "line", "point", "discard", "row length", "overlapping rows", "y orientation",
    "unbind", "switch", "rebind", "separate buffers", "end query", "begin query", "destroy",
    "capacity", "copy pixels", "draw pixels", "bitmap", "texture read",
    "texture subimage", "texture replace", "texture delete", "storage",
    "renderbuffer delete", "attachment detach", "framebuffer delete",
    "framebuffer bind", "mipmap", "blit", "last FBO context"
};

static void queue_option(int enabled)
{
#ifdef _WIN32
    _putenv_s("OSMESA_RASTER_QUEUE", enabled ? "1" : "0");
    if (RASTER_REQUIRE_WORKERS) _putenv_s("OSMESA_RASTER_WORKERS", enabled ? "4" : "0");
#else
    setenv("OSMESA_RASTER_QUEUE", enabled ? "1" : "0", 1);
    if (RASTER_REQUIRE_WORKERS) setenv("OSMESA_RASTER_WORKERS", enabled ? "4" : "0", 1);
#endif
}

static void queue_triangle(GLuint p, unsigned draw)
{
    GLfloat xy[3][4] = {{-.9f, -.8f, 0, 1}, {.85f, -.7f, 0, 1}, {-.6f, .9f, 0, 1}};
    GLfloat input[3][4] = {{.2f,.4f,.6f,.3f}, {.8f,.3f,.5f,.5f}, {.7f,.9f,.1f,.7f}};
    const GLuint elements[] = {0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0,1,2};
    unsigned i;
    glUseProgram(p);
    glUniform1f(glGetUniformLocation(p, "gain"), .5f + .03f * (draw % 9));
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(.01f * (draw % 5), 0, -.01f * (draw % 50));
    glVertexPointer(4, GL_FLOAT, 0, xy);
    glTexCoordPointer(4, GL_FLOAT, 0, input);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    /* Reuse is required by coordinate preparation's cost proof. */
    /* Keep vertex reuse while exercising every remainder of four indices. */
    glDrawElements(GL_TRIANGLES, 6 + 3 * (draw % 5), GL_UNSIGNED_INT, elements);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    /* A queued draw must own both arrays before this stack frame disappears. */
    for (i=0; i<sizeof(xy); ++i) ((volatile unsigned char *)xy)[i] = 0xff;
    for (i=0; i<sizeof(input); ++i) ((volatile unsigned char *)input)[i] = 0xff;
}

static GLuint queue_program(void)
{
    GLuint p = glCreateProgram();
    /* Keep the resulting color unchanged while uniform control swaps the
     * live components of two generic vectors. Both vectors remain present
     * and their combined live-component count is fixed, so captured input
     * lists must retain the component mapping rather than just the mask. */
    GLuint vs = compile(GL_VERTEX_SHADER,
        "varying vec3 a; varying vec3 b; varying vec4 v; void main() {"
        "gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex;"
        "a = gl_MultiTexCoord0.xyz; b = gl_MultiTexCoord0.yxz;"
        "v = gl_MultiTexCoord0; }");
    GLuint fs = compile(GL_FRAGMENT_SHADER,
        "varying vec3 a; varying vec3 b; varying vec4 v; uniform float gain;"
        "void main() { vec4 c;"
        "if (gain > .6) c = vec4(a.xy, b.z, v.w);"
        "else c = vec4(b.yx, a.z, v.w); gl_FragColor = c * gain; }");
    GLint ok;
    glAttachShader(p,vs); glAttachShader(p,fs); glLinkProgram(p);
    glDeleteShader(vs); glDeleteShader(fs);
    glGetProgramiv(p,GL_LINK_STATUS,&ok);
    return ok ? p : 0;
}

static int barrier_run(enum barrier test, int floating, int queued,
                       struct snapshot *result, void *raw)
{
    const GLenum type = floating ? GL_FLOAT : GL_UNSIGNED_BYTE;
    const size_t bytes = PIXELS * 4 * (floating ? sizeof(GLfloat) : 1);
    void *pixels = calloc(1, bytes), *other = calloc(1, bytes);
    GLfloat *image = calloc(PIXELS * 4, sizeof(GLfloat));
    OSMesaContext ctx, shared;
    GLuint p, query, fb = 0, tex = 0, depth = 0;
    SWcontext *sw;
    GLcontext *context;
    unsigned i, pending, draws = test == CAPACITY ? 270 : 8;
    GLint w, h, value;
    void *pointer;
    int fbo = test >= TEX_READ;
    queue_option(queued);
    ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
    shared = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, ctx);
    if (!pixels || !other || !image || !ctx || !shared ||
        !OSMesaMakeCurrent(ctx, pixels, type, WIDTH, HEIGHT)) return 1;
    context = (GLcontext *) ctx;
    sw = SWRAST_CONTEXT(context);
    if (test == ROW_ALIAS) OSMesaPixelStore(OSMESA_ROW_LENGTH, WIDTH/2);
    p = queue_program();
    if (!p) return 1;
    if (fbo) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, floating ? GL_RGBA32F_ARB : GL_RGBA8,
                     WIDTH, HEIGHT, 0, GL_RGBA, GL_FLOAT, image);
        glGenFramebuffersEXT(1, &fb);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT,
                                  GL_TEXTURE_2D, tex, 0);
        glGenRenderbuffersEXT(1, &depth);
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, depth);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH_COMPONENT24, WIDTH, HEIGHT);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT,
                                      GL_RENDERBUFFER_EXT, depth);
        if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT)
            return 1;
    }
    glViewport(0, 0, WIDTH, HEIGHT);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glClearColor(.1f, .2f, .3f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glGenQueries(1, &query);
    if (test != BEGIN_QUERY) glBeginQuery(GL_SAMPLES_PASSED, query);
    for (i = 0; i < draws; ++i) queue_triangle(p, i);
    pending = sw->RasterQueueCount;
    if (queued && SWRAST_PREPARED_COMPACT_COORDS &&
        (pending < 2 || sw->RasterQueuePeak > 256 || sw->RasterQueueBytes > 16u*1024u*1024u ||
         (test == CAPACITY && !sw->RasterQueueDrains))) {
        fprintf(stderr, "%s: did not retain a bounded cross-draw queue (%u)\n",
                barrier_names[test], pending);
        return 1;
    }
    /* Changing/destroying the source shader must not drain or alter captures. */
    glUniform1f(glGetUniformLocation(p, "gain"), 99);
    glDeleteProgram(p);
    glUseProgram(0);
    if (sw->RasterQueueCount != pending) return 1;
    switch (test) {
    case FINISH: glFinish(); break;
    case FLUSH: case CAPACITY: glFlush(); break;
    case READ: glReadPixels(0,0,WIDTH,HEIGHT,GL_RGBA,GL_FLOAT,image); break;
    case COLOR_POINTER: OSMesaGetColorBuffer(ctx,&w,&h,&value,&pointer); break;
    case DEPTH_POINTER: OSMesaGetDepthBuffer(ctx,&w,&h,&value,&pointer); break;
    case CLEAR: glClear(GL_COLOR_BUFFER_BIT); break;
    case CLASSIC: case LINE: case POINT:
    {
        const GLfloat xyz[][3] = {{-.9f,-.8f,-.9f},{.85f,-.7f,-.9f},{-.6f,.9f,-.9f}};
        glColor4f(.9f,.1f,.2f,.7f);
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(3,GL_FLOAT,0,xyz);
        glDrawArrays(test == CLASSIC ? GL_TRIANGLES : test == LINE ? GL_LINES : GL_POINTS,
                     0,test == CLASSIC ? 3 : 2);
        glDisableClientState(GL_VERTEX_ARRAY); break;
    }
    case ROW_LENGTH: OSMesaPixelStore(OSMESA_ROW_LENGTH, WIDTH); break;
    case ROW_ALIAS: glFinish(); break;
    case DISCARD:
        p = program(9); queue_triangle(p,0);
        glUseProgram(0); glDeleteProgram(p); break;
    case Y_UP: OSMesaPixelStore(OSMESA_Y_UP, 0); break;
    case UNBIND:
        OSMesaMakeCurrent(NULL,NULL,GL_UNSIGNED_BYTE,0,0);
        if (sw->RasterQueueCount) return 1;
        OSMesaMakeCurrent(ctx,pixels,type,WIDTH,HEIGHT); break;
    case SWITCH:
        OSMesaMakeCurrent(shared,other,type,WIDTH,HEIGHT);
        if (sw->RasterQueueCount) return 1;
        OSMesaMakeCurrent(ctx,pixels,type,WIDTH,HEIGHT); break;
    case REBIND: OSMesaMakeCurrent(ctx,other,type,WIDTH,HEIGHT); break;
    case SEPARATE:
        OSMesaMakeCurrentSeparate(ctx,pixels,WIDTH,HEIGHT,other,WIDTH,HEIGHT,type); break;
    case END_QUERY: glEndQuery(GL_SAMPLES_PASSED); break;
    case BEGIN_QUERY: glBeginQuery(GL_SAMPLES_PASSED,query); break;
    case DESTROY: case FB_DESTROY:
        checked_destroy(shared); shared = NULL;
        checked_destroy(ctx); ctx = NULL;
        memcpy(raw,pixels,bytes);
        free(pixels); free(other); free(image);
        return 0;
    case COPY_PIXELS:
        glRasterPos2f(-1,-1); glCopyPixels(10,10,16,16,GL_COLOR); break;
    case DRAW_PIXELS:
        glRasterPos2f(-1,-1); glDrawPixels(8,8,GL_RGBA,GL_FLOAT,image); break;
    case BITMAP: {
        const GLubyte bits[] = {0xff};
        glRasterPos2f(-1,-1); glBitmap(8,1,0,0,0,0,bits); break;
    }
    case TEX_READ: glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_FLOAT,image); break;
    case TEX_SUBIMAGE: glTexSubImage2D(GL_TEXTURE_2D,0,0,0,1,1,GL_RGBA,GL_FLOAT,image); break;
    case TEX_REPLACE:
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,WIDTH/2,HEIGHT/2,0,GL_RGBA,GL_FLOAT,image); break;
    case TEX_DELETE: glDeleteTextures(1,&tex); tex = 0; break;
    case RB_STORAGE:
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT,GL_DEPTH_COMPONENT16,WIDTH,HEIGHT); break;
    case RB_DELETE: glDeleteRenderbuffersEXT(1,&depth); depth = 0; break;
    case FB_DETACH:
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT,GL_COLOR_ATTACHMENT0_EXT,GL_TEXTURE_2D,0,0); break;
    case FB_DELETE: glDeleteFramebuffersEXT(1,&fb); fb = 0; break;
    case FB_BIND: glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,0); break;
    case MIPMAP: glGenerateMipmapEXT(GL_TEXTURE_2D); break;
    case BLIT: {
        PFNGLBLITFRAMEBUFFEREXTPROC blit =
            (PFNGLBLITFRAMEBUFFEREXTPROC) OSMesaGetProcAddress("glBlitFramebufferEXT");
        if (!blit) return 1;
        blit(0,0,8,8,WIDTH-8,HEIGHT-8,WIDTH,HEIGHT,GL_COLOR_BUFFER_BIT,GL_NEAREST); break;
    }
    default: return 1;
    }
    if (sw->RasterQueueCount || (queued && SWRAST_PREPARED_COMPACT_COORDS &&
        sw->RasterSnapshotBatches != sw->RasterQueuedBatches)) {
        fprintf(stderr,"%s: pending work survived its barrier\n",barrier_names[test]);
        return 1;
    }
    if (test == ROW_ALIAS && sw->RasterParallelDrains) return 1;
    if (test != END_QUERY) glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query,GL_QUERY_RESULT,&result->samples);
    glDeleteQueries(1,&query);
    /* Texture reads observe completed FBO rendering even after detachment.
     * Resizing/deleting storage is checked by query results and sanitizers. */
    if (fbo) {
        if (tex && test != TEX_REPLACE) glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_FLOAT,result->rgba);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,0);
    } else if (test != REBIND && test != SEPARATE) {
        glReadPixels(0,0,WIDTH,HEIGHT,GL_RGBA,GL_FLOAT,result->rgba);
        glReadPixels(0,0,WIDTH,HEIGHT,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,result->depth);
        glReadPixels(0,0,WIDTH,HEIGHT,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,result->stencil);
    }
    memcpy(raw,pixels,bytes);
    if (glGetError() != GL_NO_ERROR) {
        fprintf(stderr,"%s: GL error\n",barrier_names[test]); return 1;
    }
    if (fb) glDeleteFramebuffersEXT(1,&fb);
    if (tex) glDeleteTextures(1,&tex);
    if (depth) glDeleteRenderbuffersEXT(1,&depth);
    checked_destroy(shared);
    checked_destroy(ctx);
    free(pixels); free(other); free(image);
    return 0;
}

/* A client color buffer may legally be the context's own depth allocation.
 * Opposite Y directions make distinct logical rows share physical bytes. */
static int depth_alias_run(int queued, int yup, void *raw, GLuint *samples)
{
    GLubyte *initial = calloc(PIXELS, 4);
    OSMesaContext ctx;
    GLcontext *context;
    GLuint p, query, i;
    GLint w, h, bpp;
    void *storage;
    int failed;
    queue_option(queued);
    ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, NULL);
    if (!ctx || !initial ||
        !OSMesaMakeCurrent(ctx, initial, GL_UNSIGNED_BYTE, WIDTH, HEIGHT) ||
        !OSMesaGetDepthBuffer(ctx, &w, &h, &bpp, &storage) || bpp != 4 ||
        !OSMesaMakeCurrent(ctx, storage, GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) return 1;
    context = (GLcontext *) ctx;
    OSMesaPixelStore(OSMESA_Y_UP, yup);
    glViewport(0, 0, WIDTH, HEIGHT);
    glClearColor(.1f, .2f, .3f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    p = queue_program();
    if (!p) return 1;
    glGenQueries(1, &query);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    for (i = 0; i < 8; ++i) queue_triangle(p, i);
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, samples);
    memcpy(raw, storage, PIXELS * 4);
    failed = glGetError() != GL_NO_ERROR ||
        SWRAST_CONTEXT(context)->RasterParallelDrains != 0;
    glDeleteQueries(1, &query);
    glUseProgram(0);
    glDeleteProgram(p);
    checked_destroy(ctx);
    free(initial);
    return failed;
}

static vbo_draw_func saved_draw_prims;

/* Exercise the existing driver's multi-group contract through the real TNL
 * pipeline. The public multi-draw entry currently submits each group alone,
 * so use its internal representation to keep 300 groups in one vertex buffer.
 * A queue drain at group 256 must not release the producer's storage. */
static void shared_draw_prims(GLcontext *ctx, const struct gl_client_array **arrays,
    const struct _mesa_prim *prims, GLuint nr, const struct _mesa_index_buffer *ib,
    GLuint first, GLuint last)
{
    struct _mesa_prim groups[300];
    GLuint i;
    if (nr != 1 || prims[0].count % 300) abort();
    for (i = 0; i < 300; ++i) {
        groups[i] = prims[0];
        groups[i].count = prims[0].count / 300;
        groups[i].start += i * groups[i].count;
    }
    saved_draw_prims(ctx, arrays, groups, 300, ib, first, last);
}

static int shared_vertices_run(int floating, int queued, int large, struct snapshot *result)
{
    const GLuint records = large ? 60000 : 9, perGroup = large ? 600 : 6;
    const size_t bytes = PIXELS * 4 * (floating ? sizeof(GLfloat) : 1);
    GLfloat (*xy)[4] = calloc(records, sizeof(*xy)), (*input)[4] = calloc(records, sizeof(*input));
    GLuint *indices = malloc(300 * perGroup * sizeof(*indices));
    void *pixels = calloc(1, bytes);
    OSMesaContext osmesa;
    GLcontext *ctx;
    SWcontext *sw;
    GLubyte *original;
    GLuint p, query, i, c;
    queue_option(queued);
#ifdef _WIN32
    _putenv_s("OSMESA_VERTEX_BATCH_SIZE", "65536");
#else
    setenv("OSMESA_VERTEX_BATCH_SIZE", "65536", 1);
#endif
    osmesa = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
#ifdef _WIN32
    _putenv_s("OSMESA_VERTEX_BATCH_SIZE", "");
#else
    unsetenv("OSMESA_VERTEX_BATCH_SIZE");
#endif
    if (!xy || !input || !indices || !pixels || !osmesa ||
        !OSMesaMakeCurrent(osmesa, pixels, floating ? GL_FLOAT : GL_UNSIGNED_BYTE, WIDTH, HEIGHT))
        return 1;
    ctx = (GLcontext *) osmesa;
    sw = SWRAST_CONTEXT(ctx);
    original = TNL_CONTEXT(ctx)->clipspace.vertex_buf;
    for (i = 0; i < records; ++i) {
        xy[i][3] = 1;
        for (c = 0; c < 4; ++c) input[i][c] = .25f + .125f * c;
    }
    for (i = 0; i < 300; ++i) {
        const GLuint base = i % 3 == 0 ? 0 : i % 3 == 1 ? records / 2 : records - 3;
        const GLfloat triangle[3][4] = {{-.9f,-.8f,0,1},{.85f,-.7f,0,1},{-.6f,.9f,0,1}};
        for (c = 0; c < 3; ++c) {
            memcpy(xy[base+c], triangle[c], sizeof(triangle[c]));
            xy[base+c][2] = -.1f * (i % 3);
            input[base+c][i%3] = .875f;
        }
        for (c = 0; c < perGroup; ++c) indices[i*perGroup+c] = base + c % 3;
    }
    p = queue_program();
    if (!p) return 1;
    glUseProgram(p);
    glUniform1f(glGetUniformLocation(p,"gain"),.75f);
    glViewport(0,0,WIDTH,HEIGHT);
    glPixelStorei(GL_PACK_ALIGNMENT,1);
    glClearColor(.1f,.2f,.3f,1);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST); glScissor(WIDTH/2-3,HEIGHT/2-3,5,7);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_ALWAYS);
    glEnable(GL_STENCIL_TEST); glStencilOp(GL_KEEP,GL_KEEP,GL_INCR);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(.4f,.7f);
    glVertexPointer(4,GL_FLOAT,0,xy); glEnableClientState(GL_VERTEX_ARRAY);
    glTexCoordPointer(4,GL_FLOAT,0,input); glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glGenQueries(1,&query); glBeginQuery(GL_SAMPLES_PASSED,query);
    saved_draw_prims = vbo_context(ctx)->draw_prims;
    vbo_context(ctx)->draw_prims = shared_draw_prims;
    glDrawElements(GL_TRIANGLES,300*perGroup,GL_UNSIGNED_INT,indices);
    vbo_context(ctx)->draw_prims = saved_draw_prims;
    /* A large sparsely referenced buffer is charged once, rather than once
     * per group. Only the batch-count limit should have drained this queue. */
    if (queued && SWRAST_PREPARED_COMPACT_COORDS &&
        (sw->RasterQueueCount != 44 || sw->RasterQueueDrains != 1 ||
         sw->RasterQueueBytes > 16u*1024u*1024u ||
         (!sw->OwnedRasterVerticesDisabled && sw->RasterOwnedVertexBatches != 300))) return 1;
    if (sw->RasterVertexStorage || TNL_CONTEXT(ctx)->clipspace.vertex_buf != original) return 1;
    memset(xy,0xff,records*sizeof(*xy)); memset(input,0xff,records*sizeof(*input));
    memset(indices,0xff,300*perGroup*sizeof(*indices));
    free(xy); free(input); free(indices);
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query,GL_QUERY_RESULT,&result->samples);
    glReadPixels(0,0,WIDTH,HEIGHT,GL_RGBA,GL_FLOAT,result->rgba);
    glReadPixels(0,0,WIDTH,HEIGHT,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,result->depth);
    glReadPixels(0,0,WIDTH,HEIGHT,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,result->stencil);
    if (!result->samples || glGetError() != GL_NO_ERROR) return 1;
    glDeleteQueries(1,&query); glUseProgram(0); glDeleteProgram(p);
    checked_destroy(osmesa); free(pixels);
    return 0;
}

int main(void)
{
    char name[] = "raster_queue_test", mode[] = "--fragment-packets";
    char *args[] = {name,mode,NULL};
    struct snapshot *reference = calloc(1,sizeof(*reference)), *actual = calloc(1,sizeof(*actual));
    void *a = calloc(PIXELS*4,sizeof(GLfloat)), *b = calloc(PIXELS*4,sizeof(GLfloat));
    unsigned test, floating;
    int result;
    queue_option(1);
    result = span_test_main(2,args);
    if (result) return result;
    for (floating=0; floating<2; ++floating) for (test=0; test<BARRIER_COUNT; ++test) {
        memset(reference,0,sizeof(*reference)); memset(actual,0,sizeof(*actual));
        memset(a,0,PIXELS*4*sizeof(GLfloat)); memset(b,0,PIXELS*4*sizeof(GLfloat));
        if (barrier_run(test,floating,0,reference,a) || barrier_run(test,floating,1,actual,b) ||
            memcmp(reference,actual,sizeof(*actual)) || memcmp(a,b,PIXELS*4*sizeof(GLfloat))) {
            fprintf(stderr,"Queue mismatch: %s, %s\n",barrier_names[test],floating ? "float" : "byte");
            return 1;
        }
    }
    for (test=0; test<2; ++test) {
        GLuint reference_samples, actual_samples;
        if (depth_alias_run(0,test,a,&reference_samples) ||
            depth_alias_run(1,test,b,&actual_samples) ||
            reference_samples != actual_samples || memcmp(a,b,PIXELS*4)) {
            fprintf(stderr,"Overlapping color/depth mismatch, Y up %u\n",test);
            return 1;
        }
    }
    for (floating=0; floating<2; ++floating) for (test=0; test<2; ++test) {
        memset(reference,0,sizeof(*reference)); memset(actual,0,sizeof(*actual));
        if (shared_vertices_run(floating,0,test,reference) ||
            shared_vertices_run(floating,1,test,actual) || memcmp(reference,actual,sizeof(*actual))) {
            fprintf(stderr,"Shared vertex buffer mismatch, large %u float %u\n",test,floating);
            return 1;
        }
    }
    if (SWRAST_PREPARED_COMPACT_COORDS && (!queued_batches || peak_batches < 2)) return 1;
#if defined(PTHREADS) || defined(WIN32_THREADS)
    if (RASTER_REQUIRE_WORKERS && SWRAST_PREPARED_COMPACT_COORDS &&
        (!parallel_drains || !parallel_jobs)) return 1;
#endif
    printf("Queued %llu batches; peak %u; %u barrier comparisons passed\n",
           queued_batches,peak_batches,2*BARRIER_COUNT+2);
    printf("Parallel drains %llu; band jobs %llu\n",parallel_drains,parallel_jobs);
    printf("Queued batches using emitted vertex storage: %llu\n",owned_vertex_batches);
    printf("Fused prepared vertex batches: %llu\n",fused_prepared_batches);
#if SWRAST_PREPARED_GEOMETRY_PACKETS && !defined(MESA_VERTEX_EMIT_SCALAR)
    {
        const char *fused = getenv("OSMESA_DISABLE_FUSED_PREPARED_EMIT");
        const char *viewport = getenv("OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT");
        const char *floating = getenv("OSMESA_DISABLE_FLOAT_VERTEX_EMIT");
        if (!(fused && fused[0] && fused[0] != '0') &&
            !(viewport && viewport[0] && viewport[0] != '0') &&
            !(floating && floating[0] && floating[0] != '0') && !fused_prepared_batches)
            return 1;
    }
#endif
    free(reference); free(actual); free(a); free(b);
    return 0;
}
