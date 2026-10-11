/* SPDX-License-Identifier: MIT
 * The private builder imports the production span fixture under a renamed
 * main. Compare externally visible colors, FP flags, immutable planes and
 * uniforms. The wide entry owns separate varying scratch; it does not
 * promise the four-lane entry's incidental final scratch contents.
 */
#include "span4_fixture.h"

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
    GLfloat (*saved)[4] = malloc(bytes);
    unsigned r, ftz, epoch, qcase, phase, pattern, length, checks = 0;
    CHECK(saved);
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
                            memset(source->fast->kernelValues + k->count, 0xa5, 2 * bytes);
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            CHECK(generated_span(source->fast, &span, mask, count, actual.colors));
                            if (flags != fetestexcept(FE_ALL_EXCEPT) || memcmp(&expected, &actual, sizeof(actual))) {
                                fprintf(stderr, "span8 mismatch r=%u ftz=%u epoch=%u q=%u phase=%u mask=%u count=%u flags=%x/%x\n",
                                    r, ftz, epoch, qcase, phase, pattern, count, flags, fetestexcept(FE_ALL_EXCEPT));
                                return 1;
                            }
                            CHECK(!memcmp(before, planes, sizeof(planes)));
                            for (i = 0; i < k->uniform_count; ++i) {
                                unsigned value = k->schedule[i];
                                CHECK(!memcmp(saved[value], source->fast->kernelValues[value], sizeof(saved[value])));
                            }
                            if (count < 8 || pattern == 1 || qcase >= 7 || qcase == 0)
                                CHECK(span8_calls == calls);
                            if (count >= 8 && qcase == 1 && phase == 0 && pattern == 0)
                                CHECK(span8_calls > calls);
                            ++checks;
                        }
        }
    }
    free(saved);
    printf("PASS %u span8 color/FP/uniform/plane comparisons; %u actual eight-lane calls\n", checks, span8_calls);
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
    option("OSMESA_EXPERIMENT_SPAN8", "1");
    CHECK(!fegetenv(&environment));
    CHECK(!source_create(&source));
    if (strcmp(mode, "guarded")) {
        _mesa_destroy_fast_program(source.fast);
        _mesa_kernel_cache_invalidate(source.program);
        if (!strcmp(mode, "pressure") || !strcmp(mode, "pressure-pow"))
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
    span8_entry = k->native_span8;
    k->native_span8 = count_span8;
    CHECK(!compare_wide(&source));
    k->native_span8 = span8_entry; /* Worker calls must not race a counter. */
    CHECK(span8_calls);
    CHECK(!fesetround(FE_TONEAREST));
    _mm_setcsr(_mm_getcsr() & ~0x8040u);
    CHECK(!snapshot_spans(&source));
    source_destroy(&source);
    CHECK(!fesetenv(&environment));
    _mm_setcsr(saved_mxcsr);
    return 0;
}
