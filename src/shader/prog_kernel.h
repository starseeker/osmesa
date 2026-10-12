/* SPDX-License-Identifier: MIT */
#ifndef PROG_KERNEL_H
#define PROG_KERNEL_H

#include "mtypes.h"

/* A value is one shader component across four independent invocations.
 * SSA indices make swizzles and moves aliases rather than runtime work.
 * The compiled object owns no context, uniform, or invocation pointers. */
#define MESA_KERNEL_WIDTH 4
#define MESA_KERNEL_BATCH_PACKETS 8
#define MESA_KERNEL_NONE (~0u)
#define MESA_KERNEL_OUTPUTS VERT_RESULT_MAX

enum mesa_kernel_op {
    MESA_K_CONST, MESA_K_INPUT, MESA_K_DDX, MESA_K_DDY, MESA_K_PARAM,
    MESA_K_PARAM_INDEX, MESA_K_QDX, MESA_K_QDY,
    MESA_K_NEG, MESA_K_ABS, MESA_K_FLOOR, MESA_K_INT, MESA_K_RCP, MESA_K_RSQ,
    MESA_K_ADD, MESA_K_SUB, MESA_K_MUL, MESA_K_MIN, MESA_K_MAX, MESA_K_POW,
    MESA_K_EQ, MESA_K_NE, MESA_K_LT, MESA_K_LE, MESA_K_GT, MESA_K_GE,
    MESA_K_SELECT, MESA_K_TEXTURE
};

struct mesa_kernel_node {
    enum mesa_kernel_op op;
    GLuint src[5]; /* texture coordinates xyzw and the branch predicate */
    GLuint file, index, component;
    GLfloat literal;
    GLboolean uniform;
    /* Proven canonical +0/+1, permitting Boolean-only simplifications. */
    GLboolean boolean;
};

/* Live components of one input vector, or one direct-input derivative.
 * Adapters transpose four invocations together instead of gathering each
 * component independently. Absent components use MESA_KERNEL_NONE. */
struct mesa_kernel_input {
    enum mesa_kernel_op op;
    GLuint attribute;
    GLuint value[4];
};

/* A sample produces all live channels in one callback. Instruction indices
 * identify sampler state in the current program, never in a cached context. */
struct mesa_kernel_texture {
    GLuint instruction, first;
    GLuint source[5], result[4];
};

struct mesa_kernel_stage {
    GLuint first, end;
    GLuint texture; /* MESA_KERNEL_NONE for an arithmetic range */
    /* Optional leaf entry in the kernel's shared executable allocation. */
    void (*native)(GLfloat (*)[4]);
};

typedef void (*mesa_kernel_sample_func)(void *data, GLuint instruction,
    GLuint mask, const GLfloat coords[4][4], GLfloat colors[4][4]);

/* Compact active samples from several packets. Coordinates are temporary
 * storage and may be projected in place by the invocation adapter. */
typedef void (*mesa_kernel_sample_batch_func)(void *data, GLuint instruction,
    GLuint count, GLfloat coords[][4], GLfloat colors[][4]);

/* One native vertex call consumes a multiple of four vertices. Null input
 * data leaves already prepared constants/defaults or inactive inputs alone;
 * null output data and zero output strides suppress stores. Descriptors are
 * call-local and never embedded in executable code. */
struct mesa_kernel_vertex_batch {
    struct {
        const GLubyte *data;
        GLuint stride, size;
    } input[VERT_ATTRIB_MAX];
    struct {
        GLubyte *data;
        GLuint stride;
    } output[MESA_KERNEL_OUTPUTS];
};

/* Mutable numerators belong to one span. Index aliases share their exact
 * repeated-add sequence; cached program mappings never own these records. */
struct mesa_kernel_span_interpolant {
    GLfloat current, step, dy;
    GLuint value[3];
    GLboolean fixed;
};

/* Call-local numerators and borrowed read-only gradient planes. Generated
 * code knows the attribute/component mapping and tests uniform guards before
 * reading a numerator, so inactive slots need no initialization. Current
 * values are private to the span; no pointer survives the call. */
struct mesa_kernel_span_packet {
    GLfloat (*current)[4];
    const GLfloat (*stepX)[4], (*stepY)[4];
    GLfloat inverseQ[8];
    GLuint lanes; /* Only the partial entry reads this: one to three. */
    const GLfloat (*start)[4]; /* Only initialization reads these planes. */
};

struct gl_fragment_span_inputs;

struct mesa_kernel {
    struct mesa_kernel_node *nodes;
    GLuint count;
    GLuint output[MESA_KERNEL_OUTPUTS][4];
    GLuint output_count;
    GLuint output_attributes[MESA_KERNEL_OUTPUTS];
    /* Complete vertex outputs and their transitive input dependencies.
     * Adapters can preserve a constant when all of its inputs have zero
     * stride. The shared proof contains no current array or uniform state. */
    GLbitfield vertex_output_candidates;
    GLbitfield vertex_output_inputs[MESA_KERNEL_OUTPUTS];
    GLbitfield inputs;
    GLuint uniform_count;
    GLuint input_count;
    /* Uniform, input, then varying nodes, each in dependency order. */
    GLuint *schedule;
    /* Optional uniform liveness predicates, indexed by value. NONE means
     * unconditional. Adapters may omit input loads with false predicates.
     * guard_end groups adjacent schedule entries so the portable executor
     * skips a whole inactive range with one test. */
    GLuint *guards;
    GLuint *guard_end;
    GLboolean simd;
    /* Complete color-only programs can bypass per-packet invocation setup. */
    GLint color_input;
    GLboolean uniform_color;
    /* One unconditional sample supplies all color channels unchanged. */
    GLboolean texture_color;
    void (*native)(GLfloat (*)[4]);
    void *native_code;
    size_t native_size;
    struct mesa_kernel_input *input_groups;
    GLuint input_group_count;
    GLboolean derivatives;
    /* Cross-lane operations require a spatial quad: (0,0), (1,0),
     * (0,1), (1,1). Coverage suppresses stores, never helper evaluation. */
    GLboolean quad;
    struct mesa_kernel_texture *textures;
    GLuint texture_count;
    struct mesa_kernel_stage *stages;
    GLuint stage_count;
    GLenum target;
    void (*native_vertex)(GLfloat (*)[4], GLuint,
                          const struct mesa_kernel_vertex_batch *);
    /* Gather four already interpolated columns and store complete RGBA.
     * The caller must exclude draws with active analytic derivatives.
     * Columns may repeat for padded tails; outputs do not publish scratch.
     * All input reads precede output writes, permitting in-place colors. */
    void (*native_fragment)(GLfloat (*)[4], const GLfloat (*)[MAX_WIDTH][4],
                            const GLuint *, GLfloat (*)[4]);
    /* Advance four varying-W samples from finite planes, interpolate active
     * inputs (including analytic derivatives), shade and pack RGBA.
     * Coverage stays with C; this entry does not read the lane count. */
    void (*native_span)(GLfloat (*)[4], const struct mesa_kernel_span_packet *,
                       GLfloat (*)[4]);
    /* Full covered eight-sample packets use a private varying bank after
     * ordinary scratch. Uniforms and facing broadcast the narrow bank;
     * only packed colors are published. Partial packets keep native_span. */
    void (*native_span8)(GLfloat (*)[4], const struct mesa_kernel_span_packet *,
                        GLfloat (*)[4]);
    GLuint native_span8_scratch; /* Extra four-float vectors, excluding scalars. */
    GLuint native_span8_min; /* Minimum span length that amortizes wide setup. */
    /* Advance one to three samples, padding with the last real numerator.
     * Interpolation prologues join the full entry's shader/store body. */
    void (*native_span_tail)(GLfloat (*)[4], const struct mesa_kernel_span_packet *,
                            GLfloat (*)[4]);
    /* Copy active numerators and classify their start/X/Y planes without
     * floating-point arithmetic or scratch writes. False retains C handling
     * of exceptional values; only active current slots may be modified. */
    GLboolean (*native_span_init)(const GLfloat (*)[4],
                                  const struct mesa_kernel_span_packet *);
    /* Gather column 0, 1 or 2 into one independent packet lane. Uniform
     * guards suppress inactive planes and stores; no shader executes here.
     * Nonfinite planes return false before arithmetic or scratch writes,
     * preserving the compiler's C operand order for exceptional values.
     * Entries borrow the span and own no draw or invocation pointers. */
    GLboolean (*native_packet_input[3])(GLfloat (*)[4],
                                  const struct gl_fragment_span_inputs *, GLuint);
};

/* Programs and snapshots own both banks. Independent four-lane packet
 * blocks still need only count vectors: they never call native_span8. */
static INLINE GLuint
_mesa_kernel_value_count(const struct mesa_kernel *k)
{
    return k->count + k->native_span8_scratch;
}

extern struct mesa_kernel *
_mesa_kernel_create(const struct gl_program *program);

extern void
_mesa_kernel_destroy(struct mesa_kernel *kernel);

/* Refresh the uniform prelude at a draw/batch boundary. The caller owns
 * count vectors of scratch storage; input nodes are supplied separately. */
extern void
_mesa_kernel_prepare(const struct mesa_kernel *kernel,
                     const struct gl_program *program,
                     const GLfloat (*env)[4], GLfloat (*values)[4]);

extern void
_mesa_kernel_run(const struct mesa_kernel *kernel, GLfloat (*values)[4]);

extern void
_mesa_kernel_execute(const struct mesa_kernel *kernel,
                     GLfloat (*values)[4]);

/* Texture state and coverage belong to the invocation, not the shared
 * compiled object. Spatial quads pass all helper lanes in mask. */
extern void
_mesa_kernel_execute_textured(const struct mesa_kernel *kernel,
    GLfloat (*values)[4], GLuint mask, mesa_kernel_sample_func sample, void *data);

/* Each packet owns kernel->count vectors. Arithmetic retains four-lane
 * execution, while texture stages sample across packets in one callback.
 * Coverage and branch predicates exclude inactive samples independently. */
extern void
_mesa_kernel_execute_texture_batch(const struct mesa_kernel *kernel,
    GLfloat (*values)[4], GLuint packets, const GLuint masks[],
    mesa_kernel_sample_batch_func sample, void *data);

/* One policy for automatic selection, compilation and the cache key. */
extern GLboolean _mesa_kernel_native_enabled(void);
/* Zero disables wide compilation, one selects the conservative automatic
 * policy, two explicitly requests full packets for validation. CPU/OS
 * support is mandatory for both enabled policies. */
extern GLuint _mesa_kernel_native_span8_policy(void);
extern void _mesa_kernel_native_create(struct mesa_kernel *kernel);
extern void _mesa_kernel_native_destroy(struct mesa_kernel *kernel);

/* The program owns a cache reference; each invocation adapter retains an
 * entry so replacement/deletion cannot free code still held by a context. */
struct mesa_kernel_cache_entry;
extern void _mesa_kernel_cache_init(struct gl_program *program);
extern void _mesa_kernel_cache_invalidate(struct gl_program *program);
extern void _mesa_kernel_cache_destroy(struct gl_program *program);
extern struct mesa_kernel_cache_entry *
_mesa_kernel_cache_acquire(const struct gl_program *program,
                            const struct mesa_kernel **kernel);
/* The caller must already own a live reference. This does not revisit the
 * source program, which may have been replaced or destroyed. */
extern void _mesa_kernel_cache_retain(struct mesa_kernel_cache_entry *entry);
extern void _mesa_kernel_cache_release(struct mesa_kernel_cache_entry *entry);

#endif
