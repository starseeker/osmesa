/* SPDX-License-Identifier: MIT
 * Changing vertex capacity must preserve drawing across both split and
 * unsplit paths. Exercise more than 65,536 vertices through indexed and
 * consecutive draws, clipping, strips, lines, points and framebuffer tests.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

#define SIDE 257
#define VERTICES (SIDE * SIDE)
#define INDICES ((SIDE - 1) * (SIDE - 1) * 6)
#define WIDTH 113
#define HEIGHT 79
#define PIXELS (WIDTH * HEIGHT)
#define CASES 6

struct vertex { GLfloat position[4], color[4]; };
struct snapshot {
    GLfloat rgba[PIXELS][4];
    GLuint depth[PIXELS], samples;
    GLubyte stencil[PIXELS];
};

static GLuint
shader(GLenum type, const char *source)
{
    GLuint s = glCreateShader(type);
    GLint ok;
    glShaderSource(s, 1, &source, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static int
capacity(const char *value)
{
#ifdef _WIN32
    return _putenv_s("OSMESA_VERTEX_BATCH_SIZE", value);
#else
    return setenv("OSMESA_VERTEX_BATCH_SIZE", value, 1);
#endif
}

static int
render(GLuint program, unsigned test, struct snapshot *result)
{
    static const GLenum modes[CASES] = {
        GL_TRIANGLES, GL_TRIANGLES, GL_TRIANGLE_STRIP,
        GL_LINES, GL_POINTS, GL_TRIANGLES
    };
    GLuint query;
    GLint scale;
    memset(result, 0, sizeof(*result));
    glUseProgram(program);
    scale = program ? glGetUniformLocation(program, "scale") : -1;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    if (test == 5) glScalef(1.125f, 1.125f, 1);
    if (program) glUniform1f(scale, test == 5 ? 1.125f : 1);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(~0u);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(.125f, .25f, .375f, 1);
    glClearDepth(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 0, ~0u);
    glStencilOp(GL_INCR, GL_INCR, GL_INCR);
    glDisable(GL_BLEND);
    glDisable(GL_POLYGON_OFFSET_FILL);
    if (test == 5) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(3, 5, WIDTH - 8, HEIGHT - 12);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(.3f, .7f);
    }
    glGenQueries(1, &query);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    if (test == 0 || test == 5)
        glDrawElements(modes[test], INDICES, GL_UNSIGNED_INT, (const GLvoid *) 0);
    else
        glDrawArrays(modes[test], 0, test == 1 || test == 3 ? VERTICES - 1 : VERTICES);
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &result->samples);
    glDeleteQueries(1, &query);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_FLOAT, result->rgba);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, result->depth);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, result->stencil);
    return glGetError() == GL_NO_ERROR;
}

int
main(void)
{
    static const char *sizes[] = {"3000", "16384", "65536"};
    struct vertex *vertices = (struct vertex *) malloc(VERTICES * sizeof(*vertices));
    GLuint *indices = (GLuint *) malloc(INDICES * sizeof(*indices));
    struct snapshot *reference = (struct snapshot *) calloc(CASES, sizeof(*reference));
    struct snapshot *actual = (struct snapshot *) malloc(sizeof(*actual));
    GLfloat *framebuffer = (GLfloat *) malloc(PIXELS * 4 * sizeof(*framebuffer));
    unsigned x, y, n = 0, floating, glsl, size, test, comparisons = 0;
    int failures = 0;
    if (!vertices || !indices || !reference || !actual || !framebuffer) return 1;
    for (y = 0; y < SIDE; ++y)
        for (x = 0; x < SIDE; ++x) {
            struct vertex *v = vertices + y * SIDE + x;
            v->position[0] = (GLfloat) x / 128 - 1;
            v->position[1] = (GLfloat) y / 128 - 1;
            v->position[2] = (GLfloat) ((x ^ y) & 7) / 8 - .5f;
            v->position[3] = 1;
            v->color[0] = (GLfloat) (x % 31) / 32;
            v->color[1] = (GLfloat) (y % 23) / 32;
            v->color[2] = (GLfloat) ((x + y) % 13) / 16;
            v->color[3] = .375f;
            if (x + 1 < SIDE && y + 1 < SIDE) {
                const GLuint a = y * SIDE + x;
                indices[n++] = a; indices[n++] = a + 1;
                indices[n++] = a + SIDE + 1;
                indices[n++] = a; indices[n++] = a + SIDE + 1;
                indices[n++] = a + SIDE;
            }
        }
    for (floating = 0; floating < 2; ++floating)
        for (glsl = 0; glsl < 2; ++glsl)
            for (size = 0; size < sizeof(sizes) / sizeof(sizes[0]); ++size) {
                OSMesaContext ctx;
                GLuint buffers[2], program = 0;
                GLint reported;
                if (capacity(sizes[size])) return 1;
                ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
                if (!ctx || !OSMesaMakeCurrent(ctx, framebuffer,
                        floating ? GL_FLOAT : GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) return 1;
                glGetIntegerv(GL_MAX_ELEMENTS_VERTICES, &reported);
                if (reported != atoi(sizes[size])) return 1;
                glViewport(0, 0, WIDTH, HEIGHT);
                glDisable(GL_DITHER);
                glGenBuffers(2, buffers);
                glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
                glBufferData(GL_ARRAY_BUFFER, VERTICES * sizeof(*vertices), vertices, GL_STATIC_DRAW);
                glVertexPointer(4, GL_FLOAT, sizeof(*vertices), (const GLvoid *) 0);
                glColorPointer(4, GL_FLOAT, sizeof(*vertices), (const GLvoid *) (4 * sizeof(GLfloat)));
                glEnableClientState(GL_VERTEX_ARRAY);
                glEnableClientState(GL_COLOR_ARRAY);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER, INDICES * sizeof(*indices), indices, GL_STATIC_DRAW);
                if (glsl) {
                    GLuint vs = shader(GL_VERTEX_SHADER,
                        "#version 110\nuniform float scale; varying vec4 v;"
                        "void main(){gl_Position=gl_Vertex;gl_Position.xy*=scale;v=vec4(normalize(gl_Color.xyz+vec3(0.5)),gl_Color.a);}");
                    GLuint fs = shader(GL_FRAGMENT_SHADER,
                        "#version 110\nvarying vec4 v;void main(){gl_FragColor=v;}");
                    GLint linked;
                    if (!vs || !fs) return 1;
                    program = glCreateProgram();
                    glAttachShader(program, vs); glAttachShader(program, fs);
                    glLinkProgram(program);
                    glGetProgramiv(program, GL_LINK_STATUS, &linked);
                    glDeleteShader(vs); glDeleteShader(fs);
                    if (!linked) return 1;
                }
                for (test = 0; test < CASES; ++test) {
                    struct snapshot *result = size ? actual : reference + test;
                    if (!render(program, test, result)) return 1;
                    if (size) {
                        ++comparisons;
                        if (memcmp(actual, reference + test, sizeof(*actual))) {
                            fprintf(stderr, "capacity=%s float=%u glsl=%u case=%u mismatch\n",
                                    sizes[size], floating, glsl, test);
                            ++failures;
                        }
                    }
                }
                glUseProgram(0);
                if (program) glDeleteProgram(program);
                glDeleteBuffers(2, buffers);
                OSMesaDestroyContext(ctx);
            }
    free(framebuffer); free(actual); free(reference); free(indices); free(vertices);
    printf("Vertex capacities: %u comparisons, %d failures\n", comparisons, failures);
    return failures != 0;
}
