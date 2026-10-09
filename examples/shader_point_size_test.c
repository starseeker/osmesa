/* SPDX-License-Identifier: MIT
 * Point size and generic varying zero must survive the vertex adapter
 * independently. Compare coverage with equivalent classic point draws.
 */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <OSMesa/gl.h>
#include <OSMesa/glext.h>
#include <OSMesa/osmesa.h>

#define WIDTH 128
#define HEIGHT 64
#define PIXELS (WIDTH * HEIGHT)

static GLuint
compile(GLenum type, const char *text)
{
    GLuint shader = glCreateShader(type);
    GLint ok;
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "point shader compile: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint
program(unsigned layout)
{
    const char *vertex[] = {
        "#version 110\nvoid main() { gl_Position = gl_Vertex;"
        "gl_PointSize = gl_MultiTexCoord2.x; gl_FrontColor = gl_Color; }",
        "#version 110\nvarying vec4 v; void main() { gl_Position = gl_Vertex;"
        "gl_PointSize = gl_MultiTexCoord2.x; v = gl_Color; }",
        "#version 110\nvarying vec4 v, w; void main() { gl_Position = gl_Vertex;"
        "gl_PointSize = gl_MultiTexCoord2.x; v = gl_Color; w = gl_MultiTexCoord1; }",
        "#version 110\nvarying vec4 v, w; void main() { gl_Position = gl_Vertex;"
        "gl_PointSize = gl_MultiTexCoord2.x; v = gl_Color; w = gl_MultiTexCoord1;"
        "gl_TexCoord[0] = gl_MultiTexCoord0; }",
        "#version 110\nvarying vec4 v; void main() { gl_Position = gl_Vertex;"
        "v = gl_Color; }"
    };
    const char *fragment[] = {
        "#version 110\nvoid main() { gl_FragColor = gl_Color; }",
        "#version 110\nvarying vec4 v; void main() { gl_FragColor = v; }",
        "#version 110\nvarying vec4 v, w; void main() { gl_FragColor = v*w; }",
        "#version 110\nvarying vec4 v, w; uniform sampler2D tex;"
        "void main() { gl_FragColor = texture2D(tex, gl_TexCoord[0].xy)*v*w; }",
        "#version 110\nvarying vec4 v; void main() { gl_FragColor = v; }"
    };
    GLuint vs = compile(GL_VERTEX_SHADER, vertex[layout]);
    GLuint fs = compile(GL_FRAGMENT_SHADER, fragment[layout]);
    GLuint p = glCreateProgram();
    GLint ok;
    if (vs && fs) {
        glAttachShader(p, vs);
        glAttachShader(p, fs);
        glLinkProgram(p);
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        fprintf(stderr, "point shader link failed\n");
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static void
vertex(unsigned n)
{
    GLfloat w = n & 1 ? 2.0f : 1.0f;
    /* Five separate points, followed by one whose center is clipped. */
    GLfloat x = n == 5 ? -2.0f : 2.0f * (12.5f + n * 24.0f) / WIDTH - 1.0f;
    GLfloat y = 2.0f * 32.5f / HEIGHT - 1.0f;
    glColor4f(n & 1, !(n & 1), n & 1, 1);
    glMultiTexCoord4f(GL_TEXTURE0, .25f, .25f, 0, 1);
    glMultiTexCoord4f(GL_TEXTURE1, 1, 1, 1, 1);
    glMultiTexCoord4f(GL_TEXTURE2, 1 + 2 * n, 0, 0, 1);
    glVertex4f(x * w, y * w, 0, w);
}

static void
render(GLuint p, int perVertex, int smooth, int attenuation, GLfloat *image)
{
    const GLfloat params[3] = {attenuation > 0 ? .25f : 1.0f, 0, 0};
    const GLfloat scale = attenuation < 0 ? 2.0f : 1.0f;
    unsigned n;
    glUseProgram(p);
    glDisable(GL_VERTEX_PROGRAM_POINT_SIZE);
    /* Mode 2 leaves the enable flag set without an active vertex program. */
    if ((p && perVertex) || perVertex == 2) glEnable(GL_VERTEX_PROGRAM_POINT_SIZE);
    if (smooth & 1) glEnable(GL_POINT_SMOOTH);
    else glDisable(GL_POINT_SMOOTH);
    if (smooth & 2) glEnable(GL_POINT_SPRITE);
    else glDisable(GL_POINT_SPRITE);
    glPointParameterfv(GL_POINT_DISTANCE_ATTENUATION, params);
    glPointSize(3 * scale);
    glClear(GL_COLOR_BUFFER_BIT);
    if (p) {
        /* Six vertices exercise a complete SIMD packet and a partial one. */
        glBegin(GL_POINTS);
        for (n = 0; n < 6; ++n) vertex(n);
        glEnd();
    } else {
        for (n = 0; n < 6; ++n) {
            glPointSize((perVertex == 1 ? 1 + 2 * n : 3) * scale);
            glBegin(GL_POINTS);
            vertex(n);
            glEnd();
        }
    }
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_FLOAT, image);
}

int main(void)
{
    GLfloat *framebuffer = malloc(PIXELS * 4 * sizeof(GLfloat));
    GLfloat *reference = malloc(PIXELS * 4 * sizeof(GLfloat));
    GLfloat *actual = malloc(PIXELS * 4 * sizeof(GLfloat));
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    GLuint programs[5] = {0}, texture;
    const GLubyte texels[16] = {255,255,255,255, 0,0,0,255,
                               0,0,0,255, 255,255,255,255};
    unsigned floating, pass, v, i, comparisons = 0;
    int failed = 0;
    if (!framebuffer || !reference || !actual || !ctx) return 1;
    for (floating = 0; floating < 2; ++floating) {
        if (!OSMesaMakeCurrent(ctx, framebuffer,
                              floating ? GL_FLOAT : GL_UNSIGNED_BYTE,
                              WIDTH, HEIGHT)) return 1;
        glViewport(0, 0, WIDTH, HEIGHT);
        glDisable(GL_DITHER);
        glClearColor(0, 0, 0, 0);
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glTexEnvi(GL_POINT_SPRITE, GL_COORD_REPLACE, GL_TRUE);
        for (v = 0; v < 5; ++v) {
            programs[v] = program(v);
            if (!programs[v]) return 1;
        }
        /* Alternate size enable, smoothing and program layouts in one
         * context to exercise cached vertex format invalidation. Fixed
         * attenuation must be ignored with a user vertex shader, including
         * when the shader leaves gl_PointSize unwritten and disabled. */
        for (pass = 0; pass < 16; ++pass) {
            int smooth = (pass / 2) & 3;
            for (v = 0; v < 5; ++v) {
                int perVertex = v == 4 ? 0 : pass & 1;
                unsigned differences = 0, covered = 0;
                if (v == 3) glEnable(GL_TEXTURE_2D);
                else glDisable(GL_TEXTURE_2D);
                render(0, perVertex, smooth, 0, reference);
                render(programs[v], perVertex, smooth, (pass & 8) != 0, actual);
                for (i = 0; i < PIXELS; ++i) {
                    covered += reference[4*i+3] != 0;
                    /* Classic smooth alpha is quantized to GLchan before
                     * the framebuffer store; shaders retain float alpha.
                     * RGB also identifies covered pixels, and stays exact. */
                    if ((reference[4*i+3] != 0) != (actual[4*i+3] != 0) ||
                        memcmp(reference + 4*i, actual + 4*i, 3*sizeof(GLfloat)) ||
                        !(fabsf(reference[4*i+3] - actual[4*i+3]) <=
                          ((smooth & 1) && !(smooth & 2) ? 1.0f/255.0f + 1e-7f : 0.0f))) {
                        if (differences == 0)
                            fprintf(stderr, "pixel %u: [%g %g %g %g] / [%g %g %g %g]\n", i,
                                    reference[4*i], reference[4*i+1], reference[4*i+2], reference[4*i+3],
                                    actual[4*i], actual[4*i+1], actual[4*i+2], actual[4*i+3]);
                        ++differences;
                    }
                }
                if (!covered || differences || glGetError() != GL_NO_ERROR) {
                    fprintf(stderr, "point size: float=%u pass=%u layout=%u: %u pixels differ\n",
                            floating, pass, v, differences);
                    failed = 1;
                }
                ++comparisons;
            }
        }
        glUseProgram(0);
        for (v = 0; v < 5; ++v) glDeleteProgram(programs[v]);
        glDisable(GL_TEXTURE_2D);
        glDeleteTextures(1, &texture);
        for (pass = 0; pass < 2; ++pass) {
            /* Fixed attenuation also writes the separate point-size slot:
             * 1/sqrt(.25) produces the same size as a doubled GL point. */
            render(0, 1, pass, -1, reference);
            render(0, 1, pass, 1, actual);
            if (memcmp(reference, actual, PIXELS * 4 * sizeof(GLfloat)) ||
                glGetError() != GL_NO_ERROR) {
                fprintf(stderr, "classic point attenuation: float=%u smooth=%u\n", floating, pass);
                failed = 1;
            }
            ++comparisons;
        }
        for (pass = 0; pass < 4; ++pass) {
            render(0, 0, pass, 0, reference);
            render(0, 2, pass, 0, actual);
            if (memcmp(reference, actual, PIXELS * 4 * sizeof(GLfloat)) ||
                glGetError() != GL_NO_ERROR) {
                fprintf(stderr, "inactive point-size enable: float=%u mode=%u\n", floating, pass);
                failed = 1;
            }
            ++comparisons;
        }
    }
    OSMesaDestroyContext(ctx);
    free(framebuffer); free(reference); free(actual);
    if (!failed) printf("%u point-size coverage/color comparisons passed\n", comparisons);
    return failed;
}
