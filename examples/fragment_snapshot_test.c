/* SPDX-License-Identifier: MIT
 * Packet snapshots must survive uniform changes, program replacement and
 * deletion of every source allocation. Exercise real adapters and kernels,
 * including allocation failures and independently executing worker clones.
 */
#define _POSIX_C_SOURCE 200809L
#include "glheader.h"
#include "context.h"
#include "glthread.h"
#include "prog_execute.h"
#include "prog_instruction.h"
#include "prog_parameter.h"
#include <fenv.h>

static int allocation_budget = -1;
static void *snapshot_malloc(size_t size)
{
    if (allocation_budget == 0) return NULL;
    if (allocation_budget > 0) --allocation_budget;
    return malloc(size);
}
static void *snapshot_calloc(size_t count, size_t size)
{
    if (allocation_budget == 0) return NULL;
    if (allocation_budget > 0) --allocation_budget;
    return calloc(count, size);
}

/* Inject failures only into the production adapter, without replacing the
 * allocator used by kernel compilation, the cache or the test itself. */
#define malloc snapshot_malloc
#define calloc snapshot_calloc
#include "../src/shader/prog_execute.c"
#undef malloc
#undef calloc

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; \
} } while (0)

/* No GL entry points or diagnostic dumps are used by this direct fixture. */
void _mesa_record_error(GLcontext *ctx, GLenum error)
{
    (void) ctx; (void) error;
    abort();
}
void _mesa_print_program(const struct gl_program *program)
{
    (void) program;
    abort();
}

static void
option(const char *name, const char *value)
{
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

static void
instruction(struct prog_instruction *inst, gl_inst_opcode opcode,
            GLuint file, GLuint index, GLuint mask)
{
    GLuint i;
    memset(inst, 0, sizeof(*inst));
    inst->Opcode = opcode;
    inst->DstReg.File = file;
    inst->DstReg.Index = index;
    inst->DstReg.WriteMask = mask;
    inst->DstReg.CondMask = COND_TR;
    for (i = 0; i < 3; ++i) {
        inst->SrcReg[i].File = PROGRAM_INPUT;
        inst->SrcReg[i].Index = FRAG_ATTRIB_VAR0;
        inst->SrcReg[i].Swizzle = SWIZZLE_NOOP;
    }
}

struct source_program {
    GLcontext *ctx;
    struct gl_program *program;
    struct gl_program_machine *machine;
    struct gl_program_fast *fast;
};

static void
source_destroy(struct source_program *source)
{
    _mesa_destroy_fast_program(source->fast);
    if (source->program) {
        _mesa_kernel_cache_destroy(source->program);
        if (source->program->Parameters) {
            free(source->program->Parameters->ParameterValues);
            free(source->program->Parameters);
        }
        free(source->program->Instructions);
        free(source->program);
    }
    free(source->machine);
    free(source->ctx);
    memset(source, 0, sizeof(*source));
}

static int
source_create(struct source_program *source)
{
    struct gl_program *p;
    struct prog_instruction *inst;
    memset(source, 0, sizeof(*source));
    source->ctx = (GLcontext *) calloc(1, sizeof(*source->ctx));
    source->machine = (struct gl_program_machine *) calloc(1, sizeof(*source->machine));
    p = source->program = (struct gl_program *) calloc(1, sizeof(*p));
    CHECK(source->ctx && source->machine && p);
    p->Target = GL_FRAGMENT_PROGRAM_ARB;
    p->OutputsWritten = 1u << FRAG_RESULT_COLR;
    p->InputsRead = (1u << FRAG_ATTRIB_VAR0) | (1u << (FRAG_ATTRIB_VAR0 + 1)) |
                    (1u << FRAG_ATTRIB_FOGC);
    p->NumInstructions = 11;
    inst = p->Instructions = (struct prog_instruction *) calloc(p->NumInstructions, sizeof(*inst));
    p->Parameters = (struct gl_program_parameter_list *) calloc(1, sizeof(*p->Parameters));
    CHECK(inst && p->Parameters);
    p->Parameters->NumParameters = 1;
    p->Parameters->ParameterValues = (GLfloat (*)[4]) calloc(1, 4 * sizeof(GLfloat));
    CHECK(p->Parameters->ParameterValues);
    instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
    inst[0].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    inst[0].SrcReg[0].Index = 0;
    inst[0].CondUpdate = 1;
    instruction(inst + 1, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
    inst[1].SrcReg[0].File = PROGRAM_UNDEFINED;
    inst[1].DstReg.CondMask = COND_NE;
    inst[1].DstReg.CondSwizzle = SWIZZLE_XXXX;
    inst[1].BranchTarget = 5;
    instruction(inst + 2, OPCODE_DDX, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    instruction(inst + 3, OPCODE_MAD, PROGRAM_TEMPORARY, 2, WRITEMASK_XYZW);
    inst[3].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    inst[3].SrcReg[1].Index = 1;
    inst[3].SrcReg[2].File = PROGRAM_TEMPORARY;
    inst[3].SrcReg[2].Index = 1;
    instruction(inst + 4, OPCODE_ELSE, PROGRAM_UNDEFINED, 0, 0);
    inst[4].BranchTarget = 8;
    instruction(inst + 5, OPCODE_DDY, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    inst[5].SrcReg[0].Index = FRAG_ATTRIB_VAR0 + 1;
    instruction(inst + 6, OPCODE_ADD, PROGRAM_TEMPORARY, 2, WRITEMASK_XYZW);
    inst[6].SrcReg[0].Index = FRAG_ATTRIB_VAR0 + 1;
    inst[6].SrcReg[1].File = PROGRAM_TEMPORARY;
    inst[6].SrcReg[1].Index = 1;
    instruction(inst + 7, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    instruction(inst + 8, OPCODE_MAD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[8].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[8].SrcReg[0].Index = 2;
    inst[8].SrcReg[1].File = PROGRAM_ENV_PARAM;
    inst[8].SrcReg[1].Index = 2;
    inst[8].SrcReg[2].File = PROGRAM_UNIFORM;
    inst[8].SrcReg[2].Index = 0;
    instruction(inst + 9, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_W);
    inst[9].SrcReg[0].Index = FRAG_ATTRIB_FOGC;
    inst[9].SrcReg[0].Swizzle = SWIZZLE_YYYY;
    instruction(inst + 10, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    _mesa_kernel_cache_init(p);
    source->fast = _mesa_create_fast_program(source->ctx, p, source->machine);
    CHECK(source->fast);
    return 0;
}

static void
source_uniforms(struct source_program *source, GLuint epoch)
{
    GLuint c;
    source->program->LocalParams[0][0] = epoch & 1 ? -0.0f : 1;
    for (c = 0; c < 4; ++c) {
        source->program->LocalParams[1][c] = .5f + .25f * (c + epoch);
        source->ctx->FragmentProgram.Parameters[2][c] = 1 + .125f * (c + epoch);
        source->program->Parameters->ParameterValues[0][c] = .25f * epoch - .125f * c;
    }
    if (epoch == 1) {
        const GLuint bits[4] = {0x80000000u, 0x7fc12345u, 1, 0x7f800000u};
        memcpy(source->program->Parameters->ParameterValues[0], bits, sizeof(bits));
        memcpy(source->ctx->FragmentProgram.Parameters[2], bits, sizeof(bits[0]));
    }
    _mesa_prepare_fast_program(source->fast);
}


/* Compare packed columns from four unrelated rows with the established C
 * span interpolator, not a second implementation of column advancement. */
static int
packet_columns(GLboolean dynamic)
{
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    static const GLfloat q[] = {1, 1.25f, -1, .125f, 64};
    static const GLfloat dq[] = {0, .03125f, .0625f, -.0078125f, .125f};
    const GLubyte mask[3] = {1, 1, 1};
    struct source_program source;
    struct gl_fragment_span_inputs planes[4];
    GLfloat data[4][3][FRAG_ATTRIB_MAX][4], saved[4][3][FRAG_ATTRIB_MAX][4];
    GLfloat rows[4][3][4], expected[4][4];
    struct packet_image {
        GLuint before[4];
        GLfloat colors[4][4];
        GLuint after[4];
    } actual, blank;
    GLuint r, ftz, epoch, shape, lane, a, c, count, kind, total = 0;
    fenv_t environment;
#if MESA_FAST_PROGRAM_SIMD
    const unsigned int mxcsr = _mm_getcsr();
#endif
    CHECK(!fegetenv(&environment));
    option("OSMESA_DISABLE_INPUT_PLANS", dynamic ? "0" : "1");
    CHECK(!source_create(&source));
    memset(&blank, 0xa5, sizeof(blank));
    for (r = 0; r < 4; ++r)
        for (ftz = 0; ftz < 2; ++ftz) {
            CHECK(!fesetround(rounding[r]));
#if MESA_FAST_PROGRAM_SIMD
            _mm_setcsr((_mm_getcsr() & ~_MM_FLUSH_ZERO_MASK) |
                       (ftz ? _MM_FLUSH_ZERO_ON : 0));
#endif
            for (epoch = 0; epoch < 3; ++epoch) {
                struct gl_fragment_snapshot *snapshot;
                source_uniforms(&source, epoch);
                CHECK(_mesa_fragment_packet_supported(source.fast, ~0u));
                snapshot = _mesa_capture_fragment_snapshot(source.fast, ~0u);
                CHECK(snapshot);
                CHECK(snapshot->program.kernelNativePacketInputs == source.fast->kernelNativePacketInputs);
                for (shape = 0; shape < 5; ++shape) {
                    memset(data, 0, sizeof(data));
                    for (lane = 0; lane < 4; ++lane) {
                        planes[lane].start = (const GLfloat (*)[4]) data[lane][0];
                        planes[lane].stepX = (const GLfloat (*)[4]) data[lane][1];
                        planes[lane].stepY = (const GLfloat (*)[4]) data[lane][2];
                        planes[lane].available = ~0u;
                        planes[lane].facing = (GLfloat) (lane & 1);
                        data[lane][0][FRAG_ATTRIB_WPOS][3] = q[shape] + .125f * lane;
                        data[lane][1][FRAG_ATTRIB_WPOS][3] = dq[shape];
                        data[lane][2][FRAG_ATTRIB_WPOS][3] = -.015625f;
                        for (a = FRAG_ATTRIB_VAR0; a < FRAG_ATTRIB_VAR0 + 2; ++a)
                            for (c = 0; c < 4; ++c) {
                                data[lane][0][a][c] = .1f * (a + c + lane);
                                data[lane][1][a][c] = .03f * (c + 1);
                                data[lane][2][a][c] = -.07f * (lane + 1);
                            }
                        data[lane][0][FRAG_ATTRIB_VAR0][0] = -0.0f;
                        CHECK(fast_execute_interpolated_fragment_span(source.fast,
                            planes + lane, mask, 3, rows[lane]));
                    }
                    memcpy(saved, data, sizeof(data));
                    for (count = 1; count <= 4; ++count) {
                        for (lane = 0; lane < count; ++lane)
                            memcpy(expected[lane], rows[lane][(shape + lane) % 3], sizeof(expected[0]));
                        for (; lane < 4; ++lane)
                            memcpy(expected[lane], expected[count - 1], sizeof(expected[0]));
                        for (kind = 0; kind < 2; ++kind) {
                            actual = blank;
                            for (lane = 0; lane < count; ++lane) {
                                const GLuint column = (shape + lane) % 3;
                                if (kind) _mesa_snapshot_fragment_column(snapshot, planes + lane, lane, column);
                                else _mesa_gather_fragment_packet_column(source.fast, planes + lane, lane, column);
                            }
                            if (kind) _mesa_execute_fragment_snapshot(snapshot, count, actual.colors);
                            else _mesa_execute_fragment_packet(source.fast, count, actual.colors);
                            CHECK(!memcmp(actual.colors, expected, sizeof(expected)));
                            CHECK(!memcmp(actual.before, blank.before, sizeof(actual.before)));
                            CHECK(!memcmp(actual.after, blank.after, sizeof(actual.after)));
                            CHECK(!memcmp(data, saved, sizeof(data)));
                            ++total;
                        }
                    }
                }
                _mesa_destroy_fragment_snapshot(snapshot);
            }
        }
    source_destroy(&source);
    CHECK(!fesetenv(&environment));
#if MESA_FAST_PROGRAM_SIMD
    _mm_setcsr(mxcsr);
#endif
    printf("Short packet columns: %u C-span comparisons (dynamic=%u)\n", total, dynamic);
    return 0;
}

/* Compare the complete scratch image and sticky flags before any shader
 * runs. Poisoned inactive planes expose accidental loads, while distinct
 * NaN payloads expose operand-order changes in scalar interpolation. */
static GLuint forbiddenPacketCalls;
static GLboolean
forbidden_packet_input(GLfloat (*values)[4], const struct gl_fragment_span_inputs *span,
                       GLuint lane)
{
    (void) values; (void) span; (void) lane;
    ++forbiddenPacketCalls;
    return GL_FALSE;
}

static int
packet_input_arithmetic(GLuint variant)
{
    static const GLuint bits[] = {
        0, 0x80000000u, 0x3f800000u, 0xbf800000u,
        0x3f400000u, 1, 0x80000001u, 0x00800000u,
        0x7f7fffffu, 0xff7fffffu, 0x7f800000u, 0xff800000u,
        0x7fc00123u, 0xffc00456u, 0x7f800789u, 0xff800abcu
    };
    static const int modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    struct source_program source;
    GLfloat planes[3][FRAG_ATTRIB_MAX][4];
    struct gl_fragment_span_inputs span;
    GLfloat (*saved)[4], (*expected)[4];
    GLuint r, ftz, epoch, shape, lane, column, a, c, axis, total = 0;
    GLuint nativeCount = 0, rejectedCount = 0;
    GLuint inactiveDerivativeChecks = 0;
    size_t bytes;
    fenv_t environment;
#if MESA_FAST_PROGRAM_SIMD
    const unsigned mxcsr = _mm_getcsr();
#endif
    CHECK(!fegetenv(&environment));
    option("OSMESA_DISABLE_INPUT_PLANS", "0");
    CHECK(!source_create(&source));
    if (variant) {
        _mesa_destroy_fast_program(source.fast);
        _mesa_kernel_cache_invalidate(source.program);
        /* Value/DDX and DDY demand the same numerator under opposite arms.
         * The second variant also makes that value unconditional. */
        if (variant == 3) source.program->Instructions[5].Opcode = OPCODE_MOV;
        else source.program->Instructions[5].SrcReg[0].Index = FRAG_ATTRIB_VAR0;
        if (variant == 2) {
            source.program->Instructions[8].SrcReg[2].File = PROGRAM_INPUT;
            source.program->Instructions[8].SrcReg[2].Index = FRAG_ATTRIB_VAR0;
        }
        source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
        CHECK(source.fast);
    }
    if (!source.fast->kernelNativePacketInputs) {
        source_destroy(&source);
        CHECK(!fesetenv(&environment));
#if MESA_FAST_PROGRAM_SIMD
        _mm_setcsr(mxcsr);
#endif
        puts("Packet input arithmetic: C gather retained");
        return 0;
    }
    bytes = source.fast->kernel->count * sizeof(*saved);
    saved = malloc(bytes);
    expected = malloc(bytes);
    CHECK(saved && expected);
    span.start = (const GLfloat (*)[4]) planes[0];
    span.stepX = (const GLfloat (*)[4]) planes[1];
    span.stepY = (const GLfloat (*)[4]) planes[2];
    span.available = ~0u;
    span.facing = -0.0f;
    for (r = 0; r < 4; ++r)
        for (ftz = 0; ftz < 2; ++ftz) {
            CHECK(!fesetround(modes[r]));
#if MESA_FAST_PROGRAM_SIMD
            _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
#endif
            for (epoch = 0; epoch < 3; ++epoch) {
                source_uniforms(&source, epoch);
                memcpy(saved, source.fast->kernelValues, bytes);
                for (shape = 0; shape < 49; ++shape) {
                    const GLuint poison = 0x7f800123u;
                    for (axis = 0; axis < 3; ++axis)
                        for (a = 0; a < FRAG_ATTRIB_MAX; ++a)
                            for (c = 0; c < 4; ++c)
                                memcpy(&planes[axis][a][c], &poison, sizeof(poison));
                    for (a = 0; a < source.fast->kernelSpanPlan->count; ++a) {
                        const struct fast_span_binding *leaf = source.fast->kernelSpanPlan->inputs + a;
                        for (axis = 0; axis < 3; ++axis) {
                            const GLuint value = shape == 48 ? 0x3e800000u :
                                bits[(shape + 3 * axis + a) % 16];
                            memcpy(&planes[axis][leaf->attribute][leaf->component], &value, sizeof(value));
                        }
                    }
                    for (axis = 0; axis < 3; ++axis) {
                        const GLuint value = shape == 48 ? 0x3f800000u :
                            bits[(shape / 3 + axis) % 16];
                        memcpy(&planes[axis][FRAG_ATTRIB_WPOS][3], &value, sizeof(value));
                    }
                    for (column = 0; column < 3; ++column)
                        for (lane = 0; lane < 4; ++lane) {
                            int oldFlags, nativeFlags;
                            struct mesa_kernel *kernel = (struct mesa_kernel *) source.fast->kernel;
                            GLboolean (*entry)(GLfloat (*)[4], const struct gl_fragment_span_inputs *, GLuint) =
                                kernel->native_packet_input[column];
                            const GLboolean inactive = !fast_kernel_input_bindings(source.fast)->derivatives;
                            memcpy(source.fast->kernelValues, saved, bytes);
                            source.fast->kernelNativePacketInputs = GL_FALSE;
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            _mesa_gather_fragment_packet_column(source.fast, &span, lane, column);
                            oldFlags = fetestexcept(FE_ALL_EXCEPT);
                            memcpy(expected, source.fast->kernelValues, bytes);
                            memcpy(source.fast->kernelValues, saved, bytes);
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            if (source.fast->kernel->native_packet_input[column](source.fast->kernelValues, &span, lane)) {
                                CHECK(!memcmp(expected, source.fast->kernelValues, bytes));
                                CHECK(oldFlags == fetestexcept(FE_ALL_EXCEPT));
                                ++nativeCount;
                            } else {
                                CHECK(shape != 48); /* Inactive poison cannot reject finite live planes. */
                                CHECK(!memcmp(saved, source.fast->kernelValues, bytes));
                                CHECK(fetestexcept(FE_ALL_EXCEPT) == FE_DIVBYZERO);
                                ++rejectedCount;
                            }
                            memcpy(source.fast->kernelValues, saved, bytes);
                            source.fast->kernelNativePacketInputs = GL_TRUE;
                            feclearexcept(FE_ALL_EXCEPT);
                            feraiseexcept(FE_DIVBYZERO);
                            if (inactive) {
                                forbiddenPacketCalls = 0;
                                kernel->native_packet_input[column] = forbidden_packet_input;
                            }
                            _mesa_gather_fragment_packet_column(source.fast, &span, lane, column);
                            kernel->native_packet_input[column] = entry;
                            if (inactive) {
                                CHECK(!forbiddenPacketCalls);
                                ++inactiveDerivativeChecks;
                            }
                            nativeFlags = fetestexcept(FE_ALL_EXCEPT);
                            if (oldFlags != nativeFlags || memcmp(expected, source.fast->kernelValues, bytes)) {
                                fprintf(stderr, "packet input mismatch round=%u ftz=%u epoch=%u shape=%u column=%u lane=%u flags=%x/%x\n",
                                        r, ftz, epoch, shape, column, lane, oldFlags, nativeFlags);
                                for (a = 0; a < source.fast->kernel->count; ++a) {
                                    GLuint oldBits, nativeBits;
                                    memcpy(&oldBits, &expected[a][lane], sizeof(oldBits));
                                    memcpy(&nativeBits, &source.fast->kernelValues[a][lane], sizeof(nativeBits));
                                    if (oldBits != nativeBits)
                                        fprintf(stderr, "value %u op=%u attr=%u component=%u bits=%08x/%08x\n",
                                            a, source.fast->kernel->nodes[a].op,
                                            source.fast->kernel->nodes[a].index,
                                            source.fast->kernel->nodes[a].component, oldBits, nativeBits);
                                }
                                return 1;
                            }
                            ++total;
                        }
                }
            }
        }
    free(expected);
    free(saved);
    source_destroy(&source);
    CHECK(!fesetenv(&environment));
#if MESA_FAST_PROGRAM_SIMD
    _mm_setcsr(mxcsr);
#endif
    CHECK(nativeCount && rejectedCount);
    CHECK(variant != 3 || inactiveDerivativeChecks);
    printf("Packet input arithmetic: %u exact scratch/flag comparisons (%u native, %u rejected, variant=%u)\n",
           total, nativeCount, rejectedCount, variant);
    printf("Packet input inactive-derivative checks: %u\n", inactiveDerivativeChecks);
    return 0;
}

static void
gather(struct gl_program_fast *program, struct gl_fragment_snapshot *snapshot,
       GLuint count, GLuint seed)
{
    GLfloat start[FRAG_ATTRIB_MAX][4], dx[FRAG_ATTRIB_MAX][4], dy[FRAG_ATTRIB_MAX][4];
    struct gl_fragment_span_inputs planes;
    GLuint lane, c, a;
    memset(&planes, 0, sizeof(planes));
    planes.start = (const GLfloat (*)[4]) start;
    planes.stepX = (const GLfloat (*)[4]) dx;
    planes.stepY = (const GLfloat (*)[4]) dy;
    planes.available = ~0u;
    for (lane = 0; lane < count; ++lane) {
        memset(start, 0, sizeof(start)); memset(dx, 0, sizeof(dx)); memset(dy, 0, sizeof(dy));
        start[FRAG_ATTRIB_WPOS][3] = 1 + .25f * lane;
        dx[FRAG_ATTRIB_WPOS][3] = .03125f;
        dy[FRAG_ATTRIB_WPOS][3] = -.015625f;
        planes.facing = (GLfloat) ((lane + seed) & 1);
        for (a = FRAG_ATTRIB_VAR0; a < FRAG_ATTRIB_VAR0 + 2; ++a)
            for (c = 0; c < 4; ++c) {
                start[a][c] = .125f * (seed + 2 * lane + c + a);
                dx[a][c] = .0625f * (lane + c + 1);
                dy[a][c] = -.03125f * (seed + c + 1);
            }
        if (snapshot) _mesa_snapshot_fragment_lane(snapshot, &planes, lane);
        else _mesa_gather_fragment_packet_lane(program, &planes, lane);
    }
}

#define SEEDS 7
struct snapshot_worker {
    struct gl_fragment_snapshot *snapshot;
    const GLfloat (*expected)[4][4][4];
    int failed, in_place;
};

static void
worker_run(struct snapshot_worker *worker)
{
    GLuint repeat, seed, count;
    for (repeat = 0; repeat < 30 && !worker->failed; ++repeat) {
        struct gl_fragment_snapshot *copy = worker->in_place ? worker->snapshot :
            _mesa_clone_fragment_snapshot(worker->snapshot);
        if (!copy) { worker->failed = 1; return; }
        for (seed = 0; seed < SEEDS; ++seed)
            for (count = 1; count <= 4; ++count) {
                GLfloat colors[4][4];
                gather(NULL, copy, count, seed);
                _mesa_execute_fragment_snapshot(copy, count, colors);
                if (memcmp(colors, worker->expected[seed][count - 1], sizeof(colors)))
                    worker->failed = 1;
            }
        if (!worker->in_place) _mesa_destroy_fragment_snapshot(copy);
    }
}

#if defined(PTHREADS)
static void *worker_main(void *data) { worker_run((struct snapshot_worker *) data); return NULL; }
#elif defined(WIN32_THREADS)
static DWORD WINAPI worker_main(void *data) { worker_run((struct snapshot_worker *) data); return 0; }
#endif

static int
check_workers(struct gl_fragment_snapshot *snapshot,
              const GLfloat expected[SEEDS][4][4][4], GLboolean shared)
{
    struct snapshot_worker workers[4];
    GLuint i, started = 0;
    int failed = 0;
#if defined(PTHREADS)
    pthread_t threads[4];
#elif defined(WIN32_THREADS)
    HANDLE threads[4];
#endif
    for (i = 0; i < 4; ++i) {
        workers[i].snapshot = shared ? snapshot : _mesa_clone_fragment_snapshot(snapshot);
        workers[i].expected = expected;
        workers[i].failed = !workers[i].snapshot;
        workers[i].in_place = shared && i == 0;
        if (workers[i].failed) break;
    }
    if (i != 4) {
        if (!shared)
            while (i) _mesa_destroy_fragment_snapshot(workers[--i].snapshot);
        _mesa_destroy_fragment_snapshot(snapshot);
        return 1;
    }
    for (i = 0; i < 4; ++i) {
#if defined(PTHREADS)
        if (pthread_create(threads + i, NULL, worker_main, workers + i)) break;
#elif defined(WIN32_THREADS)
        threads[i] = CreateThread(NULL, 0, worker_main, workers + i, 0, NULL);
        if (!threads[i]) break;
#else
        worker_run(workers + i);
#endif
        ++started;
    }
    /* Either delete the parent while independently owned children execute,
     * or execute it while other threads clone its frozen uniform state. */
    if (!shared) _mesa_destroy_fragment_snapshot(snapshot);
    for (i = 0; i < started; ++i) {
#if defined(PTHREADS)
        pthread_join(threads[i], NULL);
#elif defined(WIN32_THREADS)
        WaitForSingleObject(threads[i], INFINITE);
        CloseHandle(threads[i]);
#endif
        failed |= workers[i].failed;
    }
    if (shared) _mesa_destroy_fragment_snapshot(snapshot);
    else for (i = 0; i < 4; ++i) _mesa_destroy_fragment_snapshot(workers[i].snapshot);
    CHECK(started == 4 && !failed);
    return 0;
}

static int
lifecycle(GLboolean dynamic)
{
    struct source_program source;
    struct gl_fragment_snapshot *snapshots[3];
    GLfloat expected[3][SEEDS][4][4][4];
    GLuint epoch, seed, count;
    option("OSMESA_DISABLE_INPUT_PLANS", dynamic ? "0" : "1");
    CHECK(!source_create(&source));
    for (epoch = 0; epoch < 3; ++epoch) {
        GLbitfield available = (1u << FRAG_ATTRIB_VAR0) | (1u << (FRAG_ATTRIB_VAR0 + 1));
        if (epoch == 2) {
            _mesa_destroy_fast_program(source.fast);
            _mesa_kernel_cache_invalidate(source.program);
            source.program->Instructions[8].Opcode = OPCODE_MUL;
            source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
            CHECK(source.fast);
        }
        source_uniforms(&source, epoch);
        if (dynamic) available = 1u << (FRAG_ATTRIB_VAR0 + (epoch & 1));
        CHECK(_mesa_fragment_packet_supported(source.fast, available));
        CHECK(!_mesa_capture_fragment_snapshot(source.fast, 0));
        snapshots[epoch] = _mesa_capture_fragment_snapshot(source.fast, available);
        CHECK(snapshots[epoch]);
        for (seed = 0; seed < SEEDS; ++seed)
            for (count = 1; count <= 4; ++count) {
                gather(source.fast, NULL, count, seed);
                _mesa_execute_fragment_packet(source.fast, count, expected[epoch][seed][count - 1]);
            }
        /* Every failing allocation must release its acquired cache reference.
         * Stop at the first complete capture, then repeat for cloning. */
        {
            int clone, budget;
            for (clone = 0; clone < 2; ++clone) {
                for (budget = 0; budget < 12; ++budget) {
                    struct gl_fragment_snapshot *copy;
                    allocation_budget = budget;
                    copy = clone ? _mesa_clone_fragment_snapshot(snapshots[epoch]) :
                        _mesa_capture_fragment_snapshot(source.fast, available);
                    allocation_budget = -1;
                    if (copy) { _mesa_destroy_fragment_snapshot(copy); break; }
                }
                CHECK(budget >= 3 && budget < 12);
            }
        }
    }
    CHECK(memcmp(expected[0], expected[1], sizeof(expected[0])));
    CHECK(memcmp(expected[0], expected[2], sizeof(expected[0])));
    source_destroy(&source);
    for (epoch = 0; epoch < 3; ++epoch)
        CHECK(!check_workers(snapshots[epoch], (const GLfloat (*)[4][4][4]) expected[epoch], epoch == 2));
    return 0;
}

static int
rejections(void)
{
    GLuint test;
    option("OSMESA_DISABLE_INPUT_PLANS", "0");
    for (test = 0; test < 5; ++test) {
        struct source_program source;
        struct gl_program *p;
        struct prog_instruction *inst;
        CHECK(!source_create(&source));
        p = source.program;
        inst = p->Instructions;
        _mesa_destroy_fast_program(source.fast);
        _mesa_kernel_cache_invalidate(p);
        p->NumInstructions = 2;
        instruction(inst, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
        inst[0].SrcReg[1].Index = FRAG_ATTRIB_VAR0 + 1;
        if (test == 0) {
            /* Texture callbacks cannot be captured without texture state. */
            inst[0].Opcode = OPCODE_TEX;
            inst[0].TexSrcTarget = TEXTURE_2D_INDEX;
        } else if (test == 1) {
            p->OutputsWritten = 1u << FRAG_RESULT_DEPR;
            inst[0].DstReg.Index = FRAG_RESULT_DEPR;
            inst[0].DstReg.WriteMask = WRITEMASK_Z;
        } else if (test == 2) {
            inst[0].SrcReg[0].Index = FRAG_ATTRIB_COL0;
        } else if (test == 3) {
            /* Computed derivatives require spatial helper invocations. */
            inst[0].DstReg.File = PROGRAM_TEMPORARY;
            inst[0].DstReg.Index = 0;
            instruction(inst + 1, OPCODE_DDX, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
            inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
            inst[1].SrcReg[0].Index = 0;
            p->NumInstructions = 3;
        } else {
            inst[1] = inst[0];
            instruction(inst, OPCODE_KIL, PROGRAM_UNDEFINED, 0, 0);
            p->NumInstructions = 3;
        }
        instruction(inst + p->NumInstructions - 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        source.fast = _mesa_create_fast_program(source.ctx, p, source.machine);
        if (test < 4) CHECK(source.fast && source.fast->kernel);
        source_uniforms(&source, 0);
        CHECK(!_mesa_capture_fragment_snapshot(source.fast, ~0u));
        source_destroy(&source);
    }
    return 0;
}

static int
uniform_branch(void)
{
    struct source_program source;
    struct gl_fragment_snapshot *snapshot;
    GLfloat expected[SEEDS][4][4][4];
    GLuint seed, count;
    option("OSMESA_DISABLE_INPUT_PLANS", "0");
    CHECK(!source_create(&source));
    _mesa_destroy_fast_program(source.fast);
    _mesa_kernel_cache_invalidate(source.program);
    instruction(source.program->Instructions + 6, OPCODE_MOV,
                PROGRAM_TEMPORARY, 2, WRITEMASK_XYZW);
    source.program->Instructions[6].SrcReg[0].File = PROGRAM_UNIFORM;
    source.program->Instructions[6].SrcReg[0].Index = 0;
    source.program->Instructions[9].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    source.program->Instructions[9].SrcReg[0].Index = 1;
    source.fast = _mesa_create_fast_program(source.ctx, source.program, source.machine);
    CHECK(source.fast);
    source_uniforms(&source, 1);
    /* A varying program can select a uniform-only branch for this draw.
     * Its empty active bindings must remain valid after copying/cloning. */
    snapshot = _mesa_capture_fragment_snapshot(source.fast, 0);
    CHECK(snapshot);
    for (seed = 0; seed < SEEDS; ++seed)
        for (count = 1; count <= 4; ++count) {
            gather(source.fast, NULL, count, seed);
            _mesa_execute_fragment_packet(source.fast, count, expected[seed][count - 1]);
        }
    source_uniforms(&source, 0);
    CHECK(!_mesa_capture_fragment_snapshot(source.fast, 0));
    source_destroy(&source);
    CHECK(!check_workers(snapshot, (const GLfloat (*)[4][4][4]) expected, GL_TRUE));
    return 0;
}

/* Selection must retain a proven sampling shortcut without native code,
 * including the temporary moves introduced by GLSL lowering. Reject output
 * changes and broader programs even when the cheap opcode filter admits
 * them; the component proof, not the filter, establishes the contract. */
static int
automatic_texture_shortcuts(void)
{
    const char *oldJIT = getenv("OSMESA_KERNEL_JIT");
    char *savedJIT = oldJIT ? (char *) malloc(strlen(oldJIT) + 1) : NULL;
    GLuint test;
    CHECK(!oldJIT || savedJIT);
    if (oldJIT) strcpy(savedJIT, oldJIT);
    option("OSMESA_KERNEL_JIT", "0");
    for (test = 0; test < 12; ++test) {
        struct source_program source;
        struct gl_program *p;
        struct prog_instruction *inst;
        GLuint disabled;
        CHECK(!source_create(&source));
        _mesa_destroy_fast_program(source.fast);
        source.fast = NULL;
        _mesa_kernel_cache_invalidate(source.program);
        p = source.program;
        inst = p->Instructions;
        p->NumInstructions = 4;
        p->InputsRead = 1u << FRAG_ATTRIB_VAR0;
        instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
        instruction(inst + 1, OPCODE_TEX, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
        inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
        inst[1].SrcReg[0].Index = 0;
        inst[1].TexSrcTarget = TEXTURE_2D_INDEX;
        instruction(inst + 2, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
        inst[2].SrcReg[0].File = PROGRAM_TEMPORARY;
        inst[2].SrcReg[0].Index = 1;
        switch (test) {
        case 1: inst[1].Opcode = OPCODE_TXP; break;
        case 2: inst[1].Opcode = OPCODE_TXB; break;
        case 3: inst[0].SrcReg[0].Swizzle = SWIZZLE_XXXX; break;
        case 4: inst[2].SrcReg[0].Swizzle = SWIZZLE_YYYY; break;
        case 5: inst[2].DstReg.WriteMask = WRITEMASK_XYZ; break;
        case 6: inst[0].Opcode = OPCODE_ADD; break;
        case 7: inst[0].SrcReg[0].NegateBase = NEGATE_XYZW; break;
        case 8: inst[1].DstReg.CondMask = COND_NE; break;
        case 9: inst[2].Opcode = OPCODE_MUL; break;
        case 10:
            inst[3] = inst[2];
            inst[2] = inst[1];
            inst[2].DstReg.Index = 2;
            inst[3].SrcReg[0].Index = 2;
            p->NumInstructions = 5;
            break;
        case 11:
            instruction(inst + 3, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_DEPR, WRITEMASK_Z);
            p->OutputsWritten |= 1u << FRAG_RESULT_DEPR;
            p->NumInstructions = 5;
            break;
        }
        instruction(inst + p->NumInstructions - 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        for (disabled = 0; disabled < 2; ++disabled) {
            option("OSMESA_SHADER_KERNEL", disabled ? "0" : NULL);
            source.fast = _mesa_create_fast_program(source.ctx, p, source.machine);
            CHECK((source.fast && source.fast->kernel) == (!disabled && test < 4));
            if (source.fast && source.fast->kernel) {
                CHECK(source.fast->kernel->texture_color);
                CHECK(!source.fast->kernel->native_code);
            }
            _mesa_destroy_fast_program(source.fast);
            source.fast = NULL;
        }
        source_destroy(&source);
        option("OSMESA_SHADER_KERNEL", "1");
    }
    option("OSMESA_KERNEL_JIT", savedJIT);
    free(savedJIT);
    return 0;
}

int main(void)
{
    option("OSMESA_SHADER_KERNEL", "1");
    option("OSMESA_KERNEL_DUMP", NULL);
    CHECK(!_mesa_capture_fragment_snapshot(NULL, ~0u));
    CHECK(!_mesa_clone_fragment_snapshot(NULL));
    _mesa_destroy_fragment_snapshot(NULL);
    CHECK(!packet_columns(GL_FALSE));
    CHECK(!packet_columns(GL_TRUE));
    CHECK(!packet_input_arithmetic(0));
    CHECK(!packet_input_arithmetic(1));
    CHECK(!packet_input_arithmetic(2));
    CHECK(!packet_input_arithmetic(3));
    CHECK(!lifecycle(GL_FALSE));
    CHECK(!lifecycle(GL_TRUE));
    CHECK(!rejections());
    CHECK(!uniform_branch());
    CHECK(!automatic_texture_shortcuts());
    printf("Fragment snapshots: uniform edits, replacement, deletion, allocation failures and worker clones passed\n");
    return 0;
}
