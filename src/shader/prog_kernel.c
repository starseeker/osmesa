/* SPDX-License-Identifier: MIT
 *
 * Lower the existing Mesa instruction stream to component SSA. This is
 * intentionally a bounded arithmetic/texture compiler: rejection is atomic and
 * callers keep the established interpreter for unsupported programs.
 */
#include "glheader.h"
#include "prog_kernel.h"
#include "prog_instruction.h"
#include "prog_parameter.h"

#if defined(__SSE2__) || defined(_M_X64) || \
    (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define KERNEL_SSE2 1
#else
#define KERNEL_SSE2 0
#endif

/* Bound compilation memory and the quadratic worst case of malformed
 * input. The hash table stays at most half full. */
#define KERNEL_MAX_NODES 16384
#define KERNEL_HASH_SIZE (2 * KERNEL_MAX_NODES)
#define KERNEL_INITIAL_HASH_SIZE 128

struct kernel_builder {
    struct mesa_kernel *kernel;
    const struct gl_program *source;
    GLuint temporary[MAX_PROGRAM_TEMPS][4];
    GLuint *hash;
    GLuint hash_size;
    GLuint capacity;
    GLboolean failed;
    GLuint condition[4];
    GLuint address;
    GLuint active;
    GLuint one;
    GLboolean loop_values;
    GLboolean preserve_inputs;
    GLuint texture_serial;
    GLuint probe_depth;
};

/* Avoid undefined C conversion for nonrepresentable inputs. GLSL leaves
 * those integer conversions undefined; use the SSE2 indefinite result
 * consistently in the portable executor as well. Both zero signs yield
 * integer zero, unlike floating-point truncation. */
static GLfloat
kernel_int(GLfloat value)
{
    return value >= -2147483648.0f && value < 2147483648.0f ?
        (GLfloat) (GLint) value : -2147483648.0f;
}

static GLuint
kernel_arity(enum mesa_kernel_op op)
{
    if (op <= MESA_K_PARAM) return 0;
    if (op <= MESA_K_RSQ) return 1;
    if (op == MESA_K_SELECT) return 3;
    if (op == MESA_K_TEXTURE) return 5;
    return 2;
}

static GLfloat
kernel_scalar(enum mesa_kernel_op op, GLfloat a, GLfloat b, GLfloat c)
{
    switch (op) {
    case MESA_K_NEG: return -a;
    case MESA_K_ABS: return (GLfloat) fabs(a);
    case MESA_K_FLOOR: return (GLfloat) floor(a);
    case MESA_K_INT: return kernel_int(a);
    case MESA_K_RCP: return 1.0f / a;
    case MESA_K_RSQ: return 1.0f / (GLfloat) sqrt(fabs(a));
    case MESA_K_ADD: return a + b;
    case MESA_K_SUB: return a - b;
    case MESA_K_MUL: return a * b;
    case MESA_K_MIN: return a < b ? a : b;
    case MESA_K_MAX: return a > b ? a : b;
    case MESA_K_POW: return (GLfloat) pow((double) a, (double) b);
    case MESA_K_EQ: return a == b ? 1.0f : 0.0f;
    case MESA_K_NE: return a != b ? 1.0f : 0.0f;
    case MESA_K_LT: return a < b ? 1.0f : 0.0f;
    case MESA_K_LE: return a <= b ? 1.0f : 0.0f;
    case MESA_K_GT: return a > b ? 1.0f : 0.0f;
    case MESA_K_GE: return a >= b ? 1.0f : 0.0f;
    case MESA_K_SELECT: return a != 0.0f ? b : c;
    default: return 0.0f;
    }
}

static GLuint
kernel_node_hash(const struct mesa_kernel_node *node)
{
    GLuint hash = 2166136261u, bits, i;
    memcpy(&bits, &node->literal, sizeof(bits));
    hash = (hash ^ node->op) * 16777619u;
    hash = (hash ^ bits) * 16777619u;
    hash = (hash ^ node->file) * 16777619u;
    hash = (hash ^ node->index) * 16777619u;
    hash = (hash ^ node->component) * 16777619u;
    for (i = 0; i < kernel_arity(node->op); ++i)
        hash = (hash ^ node->src[i]) * 16777619u;
    return hash;
}

static GLboolean
kernel_grow_hash(struct kernel_builder *b)
{
    GLuint size = b->hash_size ? 2 * b->hash_size : KERNEL_INITIAL_HASH_SIZE;
    GLuint *hash, i;
    /* Estimate four component values per instruction at half occupancy.
     * This avoids repeated rehashing of ordinary large programs, without
     * assuming a bound on operations expanded by lowering or loop unrolling.
     * Divide the bounded table size to avoid overflowing a source count. */
    if (!b->hash_size)
        while (size < KERNEL_HASH_SIZE && size / 8 < b->source->NumInstructions)
            size *= 2;
    ASSERT(size <= KERNEL_HASH_SIZE);
    hash = (GLuint *) calloc(size, sizeof(*hash));
    if (!hash) return GL_FALSE;
    /* Small copy kernels need only a few entries, not a cleared 128 KiB
     * table. Grow before exceeding half occupancy, retaining node indices
     * and the same maximum size for large or unrolled programs. */
    for (i = 0; i < b->kernel->count; ++i) {
        GLuint slot = kernel_node_hash(b->kernel->nodes + i) & (size - 1);
        while (hash[slot]) slot = (slot + 1) & (size - 1);
        hash[slot] = i + 1;
    }
    free(b->hash);
    b->hash = hash;
    b->hash_size = size;
    return GL_TRUE;
}

static GLuint
kernel_intern(struct kernel_builder *b, struct mesa_kernel_node node)
{
    struct mesa_kernel *k = b->kernel;
    GLuint hash, slot, i, bits;
    const GLuint arity = kernel_arity(node.op);

    if (b->failed) return MESA_KERNEL_NONE;
    node.uniform = node.op != MESA_K_INPUT &&
        node.op != MESA_K_DDX && node.op != MESA_K_DDY &&
        node.op != MESA_K_TEXTURE;
    for (i = 0; i < arity; ++i) {
        if (node.src[i] >= k->count) {
            b->failed = GL_TRUE;
            return MESA_KERNEL_NONE;
        }
        node.uniform &= k->nodes[node.src[i]].uniform;
    }
    /* Compare float bit patterns: +0 and -0 must not become aliases. */
    memcpy(&bits, &node.literal, sizeof(bits));
    node.boolean = (node.op >= MESA_K_EQ && node.op <= MESA_K_GE) ||
        (node.op == MESA_K_CONST && (bits == 0 || node.literal == 1.0f));
    if (node.op == MESA_K_MIN || node.op == MESA_K_MAX || node.op == MESA_K_MUL)
        node.boolean = k->nodes[node.src[0]].boolean &&
            k->nodes[node.src[1]].boolean;
    if (node.op == MESA_K_SELECT)
        node.boolean = k->nodes[node.src[1]].boolean &&
            k->nodes[node.src[2]].boolean;
    hash = kernel_node_hash(&node);
    slot = hash & (b->hash_size - 1);
    while (b->hash[slot]) {
        GLuint id = b->hash[slot] - 1;
        if (memcmp(&k->nodes[id], &node, sizeof(node)) == 0)
            return id;
        slot = (slot + 1) & (b->hash_size - 1);
    }
    if (k->count == KERNEL_MAX_NODES) {
        b->failed = GL_TRUE;
        return MESA_KERNEL_NONE;
    }
    if (2 * k->count == b->hash_size) {
        if (!kernel_grow_hash(b)) {
            b->failed = GL_TRUE;
            return MESA_KERNEL_NONE;
        }
        slot = hash & (b->hash_size - 1);
        while (b->hash[slot]) slot = (slot + 1) & (b->hash_size - 1);
    }
    if (k->count == b->capacity) {
        GLuint capacity = b->capacity ? 2 * b->capacity : 64;
        struct mesa_kernel_node *nodes = (struct mesa_kernel_node *)
            realloc(k->nodes, capacity * sizeof(*nodes));
        if (!nodes) {
            b->failed = GL_TRUE;
            return MESA_KERNEL_NONE;
        }
        b->capacity = capacity;
        k->nodes = nodes;
    }
    k->nodes[k->count] = node;
    b->hash[slot] = k->count + 1;
    return k->count++;
}

static GLuint
kernel_literal(struct kernel_builder *b, GLfloat value)
{
    struct mesa_kernel_node n;
    memset(&n, 0, sizeof(n));
    n.op = MESA_K_CONST;
    n.literal = value;
    return kernel_intern(b, n);
}

static GLuint
kernel_op(struct kernel_builder *b, enum mesa_kernel_op op,
          GLuint a, GLuint c, GLuint d)
{
    struct mesa_kernel_node n;
    const GLuint arity = kernel_arity(op);
    GLboolean constant = GL_TRUE;
    GLfloat value[3] = {0, 0, 0};
    GLuint i;
    memset(&n, 0, sizeof(n));
    n.op = op;
    n.src[0] = a;
    if (arity > 1) n.src[1] = c;
    if (arity > 2) n.src[2] = d;
    if (op == MESA_K_SELECT && a < b->kernel->count &&
        b->kernel->nodes[a].op == MESA_K_CONST)
        return b->kernel->nodes[a].literal != 0.0f ? c : d;
    if (op == MESA_K_SELECT && c == d) return c;
    if ((op == MESA_K_MIN || op == MESA_K_MAX) && a == c) return a;
    for (i = 0; i < arity; ++i) {
        if (n.src[i] >= b->kernel->count) {
            b->failed = GL_TRUE;
            return MESA_KERNEL_NONE;
        }
        constant &= b->kernel->nodes[n.src[i]].op == MESA_K_CONST;
        value[i] = b->kernel->nodes[n.src[i]].literal;
    }
    /* Only proven +0/+1 operands admit these identities. They remove
     * redundant branch-mask work without changing ordinary FP arithmetic. */
    if (arity == 2 && (op == MESA_K_MIN || op == MESA_K_MAX || op == MESA_K_MUL) &&
        b->kernel->nodes[a].boolean && b->kernel->nodes[c].boolean) {
        if (a == c) return a;
        for (i = 0; i < 2; ++i)
            if (b->kernel->nodes[n.src[i]].op == MESA_K_CONST) {
                GLboolean absorbing = value[i] == (op == MESA_K_MAX ? 1.0f : 0.0f);
                return n.src[absorbing ? i : 1 - i];
            }
    }
    /* Canonicalize Boolean conjunctions before later loop iterations add
     * more guards. In particular a ? a : +0 is exactly a, including its
     * sign bit; arbitrary floating-point values cannot use this rule.
     * Keep ordinary branch selects outside loops: their lazy operands
     * let demand analysis omit uniform-disabled arithmetic and inputs. */
    if (b->loop_values && op == MESA_K_SELECT && b->kernel->nodes[a].boolean &&
        b->kernel->nodes[c].boolean && b->kernel->nodes[d].op == MESA_K_CONST &&
        b->kernel->nodes[d].boolean && value[2] == 0.0f)
        return kernel_op(b, MESA_K_MIN, a, c, 0);
    if (b->loop_values && op == MESA_K_SELECT && d == a && b->kernel->nodes[a].boolean &&
        b->kernel->nodes[c].op == MESA_K_CONST && value[1] == 1.0f)
        return a;
    if (op == MESA_K_SELECT && b->kernel->nodes[c].op == MESA_K_CONST &&
        b->kernel->nodes[d].op == MESA_K_CONST &&
        b->kernel->nodes[c].boolean && b->kernel->nodes[d].boolean) {
        GLuint zero = value[1] == 0.0f ? c : d;
        if (value[1] == 1.0f && b->kernel->nodes[a].boolean) return a;
        return kernel_op(b, value[1] == 1.0f ? MESA_K_NE : MESA_K_EQ, a, zero, 0);
    }
    if (constant)
        return kernel_literal(b, kernel_scalar(op, value[0],
                                              value[1], value[2]));
    /* Do not reassociate floating point expressions or apply x*0/x+0
     * identities. Those change NaNs, signed zero, or rounding. */
    return kernel_intern(b, n);
}

static GLuint
kernel_value_active(const struct kernel_builder *b, GLuint value);

static GLuint
kernel_source(struct kernel_builder *b,
              const struct prog_src_register *s, GLuint component)
{
    struct mesa_kernel_node n;
    GLuint value = MESA_KERNEL_NONE;
    const GLuint swizzle = GET_SWZ(s->Swizzle, component);
    const GLint index = s->Index;
    memset(&n, 0, sizeof(n));
    if (swizzle > 3) goto reject;
    if (s->RelAddr) {
        const GLuint address = kernel_value_active(b, b->address);
        /* Only uniform addresses belong in the draw prelude. Varying
         * indexing retains the VM; cached code owns no parameter pointer. */
        if (address >= b->kernel->count ||
            !b->kernel->nodes[address].uniform) goto reject;
        switch (s->File) {
        case PROGRAM_ENV_PARAM: break;
        case PROGRAM_LOCAL_PARAM: case PROGRAM_STATE_VAR:
        case PROGRAM_UNIFORM: case PROGRAM_NAMED_PARAM: case PROGRAM_CONSTANT:
            if (!b->source->Parameters) goto reject;
            break;
        default: goto reject;
        }
        n.op = MESA_K_PARAM_INDEX;
        /* Relative LOCAL addresses use the parameter list in the VM. */
        n.file = s->File == PROGRAM_LOCAL_PARAM ? PROGRAM_UNIFORM : s->File;
        n.index = (GLuint) index;
        n.component = swizzle;
        n.src[0] = address;
        value = kernel_intern(b, n);
        goto modifiers;
    }
    if (index < 0) goto reject;
    switch (s->File) {
    case PROGRAM_TEMPORARY:
        if (index >= MAX_PROGRAM_TEMPS) goto reject;
        value = b->temporary[index][swizzle];
        break;
    case PROGRAM_OUTPUT:
        if (index >= MESA_KERNEL_OUTPUTS) goto reject;
        value = b->kernel->output[index][swizzle];
        break;
    case PROGRAM_INPUT:
        if (index >= (b->source->Target == GL_VERTEX_PROGRAM_ARB ?
                      (GLint) VERT_ATTRIB_MAX :
                      (GLint) FRAG_ATTRIB_MAX)) goto reject;
        n.op = MESA_K_INPUT;
        n.index = index;
        n.component = swizzle;
        value = kernel_intern(b, n);
        break;
    case PROGRAM_LOCAL_PARAM:
    case PROGRAM_ENV_PARAM:
    case PROGRAM_STATE_VAR:
    case PROGRAM_UNIFORM:
    case PROGRAM_NAMED_PARAM:
    case PROGRAM_CONSTANT:
        if (s->File == PROGRAM_LOCAL_PARAM) {
            if (index >= MAX_PROGRAM_LOCAL_PARAMS) goto reject;
        } else if (s->File == PROGRAM_ENV_PARAM) {
            if (index >= MAX_PROGRAM_ENV_PARAMS) goto reject;
        } else if (!b->source->Parameters ||
                   (GLuint) index >= b->source->Parameters->NumParameters)
            goto reject;
        if (s->File == PROGRAM_CONSTANT) {
            value = kernel_literal(b,
                b->source->Parameters->ParameterValues[index][swizzle]);
        } else {
            n.op = MESA_K_PARAM;
            n.file = s->File;
            n.index = index;
            n.component = swizzle;
            value = kernel_intern(b, n);
        }
        break;
    default: goto reject;
    }
modifiers:
    value = kernel_value_active(b, value);
    /* Slang can copy a whole vec4 after defining only xyz. Unwritten
     * components are undefined, and frequently disappear in DCE. Give
     * those components a stable value without rejecting the live xyz. */
    if (value == MESA_KERNEL_NONE) value = kernel_literal(b, 0.0f);
    /* The accepted ARB/GLSL instruction model negates whole operands. */
    if (s->NegateBase && s->NegateBase != NEGATE_XYZW) goto reject;
    if (s->NegateBase) value = kernel_op(b, MESA_K_NEG, value, 0, 0);
    if (s->Abs) value = kernel_op(b, MESA_K_ABS, value, 0, 0);
    if (s->NegateAbs) value = kernel_op(b, MESA_K_NEG, value, 0, 0);
    return value;
reject:
    b->failed = GL_TRUE;
    return MESA_KERNEL_NONE;
}

static GLuint
kernel_component(struct kernel_builder *b,
                 const struct prog_instruction *inst, GLuint component)
{
    const struct prog_src_register *s = inst->SrcReg;
    enum mesa_kernel_op op;
    GLuint a, c, d, value, i;
    switch (inst->Opcode) {
    case OPCODE_DDX:
    case OPCODE_DDY: {
        struct mesa_kernel_node n;
        memset(&n, 0, sizeof(n));
        /* A bound proof ignores possible early exits. Cross-lane values
         * could then differ from execution with retired helper lanes;
         * keep loops containing derivatives on the established VM. */
        if (b->source->Target != GL_FRAGMENT_PROGRAM_ARB || b->probe_depth) {
            b->failed = GL_TRUE;
            return MESA_KERNEL_NONE;
        }
        /* Preserve the established distinction between analytic input
         * derivatives and spatial derivatives of computed/selected values.
         * Resolving a guarded select to its active input here could change
         * perspective gradients into a different derivative contract. */
        b->preserve_inputs = GL_TRUE;
        a = kernel_source(b, s, component);
        b->preserve_inputs = GL_FALSE;
        if (a == MESA_KERNEL_NONE) return a;
        if (b->kernel->nodes[a].uniform) return kernel_literal(b, 0.0f);
        if (b->kernel->nodes[a].op != MESA_K_INPUT)
            return kernel_op(b, inst->Opcode == OPCODE_DDX ?
                MESA_K_QDX : MESA_K_QDY, a, 0, 0);
        /* Direct-input derivatives retain the legacy analytic gradient.
         * Derivatives of computed values instead operate on a spatial
         * quad, after all source expressions (including modifiers). */
        n.op = inst->Opcode == OPCODE_DDX ? MESA_K_DDX : MESA_K_DDY;
        n.index = b->kernel->nodes[a].index;
        n.component = b->kernel->nodes[a].component;
        return kernel_intern(b, n);
    }
    case OPCODE_DP3:
    case OPCODE_DP4:
        value = MESA_KERNEL_NONE;
        for (i = 0; i < (inst->Opcode == OPCODE_DP3 ? 3u : 4u); ++i) {
            a = kernel_source(b, s, i);
            c = kernel_source(b, s + 1, i);
            d = kernel_op(b, MESA_K_MUL, a, c, 0);
            value = i ? kernel_op(b, MESA_K_ADD, value, d, 0) : d;
        }
        return value;
    case OPCODE_RCP:
    case OPCODE_RSQ:
        a = kernel_source(b, s, 0);
        return kernel_op(b, inst->Opcode == OPCODE_RCP ?
                         MESA_K_RCP : MESA_K_RSQ, a, 0, 0);
    case OPCODE_POW:
        a = kernel_source(b, s, 0);
        c = kernel_source(b, s + 1, 0);
        return kernel_op(b, MESA_K_POW, a, c, 0);
    case OPCODE_XPD:
        if (component == 3) return kernel_literal(b, 1.0f);
        a = kernel_source(b, s, (component + 1) % 3);
        c = kernel_source(b, s + 1, (component + 2) % 3);
        value = kernel_op(b, MESA_K_MUL, a, c, 0);
        a = kernel_source(b, s, (component + 2) % 3);
        c = kernel_source(b, s + 1, (component + 1) % 3);
        d = kernel_op(b, MESA_K_MUL, a, c, 0);
        return kernel_op(b, MESA_K_SUB, value, d, 0);
    default: break;
    }
    a = kernel_source(b, s, component);
    switch (inst->Opcode) {
    case OPCODE_MOV: return a;
    case OPCODE_ABS: return kernel_op(b, MESA_K_ABS, a, 0, 0);
    case OPCODE_FLR: return kernel_op(b, MESA_K_FLOOR, a, 0, 0);
    case OPCODE_INT: return kernel_op(b, MESA_K_INT, a, 0, 0);
    case OPCODE_FRC:
        c = kernel_op(b, MESA_K_FLOOR, a, 0, 0);
        return kernel_op(b, MESA_K_SUB, a, c, 0);
    case OPCODE_ADD: op = MESA_K_ADD; break;
    case OPCODE_SUB: op = MESA_K_SUB; break;
    case OPCODE_MUL: op = MESA_K_MUL; break;
    case OPCODE_MIN: op = MESA_K_MIN; break;
    case OPCODE_MAX: op = MESA_K_MAX; break;
    case OPCODE_SEQ: op = MESA_K_EQ; break;
    case OPCODE_SNE: op = MESA_K_NE; break;
    case OPCODE_SLT: op = MESA_K_LT; break;
    case OPCODE_SLE: op = MESA_K_LE; break;
    case OPCODE_SGT: op = MESA_K_GT; break;
    case OPCODE_SGE: op = MESA_K_GE; break;
    case OPCODE_MAD:
        c = kernel_source(b, s + 1, component);
        d = kernel_source(b, s + 2, component);
        value = kernel_op(b, MESA_K_MUL, a, c, 0);
        return kernel_op(b, MESA_K_ADD, value, d, 0);
    default:
        b->failed = GL_TRUE;
        return MESA_KERNEL_NONE;
    }
    c = kernel_source(b, s + 1, component);
    return kernel_op(b, op, a, c, 0);
}

static void
kernel_texture(struct kernel_builder *b, const struct prog_instruction *inst,
               GLuint pc, GLuint active, GLuint value[4])
{
    struct mesa_kernel_node n;
    GLuint c;
    if (b->source->Target != GL_FRAGMENT_PROGRAM_ARB ||
        inst->TexSrcUnit >= MAX_TEXTURE_IMAGE_UNITS) {
        b->failed = GL_TRUE;
        return;
    }
    memset(&n, 0, sizeof(n));
    n.op = MESA_K_TEXTURE;
    n.file = pc;
    n.index = b->texture_serial++;
    /* Resolve all coordinates before publishing any destination channel:
     * texture instructions can overwrite their own coordinate register. */
    for (c = 0; c < 4; ++c) n.src[c] = kernel_source(b, inst->SrcReg, c);
    n.src[4] = active;
    for (c = 0; c < 4; ++c)
        if (inst->DstReg.WriteMask & (1u << c)) {
            n.component = c;
            value[c] = kernel_intern(b, n);
        }
}

static GLboolean
kernel_opcode_supported(gl_inst_opcode op)
{
    switch (op) {
    case OPCODE_MOV: case OPCODE_ABS: case OPCODE_FLR: case OPCODE_FRC:
    case OPCODE_RCP: case OPCODE_RSQ: case OPCODE_DP3: case OPCODE_DP4:
    case OPCODE_XPD: case OPCODE_ADD: case OPCODE_SUB: case OPCODE_MUL:
    case OPCODE_MAD: case OPCODE_MIN: case OPCODE_MAX: case OPCODE_SEQ:
    case OPCODE_SNE: case OPCODE_SLT: case OPCODE_SLE: case OPCODE_SGT:
    case OPCODE_SGE: case OPCODE_INT: case OPCODE_POW:
    case OPCODE_DDX: case OPCODE_DDY:
    case OPCODE_TEX: case OPCODE_TXP: case OPCODE_TXB:
        return GL_TRUE;
    default:
        return GL_FALSE;
    }
}

static GLuint
kernel_condition(struct kernel_builder *b, GLuint mask, GLuint component)
{
    enum mesa_kernel_op op;
    GLuint zero = kernel_literal(b, 0.0f);
    switch (mask) {
    case COND_TR: return kernel_literal(b, 1.0f);
    case COND_FL: return zero;
    case COND_EQ: op = MESA_K_EQ; break;
    case COND_NE: op = MESA_K_NE; break;
    case COND_LT: op = MESA_K_LT; break;
    case COND_LE: op = MESA_K_LE; break;
    case COND_GT: op = MESA_K_GT; break;
    case COND_GE: op = MESA_K_GE; break;
    default: b->failed = GL_TRUE; return MESA_KERNEL_NONE;
    }
    if (component > 3) { b->failed = GL_TRUE; return MESA_KERNEL_NONE; }
    return kernel_op(b, op, kernel_value_active(b, b->condition[component]), zero, 0);
}

/* Structured active masks are conjunctions. This limited implication
 * proof lets repeated ARL writes keep a uniform address when a nested
 * varying branch writes the same value already installed by its parent.
 * Failure to prove implication merely retains the ordinary select. */
static GLboolean
kernel_mask_contains(const struct mesa_kernel *k, GLuint mask, GLuint parent,
                     GLuint *remaining)
{
    const struct mesa_kernel_node *n, *p;
    if (mask == parent) return GL_TRUE;
    if (!*remaining || mask >= k->count || parent >= k->count) return GL_FALSE;
    --*remaining;
    n = k->nodes + mask;
    p = k->nodes + parent;
    if (n->op == MESA_K_CONST && n->literal == 0.0f) return GL_TRUE;
    if (p->op == MESA_K_CONST && p->literal != 0.0f) return GL_TRUE;
    /* A merge can express the same mask as an explicit conjunction.
     * Prove both required terms rather than requiring the complete
     * parent expression to occur literally in the newer mask's DAG. */
    if ((p->op == MESA_K_SELECT && k->nodes[p->src[2]].op == MESA_K_CONST &&
         k->nodes[p->src[2]].literal == 0.0f) ||
        ((p->op == MESA_K_MUL || p->op == MESA_K_MIN) && p->boolean))
        return kernel_mask_contains(k, mask, p->src[0], remaining) &&
               kernel_mask_contains(k, mask, p->src[1], remaining);
    if (n->op == MESA_K_SELECT && k->nodes[n->src[2]].op == MESA_K_CONST &&
        k->nodes[n->src[2]].literal == 0.0f)
        return kernel_mask_contains(k, n->src[0], parent, remaining) ||
               kernel_mask_contains(k, n->src[1], parent, remaining);
    if (n->op == MESA_K_SELECT && k->nodes[n->src[1]].op == MESA_K_CONST &&
        k->nodes[n->src[1]].literal == 0.0f)
        return kernel_mask_contains(k, n->src[2], parent, remaining);
    if ((n->op == MESA_K_MUL || n->op == MESA_K_MIN) && n->boolean)
        return kernel_mask_contains(k, n->src[0], parent, remaining) ||
               kernel_mask_contains(k, n->src[1], parent, remaining);
    return GL_FALSE;
}

static GLboolean
kernel_mask_implies(const struct mesa_kernel *k, GLuint mask, GLuint parent,
                    GLuint visits)
{
    /* Shared mask DAGs can revisit a node through both children. Bound
     * total visits, not just recursion depth, to avoid exponential work. */
    return kernel_mask_contains(k, mask, parent, &visits);
}

static GLuint
kernel_value_active(const struct kernel_builder *b, GLuint value)
{
    const struct mesa_kernel *k = b->kernel;
    GLuint depth;
    if (!b->loop_values || b->preserve_inputs) return value;
    /* A uniform masked write defines one value for every invocation that
     * can reach its use. Ignore the retained value of retired invocations
     * when that uniform guard is implied by the current active mask. This
     * keeps loop counters and conditions uniform across early exits.
     * Guards are simplified only inside proven loops, whose bodies exclude
     * cross-lane derivatives. Elsewhere preserve ordinary branch demand
     * analysis and helper-lane behavior. */
    for (depth = 0; depth < 64 && value < k->count; ++depth) {
        const struct mesa_kernel_node *n = k->nodes + value;
        /* A counter's first masked increment can collapse to its +0/+1
         * active mask. Continuing invocations know that value is one. */
        if (n->op != MESA_K_CONST && n->boolean &&
            kernel_mask_implies(k, b->active, value, 64)) return b->one;
        if (n->op != MESA_K_SELECT ||
            !kernel_mask_implies(k, b->active, n->src[0], 64)) break;
        value = n->src[1];
    }
    return value;
}

/* Compile immutable vector bindings after liveness has removed unused
 * input components. Inputs and their derivatives remain separate groups. */
static GLboolean
kernel_group_inputs(struct mesa_kernel *k)
{
    GLuint group[3][VERT_ATTRIB_MAX];
    GLuint step;
    if (!k->input_count) return GL_TRUE;
    k->input_groups = (struct mesa_kernel_input *)
        malloc(k->input_count * sizeof(*k->input_groups));
    if (!k->input_groups) return GL_FALSE;
    memset(group, 0xff, sizeof(group));
    for (step = 0; step < k->input_count; ++step) {
        GLuint value = k->schedule[k->uniform_count + step];
        const struct mesa_kernel_node *n = k->nodes + value;
        GLuint kind = n->op - MESA_K_INPUT;
        GLuint *slot = &group[kind][n->index];
        struct mesa_kernel_input *input;
        if (*slot == MESA_KERNEL_NONE) {
            *slot = k->input_group_count++;
            input = k->input_groups + *slot;
            input->op = n->op;
            input->attribute = n->index;
            memset(input->value, 0xff, sizeof(input->value));
        }
        input = k->input_groups + *slot;
        input->value[n->component] = value;
        if (kind) k->derivatives = GL_TRUE;
    }
    return GL_TRUE;
}

/* Compact surviving samples and partition the schedule around them. All
 * channels of a sample are adjacent: coordinates were resolved once before
 * constructing its channel nodes. A dead sample allocates no runtime state. */
static GLboolean
kernel_texture_stages(struct mesa_kernel *k)
{
    GLuint i, c, serial = MESA_KERNEL_NONE, first;
    for (i = 0; i < k->count; ++i) {
        const struct mesa_kernel_node *n = k->nodes + i;
        if (n->op == MESA_K_TEXTURE && n->index != serial) {
            serial = n->index;
            ++k->texture_count;
        }
    }
    if (!k->texture_count) return GL_TRUE;
    k->textures = (struct mesa_kernel_texture *)
        calloc(k->texture_count, sizeof(*k->textures));
    k->stages = (struct mesa_kernel_stage *)
        calloc(2 * k->texture_count + 1, sizeof(*k->stages));
    if (!k->textures || !k->stages) return GL_FALSE;
    serial = MESA_KERNEL_NONE;
    c = 0;
    for (i = 0; i < k->count; ++i) {
        struct mesa_kernel_node *n = k->nodes + i;
        struct mesa_kernel_texture *t;
        if (n->op != MESA_K_TEXTURE) continue;
        if (n->index != serial) {
            serial = n->index;
            t = k->textures + c++;
            t->instruction = n->file;
            t->first = i;
            memcpy(t->source, n->src, sizeof(t->source));
            memset(t->result, 0xff, sizeof(t->result));
        }
        n->index = c - 1;
        k->textures[n->index].result[n->component] = i;
    }
    first = k->uniform_count + k->input_count;
    for (i = first; i < k->count; ++i) {
        const GLuint id = k->schedule[i];
        const struct mesa_kernel_node *n = k->nodes + id;
        struct mesa_kernel_stage *stage;
        if (n->op != MESA_K_TEXTURE) continue;
        if (first < i) {
            stage = k->stages + k->stage_count++;
            stage->first = first;
            stage->end = i;
            stage->texture = MESA_KERNEL_NONE;
        }
        if (k->textures[n->index].first == id) {
            stage = k->stages + k->stage_count++;
            stage->texture = n->index;
        }
        first = i + 1;
    }
    if (first < k->count) {
        struct mesa_kernel_stage *stage = k->stages + k->stage_count++;
        stage->first = first;
        stage->end = k->count;
        stage->texture = MESA_KERNEL_NONE;
    }
    return GL_TRUE;
}

/* These identities apply only to the finite 0/1 predicates constructed
 * here, never to ordinary shader arithmetic or NaN-bearing conditions. */
static GLuint
kernel_guard_join(struct kernel_builder *b, GLuint a, GLuint c,
                  GLuint zero, GLuint one)
{
    if (a == c || c == zero || a == one) return a;
    if (a == zero || c == one) return c;
    return kernel_op(b, MESA_K_MAX, a, c, 0);
}

static GLuint
kernel_guard_and(struct kernel_builder *b, GLuint a, GLuint c,
                 GLuint zero, GLuint one)
{
    if (a == c || c == one || a == zero) return a;
    if (a == one || c == zero) return c;
    return kernel_op(b, MESA_K_MUL, a, c, 0);
}

/* Propagate demand backward through the value DAG. A uniform select only
 * needs its chosen arm. Shared values join all their users' predicates,
 * so CSE cannot make a value disappear from another live branch. Guards
 * are themselves uniform SSA expressions and run in the draw prelude;
 * the compiled object never captures a uniform value or context pointer. */
static GLboolean
kernel_uniform_guards(struct kernel_builder *b, GLuint zero, GLuint one)
{
    struct mesa_kernel *k = b->kernel;
    const GLuint count = k->count;
    GLuint *demand, i, c;
    GLboolean conditional = GL_FALSE;
    for (i = 0; i < count; ++i) {
        const struct mesa_kernel_node *n = k->nodes + i;
        if (n->op == MESA_K_SELECT && !n->uniform &&
            k->nodes[n->src[0]].uniform) conditional = GL_TRUE;
    }
    if (!conditional) return GL_TRUE;
    demand = (GLuint *) malloc(count * sizeof(*demand));
    if (!demand) return GL_FALSE;
    for (i = 0; i < count; ++i) demand[i] = zero;
    for (i = 0; i < MESA_KERNEL_OUTPUTS; ++i)
        for (c = 0; c < 4; ++c)
            if (k->output[i][c] != MESA_KERNEL_NONE)
                demand[k->output[i][c]] = one;
    for (i = count; i-- > 0 && !b->failed;) {
        /* Interning guards may reallocate nodes. Keep this node by value. */
        const struct mesa_kernel_node n = k->nodes[i];
        GLuint guard = demand[i];
        if (guard == zero) continue;
        if (n.op == MESA_K_SELECT && !n.uniform &&
            k->nodes[n.src[0]].uniform) {
            GLuint yes = k->nodes[n.src[0]].boolean ? n.src[0] :
                kernel_op(b, MESA_K_NE, n.src[0], zero, 0);
            GLuint no = kernel_op(b, MESA_K_EQ, n.src[0], zero, 0);
            yes = kernel_guard_and(b, guard, yes, zero, one);
            no = kernel_guard_and(b, guard, no, zero, one);
            demand[n.src[0]] = kernel_guard_join(b, demand[n.src[0]], guard, zero, one);
            demand[n.src[1]] = kernel_guard_join(b, demand[n.src[1]], yes, zero, one);
            demand[n.src[2]] = kernel_guard_join(b, demand[n.src[2]], no, zero, one);
        } else {
            /* The sampler adapter gathers coordinates before applying its
             * per-lane predicate. Keep those inputs defined, even when a
             * later uniform select does not consume the sample result. */
            if (n.op == MESA_K_TEXTURE) guard = one;
            for (c = 0; c < kernel_arity(n.op); ++c)
                demand[n.src[c]] = kernel_guard_join(b, demand[n.src[c]], guard, zero, one);
        }
    }
    if (!b->failed) {
        k->guards = (GLuint *) malloc(k->count * sizeof(*k->guards));
        if (k->guards) {
            for (i = 0; i < k->count; ++i) {
                const struct mesa_kernel_node *n = k->nodes + i;
                k->guards[i] = i < count && !n->uniform &&
                    n->op != MESA_K_TEXTURE &&
                    demand[i] != one ? demand[i] : MESA_KERNEL_NONE;
            }
        }
    }
    free(demand);
    return !b->failed && k->guards != NULL;
}

/* Mark from observable outputs, then compact in topological order.
 * Unused components and intermediate moves disappear before execution. */
static GLboolean
kernel_compact(struct mesa_kernel *k)
{
    GLuint *map = (GLuint *) calloc(k->count, sizeof(*map));
    GLuint i, c, count = 0;
    if (!map) return GL_FALSE;
    /* Guard expressions were appended after the values they protect.
     * Seed them before the reverse walk so their dependencies are seen. */
    if (k->guards)
        for (i = 0; i < k->count; ++i)
            if (k->guards[i] != MESA_KERNEL_NONE) map[k->guards[i]] = 1;
    for (i = 0; i < MESA_KERNEL_OUTPUTS; ++i)
        for (c = 0; c < 4; ++c)
            if (k->output[i][c] != MESA_KERNEL_NONE)
                map[k->output[i][c]] = 1;
    for (i = k->count; i-- > 0;)
        if (map[i])
            for (c = 0; c < kernel_arity(k->nodes[i].op); ++c)
                map[k->nodes[i].src[c]] = 1;
    /* Guards can point forward, unlike ordinary operands. Assign every
     * surviving index before rewriting either kind of reference. */
    for (i = 0; i < k->count; ++i)
        map[i] = map[i] ? count++ : MESA_KERNEL_NONE;
    count = 0;
    for (i = 0; i < k->count; ++i) {
        struct mesa_kernel_node n;
        if (map[i] == MESA_KERNEL_NONE) continue;
        n = k->nodes[i];
        for (c = 0; c < kernel_arity(n.op); ++c)
            n.src[c] = map[n.src[c]];
        if (k->guards)
            k->guards[count] = k->guards[i] == MESA_KERNEL_NONE ?
                MESA_KERNEL_NONE : map[k->guards[i]];
        k->nodes[count++] = n;
        if (n.op == MESA_K_QDX || n.op == MESA_K_QDY) k->quad = GL_TRUE;
        if (!n.uniform && n.op <= MESA_K_PARAM)
            k->inputs |= 1u << n.index;
        if (n.uniform) ++k->uniform_count;
    }
    for (i = 0; i < MESA_KERNEL_OUTPUTS; ++i) {
        GLboolean written = GL_FALSE;
        for (c = 0; c < 4; ++c)
            if (k->output[i][c] != MESA_KERNEL_NONE) {
                k->output[i][c] = map[k->output[i][c]];
                written = GL_TRUE;
            }
        if (written) k->output_attributes[k->output_count++] = i;
    }
    k->count = count;
    free(map);
    if (!count) return GL_FALSE;
    k->schedule = (GLuint *) malloc(count * sizeof(GLuint));
    if (!k->schedule) return GL_FALSE;
    count = 0;
    for (i = 0; i < k->count; ++i)
        if (k->nodes[i].uniform) k->schedule[count++] = i;
    for (i = 0; i < k->count; ++i)
        if (!k->nodes[i].uniform && k->nodes[i].op <= MESA_K_PARAM) {
            k->schedule[count++] = i;
            ++k->input_count;
        }
    for (i = 0; i < k->count; ++i)
        if (!k->nodes[i].uniform && k->nodes[i].op > MESA_K_PARAM)
            k->schedule[count++] = i;
    if (k->guards) {
        GLuint end = k->count;
        k->guard_end = (GLuint *) malloc(k->count * sizeof(*k->guard_end));
        if (!k->guard_end) return GL_FALSE;
        for (i = k->count; i-- > 0;) {
            if (i + 1 < k->count &&
                k->guards[k->schedule[i]] != k->guards[k->schedule[i + 1]])
                end = i + 1;
            k->guard_end[i] = end;
        }
    }
    return kernel_group_inputs(k) && kernel_texture_stages(k);
}

/* Bound expansion independently of graph size. A proof pass ignores
 * possible breaks and follows the remaining paths until it proves that
 * all continuing invocations exit. Unknown or excessive bounds retain
 * the VM. Nested loops share the same overall compilation-step budget. */
#define KERNEL_MAX_LOOP_UNROLL 256

static GLuint
kernel_lower(struct kernel_builder *b, GLuint first, GLuint probe_end,
              GLuint *steps, GLuint *last_pc);

static GLuint
kernel_loop_bound(const struct kernel_builder *source, GLuint begin, GLuint end,
                   GLuint *steps)
{
    struct kernel_builder *b;
    struct mesa_kernel *k;
    GLuint bound = 0, pc;
    if (source->probe_depth == MAX_PROGRAM_CALL_DEPTH) return 0;
    b = (struct kernel_builder *) malloc(sizeof(*b));
    k = (struct mesa_kernel *) malloc(sizeof(*k));
    if (!b || !k) { free(b); free(k); return 0; }
    *b = *source;
    ++b->probe_depth;
    *k = *source->kernel;
    /* These are unfinalized builders: only nodes and hash storage are
     * owned so far. The proof cannot mutate the real shader's SSA state. */
    k->nodes = (struct mesa_kernel_node *) malloc(b->capacity * sizeof(*k->nodes));
    b->hash = (GLuint *) malloc(b->hash_size * sizeof(*b->hash));
    b->kernel = k;
    if (k->nodes && b->hash) {
        GLuint reg, c;
        memcpy(k->nodes, source->kernel->nodes, k->count * sizeof(*k->nodes));
        memcpy(b->hash, source->hash, b->hash_size * sizeof(*b->hash));
        /* Prove the bound for invocations entering this loop. In a nested
         * loop, an initialized counter can otherwise retain the previous
         * iteration's value in already retired lanes. The proof excludes
         * cross-lane derivatives, so those lanes cannot affect its bound. */
        b->loop_values = GL_TRUE;
        for (reg = 0; reg < MAX_PROGRAM_TEMPS; ++reg)
            for (c = 0; c < 4; ++c)
                b->temporary[reg][c] = kernel_value_active(b, b->temporary[reg][c]);
        for (reg = 0; reg < MESA_KERNEL_OUTPUTS; ++reg)
            for (c = 0; c < 4; ++c)
                k->output[reg][c] = kernel_value_active(b, k->output[reg][c]);
        for (c = 0; c < 4; ++c)
            b->condition[c] = kernel_value_active(b, b->condition[c]);
        b->address = kernel_value_active(b, b->address);
        bound = kernel_lower(b, begin + 1, end, steps, &pc);
    }
    free(k->nodes);
    free(b->hash);
    free(k);
    free(b);
    return bound;
}

static GLuint
kernel_lower(struct kernel_builder *b, GLuint first, GLuint probe_end,
              GLuint *steps, GLuint *last_pc)
{
    const struct gl_program *program = b->source;
    struct mesa_kernel *k = b->kernel;
    const GLboolean probe = probe_end != MESA_KERNEL_NONE;
    GLuint zero = kernel_literal(b, 0.0f), active = kernel_literal(b, 1.0f);
    GLuint live = active, pc, depth = 0, call_depth = 0, loop_depth = 0;
    struct {
        GLuint parent, predicate, if_pc, else_pc;
    } stack[MAX_PROGRAM_CALL_DEPTH];
    struct {
        GLuint return_pc, target, active, live, if_depth, loop_depth;
    } calls[MAX_PROGRAM_CALL_DEPTH];
    struct {
        GLuint begin, end, bound, iteration, parent, live, if_depth, call_depth;
    } loops[MAX_PROGRAM_CALL_DEPTH];
    GLboolean ended = GL_FALSE;
    b->one = active;
    if (probe) {
        memset(loops, 0, sizeof(loops));
        loops[0].begin = first - 1;
        loops[0].end = probe_end;
        loops[0].bound = KERNEL_MAX_LOOP_UNROLL;
        loops[0].parent = loops[0].live = active;
        loop_depth = 1;
    }
    for (pc = first; pc < program->NumInstructions && !b->failed; ++pc) {
        const struct prog_instruction *inst = program->Instructions + pc;
        GLuint value[4], c, *destination;
        /* Bound inlining separately from SSA size: repeated no-op calls
         * must not turn shader compilation into unbounded work. */
        if (++*steps > 65536) break;
        b->active = active;
        b->loop_values = loop_depth != 0;
        if (inst->Opcode == OPCODE_END) {
            ended = depth == 0 && call_depth == 0 && loop_depth == 0 && !probe;
            break;
        }
        if (inst->Opcode == OPCODE_NOP) continue;
        if (inst->Opcode == OPCODE_ARL) {
            GLuint value;
            const struct mesa_kernel_node *old;
            if (inst->DstReg.File != PROGRAM_ADDRESS || inst->DstReg.Index != 0 ||
                inst->DstReg.CondMask != COND_TR || inst->CondUpdate ||
                inst->SaturateMode != SATURATE_OFF) break;
            value = kernel_op(b, MESA_K_FLOOR, kernel_source(b, inst->SrcReg, 0), 0, 0);
            if (b->failed) break;
            old = k->nodes + b->address;
            if (old->op != MESA_K_SELECT || old->src[1] != value ||
                !kernel_mask_implies(k, active, old->src[0], 64))
                b->address = kernel_op(b, MESA_K_SELECT, active, value, b->address);
            continue;
        }
        if (inst->Opcode == OPCODE_BGNLOOP) {
            GLuint bound;
            GLint end = inst->BranchTarget;
            if (loop_depth == MAX_PROGRAM_CALL_DEPTH || end <= (GLint) pc ||
                (GLuint) end >= program->NumInstructions ||
                program->Instructions[end].Opcode != OPCODE_ENDLOOP ||
                program->Instructions[end].BranchTarget != (GLint) pc)
                break;
            bound = kernel_loop_bound(b, pc, (GLuint) end, steps);
            if (!bound) break;
            loops[loop_depth].begin = pc;
            loops[loop_depth].end = end;
            loops[loop_depth].bound = bound;
            loops[loop_depth].iteration = 0;
            loops[loop_depth].parent = active;
            loops[loop_depth].live = active;
            loops[loop_depth].if_depth = depth;
            loops[loop_depth].call_depth = call_depth;
            ++loop_depth;
            continue;
        }
        if (inst->Opcode == OPCODE_BRK) {
            GLuint condition = zero;
            if (!loop_depth || call_depth != loops[loop_depth - 1].call_depth ||
                inst->BranchTarget != (GLint) loops[loop_depth - 1].end + 1)
                break;
            for (c = 0; c < 4; ++c) {
                GLuint test = kernel_condition(b, inst->DstReg.CondMask,
                    GET_SWZ(inst->DstReg.CondSwizzle, c));
                condition = kernel_op(b, MESA_K_MAX, condition, test, 0);
            }
            if (b->failed) break;
            if (probe && loop_depth == 1) {
                /* Ignore possible exits while proving a finite bound for
                 * the invocations that keep iterating. Accept an exit only
                 * when every such invocation certainly takes it. */
                if (k->nodes[active].op == MESA_K_CONST &&
                    k->nodes[active].literal != 0.0f &&
                    k->nodes[condition].op == MESA_K_CONST &&
                    k->nodes[condition].literal != 0.0f)
                    return loops[0].iteration + 1;
                continue;
            }
            condition = kernel_op(b, MESA_K_SELECT, active, condition, zero);
            loops[loop_depth - 1].live = kernel_op(b, MESA_K_SELECT,
                condition, zero, loops[loop_depth - 1].live);
            active = kernel_op(b, MESA_K_SELECT,
                loops[loop_depth - 1].live, active, zero);
            continue;
        }
        if (inst->Opcode == OPCODE_ENDLOOP) {
            if (!loop_depth || loops[loop_depth - 1].end != pc ||
                depth != loops[loop_depth - 1].if_depth ||
                call_depth != loops[loop_depth - 1].call_depth ||
                inst->BranchTarget != (GLint) loops[loop_depth - 1].begin)
                break;
            if (++loops[loop_depth - 1].iteration < loops[loop_depth - 1].bound) {
                active = kernel_op(b, MESA_K_SELECT, live,
                    loops[loop_depth - 1].live, zero);
                pc = loops[loop_depth - 1].begin;
            } else {
                if (probe && loop_depth == 1) break;
                active = kernel_op(b, MESA_K_SELECT, live,
                    loops[--loop_depth].parent, zero);
                if (loop_depth) active = kernel_op(b, MESA_K_SELECT,
                    loops[loop_depth - 1].live, active, zero);
            }
            continue;
        }
        if (inst->Opcode == OPCODE_CAL) {
            GLint target = inst->BranchTarget;
            GLboolean recursive = GL_FALSE;
            if (call_depth == MAX_PROGRAM_CALL_DEPTH || target < 0 ||
                (GLuint) target >= program->NumInstructions ||
                inst->DstReg.CondMask != COND_TR ||
                program->Instructions[target].Opcode != OPCODE_BGNSUB)
                break;
            for (c = 0; c < call_depth; ++c)
                if (calls[c].target == (GLuint) target) recursive = GL_TRUE;
            if (recursive) break;
            calls[call_depth].return_pc = pc;
            calls[call_depth].target = target;
            calls[call_depth].active = active;
            calls[call_depth].live = live;
            calls[call_depth].if_depth = depth;
            calls[call_depth].loop_depth = loop_depth;
            ++call_depth;
            live = active;
            pc = target; /* Skip BGNSUB; the for loop advances to its body. */
            continue;
        }
        if (inst->Opcode == OPCODE_RET) {
            if (!call_depth || inst->DstReg.CondMask != COND_TR) break;
            /* Retired lanes must stay inactive when ENDIF restores its
             * parent's mask. Other lanes continue to the next return. */
            live = kernel_op(b, MESA_K_SELECT, active, zero, live);
            active = zero;
            continue;
        }
        if (inst->Opcode == OPCODE_ENDSUB) {
            if (!call_depth || depth != calls[call_depth - 1].if_depth ||
                loop_depth != calls[call_depth - 1].loop_depth)
                break;
            --call_depth;
            active = calls[call_depth].active;
            live = calls[call_depth].live;
            pc = calls[call_depth].return_pc;
            continue;
        }
        if (inst->Opcode == OPCODE_IF) {
            GLuint condition = zero;
            if (depth == MAX_PROGRAM_CALL_DEPTH ||
                inst->SrcReg[0].File != PROGRAM_UNDEFINED) break;
            for (c = 0; c < 4; ++c) {
                GLuint test = kernel_condition(b, inst->DstReg.CondMask,
                    GET_SWZ(inst->DstReg.CondSwizzle, c));
                condition = kernel_op(b, MESA_K_MAX, condition, test, 0);
            }
            stack[depth].parent = active;
            stack[depth].predicate = condition;
            stack[depth].if_pc = pc;
            stack[depth].else_pc = MESA_KERNEL_NONE;
            ++depth;
            active = kernel_op(b, MESA_K_SELECT, active, condition, zero);
            continue;
        }
        if (inst->Opcode == OPCODE_ELSE) {
            GLuint inverse;
            if (!depth || stack[depth - 1].else_pc != MESA_KERNEL_NONE ||
                program->Instructions[stack[depth - 1].if_pc].BranchTarget
                != (GLint) pc + 1) break;
            stack[depth - 1].else_pc = pc;
            inverse = kernel_op(b, MESA_K_EQ,
                stack[depth - 1].predicate, zero, 0);
            active = kernel_op(b, MESA_K_SELECT,
                stack[depth - 1].parent, inverse, zero);
            active = kernel_op(b, MESA_K_SELECT, live, active, zero);
            if (loop_depth) active = kernel_op(b, MESA_K_SELECT,
                loops[loop_depth - 1].live, active, zero);
            continue;
        }
        if (inst->Opcode == OPCODE_ENDIF) {
            GLuint branch;
            if (!depth) break;
            branch = stack[depth - 1].else_pc;
            if (branch == MESA_KERNEL_NONE) {
                branch = stack[depth - 1].if_pc;
                if (program->Instructions[branch].BranchTarget !=
                    (GLint) pc) break;
            } else if (program->Instructions[branch].BranchTarget !=
                       (GLint) pc + 1) break;
            active = stack[--depth].parent;
            active = kernel_op(b, MESA_K_SELECT, live, active, zero);
            if (loop_depth) active = kernel_op(b, MESA_K_SELECT,
                loops[loop_depth - 1].live, active, zero);
            continue;
        }
        if (!kernel_opcode_supported(inst->Opcode) ||
            inst->DstReg.CondMask != COND_TR ||
            inst->SaturateMode != SATURATE_OFF) break;
        if (inst->DstReg.File == PROGRAM_TEMPORARY &&
            inst->DstReg.Index < MAX_PROGRAM_TEMPS)
            destination = b->temporary[inst->DstReg.Index];
        else if (inst->DstReg.File == PROGRAM_OUTPUT &&
                 inst->DstReg.Index < MESA_KERNEL_OUTPUTS)
            destination = k->output[inst->DstReg.Index];
        else break;
        /* Fetch before publishing: a swizzled write may alias its source. */
        if (inst->Opcode == OPCODE_TEX || inst->Opcode == OPCODE_TXP ||
            inst->Opcode == OPCODE_TXB)
            kernel_texture(b, inst, pc, active, value);
        else
            for (c = 0; c < 4; ++c)
                if (inst->DstReg.WriteMask & (1u << c))
                    value[c] = kernel_component(b, inst, c);
        if (b->failed) break;
        for (c = 0; c < 4; ++c)
            if (inst->DstReg.WriteMask & (1u << c)) {
                /* An unwritten component is undefined in the source
                 * program. Give inactive lanes a benign initial value. */
                GLuint old = destination[c] == MESA_KERNEL_NONE ?
                    zero : destination[c];
                destination[c] = kernel_op(b, MESA_K_SELECT, active,
                                            value[c], old);
                if (inst->CondUpdate)
                    b->condition[c] = kernel_op(b, MESA_K_SELECT, active,
                                                value[c], b->condition[c]);
            }
    }
    *last_pc = pc;
    return !b->failed && ended;
}

/* Retain input dependencies after dead-output removal. Union both sides of
 * selections: a later batch may change any uniform branch condition. Only
 * complete vectors qualify, since unwritten output components retain their
 * existing adapter behavior. Allocation failure merely disables the proof. */
static void
kernel_vertex_output_dependencies(struct mesa_kernel *k)
{
    GLbitfield *inputs;
    GLuint i, c;
    if (k->derivatives || k->quad || k->texture_count) return;
    inputs = (GLbitfield *) calloc(k->count, sizeof(*inputs));
    if (!inputs) return;
    for (i = 0; i < k->count; ++i) {
        const struct mesa_kernel_node *n = k->nodes + i;
        if (n->op == MESA_K_INPUT)
            inputs[i] = 1u << n->index;
        for (c = 0; c < kernel_arity(n->op); ++c)
            inputs[i] |= inputs[n->src[c]];
    }
    for (i = 0; i < k->output_count; ++i) {
        const GLuint attr = k->output_attributes[i];
        GLbitfield dependencies = 0;
        for (c = 0; c < 4; ++c) {
            const GLuint value = k->output[attr][c];
            if (value == MESA_KERNEL_NONE) break;
            dependencies |= inputs[value];
        }
        if (c == 4) {
            k->vertex_output_candidates |= 1u << attr;
            k->vertex_output_inputs[attr] = dependencies;
        }
    }
    free(inputs);
}

struct mesa_kernel *
_mesa_kernel_create(const struct gl_program *program)
{
    struct kernel_builder *b;
    struct mesa_kernel *k;
    GLuint pc;
    GLuint zero, steps = 0;
    GLboolean ended = GL_FALSE;
    if (!program || !program->Instructions ||
        (program->Target != GL_VERTEX_PROGRAM_ARB &&
         program->Target != GL_FRAGMENT_PROGRAM_ARB)) return NULL;
    b = (struct kernel_builder *) calloc(1, sizeof(*b));
    k = (struct mesa_kernel *) calloc(1, sizeof(*k));
    if (!b || !k) { free(b); free(k); return NULL; }
    b->kernel = k;
    {
        const char *disable = getenv("OSMESA_DISABLE_KERNEL_SIMD");
        k->simd = KERNEL_SSE2 &&
            !(disable && disable[0] && disable[0] != '0');
    }
    b->source = program;
    k->target = program->Target;
    if (!kernel_grow_hash(b)) { free(b); free(k); return NULL; }
    memset(b->temporary, 0xff, sizeof(b->temporary));
    memset(k->output, 0xff, sizeof(k->output));
    zero = kernel_literal(b, 0.0f);
    b->address = zero;
    for (pc = 0; pc < 4; ++pc) b->condition[pc] = zero;
    ended = kernel_lower(b, 0, MESA_KERNEL_NONE, &steps, &pc);
    /* Drop final unused exports only after all instructions have read
     * their sources. A value written to an unused varying can still feed
     * position or another live output through an earlier output read. */
    if (program->Target == GL_VERTEX_PROGRAM_ARB) {
        GLuint i, c;
        for (i = VERT_RESULT_VAR0; i < VERT_RESULT_MAX; ++i)
            if (program->UnusedVaryingOutputs & (1u << i))
                for (c = 0; c < 4; ++c)
                    k->output[i][c] = MESA_KERNEL_NONE;
    }
    if (b->failed || !ended || !k->count ||
        !kernel_uniform_guards(b, zero, kernel_literal(b, 1.0f)) ||
        !kernel_compact(k)) {
        _mesa_kernel_destroy(k);
        k = NULL;
    }
    if (k) {
        k->color_input = -1;
        if (program->Target == GL_VERTEX_PROGRAM_ARB)
            kernel_vertex_output_dependencies(k);
        if (program->Target == GL_FRAGMENT_PROGRAM_ARB &&
            program->OutputsWritten == (1u << FRAG_RESULT_COLR)) {
            GLboolean uniform = GL_TRUE, copy = GL_TRUE;
            GLint input = -1;
            GLuint c;
            for (c = 0; c < 4; ++c) {
                GLuint value = k->output[FRAG_RESULT_COLR][c];
                const struct mesa_kernel_node *n;
                if (value == MESA_KERNEL_NONE) {
                    uniform = copy = GL_FALSE;
                    break;
                }
                n = k->nodes + value;
                uniform &= n->uniform;
                if (!c) input = n->index;
                /* FOGC.y is populated with gl_FrontFacing by the normal
                 * invocation adapter, so it cannot use this shortcut. */
                copy &= n->op == MESA_K_INPUT && n->component == c &&
                    n->index == (GLuint) input && input != FRAG_ATTRIB_FOGC;
            }
            k->uniform_color = uniform;
            if (copy) k->color_input = input;
            if (k->texture_count == 1 && k->stage_count == 1 &&
                k->output_count == 1 && !k->quad && !k->derivatives) {
                const struct mesa_kernel_texture *t = k->textures;
                const struct mesa_kernel_node *predicate = k->nodes + t->source[4];
                GLboolean sample = predicate->op == MESA_K_CONST &&
                    predicate->literal == 1.0f;
                /* Prove the shortcut from component dependencies, not
                 * shader text. Uniform coordinate expressions have already
                 * run in the draw prelude; varying ones must be input leaves. */
                for (c = 0; c < 4; ++c) {
                    const struct mesa_kernel_node *coord = k->nodes + t->source[c];
                    sample &= t->result[c] != MESA_KERNEL_NONE &&
                        k->output[FRAG_RESULT_COLR][c] == t->result[c] &&
                        (coord->uniform || coord->op == MESA_K_INPUT);
                }
                k->texture_color = sample;
            }
        }
        _mesa_kernel_native_create(k);
    }
    {
        const char *stats = getenv("OSMESA_KERNEL_STATS");
        if (stats && stats[0] && stats[0] != '0')
            fprintf(stderr, "OSMesa kernel: stage=%s instructions=%u "
                    "values=%u uniform=%u inputs=%u accepted=%u pc=%u "
                    "textures=%u native_bytes=%lu\n",
                program->Target == GL_VERTEX_PROGRAM_ARB ? "vertex" :
                "fragment", program->NumInstructions, k ? k->count : 0,
                k ? k->uniform_count : 0, k ? k->input_count : 0,
                k != NULL, pc, k ? k->texture_count : 0,
                (unsigned long) (k ? k->native_size : 0));
    }
    free(b->hash);
    free(b);
    return k;
}

void
_mesa_kernel_destroy(struct mesa_kernel *kernel)
{
    if (!kernel) return;
    _mesa_kernel_native_destroy(kernel);
    free(kernel->nodes);
    free(kernel->schedule);
    free(kernel->guards);
    free(kernel->guard_end);
    free(kernel->input_groups);
    free(kernel->textures);
    free(kernel->stages);
    free(kernel);
}

void
_mesa_kernel_prepare(const struct mesa_kernel *k,
                     const struct gl_program *program,
                     const GLfloat (*env)[4], GLfloat (*values)[4])
{
    GLuint step, lane;
    for (step = 0; step < k->uniform_count; ++step) {
        GLuint i = k->schedule[step];
        const struct mesa_kernel_node *n = k->nodes + i;
        GLfloat value;
        if (n->op == MESA_K_CONST) value = n->literal;
        else if (n->op == MESA_K_PARAM || n->op == MESA_K_PARAM_INDEX) {
            const GLfloat (*params)[4];
            if (n->file == PROGRAM_ENV_PARAM) params = env;
            else if (n->file == PROGRAM_LOCAL_PARAM)
                params = program->LocalParams;
            else params = (const GLfloat (*)[4])
                program->Parameters->ParameterValues;
            if (n->op == MESA_K_PARAM_INDEX) {
                const GLuint count = n->file == PROGRAM_ENV_PARAM ?
                    MAX_PROGRAM_ENV_PARAMS : program->Parameters->NumParameters;
                /* Do the addition in double to avoid signed integer
                 * overflow. Invalid relative addresses read the VM's zero
                 * vector, including negative bases and upper-edge indices. */
                const double index = (double) (GLint) n->index + values[n->src[0]][0];
                value = index >= 0 && index < count ?
                    params[(GLuint) index][n->component] : 0.0f;
            } else value = params[n->index][n->component];
        } else {
            GLuint arity = kernel_arity(n->op);
            value = kernel_scalar(n->op, values[n->src[0]][0],
                arity > 1 ? values[n->src[1]][0] : 0.0f,
                arity > 2 ? values[n->src[2]][0] : 0.0f);
        }
        for (lane = 0; lane < MESA_KERNEL_WIDTH; ++lane)
            values[i][lane] = value;
    }
}

static void
kernel_run_range(const struct mesa_kernel *k, GLfloat (*values)[4],
                 GLuint first, GLuint end)
{
    GLuint step, lane;
    for (step = first; step < end; ++step) {
        GLuint i = k->schedule[step];
        const struct mesa_kernel_node *n = k->nodes + i;
        GLuint arity = kernel_arity(n->op);
        if (n->op == MESA_K_QDX || n->op == MESA_K_QDY) {
            const GLfloat *src = values[n->src[0]];
            for (lane = 0; lane < MESA_KERNEL_WIDTH; ++lane) {
                GLuint low = n->op == MESA_K_QDX ? lane & 2u : lane & 1u;
                GLuint high = low + (n->op == MESA_K_QDX ? 1 : 2);
                values[i][lane] = src[high] - src[low];
            }
            continue;
        }
        for (lane = 0; lane < MESA_KERNEL_WIDTH; ++lane)
            values[i][lane] = kernel_scalar(n->op,
                values[n->src[0]][lane],
                arity > 1 ? values[n->src[1]][lane] : 0.0f,
                arity > 2 ? values[n->src[2]][lane] : 0.0f);
    }
}

void
_mesa_kernel_run(const struct mesa_kernel *k, GLfloat (*values)[4])
{
    ASSERT(!k->texture_count);
    kernel_run_range(k, values, k->uniform_count + k->input_count, k->count);
}

/* Dispatch once per component packet, rather than once per lane. Keep
 * the scalar evaluator above as an independent reference and preserve
 * its expressions, including double-precision sqrt followed by a float
 * reciprocal. A temporary packet lets ordinary C compilers combine the
 * lane operations without needing to prove that SSA sources and the
 * destination occupy different parts of the scratch array. */
static void
kernel_run_packet_range(const struct mesa_kernel *k, GLfloat (*values)[4],
                        GLuint first, GLuint end)
{
    GLuint step, lane;
    for (step = first; step < end; ++step) {
        GLuint i = k->schedule[step];
        const struct mesa_kernel_node *n = k->nodes + i;
        const GLfloat *a = values[n->src[0]];
        GLfloat result[MESA_KERNEL_WIDTH];

#define PACKET_UNARY(op, expr) \
        case op: \
            for (lane = 0; lane < MESA_KERNEL_WIDTH; ++lane) \
                result[lane] = (expr); \
            break
#define PACKET_BINARY(op, expr) \
        case op: { \
            const GLfloat *b = values[n->src[1]]; \
            for (lane = 0; lane < MESA_KERNEL_WIDTH; ++lane) \
                result[lane] = (expr); \
            break; \
        }
        switch (n->op) {
        PACKET_UNARY(MESA_K_QDX, a[(lane & 2u) + 1] - a[lane & 2u]);
        PACKET_UNARY(MESA_K_QDY, a[(lane & 1u) + 2] - a[lane & 1u]);
        PACKET_UNARY(MESA_K_NEG, -a[lane]);
        PACKET_UNARY(MESA_K_ABS, (GLfloat) fabs(a[lane]));
        PACKET_UNARY(MESA_K_FLOOR, (GLfloat) floor(a[lane]));
        PACKET_UNARY(MESA_K_INT, kernel_int(a[lane]));
        PACKET_UNARY(MESA_K_RCP, 1.0f / a[lane]);
        PACKET_UNARY(MESA_K_RSQ, 1.0f / (GLfloat) sqrt(fabs(a[lane])));
        PACKET_BINARY(MESA_K_ADD, a[lane] + b[lane]);
        PACKET_BINARY(MESA_K_SUB, a[lane] - b[lane]);
        PACKET_BINARY(MESA_K_MUL, a[lane] * b[lane]);
        PACKET_BINARY(MESA_K_MIN, a[lane] < b[lane] ? a[lane] : b[lane]);
        PACKET_BINARY(MESA_K_MAX, a[lane] > b[lane] ? a[lane] : b[lane]);
        PACKET_BINARY(MESA_K_POW, (GLfloat) pow((double) a[lane], (double) b[lane]));
        PACKET_BINARY(MESA_K_EQ, a[lane] == b[lane] ? 1.0f : 0.0f);
        PACKET_BINARY(MESA_K_NE, a[lane] != b[lane] ? 1.0f : 0.0f);
        PACKET_BINARY(MESA_K_LT, a[lane] < b[lane] ? 1.0f : 0.0f);
        PACKET_BINARY(MESA_K_LE, a[lane] <= b[lane] ? 1.0f : 0.0f);
        PACKET_BINARY(MESA_K_GT, a[lane] > b[lane] ? 1.0f : 0.0f);
        PACKET_BINARY(MESA_K_GE, a[lane] >= b[lane] ? 1.0f : 0.0f);
        case MESA_K_SELECT: {
            const GLfloat *b = values[n->src[1]], *c = values[n->src[2]];
            /* The inactive arm may have been skipped entirely. */
            if (k->nodes[n->src[0]].uniform) {
                memcpy(result, a[0] != 0.0f ? b : c, sizeof(result));
                break;
            }
            for (lane = 0; lane < MESA_KERNEL_WIDTH; ++lane)
                result[lane] = a[lane] != 0.0f ? b[lane] : c[lane];
            break;
        }
        default: continue;
        }
#undef PACKET_UNARY
#undef PACKET_BINARY
        memcpy(values[i], result, sizeof(result));
    }
}

/* Keep the hot SIMD dispatch loop's cache-line placement stable when
 * unrelated functions grow. Moving otherwise identical instructions can
 * put its loop branches across fetch boundaries and slow every packet. */
static void
#if KERNEL_SSE2 && defined(__GNUC__)
__attribute__((aligned(64)))
#endif
kernel_execute_arithmetic_range(const struct mesa_kernel *k, GLfloat (*values)[4],
                                GLuint first, GLuint end)
{
#if KERNEL_SSE2
    GLuint step;
    const __m128 zero = _mm_setzero_ps();
    const __m128 one = _mm_set1_ps(1.0f);
    const __m128 sign = _mm_set1_ps(-0.0f);
    if (!k->simd) { kernel_run_packet_range(k, values, first, end); return; }
    for (step = first; step < end; ++step) {
        GLuint i = k->schedule[step];
        const struct mesa_kernel_node *n = k->nodes + i;
        __m128 a, c, result;
        a = _mm_loadu_ps(values[n->src[0]]);
#define SIMD_BINARY(op, expr) \
        case op: { \
            const __m128 b = _mm_loadu_ps(values[n->src[1]]); \
            result = (expr); \
            break; \
        }
        switch (n->op) {
        case MESA_K_QDX:
            result = _mm_sub_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(3,3,1,1)),
                                _mm_shuffle_ps(a, a, _MM_SHUFFLE(2,2,0,0)));
            break;
        case MESA_K_QDY:
            result = _mm_sub_ps(_mm_shuffle_ps(a, a, _MM_SHUFFLE(3,2,3,2)),
                                _mm_shuffle_ps(a, a, _MM_SHUFFLE(1,0,1,0)));
            break;
        case MESA_K_NEG: result = _mm_xor_ps(a, sign); break;
        case MESA_K_ABS: result = _mm_andnot_ps(sign, a); break;
        case MESA_K_FLOOR: {
            /* Floats with magnitude >= 2^23 are already integral.
             * Mask them (and non-finite values) before integer conversion
             * so the conversion only sees representable small values. */
            __m128 small = _mm_cmplt_ps(_mm_andnot_ps(sign, a),
                                        _mm_set1_ps(8388608.0f));
            __m128 trunc = _mm_cvtepi32_ps(
                _mm_cvttps_epi32(_mm_and_ps(small, a)));
            __m128 rounded = _mm_sub_ps(trunc,
                _mm_and_ps(_mm_cmplt_ps(a, trunc), one));
            /* Conversion loses the sign of zero; preserve it explicitly. */
            rounded = _mm_or_ps(rounded, _mm_and_ps(sign, a));
            result = _mm_or_ps(_mm_and_ps(small, rounded),
                               _mm_andnot_ps(small, a));
            break;
        }
        case MESA_K_RCP: result = _mm_div_ps(one, a); break;
        case MESA_K_INT:
            result = _mm_cvtepi32_ps(_mm_cvttps_epi32(a));
            break;
        case MESA_K_POW: {
            GLfloat power[4];
            GLuint lane;
            for (lane = 0; lane < 4; ++lane)
                power[lane] = (GLfloat) pow((double) values[n->src[0]][lane],
                                            (double) values[n->src[1]][lane]);
            result = _mm_loadu_ps(power);
            break;
        }
        case MESA_K_RSQ:
            result = _mm_div_ps(one, _mm_sqrt_ps(_mm_andnot_ps(sign, a)));
            break;
        SIMD_BINARY(MESA_K_ADD, _mm_add_ps(a, b));
        SIMD_BINARY(MESA_K_SUB, _mm_sub_ps(a, b));
        SIMD_BINARY(MESA_K_MUL, _mm_mul_ps(a, b));
        /* SSE min/max choose the second operand for equal or unordered
         * values, matching the scalar conditional expressions. */
        SIMD_BINARY(MESA_K_MIN, _mm_min_ps(a, b));
        SIMD_BINARY(MESA_K_MAX, _mm_max_ps(a, b));
        SIMD_BINARY(MESA_K_EQ, _mm_and_ps(_mm_cmpeq_ps(a, b), one));
        SIMD_BINARY(MESA_K_NE, _mm_and_ps(_mm_cmpneq_ps(a, b), one));
        SIMD_BINARY(MESA_K_LT, _mm_and_ps(_mm_cmplt_ps(a, b), one));
        SIMD_BINARY(MESA_K_LE, _mm_and_ps(_mm_cmple_ps(a, b), one));
        SIMD_BINARY(MESA_K_GT, _mm_and_ps(_mm_cmpgt_ps(a, b), one));
        SIMD_BINARY(MESA_K_GE, _mm_and_ps(_mm_cmpge_ps(a, b), one));
        case MESA_K_SELECT: {
            __m128 b;
            if (k->nodes[n->src[0]].uniform) {
                GLuint source = n->src[values[n->src[0]][0] != 0.0f ? 1 : 2];
                result = _mm_loadu_ps(values[source]);
                break;
            }
            b = _mm_loadu_ps(values[n->src[1]]);
            a = _mm_cmpneq_ps(a, zero);
            c = _mm_loadu_ps(values[n->src[2]]);
            result = _mm_or_ps(_mm_and_ps(a, b), _mm_andnot_ps(a, c));
            break;
        }
        default: continue;
        }
#undef SIMD_BINARY
        _mm_storeu_ps(values[i], result);
    }
#else
    kernel_run_packet_range(k, values, first, end);
#endif
}

static void
kernel_execute_range(const struct mesa_kernel *k, GLfloat (*values)[4],
                     GLuint first, GLuint end)
{
    if (!k->guards) {
        kernel_execute_arithmetic_range(k, values, first, end);
        return;
    }
    while (first < end) {
        GLuint guard = k->guards[k->schedule[first]];
        GLuint next = k->guard_end[first] < end ? k->guard_end[first] : end;
        if (guard == MESA_KERNEL_NONE || values[guard][0] != 0.0f)
            kernel_execute_arithmetic_range(k, values, first, next);
        first = next;
    }
}

void
_mesa_kernel_execute(const struct mesa_kernel *k, GLfloat (*values)[4])
{
    ASSERT(!k->texture_count);
    if (k->count == k->uniform_count + k->input_count) return;
    if (k->native) { k->native(values); return; }
    kernel_execute_range(k, values, k->uniform_count + k->input_count, k->count);
}

static INLINE GLuint
kernel_texture_inputs(const struct mesa_kernel *k,
    const struct mesa_kernel_texture *t, GLfloat (*values)[4],
    GLuint mask, GLfloat coords[4][4])
{
    GLuint active = 0, lane, c;
#if KERNEL_SSE2
    if (k->simd) {
        __m128 x = _mm_loadu_ps(values[t->source[0]]);
        __m128 y = _mm_loadu_ps(values[t->source[1]]);
        __m128 z = _mm_loadu_ps(values[t->source[2]]);
        __m128 w = _mm_loadu_ps(values[t->source[3]]);
        __m128i predicate = _mm_castps_si128(_mm_loadu_ps(values[t->source[4]]));
        /* Shader scratch groups lanes by component; the sampler
         * groups components by pixel. Transpose without arithmetic
         * so aliases, signed zeros and NaN payloads stay intact. */
        _MM_TRANSPOSE4_PS(x, y, z, w);
        _mm_storeu_ps(coords[0], x);
        _mm_storeu_ps(coords[1], y);
        _mm_storeu_ps(coords[2], z);
        _mm_storeu_ps(coords[3], w);
        /* +/- zero are false; all other IEEE encodings are true.
         * Integer tests do not evaluate masked-off NaN predicates. */
        predicate = _mm_cmpeq_epi32(_mm_and_si128(predicate,
            _mm_set1_epi32(0x7fffffff)), _mm_setzero_si128());
        active = mask & (15u ^ (GLuint) _mm_movemask_ps(_mm_castsi128_ps(predicate)));
    } else
#endif
    {
        for (lane = 0; lane < 4; ++lane) {
            if ((mask & (1u << lane)) && values[t->source[4]][lane] != 0.0f)
                active |= 1u << lane;
            for (c = 0; c < 4; ++c)
                coords[lane][c] = values[t->source[c]][lane];
        }
    }
    return active;
}

static INLINE void
kernel_texture_outputs(const struct mesa_kernel *k,
    const struct mesa_kernel_texture *t, GLfloat (*values)[4],
    const GLfloat colors[4][4])
{
    GLuint lane, c;
#if KERNEL_SSE2
    if (k->simd) {
        __m128 r = _mm_loadu_ps(colors[0]);
        __m128 g = _mm_loadu_ps(colors[1]);
        __m128 b = _mm_loadu_ps(colors[2]);
        __m128 a = _mm_loadu_ps(colors[3]);
        _MM_TRANSPOSE4_PS(r, g, b, a);
        /* Preserve zero-filled inactive lanes and store only live
         * channels; a dead channel has no scratch allocation. */
        if (t->result[0] != MESA_KERNEL_NONE) _mm_storeu_ps(values[t->result[0]], r);
        if (t->result[1] != MESA_KERNEL_NONE) _mm_storeu_ps(values[t->result[1]], g);
        if (t->result[2] != MESA_KERNEL_NONE) _mm_storeu_ps(values[t->result[2]], b);
        if (t->result[3] != MESA_KERNEL_NONE) _mm_storeu_ps(values[t->result[3]], a);
    } else
#endif
    {
        for (c = 0; c < 4; ++c)
            if (t->result[c] != MESA_KERNEL_NONE)
                for (lane = 0; lane < 4; ++lane)
                    values[t->result[c]][lane] = colors[lane][c];
    }
}

void
_mesa_kernel_execute_textured(const struct mesa_kernel *k, GLfloat (*values)[4],
    GLuint mask, mesa_kernel_sample_func sample, void *data)
{
    GLuint step;
    ASSERT(k->texture_count && sample);
    for (step = 0; step < k->stage_count; ++step) {
        const struct mesa_kernel_stage *stage = k->stages + step;
        if (stage->texture == MESA_KERNEL_NONE) {
            if (stage->native) stage->native(values);
            else kernel_execute_range(k, values, stage->first, stage->end);
        } else {
            const struct mesa_kernel_texture *t = k->textures + stage->texture;
            GLfloat coords[4][4], colors[4][4] = {{0}};
            const GLuint active = kernel_texture_inputs(k, t, values, mask, coords);
            /* Predicated-out lanes must never reach a sampler: their
             * coordinates may be invalid even when the final SELECT is safe. */
            if (active) sample(data, t->instruction, active, coords, colors);
            kernel_texture_outputs(k, t, values, (const GLfloat (*)[4]) colors);
        }
    }
}

void
_mesa_kernel_execute_texture_batch(const struct mesa_kernel *k,
    GLfloat (*values)[4], GLuint packets, const GLuint masks[],
    mesa_kernel_sample_batch_func sample, void *data)
{
    GLuint step, packet, lane;
    ASSERT(k->texture_count && sample && packets > 0 &&
           packets <= MESA_KERNEL_BATCH_PACKETS);
    for (step = 0; step < k->stage_count; ++step) {
        const struct mesa_kernel_stage *stage = k->stages + step;
        if (stage->texture == MESA_KERNEL_NONE) {
            for (packet = 0; packet < packets; ++packet) {
                GLfloat (*scratch)[4] = values + packet * k->count;
                if (stage->native) stage->native(scratch);
                else kernel_execute_range(k, scratch, stage->first, stage->end);
            }
        } else {
            const struct mesa_kernel_texture *t = k->textures + stage->texture;
            GLfloat coords[4 * MESA_KERNEL_BATCH_PACKETS][4];
            GLfloat colors[4 * MESA_KERNEL_BATCH_PACKETS][4] = {{0}};
            GLuint active[MESA_KERNEL_BATCH_PACKETS], count = 0;
            GLboolean full = GL_TRUE;
            for (packet = 0; packet < packets; ++packet) {
                active[packet] = kernel_texture_inputs(k, t,
                    values + packet * k->count, masks[packet], coords + 4 * packet);
                full &= active[packet] == 15;
            }
            /* Compact in order, never sampling rejected or predicated-out
             * coordinates. Earlier destinations cannot overwrite later input. */
            if (full) count = 4 * packets;
            else
                for (lane = 0; lane < 4 * packets; ++lane)
                    if (active[lane / 4] & (1u << (lane % 4))) {
                        if (count != lane) memcpy(coords[count], coords[lane], sizeof(coords[0]));
                        ++count;
                    }
            if (count) sample(data, t->instruction, count, coords, colors);
            /* Expand backwards in the same buffer, restoring the ordinary
             * scheduler's zero results in every inactive lane. */
            if (!full)
                for (lane = 4 * packets; lane-- > 0;) {
                    if (active[lane / 4] & (1u << (lane % 4))) {
                        --count;
                        if (count != lane) memcpy(colors[lane], colors[count], sizeof(colors[0]));
                    } else memset(colors[lane], 0, sizeof(colors[0]));
                }
            for (packet = 0; packet < packets; ++packet)
                kernel_texture_outputs(k, t, values + packet * k->count,
                                       (const GLfloat (*)[4]) (colors + 4 * packet));
        }
    }
}
