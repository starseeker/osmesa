/* SPDX-License-Identifier: MIT
 * Optional native backend. Unsupported platforms and allocation failures
 * leave the portable/SIMD interpreter available without changing shaders.
 */
#include "glheader.h"
#include "prog_kernel.h"
#include "prog_execute.h"

#if defined(OSMESA_ENABLE_SHADER_JIT) && \
    (defined(__x86_64__) || defined(_M_X64)) && \
    (defined(_WIN32) || defined(__unix__) || defined(__APPLE__))
#define KERNEL_NATIVE_X64 1
#include <setjmp.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

struct kernel_assembler {
    struct dasm_State *state;
    jmp_buf oom;
    GLint *registers;
    GLuint *last_use;
    GLuint *wide_offsets; /* Byte offsets of varying values; NONE is scalar. */
    GLboolean wide; /* Arithmetic width selected at code-generation time. */
    GLubyte *outputs;
    GLuint resident[10];
    void *code;
    size_t size;
    GLuint vertex_label;
    GLuint fragment_label;
    GLuint span_label;
    GLuint span8_label, span8_scratch, span8_min;
    GLuint span_tail_label;
    GLuint span_init_label;
    GLuint packet_input_label;
};

/* Entry, facing and rejection labels precede two guarded input passes. */
#define KERNEL_PACKET_LABEL_STRIDE (3 + 10 * FRAG_ATTRIB_MAX * 4)

/* DynASM's default allocator exits on OOM. Keep the old allocation alive
 * on realloc failure and unwind only this optional compilation attempt. */
#define Dst_DECL struct kernel_assembler *Dst
#define Dst_REF (Dst->state)
#define DASM_CHECKS
/* Use the upstream byte-writing encoder to avoid unaligned C stores. */
#define DASM_ALIGNED_WRITES
#if defined(__GNUC__) || defined(__clang__)
#define DASM_FDEF static __attribute__((unused))
#else
#define DASM_FDEF static
#endif
#define DASM_M_GROW(ctx, t, p, sz, need) do { \
    size_t kernel_need = (need); \
    if ((sz) < kernel_need) { \
        size_t kernel_size = kernel_need < 16 ? 16 : kernel_need; \
        void *kernel_mem = realloc((p), kernel_size); \
        if (!kernel_mem) longjmp((ctx)->oom, 1); \
        (p) = (t *) kernel_mem; \
        (sz) = kernel_size; \
    } \
} while (0)
#include "dynasm/dasm_proto.h"
#include "dynasm/dasm_x86.h"

static void *
kernel_code_alloc(size_t size)
{
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    void *code = mmap(NULL, size, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return code == MAP_FAILED ? NULL : code;
#endif
}

static GLboolean
kernel_code_seal(void *code, size_t size)
{
#ifdef _WIN32
    DWORD previous;
    if (!VirtualProtect(code, size, PAGE_EXECUTE_READ, &previous))
        return GL_FALSE;
    return FlushInstructionCache(GetCurrentProcess(), code, size) != 0;
#else
    return mprotect(code, size, PROT_READ | PROT_EXEC) == 0;
#endif
}

static void
kernel_code_free(void *code, size_t size)
{
    if (!code) return;
#ifdef _WIN32
    (void) size;
    VirtualFree(code, 0, MEM_RELEASE);
#else
    munmap(code, size);
#endif
}

#ifndef _WIN32
/* Keep libm's double pow and final float rounding, as in the VM. The
 * generated call spills live vector registers and follows the host ABI;
 * no context or parameter pointers are embedded in executable memory. */
static void
kernel_native_pow(GLfloat (*values)[4], GLuint result, GLuint a, GLuint b)
{
    GLuint lane;
    for (lane = 0; lane < 4; ++lane)
        values[result][lane] = (GLfloat) pow((double) values[a][lane],
                                            (double) values[b][lane]);
}
/* Keep scalar POW semantics even for explicitly requested wide shaders.
 * Automatic admission excludes it: scalar libm calls do not widen. */
static void
kernel_native_pow8(GLfloat *result, const GLfloat *a, const GLfloat *b,
                    GLuint varying_a, GLuint varying_b)
{
    GLuint lane;
    for (lane = 0; lane < 8; ++lane)
        result[lane] = (GLfloat) pow((double) a[varying_a ? lane : 0],
                                    (double) b[varying_b ? lane : 0]);
}
#endif

#include "prog_kernel_x64.h"

/* The assembler lives on the heap so allocation failure can unwind with
 * setjmp without accessing automatic variables modified after setjmp. */
static void
kernel_native_compile(struct mesa_kernel *k)
{
    GLuint stage;
    struct kernel_assembler *a = (struct kernel_assembler *)
        calloc(1, sizeof(*a));
    if (!a) return;
    if (setjmp(a->oom)) goto cleanup;
    a->registers = (GLint *) malloc(k->count * sizeof(GLint));
    a->last_use = (GLuint *) calloc(k->count, sizeof(GLuint));
    a->outputs = (GLubyte *) calloc(k->count, sizeof(GLubyte));
    if (!a->registers || !a->last_use || !a->outputs) goto cleanup;
    if (!kernel_x64_emit(a, k)) goto cleanup;
    if (dasm_link(a, &a->size) != DASM_S_OK || !a->size) goto cleanup;
    /* Validate every entry before publishing any of them. A failed
     * compilation leaves the entire C/SSE schedule available. */
    for (stage = 0; stage < k->stage_count; ++stage)
        if (k->stages[stage].texture == MESA_KERNEL_NONE) {
            const int offset = dasm_getpclabel(a, stage);
            if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
        }
    if (a->vertex_label) {
        const int offset = dasm_getpclabel(a, a->vertex_label);
        if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
    }
    if (a->fragment_label) {
        const int offset = dasm_getpclabel(a, a->fragment_label);
        if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
    }
    if (a->span_label) {
        const int offset = dasm_getpclabel(a, a->span_label);
        if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
    }
    if (a->span_tail_label) {
        const int offset = dasm_getpclabel(a, a->span_tail_label);
        if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
    }
    if (a->span_init_label) {
        const int offset = dasm_getpclabel(a, a->span_init_label);
        if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
    }
    if (a->packet_input_label) {
        const GLuint stride = KERNEL_PACKET_LABEL_STRIDE;
        GLuint column;
        for (column = 0; column < 3; ++column) {
            const int offset = dasm_getpclabel(a, a->packet_input_label + column * stride);
            if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
        }
    }
    if (a->span8_label) {
        const int offset = dasm_getpclabel(a, a->span8_label);
        if (offset < 0 || (size_t) offset >= a->size) goto cleanup;
    }
    a->code = kernel_code_alloc(a->size);
    if (!a->code || dasm_encode(a, a->code) != DASM_S_OK ||
        !kernel_code_seal(a->code, a->size)) goto cleanup;
    k->native_code = a->code;
    k->native_size = a->size;
    /* Both supported x64 ABIs use equally sized code and data pointers.
     * All range entries share this one sealed allocation and its lifetime. */
    if (!k->texture_count)
        memcpy(&k->native, &a->code, sizeof(k->native));
    else
        for (stage = 0; stage < k->stage_count; ++stage)
            if (k->stages[stage].texture == MESA_KERNEL_NONE) {
                void *entry = (GLubyte *) a->code + dasm_getpclabel(a, stage);
                memcpy(&k->stages[stage].native, &entry, sizeof(k->stages[stage].native));
            }
    if (a->vertex_label) {
        void *entry = (GLubyte *) a->code + dasm_getpclabel(a, a->vertex_label);
        memcpy(&k->native_vertex, &entry, sizeof(k->native_vertex));
    }
    if (a->fragment_label) {
        void *entry = (GLubyte *) a->code + dasm_getpclabel(a, a->fragment_label);
        memcpy(&k->native_fragment, &entry, sizeof(k->native_fragment));
    }
    if (a->span_label) {
        void *entry = (GLubyte *) a->code + dasm_getpclabel(a, a->span_label);
        memcpy(&k->native_span, &entry, sizeof(k->native_span));
    }
    if (a->span_tail_label) {
        void *entry = (GLubyte *) a->code + dasm_getpclabel(a, a->span_tail_label);
        memcpy(&k->native_span_tail, &entry, sizeof(k->native_span_tail));
    }
    if (a->span_init_label) {
        void *entry = (GLubyte *) a->code + dasm_getpclabel(a, a->span_init_label);
        memcpy(&k->native_span_init, &entry, sizeof(k->native_span_init));
    }
    if (a->packet_input_label) {
        const GLuint stride = KERNEL_PACKET_LABEL_STRIDE;
        GLuint column;
        for (column = 0; column < 3; ++column) {
            void *entry = (GLubyte *) a->code +
                dasm_getpclabel(a, a->packet_input_label + column * stride);
            memcpy(k->native_packet_input + column, &entry, sizeof(k->native_packet_input[0]));
        }
    }
    if (a->span8_label) {
        void *entry = (GLubyte *) a->code + dasm_getpclabel(a, a->span8_label);
        memcpy(&k->native_span8, &entry, sizeof(k->native_span8));
        k->native_span8_scratch = a->span8_scratch;
        k->native_span8_min = a->span8_min;
    }
    a->code = NULL;
cleanup:
    kernel_code_free(a->code, a->size);
    if (a->state) dasm_free(a);
    free(a->registers);
    free(a->last_use);
    free(a->wide_offsets);
    free(a->outputs);
    free(a);
}
#endif

GLboolean
_mesa_kernel_native_enabled(void)
{
#ifdef KERNEL_NATIVE_X64
    const char *enable = getenv("OSMESA_KERNEL_JIT");
    const char *disable = getenv("OSMESA_DISABLE_KERNEL_SIMD");
    if (disable && disable[0] && disable[0] != '0') return GL_FALSE;
    if (enable) return enable[0] && enable[0] != '0';
#ifndef _WIN32
    /* Building the optional backend opts into automatic native execution.
     * Keep the Windows ABI explicitly requested until runtime validation. */
    return GL_TRUE;
#endif
#endif
    return GL_FALSE;
}

GLuint
_mesa_kernel_native_span8_policy(void)
{
#if defined(KERNEL_NATIVE_X64) && !defined(_WIN32) && \
    (defined(__clang__) || (defined(__GNUC__) && \
     (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 8))))
    const char *request = getenv("OSMESA_NATIVE_SPAN8");
    if (request && (!request[0] || request[0] == '0')) return 0;
    if (!_mesa_kernel_native_enabled()) return 0;
    /* The runtime feature check includes OS AVX state support. Building
     * this backend never requires a global -mavx2 compiler flag. */
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("avx2")) return 0;
    if (request && strcmp(request, "auto")) return 2;
#ifdef __linux__
    return 1; /* Automatic policy is qualified on Linux SysV x64. */
#endif
#endif
    return 0;
}

void
_mesa_kernel_native_create(struct mesa_kernel *k)
{
#ifdef KERNEL_NATIVE_X64
    if (k->count > k->uniform_count + k->input_count &&
        k->simd && _mesa_kernel_native_enabled())
        kernel_native_compile(k);
#else
    (void) k;
#endif
}

void
_mesa_kernel_native_destroy(struct mesa_kernel *k)
{
#ifdef KERNEL_NATIVE_X64
    kernel_code_free(k->native_code, k->native_size);
#else
    (void) k;
#endif
}
