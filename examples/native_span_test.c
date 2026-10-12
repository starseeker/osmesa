/* SPDX-License-Identifier: MIT
 * Compare generated interpolation with the production C adapter. Reuse the
 * snapshot fixture's program factory so this exercises real uniform guards,
 * analytic derivatives, kernel caching and the ordinary shader entry too.
 */
#define main snapshot_fixture_main
#include "fragment_snapshot_test.c"
#undef main
#include <fenv.h>

typedef GLboolean (*span_call)(const struct gl_program_fast *,
    const struct gl_fragment_span_inputs *, const GLubyte *, GLuint, GLfloat (*)[4]);
static span_call volatile reference_span = fast_execute_interpolated_fragment_span;
static span_call volatile generated_span = _mesa_execute_interpolated_fragment_span;

static void (*native_entry)(GLfloat (*)[4],
    const struct mesa_kernel_span_packet *, GLfloat (*)[4]);
static GLuint native_calls;
static void (*tail_entry)(GLfloat (*)[4],
    const struct mesa_kernel_span_packet *, GLfloat (*)[4]);
static GLuint tail_calls[4];
static GLboolean (*init_entry)(const GLfloat (*)[4],
    const struct mesa_kernel_span_packet *);
static GLuint init_calls;

static GLboolean
count_init_call(const GLfloat (*values)[4], const struct mesa_kernel_span_packet *packet)
{
    ++init_calls;
    return init_entry(values, packet);
}

static void
count_native_call(GLfloat (*values)[4], const struct mesa_kernel_span_packet *packet,
                  GLfloat (*colors)[4])
{
    ++native_calls;
    native_entry(values, packet, colors);
}

static void
count_tail_call(GLfloat (*values)[4], const struct mesa_kernel_span_packet *packet,
                GLfloat (*colors)[4])
{
    if (packet->lanes < 1 || packet->lanes > 3) abort();
    ++tail_calls[packet->lanes];
    tail_entry(values, packet, colors);
}

struct span_image {
    GLuint before[8];
    GLfloat colors[513][4];
    GLuint after[8];
};

static void
span_planes(GLfloat start[][4], GLfloat dx[][4], GLfloat dy[][4],
            GLubyte *mask, GLuint count, GLuint qcase, GLuint phase, GLuint pattern)
{
    static const GLfloat q[] = {1, 1, -0.0f, 1e-37f, 1e37f, 1, -1};
    static const GLfloat dq[] = {0, .03125f, 0, -1e-39f, 1e35f, -.0375f, .0625f};
    /* Additional reciprocal-W planes test exceptional values independently
     * in Q, dQ/dx and dQ/dy. Payloads must survive exactly, not just as NaNs. */
    static const GLuint exceptional_q[][3] = {
        {0x7fc12345u, 0x3d000000u, 0xbc800000u},
        {0x7f812345u, 0x3d000000u, 0xbc800000u},
        {0x7f800000u, 0x3d000000u, 0xbc800000u},
        {0xff800000u, 0x3d000000u, 0xbc800000u},
        {0x3f800000u, 0x7fc54321u, 0xbc800000u},
        {0x3f800000u, 0x7f854321u, 0xbc800000u},
        {0x3f800000u, 0x7f800000u, 0xbc800000u},
        {0x3f800000u, 0x3d000000u, 0x7fc54321u},
        {0x3f800000u, 0x3d000000u, 0x7f854321u},
        {0, 0, 0xbc800000u}
    };
    static const GLuint exceptional_numerator[][3] = {
        {0, 0, 0},
        {0x7fc12345u, 0x7fc54321u, 0x3f000000u},
        {0x7f812345u, 0x3e000000u, 0x7f854321u},
        {0x7f800000u, 0xff800000u, 0x80000000u},
        {0xffc12345u, 0x7fc54321u, 0x7f800000u},
        {1, 0x80000001u, 0x007fffffu},
        {0x80000000u, 0, 0x80000000u}
    };
    GLuint a, c, i;
    memset(start, 0, FRAG_ATTRIB_MAX * sizeof(*start));
    memset(dx, 0, FRAG_ATTRIB_MAX * sizeof(*dx));
    memset(dy, 0, FRAG_ATTRIB_MAX * sizeof(*dy));
    if (qcase < 7) {
        start[FRAG_ATTRIB_WPOS][3] = q[qcase];
        dx[FRAG_ATTRIB_WPOS][3] = dq[qcase];
        dy[FRAG_ATTRIB_WPOS][3] = -.015625f;
    } else {
        const GLuint *bits = exceptional_q[qcase - 7];
        memcpy(&start[FRAG_ATTRIB_WPOS][3], bits, sizeof(GLfloat));
        memcpy(&dx[FRAG_ATTRIB_WPOS][3], bits + 1, sizeof(GLfloat));
        memcpy(&dy[FRAG_ATTRIB_WPOS][3], bits + 2, sizeof(GLfloat));
    }
    for (a = FRAG_ATTRIB_VAR0; a < FRAG_ATTRIB_VAR0 + 3; ++a)
        for (c = 0; c < 4; ++c) {
            start[a][c] = .125f * (a + c + 1);
            dx[a][c] = c == 0 ? 0 : .03125f * (c + 1);
            dy[a][c] = -.0625f * (c + 1);
            if (phase) {
                const GLuint *bits = exceptional_numerator[phase];
                memcpy(&start[a][c], bits, sizeof(GLfloat));
                memcpy(&dx[a][c], bits + 1, sizeof(GLfloat));
                memcpy(&dy[a][c], bits + 2, sizeof(GLfloat));
            }
        }
    if (!phase) start[FRAG_ATTRIB_VAR0][0] = -0.0f;
    for (i = 0; i < count; ++i)
        mask[i] = pattern == 0 ? 1 : pattern == 1 ? 0 :
            pattern == 2 ? i % 3 != 0 : pattern == 3 ? i >= 4 : i + 1 < count;
}

static void
pressure_program(struct source_program *source, GLboolean power)
{
    struct prog_instruction *inst = source->program->Instructions;
    const GLuint output = power ? 4 : 3;
    /* Twelve input components remain live while arithmetic claims registers.
     * Reuse an input after POW to check caller clobbers. */
    source->program->InputsRead = (1u << FRAG_ATTRIB_VAR0) |
        (1u << (FRAG_ATTRIB_VAR0 + 1)) | (1u << (FRAG_ATTRIB_VAR0 + 2));
    source->program->NumInstructions = output + 2;
    instruction(inst, OPCODE_MUL, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    inst[0].SrcReg[1].Index = FRAG_ATTRIB_VAR0 + 1;
    instruction(inst + 1, OPCODE_MAD, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    inst[1].SrcReg[1].Index = FRAG_ATTRIB_VAR0 + 2;
    inst[1].SrcReg[2].File = PROGRAM_TEMPORARY;
    inst[1].SrcReg[2].Index = 0;
    instruction(inst + 2, OPCODE_MAD, PROGRAM_TEMPORARY, 2, WRITEMASK_XYZW);
    inst[2].SrcReg[0].Index = FRAG_ATTRIB_VAR0 + 1;
    inst[2].SrcReg[2].File = PROGRAM_TEMPORARY;
    inst[2].SrcReg[2].Index = 1;
    if (power) {
        instruction(inst + 3, OPCODE_POW, PROGRAM_TEMPORARY, 3, WRITEMASK_XYZW);
        inst[3].SrcReg[0].File = PROGRAM_TEMPORARY;
        inst[3].SrcReg[0].Index = 2;
        inst[3].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
        inst[3].SrcReg[1].Index = 1;
    }
    instruction(inst + output, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[output].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[output].SrcReg[0].Index = power ? 3 : 2;
    inst[output].SrcReg[1].Index = FRAG_ATTRIB_VAR0 + 2;
    instruction(inst + output + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
}

static int
compare_span_initialization(struct source_program *source)
{
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    static const GLuint finite[] = {0x80000000u, 1, 0x007fffffu, 0x3f800000u,
                                   0x7f7fffffu, 0xff7fffffu};
    static const GLuint injected[] = {0x80000000u, 0x7fc12345u, 0x7f812345u,
                                     0x7f800000u, 0xff800000u};
    const GLuint poison = 0x7f854321u;
    struct init_image {
        GLuint before[8];
        GLfloat current[FRAG_ATTRIB_MAX][4];
        GLuint after[8];
    } blank;
    struct mesa_kernel_span_packet packet;
    struct fast_span_plan plan;
    struct gl_program_fast *program = source->fast;
    const size_t bytes = program->kernel->count * sizeof(*program->kernelValues);
    GLfloat (*saved)[4] = (GLfloat (*)[4]) malloc(bytes);
    GLfloat planes[3][FRAG_ATTRIB_MAX][4], base[3][FRAG_ATTRIB_MAX][4];
    GLboolean active[FRAG_ATTRIB_MAX][4];
    GLuint r, ftz, epoch, input, field, kind, attr, c, total = 0;
    fenv_t environment;
#if MESA_FAST_PROGRAM_SIMD
    const unsigned int mxcsr = _mm_getcsr();
#endif
    CHECK(saved && program->kernel->native_span_init && !fegetenv(&environment));
    memset(&blank, 0xa5, sizeof(blank));
    for (r = 0; r < 4; ++r)
        for (ftz = 0; ftz < 2; ++ftz) {
            CHECK(!fesetround(rounding[r]));
#if MESA_FAST_PROGRAM_SIMD
            _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
#else
            if (ftz) continue;
#endif
            for (epoch = 0; epoch < 3; ++epoch) {
                source_uniforms(source, epoch);
                /* The production C binder is independent of generated guard
                 * emission. Poison every inactive field with a signaling NaN. */
                CHECK(fast_bind_span_plan(&plan, fast_kernel_input_bindings(program)));
                CHECK(plan.count);
                memcpy(saved, program->kernelValues, bytes);
                memset(active, 0, sizeof(active));
                for (field = 0; field < 3; ++field)
                    for (attr = 0; attr < FRAG_ATTRIB_MAX; ++attr)
                        for (c = 0; c < 4; ++c)
                            memcpy(&base[field][attr][c], &poison, sizeof(poison));
                for (input = 0; input < plan.count; ++input) {
                    const struct fast_span_binding *leaf = plan.inputs + input;
                    active[leaf->attribute][leaf->component] = GL_TRUE;
                    for (field = 0; field < 3; ++field) {
                        const GLuint bits = finite[(input + field) % 6];
                        memcpy(&base[field][leaf->attribute][leaf->component], &bits, sizeof(bits));
                    }
                }
                for (input = 0; input < plan.count; ++input)
                    for (field = 0; field < 3; ++field)
                        for (kind = 0; kind < 5; ++kind) {
                            const struct fast_span_binding *leaf = plan.inputs + input;
                            struct init_image actual = blank, expected = blank;
                            GLfloat before[3][FRAG_ATTRIB_MAX][4];
                            GLboolean result;
                            int flags;
                            memcpy(planes, base, sizeof(planes));
                            memcpy(&planes[field][leaf->attribute][leaf->component],
                                   injected + kind, sizeof(GLfloat));
                            memcpy(before, planes, sizeof(before));
                            for (attr = 0; attr < FRAG_ATTRIB_MAX; ++attr)
                                for (c = 0; c < 4; ++c)
                                    if (active[attr][c])
                                        memcpy(&expected.current[attr][c], &planes[0][attr][c], sizeof(GLfloat));
                            memset(&packet, 0, sizeof(packet));
                            packet.current = actual.current;
                            packet.start = (const GLfloat (*)[4]) planes[0];
                            packet.stepX = (const GLfloat (*)[4]) planes[1];
                            packet.stepY = (const GLfloat (*)[4]) planes[2];
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            flags = fetestexcept(FE_ALL_EXCEPT);
                            result = program->kernel->native_span_init(
                                (const GLfloat (*)[4]) program->kernelValues, &packet);
                            CHECK(result == (kind == 0) && fetestexcept(FE_ALL_EXCEPT) == flags);
                            CHECK(!memcmp(program->kernelValues, saved, bytes));
                            CHECK(!memcmp(before, planes, sizeof(before)));
                            CHECK(!memcmp(actual.before, blank.before, sizeof(blank.before)));
                            CHECK(!memcmp(actual.after, blank.after, sizeof(blank.after)));
                            if (result) CHECK(!memcmp(&actual, &expected, sizeof(actual)));
                            else for (attr = 0; attr < FRAG_ATTRIB_MAX; ++attr)
                                for (c = 0; c < 4; ++c)
                                    if (!active[attr][c])
                                        CHECK(!memcmp(&actual.current[attr][c], &blank.current[attr][c], sizeof(GLfloat)));
                            ++total;
                        }
            }
        }
    free(saved);
    CHECK(!fesetenv(&environment));
#if MESA_FAST_PROGRAM_SIMD
    _mm_setcsr(mxcsr);
#endif
    printf("PASS %u guarded initialization/bit-copy/FP comparisons\n", total);
    return 0;
}

static int
compare_sparse_initialization(void)
{
    static const GLuint swizzles[] = {
        MAKE_SWIZZLE4(SWIZZLE_X, SWIZZLE_X, SWIZZLE_Y, SWIZZLE_Y),
        MAKE_SWIZZLE4(SWIZZLE_Y, SWIZZLE_Y, SWIZZLE_Z, SWIZZLE_Z),
        MAKE_SWIZZLE4(SWIZZLE_Z, SWIZZLE_Z, SWIZZLE_W, SWIZZLE_W),
        MAKE_SWIZZLE4(SWIZZLE_X, SWIZZLE_Z, SWIZZLE_Z, SWIZZLE_Z),
        MAKE_SWIZZLE4(SWIZZLE_X, SWIZZLE_W, SWIZZLE_W, SWIZZLE_W),
        SWIZZLE_YYYY
    };
    GLuint pattern, mixed;
    for (pattern = 0; pattern < sizeof(swizzles) / sizeof(swizzles[0]); ++pattern)
        for (mixed = 0; mixed < 2; ++mixed) {
            struct source_program source;
            GLuint i, arg;
            CHECK(!source_create(&source));
            _mesa_destroy_fast_program(source.fast);
            _mesa_kernel_cache_invalidate(source.program);
            /* Exercise pairs at each offset, gaps and a singleton. Sharing
             * an attribute across arms also gives adjacent components
             * different value/derivative guard unions. */
            for (i = 0; i < source.program->NumInstructions; ++i)
                for (arg = 0; arg < 3; ++arg) {
                    struct prog_src_register *reg = source.program->Instructions[i].SrcReg + arg;
                    if (reg->File != PROGRAM_INPUT || reg->Index < FRAG_ATTRIB_VAR0) continue;
                    reg->Swizzle = swizzles[pattern];
                    if (mixed && (i == 5 || i == 6)) {
                        reg->Index = FRAG_ATTRIB_VAR0;
                        reg->Swizzle = SWIZZLE_XYZW;
                    }
                }
            source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
            CHECK(source.fast && source.fast->kernel && source.fast->kernel->native_span_init);
            CHECK(!compare_span_initialization(&source));
            source_destroy(&source);
        }
    return 0;
}

static int
compare_facing_only_spans(void)
{
    static const GLuint counts[] = {0, 1, 3, 4, 7, 17};
    struct source_program source;
    struct prog_instruction *inst;
    struct gl_fragment_span_inputs planes;
    GLfloat start[FRAG_ATTRIB_MAX][4] = {{0}}, dx[FRAG_ATTRIB_MAX][4] = {{0}};
    GLfloat (*saved)[4], (*expected)[4];
    GLubyte mask[17];
    size_t bytes;
    GLuint facing, pattern, n, lane, total = 0;
    CHECK(!source_create(&source));
    _mesa_destroy_fast_program(source.fast);
    _mesa_kernel_cache_invalidate(source.program);
    source.program->InputsRead = 1u << FRAG_ATTRIB_FOGC;
    source.program->NumInstructions = 2;
    inst = source.program->Instructions;
    instruction(inst, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[0].SrcReg[0].Index = FRAG_ATTRIB_FOGC;
    inst[0].SrcReg[0].Swizzle = SWIZZLE_YYYY;
    inst[0].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    inst[0].SrcReg[1].Index = 1;
    instruction(inst + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
    CHECK(source.fast && source.fast->kernel && source.fast->kernel->native_span);
    source_uniforms(&source, 0);
    CHECK(!source.fast->kernelSpanPlan || !source.fast->kernelSpanPlan->count);
    bytes = source.fast->kernel->count * sizeof(*saved);
    saved = (GLfloat (*)[4]) malloc(bytes);
    expected = (GLfloat (*)[4]) malloc(bytes);
    CHECK(saved && expected);
    memcpy(saved, source.fast->kernelValues, bytes);
    start[FRAG_ATTRIB_WPOS][3] = 1;
    dx[FRAG_ATTRIB_WPOS][3] = .03125f;
    planes.start = (const GLfloat (*)[4]) start;
    planes.stepX = (const GLfloat (*)[4]) dx;
    /* Facing has no perspective numerator or derivative. The C adapter
     * never reads a Y plane for this contract, even with varying Q. */
    planes.stepY = NULL;
    planes.available = ~0u;
    for (facing = 0; facing < 2; ++facing)
        for (pattern = 0; pattern < 5; ++pattern)
            for (n = 0; n < sizeof(counts) / sizeof(counts[0]); ++n) {
                struct span_image old, actual;
                int old_flags, actual_flags;
                planes.facing = (GLfloat) facing;
                for (lane = 0; lane < counts[n]; ++lane)
                    mask[lane] = pattern == 0 ? 1 : pattern == 1 ? 0 :
                        pattern == 2 ? lane % 3 != 0 : pattern == 3 ? lane >= 4 :
                        lane + 1 < counts[n];
                memset(&old, 0xa5, sizeof(old));
                actual = old;
                memcpy(source.fast->kernelValues, saved, bytes);
                feclearexcept(FE_ALL_EXCEPT);
                feraiseexcept(FE_DIVBYZERO);
                CHECK(reference_span(source.fast, &planes, mask, counts[n], old.colors));
                old_flags = fetestexcept(FE_ALL_EXCEPT);
                memcpy(expected, source.fast->kernelValues, bytes);
                memcpy(source.fast->kernelValues, saved, bytes);
                feclearexcept(FE_ALL_EXCEPT);
                feraiseexcept(FE_DIVBYZERO);
                CHECK(generated_span(source.fast, &planes, mask, counts[n], actual.colors));
                actual_flags = fetestexcept(FE_ALL_EXCEPT);
                CHECK(old_flags == actual_flags && !memcmp(&old, &actual, sizeof(old)));
                CHECK(!memcmp(expected, source.fast->kernelValues, bytes));
                ++total;
            }
    free(saved);
    free(expected);
    source_destroy(&source);
    printf("PASS %u facing-only spans without Y planes\n", total);
    return 0;
}

static int
compare_spans(struct source_program *source)
{
    static const GLuint counts[] = {0, 1, 2, 3, 4, 5, 7, 15, 16, 17, 32, 33, 97, 512, 513};
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    struct gl_program_fast *program = source->fast;
    const size_t bytes = program->kernel->count * sizeof(*program->kernelValues);
    GLfloat (*saved)[4] = (GLfloat (*)[4]) malloc(bytes);
    GLfloat (*expected)[4] = (GLfloat (*)[4]) malloc(bytes);
    GLuint r, ftz, epoch, phase, q, pattern, n, total = 0;
    CHECK(saved && expected);
    for (r = 0; r < 4; ++r)
        for (ftz = 0; ftz < 2; ++ftz) {
            CHECK(!fesetround(rounding[r]));
#if MESA_FAST_PROGRAM_SIMD
            _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
#else
            if (ftz) continue;
#endif
            for (epoch = 0; epoch < 3; ++epoch) {
                source_uniforms(source, epoch);
                memcpy(saved, program->kernelValues, bytes);
                for (phase = 0; phase < 7; ++phase)
                    for (q = 0; q < 17; ++q)
                        for (pattern = 0; pattern < 5; ++pattern)
                            for (n = 0; n < sizeof(counts) / sizeof(counts[0]); ++n) {
                                GLfloat start[FRAG_ATTRIB_MAX][4], dx[FRAG_ATTRIB_MAX][4];
                                GLfloat dy[FRAG_ATTRIB_MAX][4], before[3][FRAG_ATTRIB_MAX][4];
                                GLubyte mask[513];
                                struct span_image old, actual;
                                struct gl_fragment_span_inputs planes;
                                GLboolean old_ok, actual_ok;
                                int old_flags, actual_flags;
                                span_planes(start, dx, dy, mask, counts[n], q, phase, pattern);
                                planes.start = (const GLfloat (*)[4]) start;
                                planes.stepX = (const GLfloat (*)[4]) dx;
                                planes.stepY = (const GLfloat (*)[4]) dy;
                                planes.available = ~0u;
                                planes.facing = (GLfloat) (pattern & 1);
                                memcpy(before[0], start, sizeof(start));
                                memcpy(before[1], dx, sizeof(dx));
                                memcpy(before[2], dy, sizeof(dy));
                                memset(&old, 0xa5, sizeof(old));
                                actual = old;
                                memcpy(program->kernelValues, saved, bytes);
                                feclearexcept(FE_ALL_EXCEPT);
                                feraiseexcept(FE_DIVBYZERO);
                                old_ok = reference_span(program, &planes, mask, counts[n], old.colors);
                                old_flags = fetestexcept(FE_ALL_EXCEPT);
                                memcpy(expected, program->kernelValues, bytes);
                                memcpy(program->kernelValues, saved, bytes);
                                feclearexcept(FE_ALL_EXCEPT);
                                feraiseexcept(FE_DIVBYZERO);
                                actual_ok = generated_span(program, &planes, mask, counts[n], actual.colors);
                                actual_flags = fetestexcept(FE_ALL_EXCEPT);
                                if (!old_ok || actual_ok != old_ok || old_flags != actual_flags ||
                                    memcmp(&old, &actual, sizeof(old)) ||
                                    memcmp(expected, program->kernelValues, bytes) ||
                                    memcmp(before[0], start, sizeof(start)) ||
                                    memcmp(before[1], dx, sizeof(dx)) ||
                                    memcmp(before[2], dy, sizeof(dy))) {
                                    fprintf(stderr, "span mismatch: round=%u ftz=%u epoch=%u "
                                        "phase=%u q=%u mask=%u count=%u flags=%x/%x\n",
                                        r, ftz, epoch, phase, q, pattern, counts[n], old_flags, actual_flags);
                                    GLuint i;
                                    for (i = 0; i < program->kernel->count; ++i) {
                                        GLuint a[4], b[4];
                                        memcpy(a, expected[i], sizeof(a));
                                        memcpy(b, program->kernelValues[i], sizeof(b));
                                        if (memcmp(a, b, sizeof(a)))
                                            fprintf(stderr, "scratch[%u] %08x %08x %08x %08x / "
                                                "%08x %08x %08x %08x\n", i,
                                                a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
                                    }
                                    return 1;
                                }
                                ++total;
                            }
            }
        }
    free(saved);
    free(expected);
    printf("PASS %u exact span/color/scratch/canary/input/FP comparisons\n", total);
    return 0;
}

static int
compare_shader_reference(struct source_program *source)
{
    static const GLuint counts[] = {0, 1, 2, 3, 4, 5, 7, 15, 16, 17, 32, 33, 97, 512, 513};
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    struct mesa_kernel *kernel = (struct mesa_kernel *) source->fast->kernel;
    void (*native)(GLfloat (*)[4]) = kernel->native;
    const size_t bytes = kernel->count * sizeof(*source->fast->kernelValues);
    GLfloat (*saved)[4] = (GLfloat (*)[4]) malloc(bytes);
    GLuint r, ftz, epoch, q, pattern, n, total = 0;
    CHECK(saved && native);
    /* The interpolation matrix shares the native shader's spill contract.
     * Independently check its math against C/SSE too, including input reuse
     * after POW. Scratch policies differ, so compare colors and flags here. */
    for (r = 0; r < 4; ++r)
        for (ftz = 0; ftz < 2; ++ftz) {
            CHECK(!fesetround(rounding[r]));
#if MESA_FAST_PROGRAM_SIMD
            _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
#else
            if (ftz) continue;
#endif
            for (epoch = 0; epoch < 3; ++epoch) {
                source_uniforms(source, epoch);
                memcpy(saved, source->fast->kernelValues, bytes);
                for (q = 0; q < 2; ++q)
                    for (pattern = 0; pattern < 5; ++pattern)
                        for (n = 0; n < sizeof(counts) / sizeof(counts[0]); ++n) {
                            GLfloat start[FRAG_ATTRIB_MAX][4], dx[FRAG_ATTRIB_MAX][4];
                            GLfloat dy[FRAG_ATTRIB_MAX][4];
                            GLubyte mask[513];
                            struct gl_fragment_span_inputs planes;
                            struct span_image old, actual;
                            GLboolean old_ok, actual_ok;
                            int old_flags, actual_flags;
                            span_planes(start, dx, dy, mask, counts[n], q, 0, pattern);
                            planes.start = (const GLfloat (*)[4]) start;
                            planes.stepX = (const GLfloat (*)[4]) dx;
                            planes.stepY = (const GLfloat (*)[4]) dy;
                            planes.available = ~0u;
                            planes.facing = 1;
                            memset(&old, 0xa5, sizeof(old));
                            actual = old;
                            memcpy(source->fast->kernelValues, saved, bytes);
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            kernel->native = NULL;
                            old_ok = reference_span(source->fast, &planes, mask, counts[n], old.colors);
                            kernel->native = native;
                            old_flags = fetestexcept(FE_ALL_EXCEPT);
                            memcpy(source->fast->kernelValues, saved, bytes);
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            actual_ok = generated_span(source->fast, &planes, mask, counts[n], actual.colors);
                            actual_flags = fetestexcept(FE_ALL_EXCEPT);
                            if (!old_ok || old_ok != actual_ok || old_flags != actual_flags ||
                                memcmp(&old, &actual, sizeof(old))) {
                                fprintf(stderr, "independent shader mismatch: round=%u ftz=%u "
                                    "epoch=%u q=%u mask=%u count=%u flags=%x/%x\n",
                                    r, ftz, epoch, q, pattern, counts[n], old_flags, actual_flags);
                                return 1;
                            }
                            ++total;
                        }
            }
        }
    free(saved);
    printf("PASS %u independent C/SSE shader comparisons\n", total);
    return 0;
}

static int
compare_overflow_frontiers(void)
{
    static const GLuint starts[] = {0x7f400000u, 0x7f200000u, 0x7f000000u};
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    struct source_program source;
    struct mesa_kernel *kernel;
    GLfloat start[FRAG_ATTRIB_MAX][4], dx[FRAG_ATTRIB_MAX][4], dy[FRAG_ATTRIB_MAX][4];
    struct gl_fragment_span_inputs planes;
    const GLubyte mask[4] = {1, 1, 1, 1};
    GLuint r, ftz, sign, n, extra, total = 0;
    GLuint calls[4];
    size_t bytes;
    GLfloat (*saved)[4], (*expected)[4];
    CHECK(!source_create(&source));
    _mesa_destroy_fast_program(source.fast);
    _mesa_kernel_cache_invalidate(source.program);
    /* A negation shader cannot hide an extra interpolation overflow behind an
     * overflow in shader arithmetic. The first N advances are exact and
     * finite; one more advance overflows in every rounding mode. */
    source.program->NumInstructions = 2;
    source.program->InputsRead = 1u << FRAG_ATTRIB_VAR0;
    instruction(source.program->Instructions, OPCODE_MOV, PROGRAM_OUTPUT,
                FRAG_RESULT_COLR, WRITEMASK_XYZW);
    source.program->Instructions[0].SrcReg[0].NegateBase = NEGATE_XYZW;
    instruction(source.program->Instructions + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
    CHECK(source.fast);
    source_uniforms(&source, 0);
    kernel = (struct mesa_kernel *) source.fast->kernel;
    CHECK(kernel && kernel->native_span && kernel->native_span_tail);
    bytes = kernel->count * sizeof(*saved);
    saved = (GLfloat (*)[4]) malloc(bytes);
    expected = (GLfloat (*)[4]) malloc(bytes);
    CHECK(saved && expected);
    memcpy(saved, source.fast->kernelValues, bytes);
    memcpy(calls, tail_calls, sizeof(calls));
    native_entry = kernel->native_span;
    tail_entry = kernel->native_span_tail;
    kernel->native_span = count_native_call;
    kernel->native_span_tail = count_tail_call;
    planes.start = (const GLfloat (*)[4]) start;
    planes.stepX = (const GLfloat (*)[4]) dx;
    planes.stepY = (const GLfloat (*)[4]) dy;
    planes.available = ~0u;
    planes.facing = 1;
    for (r = 0; r < 4; ++r)
        for (ftz = 0; ftz < 2; ++ftz) {
            CHECK(!fesetround(rounding[r]));
#if MESA_FAST_PROGRAM_SIMD
            _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
#else
            if (ftz) continue;
#endif
            for (sign = 0; sign < 2; ++sign)
                for (n = 0; n < 3; ++n)
                    for (extra = 0; extra < 2; ++extra) {
                        const GLuint value = starts[n] | (sign << 31);
                        const GLuint step = 0x7e000000u | (sign << 31);
                        const GLuint count = n + 1 + extra;
                        struct span_image old, actual;
                        int old_flags, actual_flags;
                        GLuint c;
                        memset(start, 0, sizeof(start));
                        memset(dx, 0, sizeof(dx));
                        memset(dy, 0, sizeof(dy));
                        start[FRAG_ATTRIB_WPOS][3] = 1;
                        dx[FRAG_ATTRIB_WPOS][3] = .03125f;
                        for (c = 0; c < 4; ++c) {
                            memcpy(&start[FRAG_ATTRIB_VAR0][c], &value, sizeof(value));
                            memcpy(&dx[FRAG_ATTRIB_VAR0][c], &step, sizeof(step));
                        }
                        memset(&old, 0xa5, sizeof(old));
                        actual = old;
                        memcpy(source.fast->kernelValues, saved, bytes);
                        feclearexcept(FE_ALL_EXCEPT);
                        feraiseexcept(FE_DIVBYZERO);
                        CHECK(reference_span(source.fast, &planes, mask, count, old.colors));
                        old_flags = fetestexcept(FE_ALL_EXCEPT);
                        CHECK(!!(old_flags & FE_OVERFLOW) == extra);
                        memcpy(expected, source.fast->kernelValues, bytes);
                        memcpy(source.fast->kernelValues, saved, bytes);
                        feclearexcept(FE_ALL_EXCEPT);
                        feraiseexcept(FE_DIVBYZERO);
                        CHECK(generated_span(source.fast, &planes, mask, count, actual.colors));
                        actual_flags = fetestexcept(FE_ALL_EXCEPT);
                        CHECK(old_flags == actual_flags && !memcmp(&old, &actual, sizeof(old)));
                        CHECK(!memcmp(expected, source.fast->kernelValues, bytes));
                        ++total;
                    }
        }
    for (n = 1; n <= 3; ++n)
        CHECK(source.fast->kernelNativeSpanTail ? tail_calls[n] > calls[n] : tail_calls[n] == calls[n]);
    kernel->native_span = native_entry;
    kernel->native_span_tail = tail_entry;
    free(expected);
    free(saved);
    source_destroy(&source);
    printf("PASS %u exact overflow-frontier comparisons\n", total);
    return 0;
}

struct span_worker {
    struct gl_fragment_snapshot *snapshot;
    const struct span_image *expected;
    int failed;
};

static void
run_span_worker(struct span_worker *worker)
{
    GLfloat start[FRAG_ATTRIB_MAX][4], dx[FRAG_ATTRIB_MAX][4], dy[FRAG_ATTRIB_MAX][4];
    struct gl_fragment_span_inputs planes;
    GLubyte mask[513];
    GLuint repeat, pattern;
    planes.start = (const GLfloat (*)[4]) start;
    planes.stepX = (const GLfloat (*)[4]) dx;
    planes.stepY = (const GLfloat (*)[4]) dy;
    planes.available = ~0u;
    for (repeat = 0; repeat < 64 && !worker->failed; ++repeat)
        for (pattern = 0; pattern < 5; ++pattern) {
            struct span_image actual;
            span_planes(start, dx, dy, mask, 17, 1, 0, pattern);
            planes.facing = (GLfloat) (pattern & 1);
            memset(&actual, 0xa5, sizeof(actual));
            _mesa_execute_fragment_snapshot_span(worker->snapshot, &planes, mask, 17, actual.colors);
            if (memcmp(&actual, worker->expected + pattern, sizeof(actual)))
                worker->failed = 1;
        }
}

#if defined(PTHREADS)
static void *span_worker_main(void *data) { run_span_worker(data); return NULL; }
#elif defined(WIN32_THREADS)
static DWORD WINAPI span_worker_main(void *data) { run_span_worker(data); return 0; }
#endif

static int
snapshot_spans(struct source_program *source)
{
    struct gl_fragment_snapshot *snapshot;
    struct span_image expected[5];
    struct span_worker workers[4];
    GLfloat start[FRAG_ATTRIB_MAX][4], dx[FRAG_ATTRIB_MAX][4], dy[FRAG_ATTRIB_MAX][4];
    struct gl_fragment_span_inputs planes;
    GLubyte mask[513];
    GLuint i, started = 0;
    int failed = 0;
#if defined(PTHREADS)
    pthread_t threads[4];
#elif defined(WIN32_THREADS)
    HANDLE threads[4];
#endif
    source_uniforms(source, 0);
    snapshot = _mesa_capture_fragment_snapshot(source->fast, ~0u);
    CHECK(snapshot && snapshot->program.kernelNativeSpan == source->fast->kernelNativeSpan);
    CHECK(snapshot->program.kernelNativeSpanTail == source->fast->kernelNativeSpanTail);
    CHECK(snapshot->program.kernelNativeSpanInit == source->fast->kernelNativeSpanInit);
    planes.start = (const GLfloat (*)[4]) start;
    planes.stepX = (const GLfloat (*)[4]) dx;
    planes.stepY = (const GLfloat (*)[4]) dy;
    planes.available = ~0u;
    for (i = 0; i < 5; ++i) {
        span_planes(start, dx, dy, mask, 17, 1, 0, i);
        planes.facing = (GLfloat) (i & 1);
        memset(expected + i, 0xa5, sizeof(expected[i]));
        CHECK(reference_span(source->fast, &planes, mask, 17, expected[i].colors));
    }
    /* Frozen snapshots must keep their own uniforms, bindings and scratch,
     * even when cloned after the source program/context have been deleted. */
    source_uniforms(source, 1);
    source_destroy(source);
    for (i = 0; i < 4; ++i) {
        workers[i].snapshot = _mesa_clone_fragment_snapshot(snapshot);
        workers[i].expected = expected;
        workers[i].failed = 0;
        CHECK(workers[i].snapshot);
    }
    for (i = 0; i < 4; ++i) {
#if defined(PTHREADS)
        if (pthread_create(threads + i, NULL, span_worker_main, workers + i)) break;
#elif defined(WIN32_THREADS)
        threads[i] = CreateThread(NULL, 0, span_worker_main, workers + i, 0, NULL);
        if (!threads[i]) break;
#else
        run_span_worker(workers + i);
#endif
        ++started;
    }
    _mesa_destroy_fragment_snapshot(snapshot);
    for (i = 0; i < started; ++i) {
#if defined(PTHREADS)
        pthread_join(threads[i], NULL);
#elif defined(WIN32_THREADS)
        WaitForSingleObject(threads[i], INFINITE);
        CloseHandle(threads[i]);
#endif
        failed |= workers[i].failed;
    }
    for (i = 0; i < 4; ++i) _mesa_destroy_fragment_snapshot(workers[i].snapshot);
    CHECK(started == 4 && !failed);
    puts("PASS four frozen span workers after source deletion");
    return 0;
}

#ifndef NATIVE_SPAN_FIXTURE
int
main(int argc, char **argv)
{
    struct source_program source;
    struct mesa_kernel *kernel;
    fenv_t environment;
    GLboolean pow_shader = GL_FALSE, uncached = GL_FALSE, disabled = GL_FALSE;
    GLboolean tails_disabled = GL_FALSE;
    GLboolean init_disabled = GL_FALSE;
    GLboolean pressure = GL_FALSE;
    GLboolean mixed_guards = GL_FALSE, unconditional = GL_FALSE;
    int i, result;
#if MESA_FAST_PROGRAM_SIMD
    const unsigned int mxcsr = _mm_getcsr();
#endif
    for (i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--pow")) pow_shader = GL_TRUE;
        else if (!strcmp(argv[i], "--uncached")) uncached = GL_TRUE;
        else if (!strcmp(argv[i], "--disabled")) disabled = GL_TRUE;
        else if (!strcmp(argv[i], "--tails-disabled")) tails_disabled = GL_TRUE;
        else if (!strcmp(argv[i], "--init-disabled")) init_disabled = GL_TRUE;
        else if (!strcmp(argv[i], "--register-pressure")) pressure = GL_TRUE;
        else if (!strcmp(argv[i], "--mixed-guards")) mixed_guards = GL_TRUE;
        else if (!strcmp(argv[i], "--unconditional")) unconditional = GL_TRUE;
        else { fprintf(stderr, "unknown option: %s\n", argv[i]); return 1; }
    }
    option("OSMESA_SHADER_KERNEL", "1");
    option("OSMESA_KERNEL_JIT", "1");
    /* This fixture checks the narrow entry's incidental scratch contract.
     * The wide fixture separately checks its packed-color contract. */
    option("OSMESA_NATIVE_SPAN8", "0");
    option("OSMESA_DISABLE_KERNEL_SIMD", "0");
    option("OSMESA_DISABLE_FAST_FRAGMENT_SIMD", "0");
    option("OSMESA_DISABLE_SPAN_PLANS", uncached ? "1" : "0");
    option("OSMESA_DISABLE_NATIVE_SPANS", disabled ? "1" : "0");
    option("OSMESA_DISABLE_NATIVE_SPAN_TAILS", tails_disabled ? "1" : "0");
    option("OSMESA_DISABLE_NATIVE_SPAN_INIT", init_disabled ? "1" : "0");
    CHECK(!fegetenv(&environment));
    CHECK(!source_create(&source));
    if (pow_shader || mixed_guards || unconditional || pressure) {
        _mesa_destroy_fast_program(source.fast);
        _mesa_kernel_cache_invalidate(source.program);
        if (pressure) pressure_program(&source, pow_shader);
        else if (pow_shader) source.program->Instructions[8].Opcode = OPCODE_POW;
        /* One numerator has value/DDX under one arm and DDY under the other.
         * The generated input union must bind it for either uniform epoch. */
        if (mixed_guards)
            source.program->Instructions[5].SrcReg[0].Index = FRAG_ATTRIB_VAR0;
        /* A value used after the branch is unconditional, while its DDX
         * remains guarded. Do not overwrite inactive derivative scratch. */
        if (unconditional) {
            source.program->Instructions[8].SrcReg[2].File = PROGRAM_INPUT;
            source.program->Instructions[8].SrcReg[2].Index = FRAG_ATTRIB_VAR0;
        }
        source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
        CHECK(source.fast);
    }
    kernel = (struct mesa_kernel *) source.fast->kernel;
    if (!kernel || !kernel->native_span || !kernel->native_span_tail || !kernel->native_span_init) {
        source_destroy(&source);
        puts("SKIP native span backend unavailable for this program/platform");
        return 77;
    }
    CHECK(source.fast->kernelNativeSpan == !disabled);
    CHECK(source.fast->kernelNativeSpanTail == !(disabled || tails_disabled));
    CHECK(source.fast->kernelNativeSpanInit == !(disabled || init_disabled));
    CHECK((source.fast->kernelSpanPlan == NULL) == uncached);
    native_entry = kernel->native_span;
    kernel->native_span = count_native_call;
    tail_entry = kernel->native_span_tail;
    kernel->native_span_tail = count_tail_call;
    init_entry = kernel->native_span_init;
    kernel->native_span_init = count_init_call;
    {
        struct gl_fragment_span_inputs unavailable;
        struct span_image colors, before;
        const GLubyte mask[4] = {1, 1, 1, 1};
        /* Availability must reject the span before any plane is read. */
        memset(&unavailable, 0, sizeof(unavailable));
        memset(&colors, 0xa5, sizeof(colors));
        before = colors;
        GLuint count;
        for (count = 1; count <= 4; ++count) {
            CHECK(!generated_span(source.fast, &unavailable, mask, count, colors.colors));
            CHECK(!memcmp(&before, &colors, sizeof(colors)) && !native_calls && !init_calls);
            CHECK(!tail_calls[1] && !tail_calls[2] && !tail_calls[3]);
        }
    }
    result = compare_spans(&source);
    kernel->native_span = native_entry;
    kernel->native_span_tail = tail_entry;
    kernel->native_span_init = init_entry;
    CHECK(!result);
    CHECK(disabled ? !native_calls : native_calls != 0);
    for (i = 1; i <= 3; ++i)
        CHECK(disabled || tails_disabled ? !tail_calls[i] : tail_calls[i] != 0);
    /* POW consumes one interpolated component in the ordinary fixture;
     * scalar initialization deliberately stays in C. */
    CHECK(disabled || init_disabled || (pow_shader && !pressure) ? !init_calls : init_calls != 0);
    printf("NATIVE initialization calls %u (disabled=%u)\n", init_calls, init_disabled);
    printf("NATIVE span calls %u (pow=%u uncached=%u disabled=%u mixed=%u unconditional=%u)\n",
        native_calls, pow_shader, uncached, disabled, mixed_guards, unconditional);
    printf("NATIVE partial calls 1=%u 2=%u 3=%u (disabled=%u)\n",
        tail_calls[1], tail_calls[2], tail_calls[3], tails_disabled);
    printf("NATIVE register pressure=%u\n", pressure);
    CHECK(!compare_span_initialization(&source));
    CHECK(!compare_sparse_initialization());
    if (pressure) CHECK(!compare_shader_reference(&source));
    CHECK(!compare_overflow_frontiers());
    CHECK(!fesetround(FE_TONEAREST));
#if MESA_FAST_PROGRAM_SIMD
    _mm_setcsr(_mm_getcsr() & ~0x8040u);
#endif
    if (!uncached) CHECK(!snapshot_spans(&source));
    source_destroy(&source);
    CHECK(!compare_facing_only_spans());
    CHECK(!fesetenv(&environment));
#if MESA_FAST_PROGRAM_SIMD
    _mm_setcsr(mxcsr);
#endif
    return 0;
}

#endif /* NATIVE_SPAN_FIXTURE */
