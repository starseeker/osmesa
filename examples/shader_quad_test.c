/* SPDX-License-Identifier: MIT
 * Spatial derivative contracts use an analytic oracle, since the older
 * interpreter cannot differentiate computed expressions. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <time.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

#define WIDTH 64
#define HEIGHT 64

struct scene {
    const char *name;
    int reverse, tiny, perspective, scissor, stencil, occluded, depth, mrt, builtins, mixed;
};

static GLuint
shader(GLenum stage, const char *source)
{
    GLuint s = glCreateShader(stage);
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
program(const struct scene *scene, int reference)
{
    const char *vert =
        "#version 110\n"
        "varying vec2 uv;\n"
        "void main() { gl_Position = gl_Vertex; uv = gl_MultiTexCoord0.xy;"
        "  gl_TexCoord[0] = gl_MultiTexCoord0;"
        "  gl_FogFragCoord = gl_MultiTexCoord0.y;"
        "  gl_FrontColor = gl_Color;"
        "  gl_FrontSecondaryColor = gl_SecondaryColor; }\n";
    const char *expression = reference ? "vec4 c = vec4(1.0);" :
        "float f = uv.x*uv.x + 3.0*uv.x*uv.y + 2.0*uv.y*uv.y;"
        "vec4 c = vec4(dFdx(f)*8.0, dFdy(f)*8.0,"
        "              gl_FrontFacing ? 0.75 : 0.25, 1.0);";
    char frag[1024];
    GLuint vs, fs, p;
    GLint ok;
    if (!reference && scene->builtins)
        expression =
            "float x = gl_Color.r * gl_TexCoord[0].x;"
            "float y = gl_SecondaryColor.g * gl_FogFragCoord;"
            "vec4 c = vec4(dFdx(x)*32.0, dFdy(y)*32.0, 0.75, 1.0);";
    if (!reference && scene->mixed)
        expression =
            "float f = uv.x*uv.x + 3.0*uv.x*uv.y + 2.0*uv.y*uv.y;"
            "vec4 c = vec4((dFdx(f) + dFdx(uv.x))*8.0,"
            "              (dFdy(f) + dFdy(uv.y))*8.0, 0.75, 1.0);";
    snprintf(frag, sizeof(frag),
        "#version 110\nvarying vec2 uv;\nvoid main() { %s %s %s }\n",
        expression, scene->mrt ?
            "gl_FragData[0] = c; gl_FragData[1] = c.bgra;" : "gl_FragColor = c;",
        scene->depth ? "gl_FragDepth = 0.2 + 0.3 * uv.x;" : "");
    vs = shader(GL_VERTEX_SHADER, vert);
    fs = shader(GL_FRAGMENT_SHADER, frag);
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
vertex(const struct scene *scene, GLfloat x, GLfloat y)
{
    GLfloat u = x / WIDTH, v = y / HEIGHT;
    GLfloat w = scene->perspective ? 1.0f / (1 + .5f*u + .25f*v) : 1;
    glTexCoord2f(u*w, v*w);
    glVertex4f((2*u - 1)*w, (2*v - 1)*w, 0, w);
}

static void
draw(const struct scene *scene)
{
    if (scene->tiny) {
        /* One covered pixel; every neighbor is a helper. The even-row
         * variant also checks flushing at a triangle's flat top. */
        const GLfloat dy = scene->tiny == 2 ? -1.0f : 0.0f;
        glBegin(GL_TRIANGLES);
        vertex(scene, 17.1f, 21.1f + dy);
        vertex(scene, 18.7f, 21.1f + dy);
        vertex(scene, 17.1f, 22.7f + dy);
        glEnd();
    } else {
        glBegin(GL_QUADS);
        vertex(scene, 0, 0);
        vertex(scene, scene->reverse ? 0 : WIDTH, scene->reverse ? HEIGHT : 0);
        vertex(scene, WIDTH, HEIGHT);
        vertex(scene, scene->reverse ? WIDTH : 0, scene->reverse ? 0 : HEIGHT);
        glEnd();
    }
}

static void
setup(const struct scene *scene)
{
    int x, y;
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_DEPTH_TEST);
    glStencilMask(~0u);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClearDepth(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (scene->stencil || scene->occluded) {
        glEnable(GL_SCISSOR_TEST);
        glClearStencil(1);
        glClearDepth(0);
        for (y = 0; y < HEIGHT; ++y)
            for (x = 0; x < WIDTH; ++x)
                if ((x + y) & 1) {
                    glScissor(x, y, 1, 1);
                    glClear(scene->stencil ? GL_STENCIL_BUFFER_BIT : GL_DEPTH_BUFFER_BIT);
                }
        glDisable(GL_SCISSOR_TEST);
        glClearDepth(1);
        if (scene->stencil) {
            glEnable(GL_STENCIL_TEST);
            glStencilFunc(GL_EQUAL, 1, ~0u);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        }
    }
    if (scene->occluded || scene->depth) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
    }
    if (scene->scissor) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(3, 5, WIDTH - 7, HEIGHT - 9);
    }
}

static double
coordinate(const struct scene *scene, double x, double y, int component)
{
    double u = (x + .5) / WIDTH, v = (y + .5) / HEIGHT;
    if (scene->perspective) {
        double q = 1 + .5*u + .25*v;
        u /= q;
        v /= q;
    }
    return component ? v : u;
}

static double
expression(const struct scene *scene, double x, double y)
{
    double u = coordinate(scene, x, y, 0), v = coordinate(scene, x, y, 1);
    return u*u + 3*u*v + 2*v*v;
}

static int
check(const struct scene *scene)
{
    GLubyte mask[WIDTH * HEIGHT][4], pixels[WIDTH * HEIGHT][4];
    GLfloat depths[WIDTH * HEIGHT];
    GLuint ref = program(scene, 1), test = program(scene, 0);
    GLuint fbo = 0, textures[2] = {0, 0};
    int x, y, target, covered = 0, failures = 0;
    if (!ref || !test) return 1;
    if (scene->mrt) {
        const GLenum buffers[2] = {GL_COLOR_ATTACHMENT0_EXT, GL_COLOR_ATTACHMENT1_EXT};
        glGenFramebuffersEXT(1, &fbo);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fbo);
        glGenTextures(2, textures);
        for (target = 0; target < 2; ++target) {
            glBindTexture(GL_TEXTURE_2D, textures[target]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, WIDTH, HEIGHT, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, buffers[target],
                                     GL_TEXTURE_2D, textures[target], 0);
        }
        glDrawBuffers(2, buffers);
        glReadBuffer(GL_COLOR_ATTACHMENT0_EXT);
        if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT)
            return 1;
    }
    setup(scene);
    glUseProgram(ref);
    draw(scene);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, mask);
    setup(scene);
    glUseProgram(test);
    draw(scene);
    if (scene->depth)
        glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_FLOAT, depths);
    for (target = 0; target < (scene->mrt ? 2 : 1); ++target) {
        if (scene->mrt) glReadBuffer(GL_COLOR_ATTACHMENT0_EXT + target);
        glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        for (y = 0; y < HEIGHT; ++y)
            for (x = 0; x < WIDTH; ++x) {
                int i = y*WIDTH + x, c;
                double expected[4];
                if (!mask[i][3]) {
                    if (pixels[i][0] || pixels[i][1] || pixels[i][2] || pixels[i][3])
                        ++failures;
                    continue;
                }
                ++covered;
                expected[0] = 8 * (expression(scene, (x & ~1) + 1, y) -
                                   expression(scene, x & ~1, y));
                expected[1] = 8 * (expression(scene, x, (y & ~1) + 1) -
                                   expression(scene, x, y & ~1));
                expected[2] = scene->reverse ? .25 : .75;
                expected[3] = 1;
                if (scene->builtins) {
                    expected[0] = 32 * (coordinate(scene, (x & ~1) + 1, y, 0) -
                                       coordinate(scene, x & ~1, y, 0));
                    expected[1] = 32 * (coordinate(scene, x, (y & ~1) + 1, 1) -
                                       coordinate(scene, x, y & ~1, 1));
                }
                if (scene->mixed) {
                    /* Direct input derivatives use analytic planes while
                     * computed expressions use spatial finite differences. */
                    const double q = 1 + .5*(x + .5)/WIDTH + .25*(y + .5)/HEIGHT;
                    const double u = coordinate(scene, x, y, 0);
                    const double v = coordinate(scene, x, y, 1);
                    expected[0] += 8 * (1 - .5*u) / (WIDTH*q);
                    expected[1] += 8 * (1 - .25*v) / (HEIGHT*q);
                }
                if (target) { double tmp = expected[0]; expected[0] = expected[2]; expected[2] = tmp; }
                for (c = 0; c < 4; ++c)
                    if (abs(pixels[i][c] - (int) (255*expected[c] + .5)) > 2) {
                        if (failures++ < 3)
                            fprintf(stderr, "%s pixel %d,%d component %d: %u vs %.3f\n",
                                    scene->name, x, y, c, pixels[i][c], 255*expected[c]);
                    }
                if (scene->depth) {
                    double u = (x + .5) / WIDTH, v = (y + .5) / HEIGHT;
                    if (scene->perspective) u /= 1 + .5*u + .25*v;
                    if (fabs(depths[i] - (.2 + .3*u)) > .0001) ++failures;
                }
            }
    }
    if (!covered || (scene->tiny && covered != 1)) ++failures;
    if (glGetError() != GL_NO_ERROR) ++failures;
    glUseProgram(0);
    glDeleteProgram(ref);
    glDeleteProgram(test);
    if (fbo) {
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
        glDeleteFramebuffersEXT(1, &fbo);
        glDeleteTextures(2, textures);
    }
    printf("%s: %d covered samples, %d failures\n", scene->name, covered, failures);
    return failures != 0;
}

static int
benchmark(int occluded)
{
    const struct scene scene = {"full"};
    GLuint p;
    int i;
    clock_t start;
    /* Refuse to time a backend that does not implement these derivatives. */
    if (check(&scene)) return 1;
    p = program(&scene, 0);
    if (!p) return 1;
    setup(&scene);
    if (occluded) {
        glClearDepth(0);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
    }
    glUseProgram(p);
    for (i = 0; i < 10; ++i) draw(&scene);
    glFinish();
    start = clock();
    for (i = 0; i < 1000; ++i) draw(&scene);
    glFinish();
    printf("quad frames=1000 width=%d height=%d occluded=%d cpu_ns_per_pixel=%.2f\n",
        WIDTH, HEIGHT, occluded, 1e9 * (clock() - start) /
        (CLOCKS_PER_SEC * 1000.0 * WIDTH * HEIGHT));
    glUseProgram(0);
    glDeleteProgram(p);
    return glGetError() != GL_NO_ERROR;
}

int main(int argc, char **argv)
{
    const struct scene scenes[] = {
        {"full"}, {"back-facing", 1},
        {"scissor", 0, 0, 0, 1}, {"stencil", 0, 0, 0, 0, 1},
        {"depth mask", 0, 0, 0, 0, 0, 1}, {"single pixel", 0, 1},
        {"single even-row pixel", 0, 2},
        {"perspective", 0, 0, 1}, {"depth output", 0, 0, 1, 0, 0, 0, 1},
        {"multiple outputs", 0, 0, 1, 0, 0, 0, 0, 1},
        {"built-in inputs", 0, 0, 1, 0, 0, 0, 0, 0, 1},
        {"mixed derivatives", 0, 0, 1, 0, 0, 0, 0, 0, 0, 1}
    };
    GLubyte framebuffer[WIDTH * HEIGHT * 4];
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
    unsigned i;
    int failed = 0;
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--bench") &&
                    strcmp(argv[1], "--bench-occluded"))) {
        fprintf(stderr, "Usage: %s [--bench | --bench-occluded]\n", argv[0]);
        return 1;
    }
    if (!ctx || !OSMesaMakeCurrent(ctx, framebuffer, GL_UNSIGNED_BYTE, WIDTH, HEIGHT))
        return 1;
    glViewport(0, 0, WIDTH, HEIGHT);
    glDisable(GL_DITHER);
    glColor4f(1, 0, 0, 1);
    glSecondaryColor3f(0, 1, 0);
    if (argc == 2) failed = benchmark(!strcmp(argv[1], "--bench-occluded"));
    else
        for (i = 0; i < sizeof(scenes) / sizeof(scenes[0]); ++i)
            failed |= check(scenes + i);
    OSMesaDestroyContext(ctx);
    return failed;
}
