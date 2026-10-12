/* SPDX-License-Identifier: MIT
 * Isolate native code generation from IR construction and rendering.
 * Reuse the qualified shader factories and immutable component plans.
 * Each iteration owns and frees a fresh executable allocation. Nothing
 * calls the new entries or changes the template kernel's code/storage.
 */
#define NATIVE_SPAN_FIXTURE
#include "native_span_test.c"
#include <time.h>

static unsigned long long
compile_clock(clockid_t clock)
{
    struct timespec time;
    if (clock_gettime(clock, &time)) abort();
    return (unsigned long long) time.tv_sec * 1000000000ull + time.tv_nsec;
}

static int
measure_compilation(const struct mesa_kernel *template, const char *fixture)
{
    unsigned rep, position, iteration;
    CHECK(!template->texture_count);
    for (rep = 0; rep < 9; ++rep) {
        unsigned long long wall[2] = {0, 0}, cpu[2] = {0, 0};
        size_t size[2] = {0, 0};
        GLuint extra[2] = {0, 0};
        /* Adjacent off/auto compilations limit frequency and load drift.
         * Alternate which policy starts each pair and aggregate 100 pairs. */
        for (iteration = 0; iteration < 100; ++iteration) {
            for (position = 0; position < 2; ++position) {
                const unsigned automatic = position ^ ((rep + iteration) & 1);
                struct mesa_kernel compiled = *template;
                unsigned long long wall_start, cpu_start, wall_end, cpu_end;
                option("OSMESA_NATIVE_SPAN8", automatic ? "auto" : "0");
                compiled.native_code = NULL;
                compiled.native_size = 0;
                compiled.native_span8 = NULL;
                compiled.native_span8_scratch = 0;
                compiled.native_span8_min = 0;
                wall_start = compile_clock(CLOCK_MONOTONIC);
                cpu_start = compile_clock(CLOCK_THREAD_CPUTIME_ID);
                _mesa_kernel_native_create(&compiled);
                cpu_end = compile_clock(CLOCK_THREAD_CPUTIME_ID);
                wall_end = compile_clock(CLOCK_MONOTONIC);
                CHECK(compiled.native_code && compiled.native_size);
                CHECK(automatic || !compiled.native_span8);
                if (iteration) {
                    CHECK(size[automatic] == compiled.native_size);
                    CHECK(extra[automatic] == compiled.native_span8_scratch);
                }
                size[automatic] = compiled.native_size;
                extra[automatic] = compiled.native_span8_scratch;
                wall[automatic] += wall_end - wall_start;
                cpu[automatic] += cpu_end - cpu_start;
                _mesa_kernel_native_destroy(&compiled);
            }
        }
        for (position = 0; position < 2; ++position)
            printf("COMPILE fixture=%s rep=%u policy=%s count=%u uniforms=%u "
                   "iterations=100 cpu_ns=%llu wall_ns=%llu code_bytes=%zu "
                   "extra_vectors=%u\n", fixture, rep, position ? "auto" : "off",
                   template->count, template->uniform_count, cpu[position], wall[position],
                   size[position], extra[position]);
    }
    return 0;
}

int
main(void)
{
    struct source_program source;
    option("OSMESA_SHADER_KERNEL", "1");
    option("OSMESA_KERNEL_JIT", "1");
    option("OSMESA_DISABLE_KERNEL_SIMD", "0");
    option("OSMESA_NATIVE_SPAN8", "auto");
    if (_mesa_kernel_native_span8_policy() != 1) return 77;
    option("OSMESA_NATIVE_SPAN8", "0");
    CHECK(!source_create(&source));
    CHECK(!measure_compilation(source.fast->kernel, "guarded"));
    _mesa_destroy_fast_program(source.fast);
    _mesa_kernel_cache_invalidate(source.program);
    pressure_program(&source, GL_FALSE);
    source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
    CHECK(source.fast && source.fast->kernel);
    CHECK(!measure_compilation(source.fast->kernel, "pressure"));
    source_destroy(&source);
    return 0;
}
