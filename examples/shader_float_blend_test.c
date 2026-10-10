/* SPDX-License-Identifier: MIT
 * Check float blending against known values. Comparing two raster paths
 * alone cannot detect both paths blending the wrong span color array.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <OSMesa/gl.h>
#include <OSMesa/glext.h>
#include <OSMesa/osmesa.h>

#define WIDTH 32
#define HEIGHT 32

static GLuint
compile(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    GLint ok;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "float blend shader: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static void
queue_option(unsigned mode)
{
#ifdef _WIN32
    _putenv_s("OSMESA_RASTER_QUEUE", mode ? "1" : "0");
    _putenv_s("OSMESA_RASTER_WORKERS", mode == 2 ? "4" : "0");
#else
    setenv("OSMESA_RASTER_QUEUE", mode ? "1" : "0", 1);
    setenv("OSMESA_RASTER_WORKERS", mode == 2 ? "4" : "0", 1);
#endif
}

static int
run(unsigned mode)
{
    const GLfloat positions[3][2] = {{-1, -1}, {1, -1}, {-1, 1}};
    const GLuint indices[] = {0, 1, 2, 0, 1, 2};
    const GLfloat background[4] = {.125f, .5f, .25f, .75f};
    GLfloat pixels[WIDTH * HEIGHT][4];
    OSMesaContext ctx;
    GLuint vs, fs, p;
    GLint linked;
    unsigned shape, test, draw, c;
    int failures = 0;
    queue_option(mode);
    ctx = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    if (!ctx || !OSMesaMakeCurrent(ctx, pixels, GL_FLOAT, WIDTH, HEIGHT))
        return 1;
    vs = compile(GL_VERTEX_SHADER,
        "#version 110\nvarying vec4 v; void main() {"
        "gl_Position = gl_Vertex; v = gl_MultiTexCoord0; }");
    fs = compile(GL_FRAGMENT_SHADER,
        "#version 110\nvarying vec4 v; void main() { gl_FragColor = v; }");
    if (!vs || !fs) return 1;
    p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(p, GL_LINK_STATUS, &linked);
    if (!linked) return 1;
    glUseProgram(p);
    glViewport(0, 0, WIDTH, HEIGHT);
    glEnable(GL_BLEND);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, positions);
    for (shape = 0; shape < 2; ++shape) {
        for (test = 0; test < 5; ++test) {
            GLfloat source[4] = {.5f, .25f, .75f, .5f};
            GLfloat expected[4], actual[4];
            const unsigned hits = shape ? 2 : 4;
            if (test < 3) source[3] = test * .5f;
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glClearColor(background[0], background[1], background[2], background[3]);
            glClear(GL_COLOR_BUFFER_BIT);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                                test == 3 ? GL_ONE : GL_SRC_ALPHA,
                                GL_ONE_MINUS_SRC_ALPHA);
            if (test == 4) glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
            glMultiTexCoord4fv(GL_TEXTURE0, source);
            for (draw = 0; draw < 2; ++draw) {
                if (shape) {
                    /* Point spans use the array-of-coordinates write path. */
                    glBegin(GL_POINTS);
                    glVertex2f(-.46875f, -.46875f); /* pixel (8, 8) */
                    glEnd();
                } else {
                    /* Vertex reuse also permits prepared, queued triangles. */
                    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, indices);
                }
            }
            glReadPixels(8, 8, 1, 1, GL_RGBA, GL_FLOAT, actual);
            for (c = 0; c < 4; ++c) {
                expected[c] = background[c];
                for (draw = 0; draw < hits; ++draw) {
                    GLfloat factor = test == 3 && c == 3 ? 1.0f : source[3];
                    if (test != 4 || (c != 1 && c != 3))
                        expected[c] = source[c] * factor +
                                      expected[c] * (1.0f - source[3]);
                }
                if (!(fabsf(actual[c] - expected[c]) <= 1e-6f)) {
                    fprintf(stderr, "float blend mode %u shape %u test %u channel %u: %g != %g\n",
                            mode, shape, test, c, actual[c], expected[c]);
                    ++failures;
                }
            }
            if (glGetError() != GL_NO_ERROR) ++failures;
        }
    }
    glUseProgram(0);
    glDeleteProgram(p);
    OSMesaDestroyContext(ctx);
    return failures;
}

int main(void)
{
    unsigned mode;
    int failures = 0;
    for (mode = 0; mode < 3; ++mode) failures += run(mode);
    return failures != 0;
}
