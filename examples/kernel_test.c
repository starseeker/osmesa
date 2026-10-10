/* SPDX-License-Identifier: MIT
 * Direct compiler tests also exercise the portable, non-SIMD executor.
 * No GL context or host instruction set is required for these checks.
 */
#define _POSIX_C_SOURCE 200809L
#include "glheader.h"
#include "glapi/glthread.h"
#include "shader/prog_kernel.h"
#include "shader/prog_instruction.h"
#include "shader/prog_parameter.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; \
} } while (0)

static void
instruction(struct prog_instruction *i, gl_inst_opcode op,
            GLuint file, GLuint index, GLuint mask)
{
    GLuint s;
    memset(i, 0, sizeof(*i));
    i->Opcode = op;
    i->DstReg.File = file;
    i->DstReg.Index = index;
    i->DstReg.WriteMask = mask;
    i->DstReg.CondMask = COND_TR;
    for (s = 0; s < 3; ++s) {
        i->SrcReg[s].File = PROGRAM_INPUT;
        i->SrcReg[s].Swizzle = SWIZZLE_NOOP;
    }
}

static int
cache_value(const struct mesa_kernel *k, const struct gl_program *p,
            GLfloat expected)
{
    GLfloat (*values)[4] = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
    GLuint i, lane;
    int ok = 1;
    if (!values) return 0;
    _mesa_kernel_prepare(k, p, NULL, values);
    for (i = 0; i < k->count; ++i)
        if (k->nodes[i].op == MESA_K_INPUT)
            for (lane = 0; lane < 4; ++lane)
                values[i][lane] = k->nodes[i].index ? 2.0f : 1.0f;
    _mesa_kernel_execute(k, values);
    for (lane = 0; lane < 4; ++lane)
        ok &= values[k->output[0][0]][lane] == expected;
    free(values);
    return ok;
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

/* Run last: change the policy while old adapters still own cached code.
 * Equivalent policies must share an entry; disabling either JIT or SIMD
 * must never borrow an executable entry from an earlier native request. */
static int
cache_policy(void)
{
    const char *requests[] = { NULL, "1", "0", "", "1", NULL };
    struct gl_program p;
    struct prog_instruction inst[2];
    struct mesa_kernel_cache_entry *entries[12], *seen[2][2] = {{0}};
    const struct mesa_kernel *kernels[12];
    GLuint disabled, request, count = 0, i;
    GLboolean supported = GL_FALSE, default_native = GL_FALSE;
#if defined(OSMESA_ENABLE_SHADER_JIT) && \
    (defined(__x86_64__) || defined(_M_X64)) && \
    (defined(_WIN32) || defined(__unix__) || defined(__APPLE__))
    supported = GL_TRUE;
#ifndef _WIN32
    default_native = GL_TRUE;
#endif
#endif
    memset(&p, 0, sizeof(p));
    p.Target = GL_VERTEX_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 2;
    instruction(inst, OPCODE_ADD, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
    inst[0].SrcReg[1].Index = 1;
    instruction(inst + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    _mesa_kernel_cache_init(&p);
    for (disabled = 0; disabled < 2; ++disabled) {
        option("OSMESA_DISABLE_KERNEL_SIMD", disabled ? "1" : "0");
        for (request = 0; request < 6; ++request) {
            GLboolean enabled;
            GLboolean requested = requests[request] ?
                requests[request][0] == '1' : default_native;
            option("OSMESA_KERNEL_JIT", requests[request]);
            enabled = _mesa_kernel_native_enabled();
            CHECK(enabled == (supported && !disabled && requested));
            entries[count] = _mesa_kernel_cache_acquire(&p, kernels + count);
            CHECK(entries[count] && kernels[count]);
            if (!enabled) CHECK(!kernels[count]->native_code);
            if (seen[disabled][enabled])
                CHECK(entries[count] == seen[disabled][enabled]);
            else {
                CHECK(entries[count] != seen[disabled][!enabled]);
                seen[disabled][enabled] = entries[count];
            }
            ++count;
        }
    }
    _mesa_kernel_cache_destroy(&p);
    for (i = 0; i < count; ++i) {
        CHECK(cache_value(kernels[i], &p, 3.0f));
        _mesa_kernel_cache_release(entries[i]);
    }
    return 0;
}

/* Build the dependency graph directly so frontend simplification cannot
 * remove operand aliases. Cover dying, shared and previously published
 * operands, including GT/GE's reversed comparison order. Deliberately
 * misalign scratch to keep resident-register optimizations independent
 * of any alignment assumption about the memory fallback. */
static int
native_operand_chains(void)
{
    static const enum mesa_kernel_op ops[] = {
        MESA_K_ADD, MESA_K_SUB, MESA_K_MUL, MESA_K_MIN, MESA_K_MAX,
        MESA_K_EQ, MESA_K_NE, MESA_K_LT, MESA_K_LE, MESA_K_GT, MESA_K_GE,
        MESA_K_NEG, MESA_K_INT
    };
    static const GLuint bits[] = {
        0, 0x80000000, 0x3f800000, 0xbf800000, 0x3e000000, 0xbfa00000,
        0x4b000001, 0xcb000001, 0x7f7fffff, 0xff7fffff, 0x00800000,
        0x80800000, 1, 0x80000001, 0x7f800000, 0xff800000,
        0x7fc01234, 0xffc05678, 0x3f800001, 0xbf7fffff
    };
    struct mesa_kernel k;
    struct mesa_kernel_node nodes[7];
    GLuint schedule[7] = {0, 1, 2, 3, 4, 5, 6};
    GLfloat reference[7][4], *storage;
    GLfloat (*actual)[4];
    GLuint op, layout, shift, offset, i, c, lane, cases = 0, hash = 2166136261u;
    if (!_mesa_kernel_native_enabled()) return 0;
    storage = (GLfloat *) malloc(sizeof(reference) + 5 * sizeof(GLfloat));
    CHECK(storage);
    actual = (GLfloat (*)[4]) (storage + 1);
    for (op = 0; op < sizeof(ops) / sizeof(ops[0]); ++op)
        for (layout = 0; layout < 6; ++layout) {
            memset(&k, 0, sizeof(k));
            memset(nodes, 0, sizeof(nodes));
            memset(k.output, 0xff, sizeof(k.output));
            k.nodes = nodes;
            k.schedule = schedule;
            k.count = 7;
            k.input_count = 2;
            k.simd = GL_TRUE;
            nodes[0].op = nodes[1].op = MESA_K_INPUT;
            nodes[2].op = nodes[3].op = nodes[5].op = MESA_K_NEG;
            nodes[2].src[0] = 0;
            nodes[3].src[0] = 1;
            nodes[4].op = ops[op];
            nodes[4].src[0] = 2;
            nodes[4].src[1] = layout == 1 ? 2 : 3;
            nodes[5].src[0] = 4;
            nodes[6].op = MESA_K_ADD;
            nodes[6].src[0] = layout == 2 ? 2 : layout == 3 ? 3 : 5;
            nodes[6].src[1] = 0;
            k.output[0][0] = 5;
            k.output[0][1] = 6;
            k.output[0][2] = layout == 4 ? 2 : 4;
            k.output[0][3] = layout == 5 ? 3 : 1;
            _mesa_kernel_native_create(&k);
            CHECK(k.native);
            for (shift = 0; shift < sizeof(bits) / sizeof(bits[0]); ++shift)
                for (offset = 0; offset < sizeof(bits) / sizeof(bits[0]); ++offset) {
                    memset(storage, 0xa5, sizeof(reference) + 5 * sizeof(GLfloat));
                    memset(reference, 0xac, sizeof(reference));
                    for (i = 0; i < 2; ++i)
                        for (lane = 0; lane < 4; ++lane) {
                            const GLuint sample = (shift + lane + i * offset) %
                                (sizeof(bits) / sizeof(bits[0]));
                            memcpy(reference[i] + lane, bits + sample, sizeof(GLfloat));
                        }
                    memcpy(actual, reference, sizeof(reference));
                    _mesa_kernel_run(&k, reference);
                    _mesa_kernel_execute(&k, actual);
                    CHECK(!memcmp(actual, reference, 2 * sizeof(*actual)));
                    for (c = 0; c < 4; ++c)
                        for (lane = 0; lane < 4; ++lane) {
                            const GLuint id = k.output[0][c];
                            const GLfloat want = reference[id][lane], got = actual[id][lane];
                            const GLboolean arithmetic = id == 6 ||
                                ((id == 4 || id == 5) && (ops[op] == MESA_K_ADD ||
                                  ops[op] == MESA_K_SUB || ops[op] == MESA_K_MUL));
                            GLuint word;
                            CHECK((arithmetic && want != want && got != got) ||
                                  !memcmp(&want, &got, sizeof(got)));
                            memcpy(&word, &got, sizeof(word));
                            hash = (hash ^ word) * 16777619u;
                        }
                    for (i = 0; i < sizeof(GLfloat); ++i)
                        CHECK(((const GLubyte *) storage)[i] == 0xa5);
                    for (i = 0; i < 4 * sizeof(GLfloat); ++i)
                        CHECK(((const GLubyte *) (actual + k.count))[i] == 0xa5);
                    ++cases;
                }
            _mesa_kernel_native_destroy(&k);
        }
    free(storage);
    printf("Native operand chains: %u packets, hash %08x\n", cases, hash);
    return 0;
}

static GLuint native_fragment_cases;

/* Compare fused gather/shading/store with the ordinary native entry.
 * Gather padded and scattered columns at allocation boundaries, alternate
 * live uniforms, and alias RGBA output with input storage. Poisoned input
 * scratch also detects stores to components excluded by uniform guards. */
static int
native_fragment_packets(const struct gl_program *p, const struct mesa_kernel *k)
{
    static const GLuint columns[][4] = {
        {0, 1, 2, 3},
        {MAX_WIDTH - 4, MAX_WIDTH - 2, MAX_WIDTH - 3, MAX_WIDTH - 1},
        {MAX_WIDTH - 1, MAX_WIDTH - 1, MAX_WIDTH - 1, MAX_WIDTH - 1},
        {1, MAX_WIDTH - 1, MAX_WIDTH - 1, MAX_WIDTH - 1},
        {MAX_WIDTH - 1, 0, 3, 3},
        {MAX_WIDTH - 1, 0, MAX_WIDTH / 2, MAX_WIDTH - 2}
    };
    static const GLuint bits[] = {
        0, 0x80000000, 0x3e800000, 0xbfa00000, 0x3f19999a,
        1, 0x7f7fffff, 0x7f800000, 0xff800000, 0x7fc12345, 0xffc54321
    };
    GLuint attributes = 1, pattern, exceptional, alias, attr, c, lane, i;
    size_t bytes;
    GLfloat (*inputs)[MAX_WIDTH][4], (*saved)[MAX_WIDTH][4];
    GLfloat (*actual)[4], (*reference)[4];
    CHECK(k->native_fragment);
    for (i = 0; i < k->input_group_count; ++i)
        if (attributes <= k->input_groups[i].attribute)
            attributes = k->input_groups[i].attribute + 1;
    bytes = attributes * sizeof(*inputs);
    inputs = (GLfloat (*)[MAX_WIDTH][4]) malloc(bytes);
    saved = (GLfloat (*)[MAX_WIDTH][4]) malloc(bytes);
    actual = (GLfloat (*)[4]) malloc((k->count + 2) * sizeof(*actual));
    reference = (GLfloat (*)[4]) malloc(k->count * sizeof(*reference));
    CHECK(inputs && saved && actual && reference);
    for (pattern = 0; pattern < sizeof(columns) / sizeof(columns[0]); ++pattern)
        for (exceptional = 0; exceptional < 2; ++exceptional)
            for (alias = 0; alias < 2; ++alias) {
                GLfloat colors[6][4], expected[4][4];
                GLfloat (*output)[4] = alias ? inputs[0] + MAX_WIDTH - 4 : colors + 1;
                const GLuint samples = exceptional ? sizeof(bits) / sizeof(bits[0]) : 5;
                memset(inputs, 0xac, bytes);
                memset(colors, 0x5a, sizeof(colors));
                for (attr = 0; attr < attributes; ++attr)
                    for (lane = 0; lane < 4; ++lane)
                        for (c = 0; c < 4; ++c) {
                            const GLuint column = columns[pattern][lane];
                            const GLuint sample = (column + attr * 7 + c * 3 + pattern) % samples;
                            memcpy(inputs[attr][column] + c, bits + sample, sizeof(GLfloat));
                        }
                memcpy(saved, inputs, bytes);
                memset(actual, 0xa5, (k->count + 2) * sizeof(*actual));
                _mesa_kernel_prepare(k, p, NULL, actual + 1);
                memcpy(reference, actual + 1, k->count * sizeof(*reference));
                for (i = 0; i < k->count; ++i)
                    if (k->nodes[i].op == MESA_K_INPUT &&
                        (!k->guards || k->guards[i] == MESA_KERNEL_NONE ||
                         reference[k->guards[i]][0] != 0.0f))
                        for (lane = 0; lane < 4; ++lane)
                            reference[i][lane] = inputs[k->nodes[i].index]
                                [columns[pattern][lane]][k->nodes[i].component];
                _mesa_kernel_execute(k, reference);
                for (lane = 0; lane < 4; ++lane)
                    for (c = 0; c < 4; ++c)
                        expected[lane][c] = reference[k->output[FRAG_RESULT_COLR][c]][lane];
                k->native_fragment(actual + 1,
                    (const GLfloat (*)[MAX_WIDTH][4]) inputs, columns[pattern], output);
                CHECK(!memcmp(output, expected, sizeof(expected)));
                for (i = 0; i < sizeof(*actual); ++i) {
                    CHECK(((const GLubyte *) actual[0])[i] == 0xa5);
                    CHECK(((const GLubyte *) actual[k->count + 1])[i] == 0xa5);
                    CHECK(((const GLubyte *) colors[0])[i] == 0x5a);
                    CHECK(((const GLubyte *) colors[5])[i] == 0x5a);
                }
                for (i = 0; i < k->count; ++i)
                    if (k->nodes[i].op == MESA_K_INPUT)
                        CHECK(!memcmp(actual[i + 1], reference[i], sizeof(*actual)));
                if (alias) memcpy(saved[0] + MAX_WIDTH - 4, expected, sizeof(expected));
                CHECK(!memcmp(inputs, saved, bytes));
                ++native_fragment_cases;
            }
    free(inputs);
    free(saved);
    free(actual);
    free(reference);
    return 0;
}

/* Give each component of one attribute a different uniform guard. The
 * all-guarded variant can omit the entire array; the other always needs X
 * while still leaving inactive Y/Z/W input scratch untouched. */
static int
native_fragment_component_guards(void)
{
    struct gl_program p;
    struct prog_instruction inst[20];
    GLuint unconditional, pc, c, flags;
    memset(&p, 0, sizeof(p));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.Instructions = inst;
    p.OutputsWritten = 1u << FRAG_RESULT_COLR;
    for (c = 0; c < 4; ++c) p.LocalParams[1][c] = (c + 1) * .25f;
    for (unconditional = 0; unconditional < 2; ++unconditional) {
        struct mesa_kernel *k;
        pc = 0;
        instruction(inst + pc, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
        inst[pc].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
        inst[pc++].SrcReg[0].Index = 1;
        for (c = 0; c < 4; ++c) {
            GLuint branch = 0;
            if (c || !unconditional) {
                instruction(inst + pc, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
                inst[pc].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
                inst[pc].SrcReg[0].Swizzle = MAKE_SWIZZLE4(c, c, c, c);
                inst[pc++].CondUpdate = 1;
                branch = pc++;
                instruction(inst + branch, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
                inst[branch].SrcReg[0].File = PROGRAM_UNDEFINED;
                inst[branch].DstReg.CondMask = COND_NE;
                inst[branch].DstReg.CondSwizzle = SWIZZLE_XXXX;
            }
            instruction(inst + pc, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, 1u << c);
            inst[pc].SrcReg[0].Index = FRAG_ATTRIB_COL0;
            inst[pc].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
            inst[pc++].SrcReg[1].Index = 1;
            if (branch) {
                inst[branch].BranchTarget = pc;
                instruction(inst + pc++, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
            }
        }
        instruction(inst + pc++, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        p.NumInstructions = pc;
        CHECK(pc <= sizeof(inst) / sizeof(inst[0]));
        k = _mesa_kernel_create(&p);
        CHECK(k);
        if (k->native)
            for (flags = 0; flags < 16; ++flags) {
                for (c = 0; c < 4; ++c)
                    p.LocalParams[0][c] = flags & (1u << c) ? -1.0f : -0.0f;
                CHECK(native_fragment_packets(&p, k) == 0);
            }
        _mesa_kernel_destroy(k);
    }
    return 0;
}

struct cache_worker {
    const struct gl_program *program;
    const struct mesa_kernel *kernel;
    int failed;
};

static void
cache_worker_run(struct cache_worker *worker)
{
    GLuint i;
    for (i = 0; i < 100; ++i) {
        const struct mesa_kernel *k;
        struct mesa_kernel_cache_entry *entry =
            _mesa_kernel_cache_acquire(worker->program, &k);
        if (!entry || k != worker->kernel ||
            !cache_value(k, worker->program, 3.0f)) worker->failed = 1;
        _mesa_kernel_cache_release(entry);
    }
}

#if defined(PTHREADS)
static void *
cache_worker_main(void *data)
{
    cache_worker_run((struct cache_worker *) data);
    return NULL;
}
#elif defined(WIN32_THREADS)
static DWORD WINAPI
cache_worker_main(void *data)
{
    cache_worker_run((struct cache_worker *) data);
    return 0;
}
#endif

static int
cache_threads(const struct gl_program *p, const struct mesa_kernel *k)
{
    struct cache_worker workers[4];
    GLuint i, started = 0;
    int ok = 1;
#if defined(PTHREADS)
    pthread_t threads[4];
#elif defined(WIN32_THREADS)
    HANDLE threads[4];
#endif
    for (i = 0; i < 4; ++i) {
        workers[i].program = p;
        workers[i].kernel = k;
        workers[i].failed = 0;
#if defined(PTHREADS)
        if (pthread_create(threads + i, NULL, cache_worker_main, workers + i))
            break;
#elif defined(WIN32_THREADS)
        threads[i] = CreateThread(NULL, 0, cache_worker_main, workers + i, 0, NULL);
        if (!threads[i]) break;
#else
        cache_worker_run(workers + i);
#endif
        ++started;
    }
    for (i = 0; i < started; ++i) {
#if defined(PTHREADS)
        if (pthread_join(threads[i], NULL)) ok = 0;
#elif defined(WIN32_THREADS)
        if (WaitForSingleObject(threads[i], INFINITE) != WAIT_OBJECT_0) ok = 0;
        CloseHandle(threads[i]);
#endif
        if (workers[i].failed) ok = 0;
    }
    return ok && started == 4;
}

/* Exercise values near the limits of float and integer representations,
 * including subnormals and the point where every float is integral. */
static int
floor_vectors(gl_inst_opcode opcode)
{
    static const GLuint bits[] = {
        0x00000000, 0x80000000, 0x00000001, 0x80000001,
        0x4affffff, 0xcaffffff, 0x4b000000, 0xcb000000,
        0x4f000000, 0xcf000000, 0x7f7fffff, 0xff7fffff,
        0x7f800000, 0xff800000, 0x7fc00000, 0xbf800001,
        0x3f7fffff, 0xbf7fffff, 0x3f800001, 0x4afffffd
    };
    GLfloat samples[sizeof(bits) / sizeof(bits[0])];
    struct gl_program p;
    struct prog_instruction inst[2];
    struct mesa_kernel *k;
    GLfloat (*values)[4];
    GLuint step, i, lane, c;
    memset(&p, 0, sizeof(p));
    memcpy(samples, bits, sizeof(samples));
    p.Target = GL_VERTEX_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 2;
    instruction(inst, opcode, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
    instruction(inst + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    k = _mesa_kernel_create(&p);
    CHECK(k);
    values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
    CHECK(values);
    _mesa_kernel_prepare(k, &p, NULL, values);
    for (step = 0; step < sizeof(samples) / sizeof(samples[0]); step += 4) {
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = samples[step + lane];
        _mesa_kernel_execute(k, values);
        for (c = 0; c < 4; ++c)
            for (lane = 0; lane < 4; ++lane) {
                const GLfloat sample = samples[step + lane];
                GLfloat expected = (GLfloat) floor(sample);
                if (opcode == OPCODE_INT)
                    expected = sample >= -2147483648.0f && sample < 2147483648.0f ?
                        (sample == 0.0f ? 0.0f : truncf(sample)) : -2147483648.0f;
                /* Integer conversion turns negative fractions into +0. */
                if (opcode == OPCODE_INT && expected == 0.0f) expected = 0.0f;
                GLfloat actual = values[k->output[0][c]][lane];
                CHECK((actual != actual && expected != expected) ||
                      memcmp(&actual, &expected, sizeof(actual)) == 0);
            }
    }
    free(values);
    _mesa_kernel_destroy(k);
    return 0;
}

/* A quad is bottom-left, bottom-right, top-left, top-right. Different
 * row/column slopes expose accidental horizontal-only packet gradients. */
static int
quad_derivatives(void)
{
    struct gl_program p;
    struct prog_instruction inst[6];
    struct mesa_kernel *k;
    GLfloat (*values)[4];
    const GLfloat x[4] = {1, 3, 1, 3}, y[4] = {2, 2, 5, 5};
    const GLfloat dx[4] = {4, 4, 10, 10}, dy[4] = {-3, -9, -3, -9};
    GLuint i, lane, run;
    memset(&p, 0, sizeof(p));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 6;
    instruction(inst, OPCODE_MUL, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
    inst[0].SrcReg[1].Index = 1;
    instruction(inst + 1, OPCODE_DDX, PROGRAM_OUTPUT, 0, WRITEMASK_X);
    inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
    instruction(inst + 2, OPCODE_DDY, PROGRAM_OUTPUT, 0, WRITEMASK_Y);
    inst[2].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[2].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    inst[2].SrcReg[0].NegateBase = NEGATE_XYZW;
    instruction(inst + 3, OPCODE_DDX, PROGRAM_OUTPUT, 0, WRITEMASK_Z);
    inst[3].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 4, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_W);
    inst[4].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 5, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    p.LocalParams[0][2] = 17;
    p.LocalParams[0][3] = 1;
    k = _mesa_kernel_create(&p);
    CHECK(k && k->quad);
    values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
    CHECK(values);
    for (run = 0; run < 2; ++run) {
        memset(values, 0, k->count * sizeof(*values));
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                memcpy(values[i], k->nodes[i].index ? y : x, sizeof(x));
        if (run) _mesa_kernel_execute(k, values);
        else _mesa_kernel_run(k, values);
        for (lane = 0; lane < 4; ++lane) {
            CHECK(values[k->output[0][0]][lane] == dx[lane]);
            CHECK(values[k->output[0][1]][lane] == dy[lane]);
            CHECK(values[k->output[0][2]][lane] == 0);
            CHECK(values[k->output[0][3]][lane] == 1);
        }
    }
    free(values);
    _mesa_kernel_destroy(k);
    /* Dead derivative expressions must not force quad invocation. */
    inst[1].DstReg.File = inst[2].DstReg.File = PROGRAM_TEMPORARY;
    inst[1].DstReg.Index = 1;
    inst[2].DstReg.Index = 2;
    k = _mesa_kernel_create(&p);
    CHECK(k && !k->quad);
    _mesa_kernel_destroy(k);
    return 0;
}

/* A selected input is a computed value: its derivative uses quad neighbors,
 * even when the draw's uniform guard is true. Do not substitute the input's
 * analytic gradient while simplifying an active path. */
static int
guarded_derivatives(void)
{
    struct gl_program p;
    struct prog_instruction inst[8];
    struct mesa_kernel *k;
    GLfloat (*values)[4];
    const GLfloat input[4] = {1, 3, 4, 8};
    const GLfloat dx[4] = {2, 2, 4, 4}, dy[4] = {3, 5, 3, 5};
    GLuint i, lane, enabled, mode;
    memset(&p, 0, sizeof(p));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 8;
    instruction(inst, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
    inst[0].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    inst[0].SrcReg[0].Index = 1;
    instruction(inst + 1, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_X);
    inst[1].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    inst[1].CondUpdate = 1;
    instruction(inst + 2, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
    inst[2].SrcReg[0].File = PROGRAM_UNDEFINED;
    inst[2].DstReg.CondMask = COND_NE;
    inst[2].DstReg.CondSwizzle = SWIZZLE_XXXX;
    inst[2].BranchTarget = 6;
    instruction(inst + 3, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
    instruction(inst + 4, OPCODE_DDX, PROGRAM_OUTPUT, 0, WRITEMASK_X);
    inst[4].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[4].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    inst[5] = inst[4];
    inst[5].Opcode = OPCODE_DDY;
    inst[5].DstReg.WriteMask = WRITEMASK_Y;
    instruction(inst + 6, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    instruction(inst + 7, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    k = _mesa_kernel_create(&p);
    CHECK(k && k->quad);
    values = calloc(k->count, sizeof(*values));
    CHECK(values);
    for (enabled = 0; enabled < 3; ++enabled)
        for (mode = 0; mode < 3; ++mode) {
            struct mesa_kernel executor = *k;
            p.LocalParams[0][0] = enabled & 1;
            _mesa_kernel_prepare(k, &p, NULL, values);
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT)
                    memcpy(values[i], input, sizeof(input));
            if (mode) executor.native = NULL;
            if (mode == 2) executor.simd = GL_FALSE;
            _mesa_kernel_execute(&executor, values);
            for (lane = 0; lane < 4; ++lane) {
                CHECK(values[k->output[0][0]][lane] == (enabled & 1 ? dx[lane] : 0));
                CHECK(values[k->output[0][1]][lane] == (enabled & 1 ? dy[lane] : 0));
            }
        }
    free(values);
    _mesa_kernel_destroy(k);
    return 0;
}

struct sample_check {
    GLuint calls, masks[2], pc[2];
};

static void
test_sample(void *data, GLuint pc, GLuint mask,
            const GLfloat coords[4][4], GLfloat colors[4][4])
{
    struct sample_check *check = (struct sample_check *) data;
    GLuint lane, c;
    if (check->calls < 2) {
        check->masks[check->calls] = mask;
        check->pc[check->calls] = pc;
    }
    ++check->calls;
    for (lane = 0; lane < 4; ++lane)
        if (mask & (1u << lane))
            for (c = 0; c < 4; ++c)
                colors[lane][c] = coords[lane][c] + 10.0f;
}

struct batch_check {
    const struct mesa_kernel *kernel;
    GLfloat coords[2][4 * MESA_KERNEL_BATCH_PACKETS][4];
    GLuint count[2], calls[2];
    GLboolean failed;
};

static GLuint
batch_texture(struct batch_check *check, GLuint pc)
{
    GLuint t;
    for (t = 0; t < check->kernel->texture_count; ++t)
        if (check->kernel->textures[t].instruction == pc) return t;
    check->failed = GL_TRUE;
    return 0;
}

static void
batch_reference_sample(void *data, GLuint pc, GLuint mask,
                       const GLfloat coords[4][4], GLfloat colors[4][4])
{
    struct batch_check *check = (struct batch_check *) data;
    const GLuint texture = batch_texture(check, pc);
    GLuint lane, c;
    for (lane = 0; lane < 4; ++lane)
        if (mask & (1u << lane)) {
            const GLuint at = check->count[texture]++;
            memcpy(check->coords[texture][at], coords[lane], sizeof(coords[0]));
            for (c = 0; c < 4; ++c) colors[lane][c] = coords[lane][c] + 10.0f;
        }
}

static void
batch_sample(void *data, GLuint pc, GLuint count,
             GLfloat coords[][4], GLfloat colors[][4])
{
    struct batch_check *check = (struct batch_check *) data;
    const GLuint texture = batch_texture(check, pc);
    const GLfloat zero[4] = {0};
    GLuint lane, c;
    ++check->calls[texture];
    if (!count || count != check->count[texture] ||
        memcmp(coords, check->coords[texture], count * sizeof(coords[0])))
        check->failed = GL_TRUE;
    for (lane = 0; lane < count; ++lane) {
        if (memcmp(colors[lane], zero, sizeof(zero))) check->failed = GL_TRUE;
        for (c = 0; c < 4; ++c) colors[lane][c] = coords[lane][c] + 10.0f;
    }
    /* Projection may modify compact coordinates in place. Later shader
     * stages must still see their original source values in scratch. */
    memset(coords, 0xff, count * sizeof(coords[0]));
}

/* Compare all scratch writes and callback coordinates, not just final
 * colors, for every block length and coverage pattern. The caller also
 * varies branches, partial outputs, dependent samples and native spills. */
static int
texture_batch_compare(const struct mesa_kernel *k, const struct gl_program *p)
{
    const GLuint vectors = MESA_KERNEL_BATCH_PACKETS * k->count + 2;
    GLfloat (*actual)[4] = (GLfloat (*)[4]) malloc(vectors * sizeof(*actual));
    GLfloat (*expected)[4] = (GLfloat (*)[4]) malloc(vectors * sizeof(*expected));
    GLuint packets, pattern, packet, i, lane;
    CHECK(actual && expected && k->texture_count <= 2);
    for (packets = 1; packets <= MESA_KERNEL_BATCH_PACKETS; ++packets)
        for (pattern = 0; pattern < 18; ++pattern) {
            struct batch_check check;
            GLuint masks[MESA_KERNEL_BATCH_PACKETS];
            memset(&check, 0, sizeof(check));
            check.kernel = k;
            memset(actual, 0x5a, vectors * sizeof(*actual));
            for (packet = 0; packet < packets; ++packet) {
                GLfloat (*values)[4] = actual + 1 + packet * k->count;
                _mesa_kernel_prepare(k, p, NULL, values);
                masks[packet] = 0x80u | (pattern == 0 ? 0 : pattern == 1 ? 15 :
                                        (pattern + 5 * packet) % 16);
                for (i = 0; i < k->count; ++i)
                    if (k->nodes[i].op == MESA_K_INPUT)
                        for (lane = 0; lane < 4; ++lane)
                            values[i][lane] = (GLfloat) ((GLint) ((11*packet+3*lane+i+pattern)%17)-8);
            }
            memcpy(expected, actual, vectors * sizeof(*actual));
            for (packet = 0; packet < packets; ++packet)
                _mesa_kernel_execute_textured(k, expected + 1 + packet * k->count,
                    masks[packet], batch_reference_sample, &check);
            _mesa_kernel_execute_texture_batch(k, actual + 1, packets, masks,
                                               batch_sample, &check);
            CHECK(!check.failed && !memcmp(actual, expected, vectors * sizeof(*actual)));
            for (i = 0; i < k->texture_count; ++i)
                CHECK(check.calls[i] == (check.count[i] != 0));
        }
    free(expected);
    free(actual);
    return 0;
}

static int
texture_packets(void)
{
    struct gl_program p;
    struct prog_instruction inst[6];
    GLuint variant;
    memset(&p, 0, sizeof(p));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.OutputsWritten = 1u << FRAG_RESULT_COLR;
    p.Instructions = inst;
    p.NumInstructions = 6;
    instruction(inst, OPCODE_TEX, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    inst[0].SrcReg[0].Index = FRAG_ATTRIB_VAR0;
    instruction(inst + 1, OPCODE_ADD, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[1].SrcReg[1].File = PROGRAM_TEMPORARY;
    instruction(inst + 2, OPCODE_TEX, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    inst[2].SrcReg[0].File = PROGRAM_TEMPORARY;
    instruction(inst + 3, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[3].SrcReg[0].File = PROGRAM_TEMPORARY;
    /* A wholly dead third sample must vanish, including its callback. */
    instruction(inst + 4, OPCODE_TEX, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    instruction(inst + 5, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    for (variant = 0; variant < 3; ++variant) {
        struct mesa_kernel *k = _mesa_kernel_create(&p);
        struct sample_check check = {0};
        GLfloat (*values)[4];
        GLuint i, lane, c;
        CHECK(k && k->texture_count == 2 && !k->native && !k->texture_color);
        if (!variant) {
            k->simd = GL_FALSE;
            for (i = 0; i < k->stage_count; ++i) k->stages[i].native = NULL;
        }
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = 4.0f * lane + k->nodes[i].component;
        _mesa_kernel_execute_textured(k, values, 5, test_sample, &check);
        CHECK(check.calls == 2 && check.pc[0] == 0 && check.pc[1] == 2);
        CHECK(check.masks[0] == 5 && check.masks[1] == 5);
        for (c = 0; c < 4; ++c)
            if (k->output[FRAG_RESULT_COLR][c] != MESA_KERNEL_NONE)
                for (lane = 0; lane < 4; ++lane)
                    CHECK(values[k->output[FRAG_RESULT_COLR][c]][lane] ==
                        (lane % 2 ? 0.0f : 30.0f + 8.0f * lane + 2.0f * c));
        free(values);
        CHECK(texture_batch_compare(k, &p) == 0);
        _mesa_kernel_destroy(k);
        /* Exercise a sample whose first live channel is not red. */
        if (variant == 1) inst[3].DstReg.WriteMask = WRITEMASK_W;
    }
    instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
    inst[0].CondUpdate = 1;
    instruction(inst + 1, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
    inst[1].SrcReg[0].File = PROGRAM_UNDEFINED;
    inst[1].DstReg.CondMask = COND_GT;
    inst[1].DstReg.CondSwizzle = SWIZZLE_XXXX;
    inst[1].BranchTarget = 3;
    instruction(inst + 2, OPCODE_TEX, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    instruction(inst + 3, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    instruction(inst + 4, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    p.NumInstructions = 5;
    for (variant = 0; variant < 3; ++variant) {
        struct mesa_kernel *k;
        struct sample_check check = {0};
        GLfloat (*values)[4];
        GLuint i, lane;
        /* The uniform cases exercise guarded arithmetic ranges around
         * the sampler, including a completely inactive sample. */
        inst[0].SrcReg[0].File = variant ? PROGRAM_LOCAL_PARAM : PROGRAM_INPUT;
        p.LocalParams[0][0] = variant == 2 ? 1.0f : 0.0f;
        k = _mesa_kernel_create(&p);
        CHECK(k && k->texture_count == 1 && !k->texture_color);
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane) values[i][lane] = (GLfloat) lane - 1;
        _mesa_kernel_execute_textured(k, values, 5, test_sample, &check);
        CHECK(check.calls == (variant == 1 ? 0 : 1));
        if (check.calls)
            CHECK(check.masks[0] == (variant ? 5 : 4) && check.pc[0] == 2);
        free(values);
        CHECK(texture_batch_compare(k, &p) == 0);
        _mesa_kernel_destroy(k);
    }
    return 0;
}

/* Keep more than ten values live across two sampler callbacks. This
 * checks range spills independently of the rendered image comparisons,
 * including an early arithmetic result used only after the second sample. */
static int
texture_range_pressure(void)
{
    struct gl_program p;
    struct prog_instruction inst[47];
    GLuint i, c, variant;
    memset(&p, 0, sizeof(p));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.OutputsWritten = 1u << FRAG_RESULT_COLR;
    p.Instructions = inst;
    p.NumInstructions = 47;
    for (i = 0; i < 20; ++i) {
        instruction(inst + i, OPCODE_ADD, PROGRAM_TEMPORARY, i, WRITEMASK_XYZW);
        inst[i].SrcReg[0].Index = FRAG_ATTRIB_VAR0;
        inst[i].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
        inst[i].SrcReg[1].Index = i;
    }
    instruction(inst + 20, OPCODE_TEX, PROGRAM_TEMPORARY, 20, WRITEMASK_XYZW);
    inst[20].SrcReg[0].File = PROGRAM_TEMPORARY;
    instruction(inst + 21, OPCODE_SUB, PROGRAM_TEMPORARY, 21, WRITEMASK_XYZW);
    inst[21].SrcReg[0].File = inst[21].SrcReg[1].File = PROGRAM_TEMPORARY;
    inst[21].SrcReg[0].Index = 20;
    inst[21].SrcReg[1].Index = 19;
    instruction(inst + 22, OPCODE_TEX, PROGRAM_TEMPORARY, 22, WRITEMASK_XYZW);
    inst[22].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[22].SrcReg[0].Index = 21;
    instruction(inst + 23, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[23].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[23].SrcReg[0].Index = 22;
    for (i = 0; i < 20; ++i) {
        instruction(inst + 24 + i, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_X);
        inst[24 + i].SrcReg[0].File = PROGRAM_OUTPUT;
        inst[24 + i].SrcReg[0].Index = FRAG_RESULT_COLR;
        inst[24 + i].SrcReg[1].File = PROGRAM_TEMPORARY;
        inst[24 + i].SrcReg[1].Index = i;
    }
    for (i = 0; i < 2; ++i) {
        instruction(inst + 44 + i, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR,
                    i ? WRITEMASK_Z : WRITEMASK_Y);
        inst[44 + i].SrcReg[0].File = PROGRAM_OUTPUT;
        inst[44 + i].SrcReg[0].Index = FRAG_RESULT_COLR;
        inst[44 + i].SrcReg[1].File = PROGRAM_TEMPORARY;
        inst[44 + i].SrcReg[1].Index = 20 + i;
    }
    instruction(inst + 46, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    for (variant = 0; variant < 3; ++variant) {
        struct mesa_kernel *k = _mesa_kernel_create(&p);
        GLfloat (*values)[4];
        GLuint iteration, lane, native = 0, ranges = 0;
        CHECK(k && k->texture_count == 2 && !k->native);
        for (i = 0; i < k->stage_count; ++i) {
            ranges += k->stages[i].texture == MESA_KERNEL_NONE;
            native += k->stages[i].native != NULL;
            if (variant < 2) k->stages[i].native = NULL;
        }
        CHECK(ranges == 3 && (k->native_code ? native == ranges : !native));
        if (!variant) k->simd = GL_FALSE;
        values = (GLfloat (*)[4]) malloc(k->count * sizeof(*values));
        CHECK(values);
        for (iteration = 0; iteration < 2; ++iteration) {
            struct sample_check check = {0};
            GLuint mask = iteration ? 5 : 15;
            GLfloat offset = 37.0f * iteration;
            for (i = 0; i < 20; ++i)
                for (c = 0; c < 4; ++c) p.LocalParams[i][c] = (GLfloat) (i+c+7*iteration);
            /* Missing boundary stores must not inherit a previous packet. */
            for (i = 0; i < k->count; ++i)
                for (lane = 0; lane < 4; ++lane) values[i][lane] = -9999.0f;
            _mesa_kernel_prepare(k, &p, NULL, values);
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT)
                    for (lane = 0; lane < 4; ++lane)
                        values[i][lane] = (GLfloat) (lane + 2*k->nodes[i].component + 30*iteration);
            _mesa_kernel_execute_textured(k, values, mask, test_sample, &check);
            CHECK(check.calls == 2 && check.pc[0] == 20 && check.pc[1] == 22);
            CHECK(check.masks[0] == mask && check.masks[1] == mask);
            for (lane = 0; lane < 4; ++lane) {
                GLboolean active = (mask & (1u << lane)) != 0;
                const GLuint *out = k->output[FRAG_RESULT_COLR];
                CHECK(values[out[0]][lane] == 190 + 20*(lane+offset) + active);
                CHECK(values[out[1]][lane] == (active ? lane+offset+14 : 0));
                CHECK(values[out[2]][lane] == (active ? -8 : -(lane+offset+25)));
                CHECK(values[out[3]][lane] == active);
            }
        }
        if (variant == 2)
            printf("Texture range pressure: %u native ranges, %lu bytes\n",
                   native, (unsigned long) k->native_size);
        free(values);
        CHECK(texture_batch_compare(k, &p) == 0);
        _mesa_kernel_destroy(k);
    }
    return 0;
}

/* A sample may bypass the scheduler only when its complete, unmodified
 * result is the sole output. Uniform coordinate arithmetic is prepared
 * at draw time; varying arithmetic and derivative inputs still execute. */
static int
texture_color_proof(void)
{
    struct gl_program p;
    struct prog_instruction inst[5];
    GLuint test;
    memset(&p, 0, sizeof(p));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.Instructions = inst;
    for (test = 0; test < 10; ++test) {
        struct mesa_kernel *k;
        p.OutputsWritten = 1u << FRAG_RESULT_COLR;
        p.NumInstructions = 4;
        instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
        inst[0].SrcReg[0].Index = inst[0].SrcReg[1].Index = FRAG_ATTRIB_VAR0;
        instruction(inst + 1, OPCODE_TEX, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
        inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
        instruction(inst + 2, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
        inst[2].SrcReg[0].File = PROGRAM_TEMPORARY;
        inst[2].SrcReg[0].Index = 1;
        instruction(inst + 3, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        switch (test) {
        case 1: inst[0].SrcReg[0].Swizzle = SWIZZLE_XXXX; break;
        case 2: inst[0].SrcReg[0].NegateBase = NEGATE_XYZW; break;
        case 3: inst[0].Opcode = OPCODE_ADD; break;
        case 4:
            inst[0].Opcode = OPCODE_ADD;
            inst[0].SrcReg[0].File = inst[0].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
            inst[0].SrcReg[0].Index = 0;
            inst[0].SrcReg[1].Index = 1;
            break;
        case 5: inst[2].SrcReg[0].Swizzle = MAKE_SWIZZLE4(SWIZZLE_Y, SWIZZLE_X, SWIZZLE_Z, SWIZZLE_W); break;
        case 6: inst[2].SrcReg[0].NegateBase = NEGATE_XYZW; break;
        case 7: inst[0].Opcode = OPCODE_DDX; break;
        case 8: inst[2].DstReg.WriteMask = WRITEMASK_XYZ; break;
        case 9:
            instruction(inst + 3, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_DEPR, WRITEMASK_Z);
            instruction(inst + 4, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
            p.NumInstructions = 5;
            p.OutputsWritten |= 1u << FRAG_RESULT_DEPR;
            break;
        }
        k = _mesa_kernel_create(&p);
        if (!k || k->texture_color != (test == 0 || test == 1 || test == 4))
            fprintf(stderr, "Texture-result proof case %u: accepted=%u, shortcut=%u\n",
                    test, k != NULL, k ? k->texture_color : 0);
        CHECK(k && k->texture_color == (test == 0 || test == 1 || test == 4));
        _mesa_kernel_destroy(k);
    }
    return 0;
}

struct texture_bits_check {
    GLuint coordinates[4][4], colors[4][4];
    GLuint mask, calls;
    GLboolean failed;
};

static void
texture_bits_sample(void *data, GLuint pc, GLuint mask,
                    const GLfloat coords[4][4], GLfloat colors[4][4])
{
    struct texture_bits_check *check = (struct texture_bits_check *) data;
    const GLfloat zero[4][4] = {{0}};
    GLuint lane;
    ++check->calls;
    if (pc || mask != check->mask || memcmp(coords, check->coordinates, sizeof(check->coordinates)) ||
        memcmp(colors, zero, sizeof(zero))) check->failed = GL_TRUE;
    for (lane = 0; lane < 4; ++lane)
        if (mask & (1u << lane)) memcpy(colors[lane], check->colors[lane], sizeof(colors[lane]));
}

/* Exercise texture I/O independently of sampler arithmetic. Comparing the
 * callback's input and all scratch storage catches transposition errors
 * even when matching mistakes at both boundaries could cancel each other.
 * Every coverage/predicate mask and live-channel subset is checked, with
 * repeated coordinate components and exceptional float bit patterns. */
static int
texture_layouts(void)
{
    static const GLuint bits[4][4] = {
        {0, 0x80000000u, 0x7f800000u, 0xff800000u},
        {0x7fc12345u, 0x7f812345u, 0xffc23456u, 0xff823456u},
        {1, 0x80000001u, 0x7f7fffffu, 0xff7fffffu},
        {0x3f800000u, 0xbf800000u, 0x3eaaaaabu, 0x01234567u}
    };
    static const GLuint swizzles[] = {
        SWIZZLE_NOOP, MAKE_SWIZZLE4(SWIZZLE_W, SWIZZLE_Z, SWIZZLE_Y, SWIZZLE_X),
        SWIZZLE_XXXX, MAKE_SWIZZLE4(SWIZZLE_X, SWIZZLE_Y, SWIZZLE_X, SWIZZLE_Y)
    };
    static const GLuint predicates[] = {0x3f800000u, 0xbf800000u, 0x7fc12345u, 1};
    struct gl_program p;
    struct prog_instruction inst[2];
    GLuint live, swizzle, variant, coverage, predicate, cases = 0;
    memset(&p, 0, sizeof(p));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.OutputsWritten = 1u << FRAG_RESULT_COLR;
    p.Instructions = inst;
    p.NumInstructions = 2;
    for (live = 1; live < 16; ++live)
        for (swizzle = 0; swizzle < sizeof(swizzles)/sizeof(swizzles[0]); ++swizzle)
            for (variant = 0; variant < 2; ++variant) {
                struct mesa_kernel *k;
                GLfloat (*values)[4], (*expected)[4];
                const struct mesa_kernel_texture *texture;
                GLuint patterns[4][4];
                GLuint i, lane, c;
                instruction(inst, OPCODE_TEX, PROGRAM_OUTPUT, FRAG_RESULT_COLR, live);
                inst[0].SrcReg[0].Index = FRAG_ATTRIB_VAR0;
                inst[0].SrcReg[0].Swizzle = swizzles[swizzle];
                instruction(inst + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
                k = _mesa_kernel_create(&p);
                CHECK(k && k->texture_count == 1 && k->stage_count == 1);
                CHECK(k->texture_color == (live == WRITEMASK_XYZW));
                if (!variant) k->simd = GL_FALSE;
                memcpy(patterns, bits, sizeof(patterns));
                /* Scalar float assignments may quiet signaling NaNs on
                 * x87. Test those encodings only on the SIMD path, whose
                 * transposes move bits without evaluating the floats. */
                if (!k->simd) {
                    patterns[1][1] |= 0x00400000u;
                    patterns[1][3] |= 0x00400000u;
                }
                texture = k->textures;
                values = (GLfloat (*)[4]) malloc(k->count * sizeof(*values));
                expected = (GLfloat (*)[4]) malloc(k->count * sizeof(*expected));
                CHECK(values && expected);
                for (coverage = 0; coverage < 16; ++coverage)
                    for (predicate = 0; predicate < 16; ++predicate) {
                        struct texture_bits_check check;
                        memset(&check, 0, sizeof(check));
                        memset(values, 0x5a, k->count * sizeof(*values));
                        _mesa_kernel_prepare(k, &p, NULL, values);
                        for (i = 0; i < k->count; ++i)
                            if (k->nodes[i].op == MESA_K_INPUT)
                                for (lane = 0; lane < 4; ++lane)
                                    memcpy(&values[i][lane], &patterns[lane][k->nodes[i].component], sizeof(GLfloat));
                        /* Directly vary the scheduler's predicate leaf,
                         * including noncanonical true values and -0. */
                        for (lane = 0; lane < 4; ++lane) {
                            GLuint truth = predicate & (1u << lane) ? predicates[lane] : (lane & 1 ? 0x80000000u : 0);
                            memcpy(&values[texture->source[4]][lane], &truth, sizeof(truth));
                            for (c = 0; c < 4; ++c) {
                                check.coordinates[lane][c] = patterns[lane][GET_SWZ(swizzles[swizzle], c)];
                                check.colors[lane][c] = patterns[3-lane][3-c];
                            }
                        }
                        check.mask = coverage & predicate;
                        memcpy(expected, values, k->count * sizeof(*values));
                        for (c = 0; c < 4; ++c)
                            if (texture->result[c] != MESA_KERNEL_NONE)
                                for (lane = 0; lane < 4; ++lane) {
                                    GLuint value = check.mask & (1u << lane) ? check.colors[lane][c] : 0;
                                    memcpy(&expected[texture->result[c]][lane], &value, sizeof(value));
                                }
                        /* High coverage bits must not escape a four-lane
                         * callback, and zero coverage must never sample. */
                        _mesa_kernel_execute_textured(k, values, coverage | 0x80u,
                                                     texture_bits_sample, &check);
                        CHECK(!check.failed && check.calls == (check.mask != 0));
                        CHECK(!memcmp(values, expected, k->count * sizeof(*values)));
                        ++cases;
                    }
                free(expected);
                free(values);
                _mesa_kernel_destroy(k);
            }
    printf("Texture packet layouts: %u cases passed\n", cases);
    return 0;
}

/* An unobserved final varying can have an earlier definition feeding a
 * live output. Prune roots after lowering, rather than skipping writes. */
static int
varying_exports(void)
{
    struct gl_program p;
    struct prog_instruction inst[6];
    struct mesa_kernel *full, *pruned;
    GLfloat result[2][4][4];
    GLuint side, i, c, lane;
    memset(&p, 0, sizeof(p));
    p.Target = GL_VERTEX_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 6;
    instruction(inst, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_VAR0, WRITEMASK_XYZW);
    instruction(inst + 1, OPCODE_MUL, PROGRAM_OUTPUT, VERT_RESULT_VAR0 + 1, WRITEMASK_XYZW);
    inst[1].SrcReg[0].Index = inst[1].SrcReg[1].Index = 1;
    instruction(inst + 2, OPCODE_ADD, PROGRAM_OUTPUT, VERT_RESULT_HPOS, WRITEMASK_XYZW);
    inst[2].SrcReg[0].File = PROGRAM_OUTPUT;
    inst[2].SrcReg[0].Index = VERT_RESULT_VAR0;
    inst[2].SrcReg[1].Index = 2;
    instruction(inst + 3, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_VAR0, WRITEMASK_XYZW);
    inst[3].SrcReg[0].Index = 3;
    instruction(inst + 4, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_PSIZ, WRITEMASK_X);
    inst[4].SrcReg[0].Index = 4;
    instruction(inst + 5, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    full = _mesa_kernel_create(&p);
    CHECK(full);
    p.UnusedVaryingOutputs = (1u << VERT_RESULT_VAR0) | (1u << (VERT_RESULT_VAR0 + 1));
    pruned = _mesa_kernel_create(&p);
    CHECK(pruned && pruned->count < full->count);
    CHECK(pruned->output_count == 2 && full->output_count == 4);
    CHECK(pruned->inputs == ((1u << 0) | (1u << 2) | (1u << 4)));
    for (c = 0; c < 4; ++c) {
        CHECK(pruned->output[VERT_RESULT_VAR0][c] == MESA_KERNEL_NONE);
        CHECK(pruned->output[VERT_RESULT_VAR0+1][c] == MESA_KERNEL_NONE);
    }
    for (side = 0; side < 2; ++side) {
        struct mesa_kernel *k = side ? pruned : full;
        GLfloat (*values)[4] = calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = (k->nodes[i].index + 1) *
                        (k->nodes[i].component + 2) + lane * .125f;
        _mesa_kernel_execute(k, values);
        for (c = 0; c < 4; ++c)
            for (lane = 0; lane < 4; ++lane) {
                result[side][c][lane] = values[k->output[VERT_RESULT_HPOS][c]][lane];
                CHECK(result[side][c][lane] == 4 * (c + 2) + lane * .25f);
                CHECK(values[k->output[VERT_RESULT_PSIZ][0]][lane] == 10 + lane * .125f);
            }
        free(values);
    }
    CHECK(memcmp(result[0], result[1], sizeof(result[0])) == 0);
    _mesa_kernel_destroy(full);
    _mesa_kernel_destroy(pruned);
    return 0;
}

/* Compare the portable packet executor with the scalar reference on a
 * dependency chain whose schedule differs from storage order. Poison
 * unused source indices to catch eager binary/ternary operand loads. */
static int
portable_packets(void)
{
    static const GLuint bits[] = {
        0x00000000, 0x80000000, 0x3f800000, 0xbf800000,
        0x3e000000, 0xbfa00000, 0x4b000001, 0xcb000001,
        0x7f7fffff, 0xff7fffff, 0x00800000, 0x80800000,
        0x00000001, 0x80000001, 0x7f800000, 0xff800000,
        0x7fc01234, 0xffc05678, 0x3f800001, 0xbf7fffff
    };
    GLfloat samples[sizeof(bits) / sizeof(bits[0])];
    struct mesa_kernel k;
    struct mesa_kernel_node nodes[6];
    GLuint schedule[6] = {0, 1, 2, 4, 3, 5};
    struct scratch {
        GLfloat before[4], values[6][4], after[4];
    } reference, packet;
    GLuint op, shift, offset, i, lane;
    memset(&k, 0, sizeof(k));
    memset(nodes, 0, sizeof(nodes));
    memcpy(samples, bits, sizeof(samples));
    k.nodes = nodes;
    k.schedule = schedule;
    k.count = 6;
    k.input_count = 3;
    nodes[3].op = MESA_K_SELECT;
    nodes[3].src[0] = 2;
    nodes[3].src[1] = 4;
    nodes[3].src[2] = 1;
    nodes[5].op = MESA_K_SUB;
    nodes[5].src[0] = 3;
    nodes[5].src[1] = 0;
    for (op = MESA_K_QDX; op <= MESA_K_SELECT; ++op) {
        nodes[4].op = (enum mesa_kernel_op) op;
        nodes[4].src[0] = 0;
        nodes[4].src[1] = op <= MESA_K_RSQ ? MESA_KERNEL_NONE : 1;
        nodes[4].src[2] = op == MESA_K_SELECT ? 2 : MESA_KERNEL_NONE;
        for (shift = 0; shift < sizeof(samples) / sizeof(samples[0]); ++shift)
            for (offset = 0; offset < sizeof(samples) / sizeof(samples[0]); ++offset) {
                memset(&reference, 0xa5, sizeof(reference));
                for (i = 0; i < 3; ++i)
                    for (lane = 0; lane < 4; ++lane)
                        reference.values[i][lane] = samples[(shift + lane + i * offset) %
                            (sizeof(samples) / sizeof(samples[0]))];
                memcpy(&packet, &reference, sizeof(packet));
                _mesa_kernel_run(&k, reference.values);
                _mesa_kernel_execute(&k, packet.values);
                CHECK(memcmp(reference.before, packet.before, sizeof(packet.before)) == 0);
                CHECK(memcmp(reference.after, packet.after, sizeof(packet.after)) == 0);
                CHECK(memcmp(reference.values, packet.values, 3 * sizeof(*packet.values)) == 0);
                for (i = 3; i < 6; ++i)
                    for (lane = 0; lane < 4; ++lane) {
                        GLfloat want = reference.values[i][lane], actual = packet.values[i][lane];
                        /* Arithmetic NaN payloads need not match, but
                         * copying/sign selection must preserve their bits. */
                        GLboolean copy = i == 4 && (op == MESA_K_NEG ||
                            op == MESA_K_MIN || op == MESA_K_MAX || op == MESA_K_SELECT);
                        CHECK((!copy && actual != actual && want != want) ||
                            memcmp(&actual, &want, sizeof(actual)) == 0);
                    }
            }
    }
    return 0;
}

/* Demand can guard values defined before an IF, and a common subexpression
 * can be needed by either arm. Keep twenty vectors live to force native
 * spills across guarded ranges, then change both uniform flags repeatedly
 * without replacing the kernel. Poison checks prove inactive arithmetic
 * was skipped, in addition to checking the observable result. */
static int
uniform_guard_packets(void)
{
    struct gl_program p;
    struct prog_instruction inst[64];
    struct mesa_kernel *k;
    GLfloat (*values)[4];
    GLfloat flags[7] = {0, -0.0f, 1, -1};
    const GLuint exceptional[3] = {0x7fc01234, 0x7f800000, 0xff800000};
    const GLfloat poison[4] = {-12345, -12345, -12345, -12345};
    GLuint pc = 0, outer, inner, outerElse, innerElse, i, c, lane;
    GLuint a, b, mode, cases = 0, skipped = 0, skippedInputs = 0;
    memset(&p, 0, sizeof(p));
    memcpy(flags + 4, exceptional, sizeof(exceptional));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.Instructions = inst;
    p.OutputsWritten = 1u << FRAG_RESULT_COLR;
    for (i = 0; i < 20; ++i) {
        instruction(inst + pc, OPCODE_ADD, PROGRAM_TEMPORARY, i, WRITEMASK_XYZW);
        inst[pc].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
        inst[pc++].SrcReg[1].Index = i + 1;
        for (c = 0; c < 4; ++c) p.LocalParams[i + 1][c] = i + c;
    }
    instruction(inst + pc, OPCODE_MUL, PROGRAM_TEMPORARY, 20, WRITEMASK_XYZW);
    inst[pc++].SrcReg[1].Index = 1;
    instruction(inst + pc, OPCODE_MOV, PROGRAM_TEMPORARY, 30, WRITEMASK_X);
    inst[pc].CondUpdate = 1;
    inst[pc].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    inst[pc++].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    outer = pc++;
    instruction(inst + outer, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
    inst[outer].SrcReg[0].File = PROGRAM_UNDEFINED;
    inst[outer].DstReg.CondMask = COND_NE;
    inst[outer].DstReg.CondSwizzle = SWIZZLE_XXXX;
    instruction(inst + pc, OPCODE_MOV, PROGRAM_TEMPORARY, 21, WRITEMASK_XYZW);
    inst[pc++].SrcReg[0].File = PROGRAM_TEMPORARY;
    for (i = 1; i < 20; ++i) {
        instruction(inst + pc, OPCODE_ADD, PROGRAM_TEMPORARY, 21, WRITEMASK_XYZW);
        inst[pc].SrcReg[0].File = inst[pc].SrcReg[1].File = PROGRAM_TEMPORARY;
        inst[pc].SrcReg[0].Index = 21;
        inst[pc++].SrcReg[1].Index = i;
    }
    instruction(inst + pc, OPCODE_MOV, PROGRAM_TEMPORARY, 30, WRITEMASK_X);
    inst[pc].CondUpdate = 1;
    inst[pc].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    inst[pc++].SrcReg[0].Swizzle = SWIZZLE_YYYY;
    inner = pc++;
    inst[inner] = inst[outer];
    instruction(inst + pc, OPCODE_ADD, PROGRAM_TEMPORARY, 21, WRITEMASK_XYZW);
    inst[pc].SrcReg[0].File = inst[pc].SrcReg[1].File = PROGRAM_TEMPORARY;
    inst[pc].SrcReg[0].Index = 21;
    inst[pc++].SrcReg[1].Index = 20;
    innerElse = pc++;
    instruction(inst + innerElse, OPCODE_ELSE, PROGRAM_UNDEFINED, 0, 0);
    inst[inner].BranchTarget = pc;
    inst[pc] = inst[pc - 2];
    inst[pc++].Opcode = OPCODE_SUB;
    instruction(inst + pc++, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    inst[innerElse].BranchTarget = pc;
    instruction(inst + pc, OPCODE_MOV, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[pc].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[pc++].SrcReg[0].Index = 21;
    outerElse = pc++;
    instruction(inst + outerElse, OPCODE_ELSE, PROGRAM_UNDEFINED, 0, 0);
    inst[outer].BranchTarget = pc;
    instruction(inst + pc, OPCODE_RCP, PROGRAM_TEMPORARY, 22, WRITEMASK_XYZW);
    inst[pc++].SrcReg[0].Index = 2;
    instruction(inst + pc, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[pc].SrcReg[0].File = inst[pc].SrcReg[1].File = PROGRAM_TEMPORARY;
    inst[pc].SrcReg[0].Index = 22;
    inst[pc++].SrcReg[1].Index = 20;
    instruction(inst + pc++, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    inst[outerElse].BranchTarget = pc;
    instruction(inst + pc, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[pc].SrcReg[0].File = PROGRAM_OUTPUT;
    inst[pc].SrcReg[0].Index = FRAG_RESULT_COLR;
    inst[pc++].SrcReg[1].Index = 3;
    instruction(inst + pc++, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    p.NumInstructions = pc;
    CHECK(pc <= sizeof(inst)/sizeof(inst[0]));
    k = _mesa_kernel_create(&p);
    CHECK(k && k->guards && k->guard_end);
    values = malloc(k->count * sizeof(*values));
    CHECK(values);
    for (a = 0; a < 7; ++a)
        for (b = 0; b < 7; ++b)
            for (mode = 0; mode < 3; ++mode) {
                struct mesa_kernel executor = *k;
                p.LocalParams[0][0] = flags[a];
                p.LocalParams[0][1] = flags[b];
                for (i = 0; i < k->count; ++i) memcpy(values[i], poison, sizeof(poison));
                _mesa_kernel_prepare(k, &p, NULL, values);
                for (i = 0; i < k->count; ++i)
                    if (k->nodes[i].op == MESA_K_INPUT &&
                        (k->guards[i] == MESA_KERNEL_NONE || values[k->guards[i]][0] != 0.0f))
                        for (lane = 0; lane < 4; ++lane) {
                            const GLuint attr = k->nodes[i].index;
                            values[i][lane] = attr == 2 ? 4.0f :
                                (attr + 1) * (k->nodes[i].component + 1) + lane * .25f;
                        }
                if (mode) executor.native = NULL;
                if (mode == 2) executor.simd = GL_FALSE;
                _mesa_kernel_execute(&executor, values);
                for (c = 0; c < 4; ++c)
                    for (lane = 0; lane < 4; ++lane) {
                        GLfloat x = c + 1 + lane * .25f;
                        GLfloat shared = x * (2 * (c + 1) + lane * .25f);
                        GLfloat expected = .25f + shared;
                        if (flags[a] != 0.0f) {
                            expected = x + p.LocalParams[1][c];
                            for (i = 1; i < 20; ++i) expected += x + p.LocalParams[i + 1][c];
                            expected = flags[b] != 0.0f ? expected + shared : expected - shared;
                        }
                        expected += 4 * (c + 1) + lane * .25f;
                        CHECK(values[k->output[FRAG_RESULT_COLR][c]][lane] == expected);
                    }
                for (i = 0; i < k->count; ++i)
                    if (k->guards[i] != MESA_KERNEL_NONE && values[k->guards[i]][0] == 0.0f) {
                        CHECK(memcmp(values[i], poison, sizeof(poison)) == 0);
                        ++skipped;
                        if (k->nodes[i].op == MESA_K_INPUT) ++skippedInputs;
                    }
                ++cases;
                if (!mode && k->native)
                    CHECK(native_fragment_packets(&p, k) == 0);
            }
    CHECK(skippedInputs > 0 && skipped > skippedInputs);
    printf("Uniform guards: %u packets, %u skipped value checks, %u inputs (%s)\n",
           cases, skipped, skippedInputs,
           k->native ? "native/SSE2/portable" : k->simd ? "SSE2/portable" : "portable");
    free(values);
    _mesa_kernel_destroy(k);
    return 0;
}

/* Keep many vectors alive across pow's native helper call, and change
 * relative uniform addresses without recompiling the shared kernel. */
static int
indexed_power_packets(void)
{
    const GLfloat addresses[] = {-2, -.25f, 0, .9f, 1, 1.9f, 2, 3, 4,
                                  MAX_PROGRAM_ENV_PARAMS};
    const GLuint files[] = {PROGRAM_UNIFORM, PROGRAM_ENV_PARAM, PROGRAM_LOCAL_PARAM};
    struct gl_program p;
    struct gl_program_parameter_list parameters;
    struct prog_instruction inst[64];
    GLfloat params[3][4], env[MAX_PROGRAM_ENV_PARAMS][4];
    GLuint file, pc, i, c, lane, test, mode, cases = 0;
    memset(&p, 0, sizeof(p));
    memset(&parameters, 0, sizeof(parameters));
    memset(env, 0, sizeof(env));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.Instructions = inst;
    p.Parameters = &parameters;
    p.OutputsWritten = 1u << FRAG_RESULT_COLR;
    parameters.NumParameters = 3;
    parameters.ParameterValues = params;
    for (file = 0; file < sizeof(files)/sizeof(files[0]); ++file) {
        struct mesa_kernel *k;
        GLfloat (*values)[4];
        pc = 0;
        for (i = 0; i < 20; ++i) {
            instruction(inst + pc, OPCODE_ADD, PROGRAM_TEMPORARY, i, WRITEMASK_XYZW);
            inst[pc].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
            inst[pc++].SrcReg[1].Index = i + 1;
            for (c = 0; c < 4; ++c) p.LocalParams[i + 1][c] = i + c + 1;
        }
        instruction(inst + pc, OPCODE_ARL, PROGRAM_ADDRESS, 0, WRITEMASK_X);
        inst[pc].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
        inst[pc++].SrcReg[0].Swizzle = SWIZZLE_XXXX;
        instruction(inst + pc, OPCODE_POW, PROGRAM_TEMPORARY, 20, WRITEMASK_XYZW);
        inst[pc].SrcReg[0].File = PROGRAM_TEMPORARY;
        inst[pc].SrcReg[0].Swizzle = SWIZZLE_XXXX;
        inst[pc].SrcReg[1].File = files[file];
        inst[pc].SrcReg[1].RelAddr = 1;
        inst[pc].SrcReg[1].Index = -1;
        inst[pc++].SrcReg[1].Swizzle = SWIZZLE_YYYY;
        instruction(inst + pc, OPCODE_INT, PROGRAM_TEMPORARY, 21, WRITEMASK_XYZW);
        inst[pc++].SrcReg[0].Index = 1;
        instruction(inst + pc, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
        inst[pc].SrcReg[0].File = inst[pc].SrcReg[1].File = PROGRAM_TEMPORARY;
        inst[pc].SrcReg[0].Index = 20;
        inst[pc++].SrcReg[1].Index = 21;
        for (i = 0; i < 20; ++i) {
            instruction(inst + pc, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
            inst[pc].SrcReg[0].File = PROGRAM_OUTPUT;
            inst[pc].SrcReg[0].Index = FRAG_RESULT_COLR;
            inst[pc].SrcReg[1].File = PROGRAM_TEMPORARY;
            inst[pc++].SrcReg[1].Index = i;
        }
        instruction(inst + pc++, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        p.NumInstructions = pc;
        k = _mesa_kernel_create(&p);
        CHECK(k);
        values = malloc(k->count * sizeof(*values));
        CHECK(values);
        for (test = 0; test < sizeof(addresses)/sizeof(addresses[0]); ++test)
            for (mode = 0; mode < 3; ++mode) {
                struct mesa_kernel executor = *k;
                const GLint index = (GLint) floor(addresses[test]) - 1;
                GLfloat exponent;
                p.LocalParams[0][0] = addresses[test];
                for (i = 0; i < 3; ++i) {
                    params[i][1] = test & 1 ? (GLfloat) i - 1 : .5f * i;
                    env[i][1] = params[i][1];
                }
                /* Exercise the far boundary of ENV independently of the
                 * shorter program parameter list, with the negative base. */
                env[MAX_PROGRAM_ENV_PARAMS - 1][1] = 2;
                exponent = files[file] == PROGRAM_ENV_PARAM ?
                    (index >= 0 && index < MAX_PROGRAM_ENV_PARAMS ? env[index][1] : 0) :
                    (index >= 0 && index < 3 ? params[index][1] : 0);
                _mesa_kernel_prepare(k, &p, (const GLfloat (*)[4]) env, values);
                for (i = 0; i < k->count; ++i)
                    if (k->nodes[i].op == MESA_K_INPUT)
                        for (lane = 0; lane < 4; ++lane)
                            values[i][lane] = k->nodes[i].index ?
                                lane - 1.75f + k->nodes[i].component :
                                lane - 2.0f + k->nodes[i].component * .25f;
                if (mode) executor.native = NULL;
                if (mode == 2) executor.simd = GL_FALSE;
                _mesa_kernel_execute(&executor, values);
                for (lane = 0; lane < 4; ++lane)
                    for (c = 0; c < 4; ++c) {
                        GLfloat expected = (GLfloat) pow((double) (lane - 1.0f), exponent);
                        const GLfloat actual = values[k->output[FRAG_RESULT_COLR][c]][lane];
                        expected += (GLfloat) (GLint) (lane - 1.75f + c);
                        for (i = 0; i < 20; ++i)
                            expected += (lane - 2.0f + c * .25f) + p.LocalParams[i + 1][c];
                        CHECK(actual == expected || (isnan(actual) && isnan(expected)));
                    }
                ++cases;
            }
        free(values);
        _mesa_kernel_destroy(k);
    }
    printf("Indexed uniforms, integer conversion and pow spills: %u packets\n", cases);
    return 0;
}

/* Each lane retires at its own threshold, including a break nested in an
 * IF. Observe the accumulator and induction variable after loop exit. */
static int
bounded_loop_packets(void)
{
    struct gl_program p;
    struct gl_program_parameter_list parameters;
    struct prog_instruction inst[20];
    const GLfloat thresholds[] = {-1, 0, .5f, 1, 2, 2.5f, 3, 4, 5};
    GLfloat params[5][4] = {{0, 1, 4, 2}, {1, 1, 1, 1}, {2, 2, 2, 2},
                           {3, 3, 3, 3}, {4, 4, 4, 4}};
    struct mesa_kernel *k;
    GLfloat (*values)[4];
    GLuint pc = 0, begin, end, branch1, branch2, branch3, ifpc, endifpc;
    GLuint i, c, lane, test, mode, cases = 0;
    memset(&p, 0, sizeof(p));
    memset(&parameters, 0, sizeof(parameters));
    p.Target = GL_FRAGMENT_PROGRAM_ARB;
    p.Instructions = inst;
    p.Parameters = &parameters;
    p.OutputsWritten = 1u << FRAG_RESULT_COLR;
    parameters.NumParameters = 5;
    parameters.ParameterValues = params;
    instruction(inst + pc, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
    inst[pc].SrcReg[0].File = PROGRAM_CONSTANT;
    inst[pc++].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    instruction(inst + pc, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    inst[pc].SrcReg[0].File = PROGRAM_CONSTANT;
    inst[pc++].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    begin = pc++;
    instruction(inst + begin, OPCODE_BGNLOOP, PROGRAM_UNDEFINED, 0, 0);
    instruction(inst + pc, OPCODE_SGE, PROGRAM_TEMPORARY, 2, WRITEMASK_X);
    inst[pc].CondUpdate = 1;
    inst[pc].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[pc].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    inst[pc].SrcReg[1].File = PROGRAM_CONSTANT;
    inst[pc++].SrcReg[1].Swizzle = SWIZZLE_ZZZZ;
    branch1 = pc++;
    instruction(inst + branch1, OPCODE_BRK, PROGRAM_UNDEFINED, 0, 0);
    inst[branch1].DstReg.CondMask = COND_NE;
    inst[branch1].DstReg.CondSwizzle = SWIZZLE_XXXX;
    inst[pc] = inst[begin + 1];
    inst[pc].SrcReg[1].File = PROGRAM_INPUT;
    inst[pc++].SrcReg[1].Swizzle = SWIZZLE_XXXX;
    branch2 = pc++;
    inst[branch2] = inst[branch1];
    inst[pc] = inst[begin + 1];
    inst[pc++].SrcReg[1].Swizzle = SWIZZLE_WWWW;
    ifpc = pc++;
    instruction(inst + ifpc, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
    inst[ifpc].SrcReg[0].File = PROGRAM_UNDEFINED;
    inst[ifpc].DstReg.CondMask = COND_NE;
    inst[ifpc].DstReg.CondSwizzle = SWIZZLE_XXXX;
    instruction(inst + pc, OPCODE_SGT, PROGRAM_TEMPORARY, 2, WRITEMASK_X);
    inst[pc].CondUpdate = 1;
    inst[pc].SrcReg[0].Index = 2;
    inst[pc].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    inst[pc].SrcReg[1].File = PROGRAM_CONSTANT;
    inst[pc++].SrcReg[1].Swizzle = SWIZZLE_XXXX;
    branch3 = pc++;
    inst[branch3] = inst[branch1];
    endifpc = pc++;
    instruction(inst + endifpc, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    inst[ifpc].BranchTarget = endifpc;
    instruction(inst + pc, OPCODE_ARL, PROGRAM_ADDRESS, 0, WRITEMASK_X);
    inst[pc].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[pc++].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    instruction(inst + pc, OPCODE_MAD, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    inst[pc].SrcReg[0].Index = 1;
    inst[pc].SrcReg[1].File = PROGRAM_UNIFORM;
    inst[pc].SrcReg[1].Index = 1;
    inst[pc].SrcReg[1].RelAddr = 1;
    inst[pc].SrcReg[2].File = PROGRAM_TEMPORARY;
    inst[pc++].SrcReg[2].Index = 1;
    instruction(inst + pc, OPCODE_ADD, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
    inst[pc].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[pc].SrcReg[0].Swizzle = SWIZZLE_XXXX;
    inst[pc].SrcReg[1].File = PROGRAM_CONSTANT;
    inst[pc++].SrcReg[1].Swizzle = SWIZZLE_YYYY;
    end = pc++;
    instruction(inst + end, OPCODE_ENDLOOP, PROGRAM_UNDEFINED, 0, 0);
    inst[begin].BranchTarget = end;
    inst[end].BranchTarget = begin;
    inst[branch1].BranchTarget = inst[branch2].BranchTarget = inst[branch3].BranchTarget = end + 1;
    instruction(inst + pc, OPCODE_ADD, PROGRAM_OUTPUT, FRAG_RESULT_COLR, WRITEMASK_XYZW);
    inst[pc].SrcReg[0].File = inst[pc].SrcReg[1].File = PROGRAM_TEMPORARY;
    inst[pc].SrcReg[0].Index = 1;
    inst[pc++].SrcReg[1].Swizzle = SWIZZLE_XXXX;
    instruction(inst + pc++, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    p.NumInstructions = pc;
    k = _mesa_kernel_create(&p);
    CHECK(k);
    values = malloc(k->count * sizeof(*values));
    CHECK(values);
    for (test = 0; test < sizeof(thresholds)/sizeof(thresholds[0]); ++test)
        for (mode = 0; mode < 3; ++mode) {
            struct mesa_kernel executor = *k;
            _mesa_kernel_prepare(k, &p, NULL, values);
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT)
                    for (lane = 0; lane < 4; ++lane) {
                        const GLuint attr = k->nodes[i].index;
                        values[i][lane] = attr == 0 ? thresholds[(test + lane) % 9] :
                            attr == 2 ? (lane & 1 ? 1.0f : 0.0f) :
                            1 + lane * .25f + k->nodes[i].component;
                    }
            if (mode) executor.native = NULL;
            if (mode == 2) executor.simd = GL_FALSE;
            _mesa_kernel_execute(&executor, values);
            for (lane = 0; lane < 4; ++lane) {
                const GLfloat threshold = thresholds[(test + lane) % 9];
                GLuint trips = 0;
                while (trips < 4 && trips < threshold && !(trips >= 2 && (lane & 1))) ++trips;
                for (c = 0; c < 4; ++c)
                    CHECK(values[k->output[FRAG_RESULT_COLR][c]][lane] ==
                        (trips * (trips + 1) / 2) * (1 + lane * .25f + c) + trips);
            }
            ++cases;
        }
    free(values);
    _mesa_kernel_destroy(k);
    /* No static bound, a malformed back edge, and helper-sensitive loop
     * derivatives must reject atomically rather than truncate execution. */
    inst[begin + 1].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    CHECK(_mesa_kernel_create(&p) == NULL);
    inst[begin + 1].SrcReg[1].File = PROGRAM_CONSTANT;
    inst[end].BranchTarget = begin + 1;
    CHECK(_mesa_kernel_create(&p) == NULL);
    inst[end].BranchTarget = begin;
    inst[end - 2].Opcode = OPCODE_DDX;
    CHECK(_mesa_kernel_create(&p) == NULL);
    printf("Bounded loops and lane retirement: %u packets\n", cases);
    return 0;
}

static int
vertex_output_dependencies(void)
{
    struct gl_program p;
    struct prog_instruction inst[14];
    struct mesa_kernel *k;
    const GLbitfield a = 1u << 6, b = 1u << 7, last = 1u << 31;
    memset(&p, 0, sizeof(p));
    p.Target = GL_VERTEX_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 14;
    instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    inst[0].SrcReg[0].Index = 6;
    instruction(inst + 1, OPCODE_MUL, PROGRAM_OUTPUT, VERT_RESULT_COL0, WRITEMASK_XYZW);
    inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[1].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 2, OPCODE_ADD, PROGRAM_OUTPUT, VERT_RESULT_COL1, WRITEMASK_XYZW);
    inst[2].SrcReg[0].File = PROGRAM_OUTPUT;
    inst[2].SrcReg[0].Index = VERT_RESULT_COL0;
    inst[2].SrcReg[1].Index = 7;
    instruction(inst + 3, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_BFC0, WRITEMASK_XYZW);
    inst[3].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 4, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_BFC1, WRITEMASK_XYZ);
    inst[4].SrcReg[0].Index = 31;
    instruction(inst + 5, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_VAR0, WRITEMASK_XYZW);
    inst[5].SrcReg[0].Index = 2;
    instruction(inst + 6, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_VAR0, WRITEMASK_XYZW);
    inst[6].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 7, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_TEX0, WRITEMASK_XYZW);
    inst[7].SrcReg[0].Index = 7;
    instruction(inst + 8, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    inst[8].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    inst[8].CondUpdate = 1;
    instruction(inst + 9, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
    inst[9].SrcReg[0].File = PROGRAM_UNDEFINED;
    inst[9].DstReg.CondMask = COND_NE;
    inst[9].DstReg.CondSwizzle = SWIZZLE_XXXX;
    inst[9].BranchTarget = 11;
    instruction(inst + 10, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_TEX0, WRITEMASK_XYZW);
    inst[10].SrcReg[0].Index = 31;
    instruction(inst + 11, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    instruction(inst + 12, OPCODE_MOV, PROGRAM_OUTPUT, VERT_RESULT_HPOS, WRITEMASK_XYZW);
    instruction(inst + 13, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    k = _mesa_kernel_create(&p);
    CHECK(k);
    /* Include transitive output reads and both uniform-select branches.
     * Dead writes must not add inputs; partial vectors must not qualify. */
    CHECK(k->vertex_output_candidates == ((1u << VERT_RESULT_HPOS) |
        (1u << VERT_RESULT_COL0) | (1u << VERT_RESULT_COL1) |
        (1u << VERT_RESULT_BFC0) | (1u << VERT_RESULT_VAR0) |
        (1u << VERT_RESULT_TEX0)));
    CHECK(k->vertex_output_inputs[VERT_RESULT_HPOS] == 1);
    CHECK(k->vertex_output_inputs[VERT_RESULT_COL0] == a);
    CHECK(k->vertex_output_inputs[VERT_RESULT_COL1] == (a | b));
    CHECK(k->vertex_output_inputs[VERT_RESULT_BFC0] == 0);
    CHECK(k->vertex_output_inputs[VERT_RESULT_VAR0] == 0);
    CHECK(k->vertex_output_inputs[VERT_RESULT_TEX0] == (b | last));
    _mesa_kernel_destroy(k);
    return 0;
}

/* Compare a whole native vertex call with separate packet invocations.
 * Tight and padded arrays expose short-input reads, byte canaries expose
 * output overruns, and many live outputs force register eviction. */
static int
native_vertex_batches(void)
{
    static const GLuint counts[] = {0, 4, 8, 28};
    static const GLuint attrs[] = {0, 1, 2, 3, 4, 5, 6, 13};
    static const GLuint bits[] = {0, 0x80000000, 0x3f800000, 0xbf000000,
        1, 0x7f7fffff, 0x7f800000, 0xff800000, 0x7fc12345};
    struct gl_program p;
    struct prog_instruction inst[15];
    struct mesa_kernel *k;
    GLuint choice, size, padded, constant, n, cases = 0;
    memset(&p, 0, sizeof(p));
    p.Target = GL_VERTEX_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 15;
    instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    inst[0].SrcReg[0].Index = 1;
    instruction(inst + 1, OPCODE_MOV, PROGRAM_TEMPORARY, 2, WRITEMASK_XYZW);
    inst[1].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    inst[1].SrcReg[0].Index = 3;
    inst[1].CondUpdate = 1;
    instruction(inst + 2, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
    inst[2].SrcReg[0].File = PROGRAM_UNDEFINED;
    inst[2].DstReg.CondMask = COND_NE;
    inst[2].DstReg.CondSwizzle = SWIZZLE_XXXX;
    inst[2].BranchTarget = 4;
    instruction(inst + 3, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    inst[3].SrcReg[0].Index = 2;
    instruction(inst + 4, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
    instruction(inst + 5, OPCODE_MUL, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    inst[5].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    for (n = 0; n < 3; ++n) {
        instruction(inst + 6 + n, n == 0 ? OPCODE_ADD : n == 1 ? OPCODE_SUB : OPCODE_MUL,
                    PROGRAM_OUTPUT, attrs[n], WRITEMASK_XYZW);
        inst[6 + n].SrcReg[0].File = PROGRAM_TEMPORARY;
        inst[6 + n].SrcReg[1].File = PROGRAM_TEMPORARY;
        inst[6 + n].SrcReg[1].Index = 1;
    }
    instruction(inst + 9, OPCODE_MOV, PROGRAM_OUTPUT, 3, WRITEMASK_XYZW);
    instruction(inst + 10, OPCODE_MOV, PROGRAM_OUTPUT, 4, WRITEMASK_XYZW);
    inst[10].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[10].SrcReg[0].Index = 1;
    for (n = 0; n < 2; ++n) {
        instruction(inst + 11 + n, n ? OPCODE_MUL : OPCODE_ADD,
                    PROGRAM_OUTPUT, 5 + n, WRITEMASK_XYZW);
        inst[11 + n].SrcReg[0].File = PROGRAM_TEMPORARY;
        inst[11 + n].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
        inst[11 + n].SrcReg[1].Index = n + 1;
    }
    inst[13] = inst[6];
    inst[13].DstReg.Index = 13;
    inst[13].SrcReg[1].Swizzle = MAKE_SWIZZLE4(2, 1, 0, 3);
    instruction(inst + 14, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    k = _mesa_kernel_create(&p);
    CHECK(k);
    if (!k->native) { _mesa_kernel_destroy(k); return 0; }
    CHECK(k->native_vertex);
    k->native_vertex(NULL, 0, NULL);
    for (choice = 0; choice < 2; ++choice)
    for (size = 1; size <= 4; ++size)
    for (padded = 0; padded < 2; ++padded)
    for (constant = 0; constant < 4; ++constant)
    for (n = 0; n < sizeof(counts) / sizeof(counts[0]); ++n) {
        struct mesa_kernel_vertex_batch batch;
        GLfloat (*values[2])[4];
        GLubyte *source[3], *result[2][8];
        GLuint sizes[3], strides[3], outputStride[8];
        size_t outputBytes[8];
        const GLuint count = counts[n];
        GLuint attr, c, lane, side, i, base;
        memset(&batch, 0, sizeof(batch));
        for (c = 0; c < 4; ++c) {
            p.LocalParams[0][c] = .125f * (c + 1);
            p.LocalParams[1][c] = c * .25f;
            p.LocalParams[2][c] = -.5f;
            p.LocalParams[3][c] = choice;
        }
        for (attr = 0; attr < 3; ++attr) {
            size_t bytes;
            sizes[attr] = attr ? 1 + size % 4 : size;
            strides[attr] = (constant & (attr ? 2 : 1)) ? 0 :
                (sizes[attr] + padded * 3) * sizeof(GLfloat);
            bytes = (count ? count - 1 : 0) * strides[attr] + sizes[attr] * sizeof(GLfloat);
            source[attr] = malloc(bytes);
            CHECK(source[attr]);
            memset(source[attr], 0xc7, bytes);
            for (i = 0; i < (strides[attr] ? count : 1); ++i)
                for (c = 0; c < sizes[attr]; ++c)
                    memcpy(source[attr] + i * strides[attr] + c * sizeof(GLfloat),
                           bits + (i + c + attr) % (sizeof(bits) / sizeof(bits[0])), sizeof(GLfloat));
            if (strides[attr] && (!attr || attr == choice + 1)) {
                batch.input[attr].data = source[attr];
                batch.input[attr].stride = strides[attr];
                batch.input[attr].size = sizes[attr];
            }
        }
        for (attr = 0; attr < 8; ++attr) {
            outputStride[attr] = attr == 4 && (constant & 2) ? 0 : (4 + 3 * padded) * sizeof(GLfloat);
            outputBytes[attr] = (count ? count - 1 : 0) * outputStride[attr] + 24;
            for (side = 0; side < 2; ++side) {
                result[side][attr] = malloc(outputBytes[attr]);
                CHECK(result[side][attr]);
                memset(result[side][attr], 0xa5, outputBytes[attr]);
            }
            if (!(attr == 7 && choice)) {
                batch.output[attrs[attr]].data = result[1][attr] + 4;
                batch.output[attrs[attr]].stride = outputStride[attr];
            }
        }
        for (side = 0; side < 2; ++side) {
            values[side] = calloc(k->count, sizeof(*values[side]));
            CHECK(values[side]);
            _mesa_kernel_prepare(k, &p, NULL, values[side]);
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT) {
                    const struct mesa_kernel_node *input = k->nodes + i;
                    attr = input->index;
                    c = input->component;
                    if (!strides[attr] || c >= sizes[attr]) {
                        const GLfloat v = c < sizes[attr] ? ((GLfloat *) source[attr])[c] : c == 3 ? 1 : 0;
                        for (lane = 0; lane < 4; ++lane) values[side][i][lane] = v;
                    }
                }
        }
        for (base = 0; base < count; base += 4) {
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT) {
                    const struct mesa_kernel_node *input = k->nodes + i;
                    attr = input->index;
                    c = input->component;
                    if (batch.input[attr].data && c < sizes[attr])
                        for (lane = 0; lane < 4; ++lane)
                            values[0][i][lane] = ((GLfloat *) (source[attr] +
                                (base + lane) * strides[attr]))[c];
                }
            _mesa_kernel_execute(k, values[0]);
            for (attr = 0; attr < 8; ++attr)
                if (batch.output[attrs[attr]].data && outputStride[attr])
                    for (lane = 0; lane < 4; ++lane)
                        for (c = 0; c < 4; ++c)
                            ((GLfloat *) (result[0][attr] + 4 +
                                (base + lane) * outputStride[attr]))[c] =
                                values[0][k->output[attrs[attr]][c]][lane];
        }
        k->native_vertex(values[1], count, &batch);
        for (attr = 0; attr < 8; ++attr) {
            CHECK(!memcmp(result[0][attr], result[1][attr], outputBytes[attr]));
            if (count)
                for (c = 0; c < 4; ++c) {
                    i = k->output[attrs[attr]][c];
                    CHECK(!memcmp(values[0][i], values[1][i], sizeof(values[0][i])));
                }
            for (side = 0; side < 2; ++side) free(result[side][attr]);
        }
        for (side = 0; side < 2; ++side) free(values[side]);
        for (attr = 0; attr < 3; ++attr) free(source[attr]);
        ++cases;
    }
    _mesa_kernel_destroy(k);
    inst[9].DstReg.WriteMask = WRITEMASK_X;
    k = _mesa_kernel_create(&p);
    CHECK(k && !k->native_vertex);
    _mesa_kernel_destroy(k);
    inst[9].DstReg.WriteMask = WRITEMASK_XYZW;
    inst[6].Opcode = OPCODE_POW;
    k = _mesa_kernel_create(&p);
    CHECK(k && !k->native_vertex);
    _mesa_kernel_destroy(k);
    printf("Native vertex batches: %u exact buffer and final-scratch comparisons\n", cases);
    return 0;
}

static int
interned_chains(void)
{
    static const GLuint lengths[] = {1, 13, 14, 29, 30, 61, 62, 125, 126,
                                     509, 510, 2045, 2046, 4093, 4094};
    GLuint test, operation;
    for (operation = 0; operation < 2; ++operation) {
        for (test = 0; test < sizeof(lengths) / sizeof(lengths[0]); ++test) {
            const GLuint length = lengths[test];
            const GLboolean cross = operation != 0;
            struct gl_program p;
            struct prog_instruction *inst = (struct prog_instruction *)
                calloc(2 * length + 5, sizeof(*inst));
            struct mesa_kernel *k;
            GLfloat (*values)[4];
            GLuint pc = 0, i, chain, c, lane;
            CHECK(inst);
            if (cross && length > 1024) { free(inst); continue; }
            memset(&p, 0, sizeof(p));
            p.Target = GL_VERTEX_PROGRAM_ARB;
            p.Instructions = inst;
            p.OutputsWritten = (1u << VERT_RESULT_HPOS) | (1u << VERT_RESULT_COL0);
            for (chain = 0; chain < 2; ++chain)
                instruction(inst + pc++, OPCODE_MOV, PROGRAM_TEMPORARY, chain, WRITEMASK_XYZW);
            /* Equal chains must share nodes even as interning storage grows.
             * Keep every sum live and check independent lane/component values;
             * dead-code elimination must not conceal lost or duplicate entries.
             * Cross products expand past the initial instruction-count estimate. */
            for (i = 0; i < length; ++i)
                for (chain = 0; chain < 2; ++chain) {
                    instruction(inst + pc, cross ? OPCODE_XPD : OPCODE_ADD,
                                PROGRAM_TEMPORARY, chain, WRITEMASK_XYZW);
                    inst[pc].SrcReg[0].File = PROGRAM_TEMPORARY;
                    inst[pc].SrcReg[0].Index = chain;
                    inst[pc++].SrcReg[1].Index = 1;
                }
            for (chain = 0; chain < 2; ++chain) {
                instruction(inst + pc, OPCODE_MOV, PROGRAM_OUTPUT,
                            chain ? VERT_RESULT_COL0 : VERT_RESULT_HPOS, WRITEMASK_XYZW);
                inst[pc].SrcReg[0].File = PROGRAM_TEMPORARY;
                inst[pc++].SrcReg[0].Index = chain;
            }
            instruction(inst + pc++, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
            p.NumInstructions = pc;
            k = _mesa_kernel_create(&p);
            /* The final case exceeds the established 16,384-node compiler
             * budget before dead constants are removed. Rejection is atomic. */
            if (length == 4094) {
                CHECK(!k);
                free(inst);
                continue;
            }
            CHECK(k && k->count == (cross ? 7 + 9 * length : 8 + 4 * length));
            CHECK(k->input_count == (cross ? 6 : 8) && k->uniform_count == cross);
            for (c = 0; c < 4; ++c)
                CHECK(k->output[VERT_RESULT_HPOS][c] == k->output[VERT_RESULT_COL0][c]);
            values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
            CHECK(values);
            _mesa_kernel_prepare(k, &p, NULL, values);
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT)
                    for (lane = 0; lane < 4; ++lane)
                        values[i][lane] = k->nodes[i].index ?
                            (cross ? k->nodes[i].component == 2 :
                             (k->nodes[i].component + 1) * .125f) :
                            k->nodes[i].component + 1 + lane * .25f;
            _mesa_kernel_execute(k, values);
            for (c = 0; c < 4; ++c)
                for (lane = 0; lane < 4; ++lane) {
                    const GLfloat rotation[4] = {1 + lane * .25f, 2 + lane * .25f,
                                                -1 - lane * .25f, -2 - lane * .25f};
                    const GLfloat expected = cross ?
                        (c < 2 ? rotation[(c + length) % 4] : c == 3) :
                        c + 1 + lane * .25f + length * (c + 1) * .125f;
                    CHECK(values[k->output[VERT_RESULT_HPOS][c]][lane] ==
                          expected);
                }
            free(values);
            _mesa_kernel_destroy(k);
            free(inst);
        }
    }
    return 0;
}

int main(void)
{
    struct gl_program p;
    struct prog_instruction inst[5];
    struct mesa_kernel *k;
    GLfloat (*values)[4];
    GLuint i, lane;
    CHECK(interned_chains() == 0);
    CHECK(portable_packets() == 0);
    CHECK(uniform_guard_packets() == 0);
    CHECK(native_operand_chains() == 0);
    CHECK(native_fragment_component_guards() == 0);
    CHECK(indexed_power_packets() == 0);
    CHECK(bounded_loop_packets() == 0);
    CHECK(floor_vectors(OPCODE_FLR) == 0);
    CHECK(floor_vectors(OPCODE_INT) == 0);
    CHECK(quad_derivatives() == 0);
    CHECK(guarded_derivatives() == 0);
    CHECK(vertex_output_dependencies() == 0);
    CHECK(native_vertex_batches() == 0);
    memset(&p, 0, sizeof(p));
    p.Target = GL_VERTEX_PROGRAM_ARB;
    p.Instructions = inst;
    p.NumInstructions = 5;
    /* Copy input, overwrite xy with yx simultaneously, and add a uniform.
     * The dead multiply must not survive, nor the temporary-register MOV. */
    instruction(inst, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_XYZW);
    instruction(inst + 1, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_XY);
    inst[1].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[1].SrcReg[0].Swizzle = MAKE_SWIZZLE4(1, 0, 2, 3);
    instruction(inst + 2, OPCODE_MUL, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
    instruction(inst + 3, OPCODE_ADD, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
    inst[3].SrcReg[0].File = PROGRAM_TEMPORARY;
    inst[3].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 4, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    k = _mesa_kernel_create(&p);
    CHECK(k && k->count == 12 && k->uniform_count == 4);
    values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
    CHECK(values);
    for (i = 0; i < 4; ++i) p.LocalParams[0][i] = (GLfloat) i;
    _mesa_kernel_prepare(k, &p, NULL, values);
    for (i = 0; i < k->count; ++i)
        if (k->nodes[i].op == MESA_K_INPUT)
            for (lane = 0; lane < 4; ++lane)
                values[i][lane] = 10.0f * k->nodes[i].component + lane;
    _mesa_kernel_run(k, values);
    for (lane = 0; lane < 4; ++lane) {
        CHECK(values[k->output[0][0]][lane] == 10.0f + lane);
        CHECK(values[k->output[0][1]][lane] == 1.0f + lane);
        CHECK(values[k->output[0][2]][lane] == 22.0f + lane);
        CHECK(values[k->output[0][3]][lane] == 33.0f + lane);
    }
    /* Compilation must not capture mutable uniform values. */
    p.LocalParams[0][0] = 100;
    _mesa_kernel_prepare(k, &p, NULL, values);
    _mesa_kernel_run(k, values);
    CHECK(values[k->output[0][0]][2] == 112.0f);
    free(values);
    _mesa_kernel_destroy(k);

    /* Uniform-only work is evaluated by the prelude, including floor of
     * large values which must not use a range-limited integer shortcut. */
    instruction(inst, OPCODE_FLR, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
    inst[0].SrcReg[0].File = PROGRAM_LOCAL_PARAM;
    instruction(inst + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
    p.NumInstructions = 2;
    p.LocalParams[0][0] = -1.25f;
    p.LocalParams[0][1] = 1.0e20f;
    k = _mesa_kernel_create(&p);
    CHECK(k && k->uniform_count == k->count);
    values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
    CHECK(values);
    _mesa_kernel_prepare(k, &p, NULL, values);
    CHECK(values[k->output[0][0]][0] == -2.0f);
    CHECK(values[k->output[0][1]][0] == 1.0e20f);
    free(values);
    _mesa_kernel_destroy(k);

    inst[0].SrcReg[0].RelAddr = 1;
    CHECK(!_mesa_kernel_create(&p));
    inst[0].SrcReg[0].RelAddr = 0;
    inst[0].Opcode = OPCODE_TEX;
    CHECK(!_mesa_kernel_create(&p));
    inst[0].Opcode = OPCODE_BGNLOOP;
    inst[0].DstReg.WriteMask = 0;
    CHECK(!_mesa_kernel_create(&p));
    /* Distinct signed zeros must survive constant interning. */
    {
        struct gl_program_parameter_list params;
        GLfloat constants[1][4] = {{0.0f, -0.0f, 2.0f, 3.0f}};
        memset(&params, 0, sizeof(params));
        params.NumParameters = 1;
        params.ParameterValues = constants;
        p.Parameters = &params;
        instruction(inst, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        inst[0].SrcReg[0].File = PROGRAM_CONSTANT;
        k = _mesa_kernel_create(&p);
        CHECK(k && k->count == 4);
        CHECK(k->output[0][0] != k->output[0][1]);
        _mesa_kernel_destroy(k);
    }
    /* Differential arithmetic coverage, including values outside the
     * range of SSE float-to-int conversions and unordered comparisons. */
    {
        static const gl_inst_opcode ops[] = {
            OPCODE_ADD, OPCODE_SUB, OPCODE_MUL, OPCODE_MAD,
            OPCODE_MIN, OPCODE_MAX, OPCODE_ABS, OPCODE_FLR, OPCODE_FRC,
            OPCODE_RCP, OPCODE_RSQ, OPCODE_DP3, OPCODE_DP4, OPCODE_XPD,
            OPCODE_SEQ, OPCODE_SNE, OPCODE_SLT, OPCODE_SLE,
            OPCODE_SGT, OPCODE_SGE
        };
        GLfloat sample[9] = {
            -1.25f, 0.0f, -0.0f, 1.0e20f, -1.0e20f, 0.25f
        };
        const GLuint exceptional[3] = {
            0x7f800000u, 0xff800000u, 0x7fc00000u
        };
        GLuint op, c;
        /* Supply infinities and a quiet NaN without depending on the
         * platform C library's NAN/INFINITY macro availability. */
        memcpy(sample + 6, exceptional, sizeof(exceptional));
        p.Parameters = NULL;
        for (op = 0; op < sizeof(ops) / sizeof(ops[0]); ++op) {
            GLfloat expected[4][4];
            instruction(inst, ops[op], PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
            inst[0].SrcReg[1].Index = 1;
            inst[0].SrcReg[2].Index = 2;
            k = _mesa_kernel_create(&p);
            CHECK(k);
            values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
            CHECK(values);
            _mesa_kernel_prepare(k, &p, NULL, values);
            for (i = 0; i < k->count; ++i)
                if (k->nodes[i].op == MESA_K_INPUT)
                    for (lane = 0; lane < 4; ++lane)
                        values[i][lane] = sample[(lane +
                            k->nodes[i].index + k->nodes[i].component) % 9];
            _mesa_kernel_run(k, values);
            for (c = 0; c < 4; ++c)
                memcpy(expected[c], values[k->output[0][c]],
                       sizeof(expected[c]));
            /* Native kernels store outputs and spills, not every SSA
             * intermediate. Clear old results to catch missing stores. */
            for (i = k->uniform_count + k->input_count; i < k->count; ++i)
                memset(values[k->schedule[i]], 0, sizeof(*values));
            _mesa_kernel_execute(k, values);
            for (c = 0; c < 4; ++c)
                for (lane = 0; lane < 4; ++lane) {
                    GLfloat actual = values[k->output[0][c]][lane];
                    GLfloat want = expected[c][lane];
                    CHECK((actual != actual && want != want) ||
                          memcmp(&actual, &want, sizeof(actual)) == 0);
                }
            free(values);
            _mesa_kernel_destroy(k);
            p.Target = GL_FRAGMENT_PROGRAM_ARB;
            k = _mesa_kernel_create(&p);
            CHECK(k);
            if (k->native) CHECK(native_fragment_packets(&p, k) == 0);
            _mesa_kernel_destroy(k);
            p.Target = GL_VERTEX_PROGRAM_ARB;
        }
    }
    /* Divergent lanes must merge values using the saved IF predicate,
     * even when the then body changes the condition register. */
    {
        struct prog_instruction branch[7];
        GLuint c;
        p.Instructions = branch;
        p.NumInstructions = 7;
        instruction(branch, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
        branch[0].CondUpdate = 1;
        instruction(branch + 1, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
        branch[1].SrcReg[0].File = PROGRAM_UNDEFINED;
        branch[1].DstReg.CondMask = COND_GT;
        branch[1].DstReg.CondSwizzle = SWIZZLE_XXXX;
        branch[1].BranchTarget = 4;
        instruction(branch + 2, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        branch[2].SrcReg[0].Index = 1;
        branch[2].CondUpdate = 1;
        instruction(branch + 3, OPCODE_ELSE, PROGRAM_UNDEFINED, 0, 0);
        branch[3].BranchTarget = 6;
        instruction(branch + 4, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        branch[4].SrcReg[0].Index = 2;
        instruction(branch + 5, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
        instruction(branch + 6, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        k = _mesa_kernel_create(&p);
        CHECK(k);
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = k->nodes[i].index ?
                        (GLfloat) (10 * k->nodes[i].index + lane) :
                        (GLfloat) lane - 1.0f;
        _mesa_kernel_execute(k, values);
        for (c = 0; c < 4; ++c)
            for (lane = 0; lane < 4; ++lane)
                CHECK(values[k->output[0][c]][lane] ==
                      (GLfloat) (lane > 1 ? 10 + lane : 20 + lane));
        free(values);
        _mesa_kernel_destroy(k);
        branch[3].BranchTarget = 5;
        CHECK(!_mesa_kernel_create(&p));
    }
    /* Keep twenty independent varying values live before summing them.
     * This exceeds the native allocator's ten resident registers. */
    {
        struct prog_instruction pressure[41];
        p.Instructions = pressure;
        p.NumInstructions = 41;
        for (i = 0; i < 20; ++i) {
            instruction(pressure + i, OPCODE_ADD, PROGRAM_TEMPORARY,
                        i, WRITEMASK_X);
            pressure[i].SrcReg[1].File = PROGRAM_LOCAL_PARAM;
            pressure[i].SrcReg[1].Index = i;
            p.LocalParams[i][0] = (GLfloat) i;
        }
        instruction(pressure + 20, OPCODE_MOV, PROGRAM_OUTPUT, 0,
                    WRITEMASK_X);
        pressure[20].SrcReg[0].File = PROGRAM_TEMPORARY;
        for (i = 1; i < 20; ++i) {
            instruction(pressure + 20 + i, OPCODE_ADD, PROGRAM_OUTPUT, 0,
                        WRITEMASK_X);
            pressure[20 + i].SrcReg[0].File = PROGRAM_OUTPUT;
            pressure[20 + i].SrcReg[1].File = PROGRAM_TEMPORARY;
            pressure[20 + i].SrcReg[1].Index = i;
        }
        instruction(pressure + 40, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        k = _mesa_kernel_create(&p);
        CHECK(k);
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = (GLfloat) lane;
        _mesa_kernel_execute(k, values);
        for (lane = 0; lane < 4; ++lane)
            CHECK(values[k->output[0][0]][lane] == 190.0f + 20.0f * lane);
        printf("Register pressure check passed (%s backend)\n",
               k->native ? "native" : (k->simd ? "SSE2" : "portable"));
        free(values);
        _mesa_kernel_destroy(k);
    }
    /* Inline a function with a lane-dependent early return. Lanes that
     * returned in the IF must not execute the later assignment. */
    {
        struct prog_instruction sub[12];
        GLuint c;
        p.Instructions = sub;
        p.NumInstructions = 12;
        instruction(sub, OPCODE_CAL, PROGRAM_UNDEFINED, 0, 0);
        sub[0].BranchTarget = 3;
        instruction(sub + 1, OPCODE_MOV, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        sub[1].SrcReg[0].File = PROGRAM_TEMPORARY;
        sub[1].SrcReg[0].Index = 1;
        instruction(sub + 2, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 3, OPCODE_BGNSUB, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 4, OPCODE_MOV, PROGRAM_TEMPORARY, 0, WRITEMASK_X);
        sub[4].CondUpdate = 1;
        instruction(sub + 5, OPCODE_IF, PROGRAM_UNDEFINED, 0, 0);
        sub[5].SrcReg[0].File = PROGRAM_UNDEFINED;
        sub[5].DstReg.CondMask = COND_GT;
        sub[5].DstReg.CondSwizzle = SWIZZLE_XXXX;
        sub[5].BranchTarget = 8;
        instruction(sub + 6, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
        sub[6].SrcReg[0].Index = 1;
        instruction(sub + 7, OPCODE_RET, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 8, OPCODE_ENDIF, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 9, OPCODE_MOV, PROGRAM_TEMPORARY, 1, WRITEMASK_XYZW);
        sub[9].SrcReg[0].Index = 2;
        instruction(sub + 10, OPCODE_RET, PROGRAM_UNDEFINED, 0, 0);
        instruction(sub + 11, OPCODE_ENDSUB, PROGRAM_UNDEFINED, 0, 0);
        k = _mesa_kernel_create(&p);
        CHECK(k);
        values = (GLfloat (*)[4]) calloc(k->count, sizeof(*values));
        CHECK(values);
        _mesa_kernel_prepare(k, &p, NULL, values);
        for (i = 0; i < k->count; ++i)
            if (k->nodes[i].op == MESA_K_INPUT)
                for (lane = 0; lane < 4; ++lane)
                    values[i][lane] = k->nodes[i].index ?
                        (GLfloat) (10 * k->nodes[i].index + lane) :
                        (GLfloat) lane - 1.0f;
        _mesa_kernel_execute(k, values);
        for (c = 0; c < 4; ++c)
            for (lane = 0; lane < 4; ++lane)
                CHECK(values[k->output[0][c]][lane] ==
                      (GLfloat) (lane > 1 ? 10 + lane : 20 + lane));
        free(values);
        _mesa_kernel_destroy(k);
        instruction(sub + 9, OPCODE_CAL, PROGRAM_UNDEFINED, 0, 0);
        sub[9].BranchTarget = 3;
        CHECK(!_mesa_kernel_create(&p));
    }
    /* Cached code is shared, but an adapter holding the old version must
     * remain valid when its program is replaced or deleted. */
    {
        struct mesa_kernel_cache_entry *a, *b, *c;
        const struct mesa_kernel *old, *same, *replacement;
        unsigned long long serial;
        p.Instructions = inst;
        p.NumInstructions = 2;
        instruction(inst, OPCODE_ADD, PROGRAM_OUTPUT, 0, WRITEMASK_XYZW);
        inst[0].SrcReg[1].Index = 1;
        instruction(inst + 1, OPCODE_END, PROGRAM_UNDEFINED, 0, 0);
        _mesa_kernel_cache_init(&p);
        serial = p.Serial;
        a = _mesa_kernel_cache_acquire(&p, &old);
        b = _mesa_kernel_cache_acquire(&p, &same);
        CHECK(a && b == a && old && same == old);
        CHECK(cache_value(old, &p, 3.0f));
        CHECK(cache_threads(&p, old));
        _mesa_kernel_cache_release(b);
        inst[0].Opcode = OPCODE_SUB;
        _mesa_kernel_cache_invalidate(&p);
        CHECK(p.Serial != serial);
        c = _mesa_kernel_cache_acquire(&p, &replacement);
        CHECK(c && c != a && replacement && replacement != old);
        _mesa_kernel_cache_destroy(&p);
        CHECK(cache_value(old, &p, 3.0f));
        CHECK(cache_value(replacement, &p, -1.0f));
        _mesa_kernel_cache_release(a);
        _mesa_kernel_cache_release(c);

        /* Rejected programs are cached too, and allocation failure of the
         * owner can still use a standalone entry with the same lifetime. */
        _mesa_kernel_cache_init(&p);
        inst[0].Opcode = OPCODE_TEX;
        a = _mesa_kernel_cache_acquire(&p, &old);
        b = _mesa_kernel_cache_acquire(&p, &same);
        CHECK(a && a == b && !old && !same);
        _mesa_kernel_cache_destroy(&p);
        _mesa_kernel_cache_release(a);
        _mesa_kernel_cache_release(b);
        inst[0].Opcode = OPCODE_ADD;
        a = _mesa_kernel_cache_acquire(&p, &old);
        CHECK(a && old && cache_value(old, &p, 3.0f));
        _mesa_kernel_cache_release(a);
    }
    CHECK(varying_exports() == 0);
    CHECK(texture_packets() == 0);
    CHECK(texture_range_pressure() == 0);
    CHECK(texture_color_proof() == 0);
    CHECK(texture_layouts() == 0);
    printf("Native fragment packets: %u exact comparisons\n", native_fragment_cases);
    CHECK(cache_policy() == 0);
    puts("Kernel compiler, cache lifetimes, portable and SIMD execution passed");
    return 0;
}
