/* SPDX-License-Identifier: MIT
 * Share the narrow fixture's reference, shader factories and snapshot
 * workers. Compare colors, FP flags, immutable planes and uniforms while
 * guarding both ends of the compact wide scratch. The wide entry publishes
 * packed colors rather than incidental narrow varying scratch.
 */
#define NATIVE_SPAN_FIXTURE
#include "native_span_test.c"

static void (*span8_entry)(GLfloat (*)[4],
    const struct mesa_kernel_span_packet *, GLfloat (*)[4]);
static unsigned span8_calls;

static void
count_span8(GLfloat (*values)[4], const struct mesa_kernel_span_packet *packet,
             GLfloat (*colors)[4])
{
    ++span8_calls;
    span8_entry(values, packet, colors);
}

static int
compare_wide(struct source_program *source)
{
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    static const unsigned lengths[] = {1, 3, 4, 7, 8, 9, 12, 15, 16, 17, 31, 32, 33, 63, 128, 257, 511, 513};
    struct mesa_kernel *k = (struct mesa_kernel *) source->fast->kernel;
    GLfloat planes[3][FRAG_ATTRIB_MAX][4], before[3][FRAG_ATTRIB_MAX][4];
    struct gl_fragment_span_inputs span;
    GLubyte mask[513];
    const size_t bytes = k->count * sizeof(*source->fast->kernelValues);
    GLfloat (*original)[4] = source->fast->kernelValues;
    const GLuint vectors = _mesa_kernel_value_count(k);
    GLfloat (*storage)[4] = malloc((vectors + 4) * sizeof(*storage));
    GLfloat (*saved)[4] = malloc(bytes);
    unsigned r, ftz, epoch, qcase, phase, pattern, length, checks = 0;
    CHECK(saved && storage);
    memset(storage, 0xa5, (vectors + 4) * sizeof(*storage));
    source->fast->kernelValues = storage + 2;
    memcpy(source->fast->kernelValues, original, bytes);
    CHECK(k->native_span8_scratch <= 2 * (k->count - k->uniform_count));
    span.start = (const GLfloat (*)[4]) planes[0];
    span.stepX = (const GLfloat (*)[4]) planes[1];
    span.stepY = (const GLfloat (*)[4]) planes[2];
    span.available = ~0u;
    for (r = 0; r < 4; ++r) for (ftz = 0; ftz < 2; ++ftz) {
        CHECK(!fesetround(rounding[r]));
        _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
        for (epoch = 0; epoch < 3; ++epoch) {
            source_uniforms(source, epoch);
            memcpy(saved, source->fast->kernelValues, bytes);
            for (qcase = 0; qcase < 17; ++qcase)
                for (phase = 0; phase < 7; ++phase)
                    for (pattern = 0; pattern < 5; ++pattern)
                        for (length = 0; length < sizeof(lengths) / sizeof(*lengths); ++length) {
                            const unsigned count = lengths[length], calls = span8_calls;
                            struct span_image expected, actual;
                            unsigned i;
                            int flags;
                            span_planes(planes[0], planes[1], planes[2], mask,
                                        count, qcase, phase, pattern);
                            if (!pattern)
                                for (i = 0; i < count; ++i) mask[i] = i & 1 ? 255 : 1;
                            memcpy(before, planes, sizeof(planes));
                            span.facing = (GLfloat) (epoch & 1);
                            memset(&expected, 0xa5, sizeof(expected));
                            actual = expected;
                            memcpy(source->fast->kernelValues, saved, bytes);
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            CHECK(reference_span(source->fast, &span, mask, count, expected.colors));
                            flags = fetestexcept(FE_ALL_EXCEPT);
                            memcpy(source->fast->kernelValues, saved, bytes);
                            memset(source->fast->kernelValues + k->count, 0xa5,
                                   k->native_span8_scratch * sizeof(*storage));
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            CHECK(generated_span(source->fast, &span, mask, count, actual.colors));
                            if (flags != fetestexcept(FE_ALL_EXCEPT) || memcmp(&expected, &actual, sizeof(actual))) {
                                fprintf(stderr, "span8 mismatch r=%u ftz=%u epoch=%u q=%u phase=%u mask=%u count=%u flags=%x/%x\n",
                                    r, ftz, epoch, qcase, phase, pattern, count, flags, fetestexcept(FE_ALL_EXCEPT));
                                return 1;
                            }
                            CHECK(!memcmp(before, planes, sizeof(planes)));
                            for (i = 0; i < 8; ++i) {
                                const GLuint canary = 0xa5a5a5a5u;
                                CHECK(!memcmp((GLfloat *) storage + i, &canary, sizeof(canary)));
                                CHECK(!memcmp((GLfloat *) (storage + vectors + 2) + i,
                                              &canary, sizeof(canary)));
                            }
                            for (i = 0; i < k->uniform_count; ++i) {
                                unsigned value = k->schedule[i];
                                CHECK(!memcmp(saved[value], source->fast->kernelValues[value], sizeof(saved[value])));
                            }
                            if (count < k->native_span8_min || pattern == 1 || qcase >= 7 || qcase == 0)
                                CHECK(span8_calls == calls);
                            if (count >= k->native_span8_min && qcase == 1 && phase == 0 && pattern == 0)
                                CHECK(span8_calls > calls);
                            ++checks;
                        }
        }
    }
    source->fast->kernelValues = original;
    free(storage);
    free(saved);
    printf("PASS %u span8 color/FP/uniform/plane comparisons; %u actual eight-lane calls\n", checks, span8_calls);
    return 0;
}

/* Exercise every admitted arithmetic operation through actual wide code,
 * including conversions, comparisons and varying selects. The same plane
 * matrix checks exceptional results, FP flags and compact-bank canaries. */
static int
compare_operations(void)
{
    static const gl_inst_opcode operations[] = {
        OPCODE_ADD, OPCODE_SUB, OPCODE_MUL, OPCODE_MIN, OPCODE_MAX,
        OPCODE_ABS, OPCODE_FLR, OPCODE_INT, OPCODE_RCP, OPCODE_RSQ,
        OPCODE_SEQ, OPCODE_SNE, OPCODE_SLT, OPCODE_SLE, OPCODE_SGT,
        OPCODE_SGE, OPCODE_IF
    };
    GLuint i;
    for (i = 0; i < sizeof(operations) / sizeof(*operations); ++i) {
        struct source_program source;
        struct mesa_kernel *k;
        CHECK(!fesetround(FE_TONEAREST));
        _mm_setcsr(_mm_getcsr() & ~0x8040u);
        CHECK(!source_create(&source));
        _mesa_destroy_fast_program(source.fast);
        _mesa_kernel_cache_invalidate(source.program);
        if (operations[i] == OPCODE_IF) {
            /* A varying branch lowers to selects; ARB CMP retains the VM. */
            source.program->Instructions[0].SrcReg[0].File = PROGRAM_INPUT;
            source.program->Instructions[0].SrcReg[0].Index = FRAG_ATTRIB_VAR0;
        } else {
            instruction(source.program->Instructions, operations[i], PROGRAM_OUTPUT,
                        FRAG_RESULT_COLR, WRITEMASK_XYZW);
            source.program->Instructions[0].SrcReg[1].Index = FRAG_ATTRIB_VAR0 + 1;
            source.program->Instructions[0].SrcReg[2].Index = FRAG_ATTRIB_VAR0 + 2;
            if (!i) source.program->Instructions[0].SrcReg[0].NegateBase = NEGATE_XYZW;
            instruction(source.program->Instructions + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
            source.program->NumInstructions = 2;
            source.program->InputsRead = (1u << FRAG_ATTRIB_VAR0) |
                (1u << (FRAG_ATTRIB_VAR0 + 1)) | (1u << (FRAG_ATTRIB_VAR0 + 2));
        }
        source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
        CHECK(source.fast);
        k = (struct mesa_kernel *) source.fast->kernel;
        CHECK(k && k->native_span8);
        span8_calls = 0;
        span8_entry = k->native_span8;
        k->native_span8 = count_span8;
        CHECK(!compare_wide(&source));
        CHECK(span8_calls);
        k->native_span8 = span8_entry;
        source_destroy(&source);
    }
    puts("PASS wide arithmetic operations, FP flags and scratch bounds");
    return 0;
}

/* Keep old adapters alive while toggling policy. A cheap shader must
 * stay narrow automatically, even after an explicitly wide cache entry. */
static int
cache_width_policy(void)
{
    struct source_program source;
    struct gl_program_fast *adapters[5];
    const char *requests[] = {"1", "auto", "0", "auto", "1"};
    GLuint i;
    option("OSMESA_NATIVE_SPAN8", "1");
    if (_mesa_kernel_native_span8_policy() != 2) return 77;
    CHECK(!source_create(&source));
    _mesa_destroy_fast_program(source.fast);
    _mesa_kernel_cache_invalidate(source.program);
    instruction(source.program->Instructions, OPCODE_ADD, PROGRAM_OUTPUT,
                FRAG_RESULT_COLR, WRITEMASK_XYZW);
    source.program->Instructions[0].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    source.program->Instructions[0].SrcReg[1].Index = 1;
    instruction(source.program->Instructions + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    source.program->NumInstructions = 2;
    source.program->InputsRead = 1u << FRAG_ATTRIB_VAR0;
    for (i = 0; i < 5; ++i) {
        option("OSMESA_NATIVE_SPAN8", requests[i]);
        adapters[i] = _mesa_create_fast_program(source.ctx, source.program, source.machine);
        CHECK(adapters[i] && adapters[i]->kernel && adapters[i]->kernel->native_span);
        CHECK((adapters[i]->kernel->native_span8 != NULL) == (i == 0 || i == 4));
        CHECK(adapters[i]->kernel->native_span8 || !adapters[i]->kernel->native_span8_scratch);
    }
    CHECK(adapters[0]->kernel == adapters[4]->kernel);
    CHECK(adapters[1]->kernel == adapters[3]->kernel);
    CHECK(adapters[0]->kernel != adapters[1]->kernel);
#ifdef __linux__
    CHECK(adapters[1]->kernel != adapters[2]->kernel);
#endif
    /* A JIT/SIMD disable must also defeat an explicit wide request. */
    option("OSMESA_NATIVE_SPAN8", "1");
    option("OSMESA_KERNEL_JIT", "0");
    CHECK(!_mesa_kernel_native_span8_policy());
    option("OSMESA_KERNEL_JIT", "1");
    option("OSMESA_DISABLE_KERNEL_SIMD", "1");
    CHECK(!_mesa_kernel_native_span8_policy());
    option("OSMESA_DISABLE_KERNEL_SIMD", "0");
    /* Old forced code must still execute correctly after cache switches. */
    source.fast = adapters[0];
    span8_entry = ((struct mesa_kernel *) source.fast->kernel)->native_span8;
    ((struct mesa_kernel *) source.fast->kernel)->native_span8 = count_span8;
    CHECK(!compare_wide(&source));
    ((struct mesa_kernel *) source.fast->kernel)->native_span8 = span8_entry;
    for (i = 1; i < 5; ++i) _mesa_destroy_fast_program(adapters[i]);
    source_destroy(&source);
    option("OSMESA_NATIVE_SPAN8", "auto");
    CHECK(!source_create(&source));
    _mesa_destroy_fast_program(source.fast);
    _mesa_kernel_cache_invalidate(source.program);
    pressure_program(&source, GL_TRUE);
    source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
    CHECK(source.fast && source.fast->kernel && source.fast->kernel->native_span);
    CHECK(!source.fast->kernel->native_span8 && !source.fast->kernel->native_span8_scratch);
    source_destroy(&source);
    puts("PASS cheap-shader admission and immutable width-policy cache entries");
    return 0;
}

int
main(int argc, char **argv)
{
    struct source_program source;
    struct mesa_kernel *k;
    fenv_t environment;
    unsigned saved_mxcsr = _mm_getcsr();
    const char *mode = argc > 1 ? argv[1] : "guarded";
    option("OSMESA_SHADER_KERNEL", "1");
    option("OSMESA_KERNEL_JIT", "1");
    option("OSMESA_NATIVE_SPAN8", !strcmp(mode, "auto-pressure") ? "auto" : "1");
    option("OSMESA_DISABLE_NATIVE_SPANS", "0");
    option("OSMESA_DISABLE_KERNEL_SIMD", "0");
    option("OSMESA_DISABLE_SPAN_PLANS", !strcmp(mode, "pressure-uncached") ? "1" : "0");
    option("OSMESA_DISABLE_NATIVE_SPAN_TAILS", !strcmp(mode, "pressure-c-tails") ? "1" : "0");
    CHECK(!fegetenv(&environment));
    if (!strcmp(mode, "policy")) return cache_width_policy();
    if (!strcmp(mode, "ops")) {
        int result;
        if (_mesa_kernel_native_span8_policy() != 2) return 77;
        result = compare_operations();
        CHECK(!fesetenv(&environment));
        _mm_setcsr(saved_mxcsr);
        return result;
    }
    if (!strcmp(mode, "auto-pressure") && _mesa_kernel_native_span8_policy() != 1) return 77;
    CHECK(!source_create(&source));
    if (strcmp(mode, "guarded")) {
        _mesa_destroy_fast_program(source.fast);
        _mesa_kernel_cache_invalidate(source.program);
        if (!strncmp(mode, "pressure", 8) || !strcmp(mode, "auto-pressure"))
            pressure_program(&source, !strcmp(mode, "pressure-pow"));
        else if (!strcmp(mode, "pow")) source.program->Instructions[8].Opcode = OPCODE_POW;
        else if (!strcmp(mode, "mixed")) source.program->Instructions[5].SrcReg[0].Index = FRAG_ATTRIB_VAR0;
        else if (!strcmp(mode, "unconditional")) {
            source.program->Instructions[8].SrcReg[2].File = PROGRAM_INPUT;
            source.program->Instructions[8].SrcReg[2].Index = FRAG_ATTRIB_VAR0;
        } else { fprintf(stderr, "Unknown mode: %s\n", mode); return 2; }
        source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
        CHECK(source.fast);
    }
    k = (struct mesa_kernel *) source.fast->kernel;
    if (!k || !k->native_span8) { puts("SKIP span8 unavailable"); return 77; }
    CHECK(k->native_span8_min == (!strcmp(mode, "auto-pressure") ? 16 : 8));
    span8_entry = k->native_span8;
    k->native_span8 = count_span8;
    CHECK(!compare_wide(&source));
    k->native_span8 = span8_entry; /* Worker calls must not race a counter. */
    CHECK(span8_calls);
    CHECK(!fesetround(FE_TONEAREST));
    _mm_setcsr(_mm_getcsr() & ~0x8040u);
    if (source.fast->kernelSpanPlan) CHECK(!snapshot_spans(&source));
    source_destroy(&source);
    CHECK(!fesetenv(&environment));
    _mm_setcsr(saved_mxcsr);
    return 0;
}
