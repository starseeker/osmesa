/* SPDX-License-Identifier: MIT
 * Compare the established spatial-quad span adapter with paired-row tiles.
 * The analytic derivative oracle lives in shader_quad_test. This test checks
 * raster coverage, interpolants, framebuffer operations and primitive order.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

/* Odd dimensions exercise partial quads at framebuffer and tile edges. */
#define WIDTH 127
#define HEIGHT 93
#define PIXELS (WIDTH * HEIGHT)
#define CASES 13

struct snapshot {
    GLubyte rgba[PIXELS][4];
    GLuint depth[PIXELS];
    GLubyte stencil[PIXELS];
    GLuint samples;
};

static const char *names[CASES] = {
    "smooth interpolation", "flat colors", "blending and primitive order",
    "depth equality", "shader depth", "masked fragment operations",
    "fragment coordinate depth", "early stencil and coverage masks",
    "color writes disabled", "fully occluded", "stencil rejects all",
    "viewport outside framebuffer", "sparse early depth"
};

static GLuint
compile(GLenum type, const char *source)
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

static GLuint
program(int depth)
{
    const char *vert =
        "#version 110\n"
        "varying vec2 uv;"
        "void main() { gl_Position = gl_Vertex; uv = gl_MultiTexCoord0.xy;"
        "gl_TexCoord[0] = gl_MultiTexCoord0;"
        "gl_FrontColor = gl_Color; gl_BackColor = gl_Color;"
        "gl_FrontSecondaryColor = gl_SecondaryColor;"
        "gl_BackSecondaryColor = gl_SecondaryColor;"
        "gl_FogFragCoord = gl_MultiTexCoord0.y; }";
    char frag[1400];
    GLuint vs, fs, p;
    GLint ok;
    snprintf(frag, sizeof(frag),
        "#version 110\nvarying vec2 uv; uniform float gain;"
        "void main() { float f = uv.x*uv.x + uv.x*uv.y;"
        "vec3 c = vec3(gl_Color.r*.3 + gl_TexCoord[0].x*.2,"
        " gl_Color.g*.3 + gl_SecondaryColor.g*.01 + gl_FogFragCoord*.2,"
        " gl_Color.b*.3 + gl_FragCoord.z*.2);"
        "c += vec3(dFdx(f), dFdy(f), 0.0)*2.0;"
        "gl_FragColor = vec4(c*gain, gl_Color.a); %s }",
        depth == 1 ? "gl_FragDepth = 0.25 + 0.5*uv.x;" :
        depth == 2 ? "gl_FragDepth = gl_FragCoord.z;" : "");
    vs = compile(GL_VERTEX_SHADER, vert);
    fs = compile(GL_FRAGMENT_SHADER, frag);
    if (!vs || !fs) return 0;
    p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static void
vertex(GLfloat x, GLfloat y, int seed)
{
    const GLfloat u = x / WIDTH, v = y / HEIGHT;
    const GLfloat w = 1.0f / (1.1f + .3f*u + .2f*v);
    const GLfloat z = -.7f + .008f*(seed % 137) + .1f*u;
    glColor4f(.15f + .6f*u, .8f - .6f*v, .2f + .4f*v,
              .2f + .6f*u);
    glSecondaryColor3f(.1f + .2f*v, .2f + .4f*u, .3f);
    glTexCoord4f(u*w, v*w, .2f, 1.0f);
    glVertex4f((2*u - 1)*w, (2*v - 1)*w, z*w, w);
}

static void
triangle(GLuint p, int seed, const GLfloat xy[6])
{
    int i;
    /* Uniform changes between primitives must never affect queued rows. */
    glUniform1f(glGetUniformLocation(p, "gain"), .5f + .1f*(seed % 5));
    glBegin(GL_TRIANGLES);
    for (i = 0; i < 3; ++i) vertex(xy[2*i], xy[2*i+1], seed);
    glEnd();
}

static void
draw(GLuint p, int reverse)
{
    const GLfloat shapes[][6] = {
        {0, 0, WIDTH, 0, WIDTH, HEIGHT},
        {0, 0, WIDTH, HEIGHT, 0, HEIGHT},
        {2.1f, 20.1f, 60.8f, 20.1f, 2.1f, 21.7f},
        {2.1f, 21.1f, 90.8f, 21.1f, 2.1f, 22.7f},
        {5, 2, 95, 40.8f, 10, 40.8f}, /* flat top on an even row */
        {2, 30.1f, 125, 32.9f, 124, 32.1f}, /* disjoint row intervals */
        {-10, -8, WIDTH+20, 25, 29, HEIGHT+12} /* clipped primitive */
    };
    unsigned state = 0x519c32u;
    int i;
    for (i = 0; i < (int) (sizeof(shapes)/sizeof(shapes[0])); ++i)
        triangle(p, i, shapes[i]);
    for (i = 0; i < 120; ++i) {
        GLfloat xy[6];
        int j;
        for (j = 0; j < 6; ++j) {
            state = state * 1664525u + 1013904223u;
            xy[j] = (GLfloat) ((state >> 8) % (j & 1 ? HEIGHT*16 : WIDTH*16)) / 16;
        }
        if (reverse) {
            GLfloat tmp = xy[0]; xy[0] = xy[4]; xy[4] = tmp;
            tmp = xy[1]; xy[1] = xy[5]; xy[5] = tmp;
        }
        triangle(p, i + 7, xy);
    }
}

static int
render(GLuint programs[3], int test, struct snapshot *result)
{
    GLuint query, p = programs[test == 4 ? 1 : test == 6 ? 2 : 0];
    GLubyte stipple[128];
    unsigned i;
    glViewport(0, 0, WIDTH, HEIGHT);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_POLYGON_STIPPLE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_DEPTH_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(~0u);
    glClearColor(0, 0, 0, 0);
    glClearDepth(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glShadeModel(test == 1 ? GL_FLAT : GL_SMOOTH);
    glUseProgram(p);
    if (test == 2) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                            GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    if (test >= 3) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
    }
    if (test == 3 || test == 6) {
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        draw(p, 0);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthFunc(GL_EQUAL);
        glDepthMask(GL_FALSE);
    }
    if (test == 5 || test == 7) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(3, 5, WIDTH - 7, HEIGHT - 11);
        for (i = 0; i < sizeof(stipple); ++i) stipple[i] = i & 4 ? 0x5a : 0xa5;
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPolygonStipple(stipple);
        glEnable(GL_POLYGON_STIPPLE);
        if (test == 5) {
            glEnable(GL_ALPHA_TEST);
            glAlphaFunc(GL_GREATER, .45f);
        }
        glEnable(GL_STENCIL_TEST);
        glStencilFuncSeparate(GL_FRONT, GL_ALWAYS, 3, ~0u);
        glStencilFuncSeparate(GL_BACK, GL_ALWAYS, 7, ~0u);
        glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_INCR, GL_REPLACE);
        glStencilOpSeparate(GL_BACK, GL_KEEP, GL_DECR, GL_REPLACE);
        glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_TRUE);
    }
    if (test == 8 || test == 10) {
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(test == 10 ? GL_NEVER : GL_ALWAYS, 1, ~0u);
        glStencilOp(GL_INCR, GL_DECR, GL_INCR);
        if (test == 8) glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    }
    if (test == 9) {
        glClearDepth(0);
        glClear(GL_DEPTH_BUFFER_BIT);
    }
    if (test == 11)
        glViewport(-5, -7, WIDTH + 11, HEIGHT + 15);
    if (test == 12) {
        /* Alternate rejected/live strips within each tile. Future live
         * samples must retain the same interpolation rounding after skips. */
        glEnable(GL_SCISSOR_TEST);
        glClearDepth(0);
        for (i = 0; i < WIDTH; i += 16) {
            glScissor(i, 0, 8, HEIGHT);
            glClear(GL_DEPTH_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
    }
    glGenQueries(1, &query);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    draw(p, 0);
    if (test == 2 || test == 5 || test == 7 || test == 8) draw(p, 1);
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &result->samples);
    glDeleteQueries(1, &query);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, result->rgba);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, result->depth);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, result->stencil);
    return ((test == 9 || test == 10) ? result->samples != 0 : !result->samples)
        || glGetError() != GL_NO_ERROR;
}

int main(void)
{
    struct snapshot *reference = calloc(CASES, sizeof(*reference));
    struct snapshot *actual = malloc(sizeof(*actual));
    GLubyte *framebuffer = malloc(PIXELS * 4);
    int depthBits, tiles, test, failures = 0;
    if (!reference || !actual || !framebuffer) return 1;
    for (depthBits = 16; depthBits <= 24; depthBits += 8) {
        printf("%d-bit depth buffer\n", depthBits);
        for (tiles = 0; tiles < 2; ++tiles) {
            OSMesaContext ctx;
            GLuint programs[3];
#ifdef _WIN32
            _putenv_s("OSMESA_DISABLE_SHADER_TILES", tiles ? "0" : "1");
#else
            setenv("OSMESA_DISABLE_SHADER_TILES", tiles ? "0" : "1", 1);
#endif
            ctx = OSMesaCreateContextExt(OSMESA_RGBA, depthBits, 8, 0, NULL);
            if (!ctx || !OSMesaMakeCurrent(ctx, framebuffer, GL_UNSIGNED_BYTE, WIDTH, HEIGHT))
                return 1;
            glViewport(0, 0, WIDTH, HEIGHT);
            glDisable(GL_DITHER);
            for (test = 0; test < 3; ++test)
                if (!(programs[test] = program(test))) return 1;
            for (test = 0; test < CASES; ++test) {
                unsigned i, c, colors = 0, depths = 0, stencils = 0;
                int maxDelta = 0;
                struct snapshot *r = reference + test;
                failures += render(programs, test, tiles ? actual : r);
                if (!tiles) continue;
                for (i = 0; i < PIXELS; ++i) {
                    for (c = 0; c < 4; ++c) {
                        int delta = abs((int) actual->rgba[i][c] - r->rgba[i][c]);
                        /* Derivative helpers use the adjacent row's actual
                         * interpolants in tiles, so allow two RGB byte levels.
                         * Alpha, incoming/written depth and stencil are exact. */
                        if (delta > (c == 3 ? 0 : 2))
                            ++colors;
                        if (delta > maxDelta) maxDelta = delta;
                    }
                    depths += actual->depth[i] != r->depth[i];
                    stencils += actual->stencil[i] != r->stencil[i];
                }
                printf("%s: %u color, %u depth, %u stencil mismatches; "
                       "max color delta %d; samples %u/%u\n",
                       names[test], colors, depths, stencils, maxDelta,
                       actual->samples, r->samples);
                failures += colors || depths || stencils || actual->samples != r->samples;
            }
            glUseProgram(0);
            for (test = 0; test < 3; ++test) glDeleteProgram(programs[test]);
            OSMesaDestroyContext(ctx);
        }
    }
    free(reference);
    free(actual);
    free(framebuffer);
    return failures != 0;
}
