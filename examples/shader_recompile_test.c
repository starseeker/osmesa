/* SPDX-License-Identifier: MIT
 * Recompile the same attached shader objects, retaining old executables
 * until each of two sharing programs is relinked. Check uniform interfaces
 * and rendered color, depth and coverage against independent expectations.
 */
#define GL_GLEXT_PROTOTYPES
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

#define WIDTH 32
#define HEIGHT 16
#define PIXELS (WIDTH * HEIGHT)

static const char *vertices[] = {
    "void main() { gl_Position=gl_Vertex; gl_FrontColor=gl_Color; }",
    "attribute vec4 offset; uniform float gain; varying vec4 tint;"
    "void main() { gl_Position=gl_Vertex+offset; tint=gl_Color*gain; }",
    "void main() { gl_Position=gl_Vertex; gl_Position.xy*=0.5;"
    "gl_FrontColor=gl_Color.bgra; }",
    "uniform vec2 gain; void main() { gl_Position=gl_Vertex;"
    "gl_Position.xy*=gain; gl_FrontColor=gl_Color; }",
    "attribute vec2 offset; varying vec2 tint;"
    "void main() { gl_Position=gl_Vertex; gl_Position.xy+=offset;"
    "tint=vec2(0.5); }",
    "void main() { gl_Position=gl_Vertex; }"
};
static const char *fragments[] = {
    "void main() { gl_FragColor=gl_Color; }",
    "uniform vec4 shade; varying vec4 tint;"
    "void main() { gl_FragColor=tint*shade; gl_FragDepth=0.25; }",
    "void main() { if (gl_FragCoord.x>=16.0) discard; gl_FragColor=gl_Color; }",
    "uniform sampler2D tex; void main() { gl_FragColor=texture2D(tex,vec2(0.5)); }",
    "varying vec2 tint; void main() { gl_FragColor=vec4(tint,0.25,1.0); }",
    "uniform vec4 shade; void main() { gl_FragColor=shade; }"
};

static int
compile(GLuint shader, const char *source, int expected)
{
    GLint ok, length;
    char log[1024];
    if (source) {
        const char *strings[] = {"#version 110\n", source};
        glShaderSource(shader, 2, strings, NULL);
    }
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    if (ok != expected || (!expected && length <= 1)) {
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "compile status %d, expected %d: %s\n", ok, expected, log);
        return 0;
    }
    return glGetError() == GL_NO_ERROR;
}

static int
link(GLuint program)
{
    GLint ok;
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "link: %s\n", log);
    }
    return ok;
}

static int
check_uniforms(GLuint program, unsigned version, int newlyLinked)
{
    GLint count, i;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &count);
    if (count != (version == 1 || version == 3 ? 2 : version == 5 ? 1 : 0)) {
        fprintf(stderr, "version %u: unexpected uniform count %d\n", version, count);
        return 0;
    }
    for (i = 0; i < count; ++i) {
        char name[64];
        GLint size, location;
        GLenum type, want;
        GLfloat values[4] = {0, 0, 0, 0};
        glGetActiveUniform(program, i, sizeof(name), NULL, &size, &type, name);
        if (!strcmp(name, "gain")) want = version == 1 ? GL_FLOAT : GL_FLOAT_VEC2;
        else if (!strcmp(name, "shade") && (version == 1 || version == 5)) want = GL_FLOAT_VEC4;
        else if (!strcmp(name, "tex") && version == 3) want = GL_SAMPLER_2D;
        else return 0;
        location = glGetUniformLocation(program, name);
        if (type != want || size != 1 || location < 0) return 0;
        if (newlyLinked) {
            glGetUniformfv(program, location, values);
            if (values[0] || values[1] || values[2] || values[3]) return 0;
        }
    }
    if ((version == 1 || version == 4) &&
        glGetAttribLocation(program, "offset") != 3) return 0;
    return glGetError() == GL_NO_ERROR;
}

static int
draw(GLuint program, unsigned version)
{
    static const GLubyte colors[][4] = {
        {191, 128, 64, 255}, {48, 64, 16, 128}, {64, 128, 191, 255},
        {32, 96, 160, 255}, {128, 128, 64, 255}, {64, 128, 191, 255}
    };
    GLubyte image[PIXELS][4];
    GLfloat depth[PIXELS];
    GLuint query, samples, covered = 0;
    unsigned x, y, c;
    if (!check_uniforms(program, version, 0)) return 0;
    if (version == 1) {
        glUniform1f(glGetUniformLocation(program, "gain"), .5f);
        glUniform4f(glGetUniformLocation(program, "shade"), .5f, 1, .5f, 1);
        glVertexAttrib4f(3, .5f, 0, 0, 0);
    } else if (version == 3) {
        glUniform2f(glGetUniformLocation(program, "gain"), .5f, 1);
        glUniform1i(glGetUniformLocation(program, "tex"), 0);
    } else if (version == 4) glVertexAttrib4f(3, 0, .5f, 0, 0);
    else if (version == 5)
        glUniform4f(glGetUniformLocation(program, "shade"), .25f, .5f, .75f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glGenQueries(1, &query);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    glColor4f(.75f, .5f, .25f, 1);
    glBegin(GL_QUADS);
    glVertex2f(-1, -1); glVertex2f(1, -1);
    glVertex2f(1, 1); glVertex2f(-1, 1);
    glEnd();
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &samples);
    glDeleteQueries(1, &query);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, image);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    if (glGetError() != GL_NO_ERROR) return 0;
    for (y = 0; y < HEIGHT; ++y) {
        for (x = 0; x < WIDTH; ++x) {
            const int inside = version == 1 ? x >= WIDTH/4 :
                version == 2 ? x >= WIDTH/4 && x < WIDTH/2 &&
                               y >= HEIGHT/4 && y < 3*HEIGHT/4 :
                version == 3 ? x >= WIDTH/4 && x < 3*WIDTH/4 :
                version == 4 ? y >= HEIGHT/4 : 1;
            const GLfloat z = inside ? (version == 1 ? .25f : .5f) : 1;
            covered += inside;
            for (c = 0; c < 4; ++c) {
                const int want = inside ? colors[version][c] : 0;
                if (abs((int) image[y*WIDTH+x][c] - want) > 1) {
                    fprintf(stderr, "version %u pixel %u,%u component %u: %u, expected %d\n",
                            version, x, y, c, image[y*WIDTH+x][c], want);
                    return 0;
                }
            }
            if (fabsf(depth[y*WIDTH+x] - z) > .000001f) {
                fprintf(stderr, "version %u pixel %u,%u depth %g, expected %g\n",
                        version, x, y, depth[y*WIDTH+x], z);
                return 0;
            }
        }
    }
    if (samples != covered) {
        fprintf(stderr, "version %u samples %u, expected %u\n", version, samples, covered);
        return 0;
    }
    return 1;
}

static int
check_both(OSMesaContext contexts[2], GLubyte buffers[2][PIXELS*4],
           const GLuint programs[2], const unsigned versions[2])
{
    unsigned i;
    for (i = 0; i < 2; ++i) {
        if (!OSMesaMakeCurrent(contexts[i], buffers[i], GL_UNSIGNED_BYTE, WIDTH, HEIGHT) ||
            !draw(programs[i], versions[i])) return 0;
    }
    return 1;
}

int main(void)
{
    OSMesaContext contexts[2] = {NULL, NULL};
    GLubyte buffers[2][PIXELS*4];
    const GLubyte texel[4] = {32, 96, 160, 255};
    GLuint programs[2] = {0, 0}, shaders[2] = {0, 0}, texture = 0;
    unsigned versions[2] = {0, 0}, i, step;
    int failed = 1;
    contexts[0] = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, NULL);
    contexts[1] = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, contexts[0]);
    if (!contexts[0] || !contexts[1] ||
        !OSMesaMakeCurrent(contexts[0], buffers[0], GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
    shaders[0] = glCreateShader(GL_VERTEX_SHADER);
    shaders[1] = glCreateShader(GL_FRAGMENT_SHADER);
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, texel);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    if (!compile(shaders[0], vertices[0], 1) || !compile(shaders[1], fragments[0], 1)) goto cleanup;
    for (i = 0; i < 2; ++i) {
        if (!OSMesaMakeCurrent(contexts[i], buffers[i], GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
        glViewport(0, 0, WIDTH, HEIGHT);
        glDisable(GL_DITHER);
        glEnable(GL_DEPTH_TEST);
        glClearColor(0, 0, 0, 0);
        glBindTexture(GL_TEXTURE_2D, texture);
        programs[i] = glCreateProgram();
        glAttachShader(programs[i], shaders[0]);
        glAttachShader(programs[i], shaders[1]);
        glBindAttribLocation(programs[i], 3, "offset");
        if (!link(programs[i])) goto cleanup;
        glUseProgram(programs[i]);
    }
    if (!check_both(contexts, buffers, programs, versions)) goto cleanup;
    for (step = 1; step <= 12; ++step) {
        const unsigned version = step % 6;
        if (step == 3) {
            /* Failure changes shader status/logs, not an already linked
             * program. Recovery must also drop any partial compiler state. */
            const char *invalid = "uniform vec4 broken; void main() { gl_FragColor=missing; }";
            GLuint rejected;
            GLint ok;
            if (!compile(shaders[1], invalid, 0) ||
                !check_both(contexts, buffers, programs, versions)) goto cleanup;
            rejected = glCreateProgram();
            glAttachShader(rejected, shaders[0]);
            glAttachShader(rejected, shaders[1]);
            glLinkProgram(rejected);
            glGetProgramiv(rejected, GL_LINK_STATUS, &ok);
            glDeleteProgram(rejected);
            if (ok) goto cleanup;
        }
        if (!compile(shaders[0], vertices[version], 1) ||
            !compile(shaders[1], fragments[version], 1) ||
            !compile(shaders[0], NULL, 1) || !compile(shaders[1], NULL, 1) ||
            !check_both(contexts, buffers, programs, versions)) goto cleanup;
        for (i = 0; i < 2; ++i) {
            /* Relinking the bound program takes effect without UseProgram;
             * the other program still owns its old executable and uniforms. */
            if (!OSMesaMakeCurrent(contexts[i], buffers[i], GL_UNSIGNED_BYTE, WIDTH, HEIGHT) ||
                !link(programs[i]) || !check_uniforms(programs[i], version, 1)) goto cleanup;
            versions[i] = version;
            if (!check_both(contexts, buffers, programs, versions)) goto cleanup;
        }
    }
    failed = 0;
cleanup:
    for (i = 0; i < 2; ++i) {
        if (contexts[i] && OSMesaMakeCurrent(contexts[i], buffers[i], GL_UNSIGNED_BYTE, WIDTH, HEIGHT))
            glUseProgram(0);
    }
    if (OSMesaGetCurrentContext()) {
        glDeleteProgram(programs[0]); glDeleteProgram(programs[1]);
        glDeleteShader(shaders[0]); glDeleteShader(shaders[1]);
        glDeleteTextures(1, &texture);
    }
    OSMesaMakeCurrent(NULL, NULL, 0, 0, 0);
    if (contexts[1]) OSMesaDestroyContext(contexts[1]);
    if (contexts[0]) OSMesaDestroyContext(contexts[0]);
    if (!failed) puts("Shader recompilation, recovery and independent linked executables passed");
    return failed;
}
