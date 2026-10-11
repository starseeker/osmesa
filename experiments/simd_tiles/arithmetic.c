/* SPDX-License-Identifier: MIT
 * Replay actual captured component graphs using the current SSE2 JIT and
 * a derived eight-lane AVX2 JIT with the same allocation and operation order.
 * This measures arithmetic headroom and a simple adapter, not whole frames
 * or the production fused interpolation entry. No renderer is modified.
 */
#define _GNU_SOURCE
#include "trace.h"
#include <fenv.h>
#include <stdint.h>
#include <time.h>
#include <sched.h>
#include <unistd.h>
#include <emmintrin.h>
#include "macros.h"
#include "../../src/shader/prog_kernel_jit.c"

static void
prototype_pow8(GLfloat (*storage)[4], GLuint result, GLuint a, GLuint b)
{
    GLfloat (*values)[8] = (GLfloat (*)[8]) storage;
    GLuint lane;
    for (lane = 0; lane < 8; ++lane)
        values[result][lane] = (GLfloat) pow((double) values[a][lane],
                                            (double) values[b][lane]);
}
#include "wide.h"

static uint64_t
now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) abort();
    return (uint64_t) ts.tv_sec * 1000000000u + ts.tv_nsec;
}

static void *
load_array(FILE *in, size_t bytes)
{
    void *data = malloc(bytes ? bytes : 1);
    if (!data || fread(data, 1, bytes, in) != bytes) abort();
    return data;
}

typedef GLfloat prototype_four[4];
static prototype_four *
load_kernel(const char *path, struct mesa_kernel *k)
{
    struct prototype_kernel_header h;
    unsigned i;
    GLfloat (*values)[4];
    FILE *in = fopen(path, "rb");
    if (!in || fread(&h, sizeof(h), 1, in) != 1 || h.magic != 0x53494d44 ||
        !h.count || h.count > 65536 || h.input_groups > FRAG_ATTRIB_MAX * 3) abort();
    memset(k, 0, sizeof(*k));
    memset(k->output, 0xff, sizeof(k->output));
    k->count = h.count; k->uniform_count = h.uniform_count;
    k->input_count = h.input_count; k->input_group_count = h.input_groups;
    k->derivatives = h.derivatives; k->quad = h.quad;
    k->simd = GL_TRUE; k->target = GL_FRAGMENT_PROGRAM_ARB;
    k->output_count = 1; k->output_attributes[0] = FRAG_RESULT_COLR;
    memcpy(k->output[FRAG_RESULT_COLR], h.output, sizeof(h.output));
    k->nodes = load_array(in, k->count * sizeof(*k->nodes));
    k->schedule = load_array(in, k->count * sizeof(*k->schedule));
    if (h.guards) {
        k->guards = load_array(in, k->count * sizeof(*k->guards));
        k->guard_end = load_array(in, k->count * sizeof(*k->guard_end));
    }
    k->input_groups = load_array(in, k->input_group_count * sizeof(*k->input_groups));
    k->stage_count = h.stages;
    k->stages = calloc(k->stage_count ? k->stage_count : 1, sizeof(*k->stages));
    if (!k->stages) abort();
    for (i = 0; i < k->stage_count; ++i) {
        unsigned range[3];
        if (fread(range, sizeof(unsigned), 3, in) != 3) abort();
        k->stages[i].first = range[0]; k->stages[i].end = range[1];
        k->stages[i].texture = range[2];
    }
    values = load_array(in, k->count * sizeof(*values));
    if (fgetc(in) != EOF || fclose(in)) abort();
    _mesa_kernel_native_create(k);
    if (!k->native) { fprintf(stderr, "Captured kernel lacks native reference\n"); abort(); }
    return values;
}

static void *
compile_wide(const struct mesa_kernel *k, size_t *size)
{
    struct kernel_assembler *a = calloc(1, sizeof(*a));
    void *code = NULL;
    unsigned i, c, step, first = k->uniform_count + k->input_count;
    if (!a) return NULL;
    if (setjmp(a->oom)) goto done;
    a->registers = malloc(k->count * sizeof(*a->registers));
    a->last_use = calloc(k->count, sizeof(*a->last_use));
    a->outputs = calloc(k->count, sizeof(*a->outputs));
    if (!a->registers || !a->last_use || !a->outputs) goto done;
    memset(a->registers, 0xff, k->count * sizeof(*a->registers));
    memset(a->resident, 0xff, sizeof(a->resident));
    for (i = 0; i < 4; ++i) a->outputs[k->output[FRAG_RESULT_COLR][i]] = 1;
    for (step = first; step < k->count; ++step) {
        const struct mesa_kernel_node *n = k->nodes + k->schedule[step];
        unsigned arity = n->op <= MESA_K_RSQ ? 1 :
            n->op == MESA_K_TEXTURE ? 5 : n->op == MESA_K_SELECT ? 3 : 2;
        for (c = 0; c < arity; ++c) a->last_use[n->src[c]] = step;
    }
    dasm_init(a, 1);
    dasm_setupglobal(a, NULL, 0);
    dasm_setup(a, prototype_actions);
    dasm_growpc(a, 1 + 3 * k->count);
    if (!prototype_emit_range(a, k, first, k->count, 0, 1,
                               GL_FALSE, GL_FALSE, GL_FALSE)) goto done;
    if (dasm_link(a, &a->size) != DASM_S_OK || !a->size) goto done;
    a->code = kernel_code_alloc(a->size);
    if (!a->code || dasm_encode(a, a->code) != DASM_S_OK ||
        !kernel_code_seal(a->code, a->size)) goto done;
    code = a->code; a->code = NULL; *size = a->size;
done:
    kernel_code_free(a->code, a->size);
    if (a->state) dasm_free(a);
    free(a->registers); free(a->last_use); free(a->outputs); free(a);
    return code;
}

static uint32_t random_state = 0x75fb9137;
static uint32_t
random_word(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    return random_state ^= random_state << 5;
}

static int
validate(const struct mesa_kernel *k, const GLfloat (*seed)[4], void (*wide)(void *))
{
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    static const uint32_t exceptional[] = {0, 0x80000000, 1, 0x80000001,
        0x007fffff, 0x00800000, 0x7f7fffff, 0xff7fffff, 0x7f800000, 0xff800000,
        0x7fc12345, 0xffc54321, 0x7f812345};
    GLfloat (*small)[4] = calloc(2 * k->count, sizeof(*small));
    GLfloat (*large)[8] = calloc(k->count, sizeof(*large));
    unsigned r, ftz, test, i, lane, c, checks = 0, saved = _mm_getcsr();
    if (!small || !large) abort();
    for (r = 0; r < 4; ++r) for (ftz = 0; ftz < 2; ++ftz) {
        if (fesetround(rounding[r])) abort();
        _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
        for (test = 0; test < 256; ++test) {
            for (i = 0; i < k->count; ++i) for (lane = 0; lane < 8; ++lane) {
                GLfloat value = seed[i][lane % 4];
                if (k->nodes[i].op == MESA_K_INPUT || k->nodes[i].op == MESA_K_DDX ||
                    k->nodes[i].op == MESA_K_DDY) {
                    value = ((int) (random_word() % 32769) - 16384) / 8192.0f;
                    if (test % 4 == 0) {
                        uint32_t bits = exceptional[random_word() %
                            (sizeof(exceptional) / sizeof(*exceptional))];
                        memcpy(&value, &bits, sizeof(value));
                    }
                }
                small[(lane / 4) * k->count + i][lane % 4] = large[i][lane] = value;
            }
            /* Exercise both sides of the generated uniform guard tests,
             * beyond the one material state retained by the capture. */
            if (k->guards && test % 8 < 2) for (i = 0; i < k->count; ++i) {
                const unsigned guard = k->guards[i];
                if (guard == MESA_KERNEL_NONE) continue;
                for (lane = 0; lane < 8; ++lane)
                    small[(lane / 4) * k->count + guard][lane % 4] =
                        large[guard][lane] = (GLfloat) (test % 8);
            }
            feclearexcept(FE_ALL_EXCEPT);
            k->native(small); k->native(small + k->count);
            i = fetestexcept(FE_ALL_EXCEPT);
            feclearexcept(FE_ALL_EXCEPT);
            wide(large);
            if ((unsigned) fetestexcept(FE_ALL_EXCEPT) != i) {
                fprintf(stderr, "exception mismatch r=%u ftz=%u test=%u\n", r, ftz, test);
                return 1;
            }
            for (c = 0; c < 4; ++c) for (lane = 0; lane < 8; ++lane) {
                unsigned id = k->output[FRAG_RESULT_COLR][c];
                if (memcmp(&small[(lane / 4) * k->count + id][lane % 4],
                           &large[id][lane], sizeof(GLfloat))) {
                    fprintf(stderr, "output mismatch r=%u ftz=%u test=%u lane=%u channel=%u\n",
                            r, ftz, test, lane, c);
                    return 1;
                }
                ++checks;
            }
        }
    }
    _mm_setcsr(saved); fesetround(FE_TONEAREST);
    free(small); free(large);
    printf("VALIDATED %u output components, four rounding modes and FTZ, including exceptional inputs\n", checks);
    return 0;
}

int
main(int argc, char **argv)
{
    struct mesa_kernel k;
    GLfloat (*seed)[4], *values = NULL, *input = NULL, output[8][4];
    void (*wide)(void *);
    void *code;
    size_t code_size = 0;
    unsigned i, lane, c, p, width, active, packets, gather, active_nodes = 0;
    uint64_t begin, end, iterations, it;
    int cpu_before, cpu_after, result = 0;
    double checksum = 0;
    if (argc != 3 && argc != 6) {
        fprintf(stderr, "usage: %s capture --validate | capture width active gather iterations\n", argv[0]);
        return 2;
    }
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("avx2")) { fprintf(stderr, "AVX2 unavailable\n"); return 77; }
    seed = load_kernel(argv[1], &k);
    for (i = k.uniform_count + k.input_count; i < k.count; ++i) {
        const unsigned id = k.schedule[i];
        if (!k.guards || k.guards[id] == MESA_KERNEL_NONE || seed[k.guards[id]][0] != 0)
            ++active_nodes;
    }
    code = compile_wide(&k, &code_size);
    if (!code) { fprintf(stderr, "Wide compilation failed\n"); return 1; }
    memcpy(&wide, &code, sizeof(wide));
    if (argc == 3) {
        result = validate(&k, (const GLfloat (*)[4]) seed, wide);
        goto cleanup;
    }
    width = (unsigned) strtoul(argv[2], NULL, 10);
    active = (unsigned) strtoul(argv[3], NULL, 10);
    gather = (unsigned) strtoul(argv[4], NULL, 10);
    iterations = strtoull(argv[5], NULL, 10);
    if ((width != 4 && width != 8) || !active || active > 8 || gather > 1 || !iterations) return 2;
    packets = (active + width - 1) / width;
    values = calloc(packets * k.count * width, sizeof(*values));
    input = calloc(8 * (k.input_count ? k.input_count : 1), sizeof(*input));
    if (!values || !input) abort();
    for (p = 0; p < packets; ++p) for (i = 0; i < k.count; ++i)
        for (lane = 0; lane < width; ++lane)
            values[(p * k.count + i) * width + lane] = seed[i][lane % 4];
    for (i = 0; i < k.input_count; ++i) for (lane = 0; lane < 8; ++lane) {
        GLfloat value = .125f + .03125f * (i + lane);
        unsigned id = k.schedule[k.uniform_count + i];
        input[lane * k.input_count + i] = value;
        if (lane < packets * width)
            values[((lane / width) * k.count + id) * width + lane % width] = value;
    }
    usleep(40000); /* Observer brackets are outside the measured loop. */
    cpu_before = sched_getcpu(); begin = now();
    printf("BENCH_WINDOW begin_ns=%llu cpu=%d\n", (unsigned long long) begin, cpu_before);
    fflush(stdout);
    for (it = 0; it < iterations; ++it) for (p = 0; p < packets; ++p) {
        GLfloat *packet = values + p * k.count * width;
        if (gather) for (i = 0; i < k.input_count; ++i) {
            const unsigned id = k.schedule[k.uniform_count + i];
            for (lane = 0; lane < width; ++lane) {
                const unsigned column = MIN2(p * width + lane, active - 1);
                packet[id * width + lane] = input[column * k.input_count + i];
            }
        }
        if (width == 4) k.native((GLfloat (*)[4]) packet);
        else wide(packet);
        if (gather) for (lane = 0; lane < width && p * width + lane < active; ++lane)
            for (c = 0; c < 4; ++c)
                output[p * width + lane][c] = packet[k.output[FRAG_RESULT_COLR][c] * width + lane];
    }
    end = now(); cpu_after = sched_getcpu();
    printf("BENCH_WINDOW end_ns=%llu cpu=%d\n", (unsigned long long) end, cpu_after);
    fflush(stdout); usleep(40000);
    if (gather) for (lane = 0; lane < active; ++lane)
        for (c = 0; c < 4; ++c) checksum += output[lane][c];
    else for (p = 0; p < packets; ++p) for (c = 0; c < 4; ++c)
        checksum += values[(p * k.count + k.output[FRAG_RESULT_COLR][c]) * width];
    printf("{\"width\":%u,\"active\":%u,\"gather\":%u,\"nodes\":%u,\"varying\":%u,\"active_nodes\":%u,\"inputs\":%u,\"allocation_bytes\":%zu,\"iterations\":%llu,\"ns_per_active\":%.6f,\"checksum\":%.9g}\n",
        width, active, gather, k.count, k.count - k.uniform_count - k.input_count,
        active_nodes, k.input_count, width == 8 ? code_size : k.native_size,
        (unsigned long long) iterations, (double) (end - begin) / iterations / active, checksum);
    result = cpu_before == cpu_after ? 0 : 1;
cleanup:
    kernel_code_free(code, code_size); _mesa_kernel_native_destroy(&k);
    free(k.nodes); free(k.schedule); free(k.guards); free(k.guard_end);
    free(k.input_groups); free(k.stages); free(seed); free(values); free(input);
    return result;
}
