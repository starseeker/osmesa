/* SPDX-License-Identifier: MIT
 * Check short parameter allocations and constant-pool ownership directly.
 * Tight allocations expose overreads that larger GLSL literal arrays hide.
 */
#include "main/context.h"
#include "shader/prog_instruction.h"
#include "shader/prog_parameter.h"
#include "shader/prog_statevars.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; \
} } while (0)

/* This fixture has no GL context or state parameters. Keep those unused
 * dependencies explicit, while using the real allocation helpers. */
GLbitfield _mesa_program_state_flags(const gl_state_index state[STATE_LENGTH])
{
    (void) state;
    abort();
}

const char *_mesa_program_state_string(const gl_state_index state[STATE_LENGTH])
{
    (void) state;
    abort();
}

void _mesa_record_error(GLcontext *ctx, GLenum error)
{
    (void) ctx;
    (void) error;
    abort();
}

static int short_parameters(void)
{
    struct gl_program_parameter_list *list = _mesa_new_parameter_list();
    GLuint size, c;
    CHECK(list);
    for (size = 1; size <= 9; ++size) {
        GLfloat *values = malloc(size * sizeof(*values));
        GLint index;
        CHECK(values);
        for (c = 0; c < size; ++c) values[c] = size * 10 + c;
        index = _mesa_add_parameter(list, PROGRAM_NAMED_PARAM, NULL,
                                    size, GL_NONE, values, NULL);
        CHECK(index >= 0);
        for (c = 0; c < size; ++c)
            CHECK(list->ParameterValues[index + c/4][c%4] == values[c]);
        for (; c % 4; ++c)
            CHECK(list->ParameterValues[index + c/4][c%4] == 0);
        free(values);
    }
    _mesa_free_parameter_list(list);
    return 0;
}

static int constant_ownership(void)
{
    struct gl_program_parameter_list *list = _mesa_new_parameter_list();
    const GLfloat first[4] = {1, 2, 3, 4};
    const GLfloat padding[4] = {17, 17, 17, 17};
    const GLfloat wider[4] = {1, 17, 17, 17};
    const GLfloat zero[4] = {0, 0, 0, 0};
    GLuint swizzle, zeroSwizzle, c;
    GLint index, zeroIndex;
    CHECK(list);
    CHECK(_mesa_add_unnamed_constant(list, first, 1, &swizzle) == 0);
    /* Even initialized padding belongs to future packed constants. */
    for (c = 1; c < 4; ++c) list->ParameterValues[0][c] = 17;
    CHECK(!_mesa_lookup_parameter_constant(list, padding, 1, &index, &swizzle));
    CHECK(!_mesa_lookup_parameter_constant(list, wider, 4, &index, NULL));
    for (c = 1; c < 4; ++c) list->ParameterValues[0][c] = 0;
    zeroIndex = _mesa_add_unnamed_constant(list, zero, 1, &zeroSwizzle);
    CHECK(zeroIndex >= 0);
    for (c = 1; c < 4; ++c)
        CHECK(_mesa_add_unnamed_constant(list, first + c, 1, &swizzle) >= 0);
    /* Later scalar packing must not overwrite a previously returned zero. */
    CHECK(list->ParameterValues[zeroIndex][GET_SWZ(zeroSwizzle, 0)] == 0);
    for (c = 0; c < 4; ++c) {
        CHECK(_mesa_lookup_parameter_constant(list, first + c, 1, &index, &swizzle));
        CHECK(list->ParameterValues[index][GET_SWZ(swizzle, 0)] == first[c]);
    }
    _mesa_free_parameter_list(list);
    return 0;
}

int main(void)
{
    int failed = short_parameters();
    failed |= constant_ownership();
    if (failed) return 1;
    puts("Short parameter storage and constant ownership passed");
    return 0;
}
