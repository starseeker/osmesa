/* Bounded shared-context lifetime and concurrent binding regression. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#ifdef OSMESA_TEST_ALLOCATIONS
GLAPI GLint _mesa_test_buffer_refcount(GLuint);
#endif

struct state {
    OSMesaContext ctx;
    GLuint buffer, texture;
    int phase, failed;
#ifdef _WIN32
    CRITICAL_SECTION mutex;
    CONDITION_VARIABLE changed;
#else
    pthread_mutex_t mutex;
    pthread_cond_t changed;
#endif
};
static void phase(struct state *s, int value, int wait)
{
#ifdef _WIN32
    EnterCriticalSection(&s->mutex);
    if (wait) {
        while (s->phase < value)
            SleepConditionVariableCS(&s->changed, &s->mutex, INFINITE);
    } else { s->phase = value; WakeAllConditionVariable(&s->changed); }
    LeaveCriticalSection(&s->mutex);
#else
    pthread_mutex_lock(&s->mutex);
    if (wait) {
        while (s->phase < value) pthread_cond_wait(&s->changed, &s->mutex);
    } else { s->phase = value; pthread_cond_broadcast(&s->changed); }
    pthread_mutex_unlock(&s->mutex);
#endif
}
static int check_data(unsigned char expected)
{
    unsigned char buffer[16], texture[4];
    unsigned i;
    glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(buffer), buffer);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, texture);
    for (i = 0; i < sizeof(buffer); i++) if (buffer[i] != expected) return 1;
    for (i = 0; i < sizeof(texture); i++) if (texture[i] != expected) return 1;
    return glGetError() != GL_NO_ERROR;
}
static int churn(struct state *s)
{
    int i;
    for (i = 0; i < 200; i++) {
        glBindBuffer(GL_ARRAY_BUFFER, s->buffer);
        glBindTexture(GL_TEXTURE_2D, s->texture);
        if (check_data(0x66)) return 1;
        glVertexPointer(2, GL_FLOAT, 0, NULL);
        glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT | GL_CLIENT_PIXEL_STORE_BIT);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glVertexPointer(2, GL_FLOAT, 0, NULL);
        glPopClientAttrib();
        if (check_data(0x66)) return 1;
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glVertexPointer(2, GL_FLOAT, 0, NULL);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    return glGetError() != GL_NO_ERROR;
}

static int saved_orphan(void)
{
    static const GLenum targets[] = {
        GL_ARRAY_BUFFER, GL_ELEMENT_ARRAY_BUFFER,
        GL_PIXEL_PACK_BUFFER, GL_PIXEL_UNPACK_BUFFER
    };
    GLuint name;
    unsigned i, j;
    unsigned char data[16], readback[16];
    glGenBuffers(1, &name);
    for (i = 0; i < 4; i++) glBindBuffer(targets[i], name);
    memset(data, 0x77, sizeof(data));
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STATIC_DRAW);
    glVertexPointer(2, GL_FLOAT, 0, NULL);
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT | GL_CLIENT_PIXEL_STORE_BIT);
    glDeleteBuffers(1, &name);
    for (i = 0; i < 4; i++) glBindBuffer(targets[i], name);
    memset(data, 0x88, sizeof(data));
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STATIC_DRAW);
    glPopClientAttrib();
    /* Saved references restore the orphan, rather than its replacement. */
    for (i = 0; i < 4; i++) {
        glGetBufferSubData(targets[i], 0, sizeof(readback), readback);
        for (j = 0; j < sizeof(readback); j++)
            if (readback[j] != 0x77) return 1;
    }
    /* Binding the same numeric name must now select its replacement. */
    glBindBuffer(GL_ARRAY_BUFFER, name);
    glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(readback), readback);
    for (j = 0; j < sizeof(readback); j++)
        if (readback[j] != 0x88) return 1;
    for (i = 0; i < 4; i++) glBindBuffer(targets[i], 0);
    glVertexPointer(2, GL_FLOAT, 0, NULL);
    if (!glIsBuffer(name)) return 1;
    glDeleteBuffers(1, &name);
    return glGetError() != GL_NO_ERROR;
}
#ifdef _WIN32
static DWORD WINAPI worker(void *arg)
#else
static void *worker(void *arg)
#endif
{
    struct state *s = (struct state *) arg;
    GLubyte pixels[64];
    if (!OSMesaMakeCurrent(s->ctx, pixels, GL_UNSIGNED_BYTE, 4, 4)) {
        s->failed = 1;
    } else {
        glBindBuffer(GL_ARRAY_BUFFER, s->buffer);
        glVertexPointer(2, GL_FLOAT, 0, NULL);
        glBindTexture(GL_TEXTURE_2D, s->texture);
        s->failed |= check_data(0x33);
    }
    phase(s, 1, 0); phase(s, 2, 1);
    if (!s->failed) {
        s->failed |= check_data(0x33);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        /* Last reference to the deleted buffer is the vertex pointer. */
        glVertexPointer(2, GL_FLOAT, 0, NULL);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    phase(s, 3, 0); phase(s, 4, 1);
    if (!s->failed) s->failed |= churn(s);
    OSMesaMakeCurrent(NULL, NULL, 0, 0, 0);
    return 0;
}
int main(void)
{
    struct state s;
    OSMesaContext owner;
    GLubyte pixels[64], data[16];
    int failed = 0;
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
#endif
    memset(&s, 0, sizeof(s));
#ifdef _WIN32
    InitializeCriticalSection(&s.mutex); InitializeConditionVariable(&s.changed);
#else
    pthread_mutex_init(&s.mutex, NULL); pthread_cond_init(&s.changed, NULL);
#endif
    owner = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    s.ctx = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, owner);
    if (!owner || !s.ctx || !OSMesaMakeCurrent(owner, pixels, GL_UNSIGNED_BYTE, 4, 4)) return 1;
    glGenBuffers(1, &s.buffer); glGenTextures(1, &s.texture);
    glBindBuffer(GL_ARRAY_BUFFER, s.buffer); glBindTexture(GL_TEXTURE_2D, s.texture);
    memset(data, 0x33, sizeof(data));
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STATIC_DRAW);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
#ifdef _WIN32
    thread = CreateThread(NULL, 0, worker, &s, 0, NULL);
    if (!thread) return 1;
#else
    if (pthread_create(&thread, NULL, worker, &s)) return 1;
#endif
    phase(&s, 1, 1);
    glDeleteBuffers(1, &s.buffer); glDeleteTextures(1, &s.texture);
    glBindBuffer(GL_ARRAY_BUFFER, s.buffer); glBindTexture(GL_TEXTURE_2D, s.texture);
    memset(data, 0x66, sizeof(data));
    glBufferData(GL_ARRAY_BUFFER, sizeof(data), data, GL_STATIC_DRAW);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    phase(&s, 2, 0); phase(&s, 3, 1);
    if (!glIsBuffer(s.buffer) || !glIsTexture(s.texture) || check_data(0x66)) {
        fprintf(stderr, "releasing an orphan removed the replacement name\n");
        failed = 1;
    }
    phase(&s, 4, 0);
    /* Skip owner's churn on a broken namespace; still join the worker. */
    if (!failed) failed |= churn(&s);
#ifdef _WIN32
    if (WaitForSingleObject(thread, INFINITE) != WAIT_OBJECT_0) failed = 1;
    CloseHandle(thread);
#else
    if (pthread_join(thread, NULL)) failed = 1;
#endif
    failed |= s.failed;
#ifdef OSMESA_TEST_ALLOCATIONS
    /* Both threads released every binding and snapshot; only the name owns it. */
    if (_mesa_test_buffer_refcount(s.buffer) != 1) {
        fprintf(stderr, "binding/client-state cycles left excess references\n");
        failed = 1;
    }
#endif
    if (!failed) failed |= saved_orphan();
    glDeleteBuffers(1, &s.buffer); glDeleteTextures(1, &s.texture);
    failed |= glGetError() != GL_NO_ERROR;
    OSMesaMakeCurrent(NULL, NULL, 0, 0, 0);
    OSMesaDestroyContext(s.ctx); OSMesaDestroyContext(owner);
#ifdef _WIN32
    DeleteCriticalSection(&s.mutex);
#else
    pthread_cond_destroy(&s.changed); pthread_mutex_destroy(&s.mutex);
#endif
    if (!failed) puts("Shared object deletion, name reuse, and 400 binding cycles passed");
    return failed;
}
