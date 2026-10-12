/* SPDX-License-Identifier: MIT
 * Program-owned immutable kernels, shared by context-owned adapters.
 * The lock only covers compilation and references, never shader execution.
 */
#include "glheader.h"
#include "glthread.h"
#include "prog_kernel.h"

struct mesa_kernel_cache_entry {
    struct mesa_kernel_cache_entry *next;
    struct mesa_kernel *kernel;
    GLuint options;
    GLuint references;
};

struct mesa_kernel_program_cache {
    struct mesa_kernel_cache_entry *entries;
    const struct prog_instruction *instructions;
    GLuint count;
};

_glthread_DECLARE_STATIC_MUTEX(kernel_cache_mutex);
static unsigned long long kernel_program_serial;

static void
kernel_cache_unref(struct mesa_kernel_cache_entry *entry)
{
    if (entry && --entry->references == 0) {
        _mesa_kernel_destroy(entry->kernel);
        free(entry);
    }
}

static void
kernel_cache_clear(struct mesa_kernel_program_cache *cache)
{
    if (cache) {
        struct mesa_kernel_cache_entry *entry = cache->entries;
        cache->entries = NULL;
        while (entry) {
            struct mesa_kernel_cache_entry *next = entry->next;
            kernel_cache_unref(entry);
            entry = next;
        }
    }
}

void
_mesa_kernel_cache_init(struct gl_program *program)
{
    /* This tiny owner may fail independently of program allocation. A
     * missing owner simply leaves each adapter with its own compilation. */
    program->KernelCache = (struct mesa_kernel_program_cache *)
        calloc(1, sizeof(*program->KernelCache));
    _glthread_LOCK_MUTEX(kernel_cache_mutex);
    program->Serial = ++kernel_program_serial;
    _glthread_UNLOCK_MUTEX(kernel_cache_mutex);
}

void
_mesa_kernel_cache_invalidate(struct gl_program *program)
{
    if (!program) return;
    _glthread_LOCK_MUTEX(kernel_cache_mutex);
    program->Serial = ++kernel_program_serial;
    kernel_cache_clear(program->KernelCache);
    _glthread_UNLOCK_MUTEX(kernel_cache_mutex);
}

void
_mesa_kernel_cache_destroy(struct gl_program *program)
{
    _glthread_LOCK_MUTEX(kernel_cache_mutex);
    kernel_cache_clear(program->KernelCache);
    free(program->KernelCache);
    program->KernelCache = NULL;
    _glthread_UNLOCK_MUTEX(kernel_cache_mutex);
}

static GLuint
kernel_cache_option(const char *name)
{
    const char *value = getenv(name);
    return value && value[0] && value[0] != '0';
}

struct mesa_kernel_cache_entry *
_mesa_kernel_cache_acquire(const struct gl_program *program,
                            const struct mesa_kernel **kernel)
{
    struct mesa_kernel_program_cache *cache = program->KernelCache;
    struct mesa_kernel_cache_entry *entry = NULL;
    GLuint options = kernel_cache_option("OSMESA_DISABLE_KERNEL_SIMD") |
        (_mesa_kernel_native_enabled() << 1);
    /* Keep width policies distinct while old adapters and snapshots
     * continue to own their immutable code. */
    if (program->Target == GL_FRAGMENT_PROGRAM_ARB)
        options |= _mesa_kernel_native_span8_policy() << 2;
    *kernel = NULL;
    _glthread_LOCK_MUTEX(kernel_cache_mutex);
    if (cache) {
        /* Public replacement sends ProgramStringNotify. Also accommodate
         * internal passes that replace the instruction allocation. */
        if (cache->instructions != program->Instructions ||
            cache->count != program->NumInstructions) {
            kernel_cache_clear(cache);
            cache->instructions = program->Instructions;
            cache->count = program->NumInstructions;
        }
        for (entry = cache->entries; entry; entry = entry->next)
            if (entry->options == options) break;
    }
    if (!entry) {
        entry = (struct mesa_kernel_cache_entry *) calloc(1, sizeof(*entry));
        if (entry) {
            entry->options = options;
            /* Cache rejection as well, so switching among unsupported
             * programs does not repeatedly try the same compilation. */
            entry->kernel = _mesa_kernel_create(program);
            if (cache) {
                entry->references = 1;
                entry->next = cache->entries;
                cache->entries = entry;
            }
        }
    }
    if (entry) {
        ++entry->references;
        *kernel = entry->kernel;
    }
    _glthread_UNLOCK_MUTEX(kernel_cache_mutex);
    return entry;
}

void
_mesa_kernel_cache_retain(struct mesa_kernel_cache_entry *entry)
{
    if (!entry) return;
    _glthread_LOCK_MUTEX(kernel_cache_mutex);
    ASSERT(entry->references);
    ++entry->references;
    _glthread_UNLOCK_MUTEX(kernel_cache_mutex);
}

void
_mesa_kernel_cache_release(struct mesa_kernel_cache_entry *entry)
{
    if (!entry) return;
    _glthread_LOCK_MUTEX(kernel_cache_mutex);
    kernel_cache_unref(entry);
    _glthread_UNLOCK_MUTEX(kernel_cache_mutex);
}
