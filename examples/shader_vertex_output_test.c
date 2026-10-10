/* SPDX-License-Identifier: MIT
 * Compare constant-output storage with expanded vertex results. A shared
 * program alternates current and array attributes, uniforms, front/back
 * colors, generic/built-in varyings, flat shading and clipped primitives.
 * Four disjoint draws inside each query change only client position memory:
 * clipping expansion must invalidate cached output strides without GL state
 * changes or an intervening readback to hide a stale emitter.
 * --batch compares packet execution with the scalar vertex interpreter.
 * --transforms compares resolved matrix/dot outputs with decoded packets.
 * --transform-outputs compares constant-output storage for those plans.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

#define WIDTH 43
#define HEIGHT 37
#define PIXELS (WIDTH * HEIGHT)

struct snapshot {
    GLfloat color[PIXELS][4];
    GLuint depth[PIXELS], samples;
};

static GLuint
make_program(unsigned arithmetic)
{
    const char *vertex[] = {
        "#version 110\nattribute vec4 shade; uniform vec4 tint; varying vec4 v;"
        "void main() { gl_Position=gl_Vertex; gl_FrontColor=gl_Color;"
        "gl_BackColor=gl_Color.bgra; gl_FrontSecondaryColor=shade;"
        "gl_BackSecondaryColor=shade.gbar; v=gl_MultiTexCoord0; gl_TexCoord[0]=tint; }",
        "#version 110\nattribute vec4 shade; uniform vec4 tint; uniform float gain;"
        "varying vec4 v; void main() { gl_Position=gl_Vertex;"
        "vec4 c=gl_Color*gain, s=shade*gain, t=gl_MultiTexCoord0*gain;"
        "gl_FrontColor=c; gl_BackColor=c.bgra; gl_FrontSecondaryColor=s;"
        "gl_BackSecondaryColor=s.gbar; v=t; gl_TexCoord[0]=tint; }",
        /* Read written outputs as well as inputs, temporaries and live
         * uniforms. Each register file has a different packet base address;
         * modifiers and repeated/permuted components must follow that base. */
        "#version 110\nattribute vec4 shade; uniform vec4 tint; uniform float gain;"
        "varying vec4 v; void main() { gl_Position=gl_Vertex; gl_TexCoord[0]=tint;"
        "gl_FrontColor=gl_Color*gain;"
        "vec4 t=-abs(gl_FrontColor.wzyx-gl_TexCoord[0]);"
        "gl_BackColor=(vec4(1.0)+t).bgra; gl_FrontSecondaryColor=shade*gain;"
        "gl_BackSecondaryColor=gl_FrontSecondaryColor.gbar;"
        "v=gl_MultiTexCoord0.yxwz*gain+t.zwwx*.125; }",
        /* Matrix products lower to dots or multiply/add chains. Exercise
         * both operand orders, mixed output components and output reads. */
        "#version 110\nattribute vec4 shade; uniform vec4 tint; uniform mat4 warp;"
        "varying vec4 v; void main() { gl_Position=ftransform();"
        "gl_FrontColor=warp*gl_Color; gl_BackColor=gl_FrontColor.bgra;"
        "gl_FrontSecondaryColor=vec4(mat3(warp)*shade.xyz,shade.w);"
        "gl_BackSecondaryColor=gl_FrontSecondaryColor.gbar;"
        "v=gl_MultiTexCoord0*warp; gl_TexCoord[0]=tint; }"
    };
    const char *fragment = "#version 110\nvarying vec4 v; void main() {"
        "gl_FragColor=gl_Color*0.375+vec4(gl_SecondaryColor.rgb,0.0)*0.125"
        "+v*0.25+gl_TexCoord[0]*0.125; }";
    GLuint program = glCreateProgram(), i;
    GLint ok;
    for (i = 0; i < 2; ++i) {
        GLuint shader = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        const char *source = i ? fragment : vertex[arithmetic];
        glShaderSource(shader, 1, &source, NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1024];
            glGetShaderInfoLog(shader, sizeof(log), NULL, log);
            fprintf(stderr, "compile: %s\n", log);
            glDeleteShader(shader);
            glDeleteProgram(program);
            return 0;
        }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glBindAttribLocation(program, 6, "shade");
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "link: %s\n", log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

static uint64_t
snapshot(struct snapshot *s)
{
    const void *fields[] = {s->color, s->depth, &s->samples};
    const size_t sizes[] = {sizeof(s->color), sizeof(s->depth), sizeof(s->samples)};
    uint64_t hash = UINT64_C(14695981039346656037);
    unsigned field;
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_FLOAT, s->color);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, s->depth);
    for (field = 0; field < 3; ++field) {
        const GLubyte *p = fields[field];
        size_t i;
        for (i = 0; i < sizes[field]; ++i) {
            hash ^= p[i];
            hash *= UINT64_C(1099511628211);
        }
    }
    return hash;
}

int main(int argc, char **argv)
{
    static const GLenum types[] = {GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT, GL_FLOAT};
    static const GLenum primitives[] = {GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_QUADS,
        GL_POLYGON, GL_TRIANGLES, GL_POINTS, GL_POINTS};
    static const unsigned counts[] = {6, 4, 4, 4, 3, 1, 2};
    static const unsigned corners[][6] = {{0,1,2,0,2,3}, {0,1,3,2}, {0,1,2,3},
        {0,1,2,3}, {0,1,2}, {0}, {0,1}};
    static const GLfloat xy[4][2] = {{-.8f,-.18f}, {.8f,-.18f}, {.8f,.18f}, {-.8f,.18f}};
    OSMesaContext contexts[2] = {NULL, NULL};
    void *buffers[2] = {NULL, NULL};
    struct snapshot *images = calloc(2, sizeof(*images));
    GLfloat positions[6][4], colors[6][4], shades[6][4], texcoords[6][4];
    GLuint programs[4] = {0, 0, 0, 0};
    FILE *trace = NULL;
    const char *disable = "OSMESA_DISABLE_VERTEX_OUTPUT_PLANS";
    unsigned enabled, type, kind, primitive, flat, face, arrays, special, cases = 0;
    int failed = 1, arg;
    unsigned programCount = 3;
    for (arg = 1; arg < argc; ++arg) {
        if (!strcmp(argv[arg], "--emit")) disable = "OSMESA_DISABLE_CONSTANT_VERTEX_EMIT";
        else if (!strcmp(argv[arg], "--batch")) disable = "OSMESA_DISABLE_FAST_VERTEX_BATCH";
        else if (!strcmp(argv[arg], "--transforms")) {
            disable = "OSMESA_DISABLE_VERTEX_TRANSFORMS";
            programCount = 4;
        }
        else if (!strcmp(argv[arg], "--transform-outputs")) {
            disable = "OSMESA_DISABLE_VERTEX_OUTPUT_PLANS";
            programCount = 4;
        }
        else if (!strcmp(argv[arg], "--stores")) disable = "OSMESA_DISABLE_VERTEX_STORE_PLANS";
        else if (!strcmp(argv[arg], "--native-batch")) disable = "OSMESA_DISABLE_NATIVE_VERTEX_BATCH";
        else if (!strcmp(argv[arg], "--viewport")) disable = "OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT";
        else if (!strcmp(argv[arg], "--snapshot") && arg + 1 < argc && !trace) {
            trace = fopen(argv[++arg], "wb");
            if (!trace) goto cleanup;
        } else goto cleanup;
    }
    if (!images) goto cleanup;
    contexts[0] = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, NULL);
    contexts[1] = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, contexts[0]);
    for (enabled = 0; enabled < 2; ++enabled) {
        buffers[enabled] = malloc(PIXELS * 4 * sizeof(GLfloat));
        if (!contexts[enabled] || !buffers[enabled] ||
            !OSMesaMakeCurrent(contexts[enabled], buffers[enabled], GL_FLOAT, WIDTH, HEIGHT))
            goto cleanup;
        glViewport(0, 0, WIDTH, HEIGHT);
        glDisable(GL_DITHER);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_ALWAYS);
        glEnable(GL_LIGHTING);
        glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, GL_TRUE);
        glEnable(GL_VERTEX_PROGRAM_TWO_SIDE_ARB);
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(4, GL_FLOAT, 0, positions);
        glColorPointer(4, GL_FLOAT, 0, colors);
        glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, 0, shades);
        glTexCoordPointer(4, GL_FLOAT, 0, texcoords);
        glClearColor(.03f, .05f, .07f, .09f);
    }
    for (kind = 0; kind < programCount; ++kind) {
        programs[kind] = make_program(kind);
        if (!programs[kind]) goto cleanup;
    }
    for (type = 0; type < 3; ++type)
    for (kind = 0; kind < programCount; ++kind)
    /* Include scalar-only batches in the transform comparisons. Their
     * arithmetic may differ from packets even with constant attributes. */
    for (primitive = 0; primitive < (programCount == 4 ? 7u : 4u); ++primitive)
    for (flat = 0; flat < 2; ++flat)
    for (face = 0; face < 2; ++face)
    for (special = 0; special < 3; ++special)
    for (arrays = 0; arrays < 8; ++arrays) {
        const GLuint program = programs[kind];
        GLfloat color[4] = {.25f + .03125f*arrays, .5f, .75f, .875f};
        GLfloat shade[4] = {.5f, .25f, .125f + .0625f*arrays, .75f};
        GLfloat texcoord[4] = {.125f, .375f, .5f, .25f};
        GLfloat tint[4] = {.03125f*arrays, .25f*face, .125f*flat, .5f};
        unsigned i, c;
        if (kind == 3 && special == 0)
            for (c = 0; c < 4; ++c) color[c] = texcoord[c] = 1.0f;
        if (special == 1) {
            color[0] = -0.0f;
            shade[1] = -0.0f;
            texcoord[2] = -0.0f;
        } else if (special == 2) {
            /* Constant back colors still undergo the original clipping
             * arithmetic: infinity minus itself is not an identity copy. */
            color[0] = INFINITY;
            shade[1] = -INFINITY;
            texcoord[2] = INFINITY;
        }
        for (i = 0; i < 6; ++i)
            for (c = 0; c < 4; ++c) {
                colors[i][c] = color[c] + .015625f*i;
                shades[i][c] = shade[c] + .03125f*i;
                texcoords[i][c] = texcoord[c] + .0625f*i;
            }
        for (enabled = 0; enabled < 2; ++enabled) {
            GLuint query;
            unsigned band;
            uint64_t hash;
#ifdef _WIN32
            _putenv_s(disable, enabled ? "0" : "1");
#else
            setenv(disable, enabled ? "0" : "1", 1);
#endif
            if (!OSMesaMakeCurrent(contexts[enabled], buffers[enabled], types[type], WIDTH, HEIGHT))
                goto cleanup;
            glUseProgram(program);
            glUniform4fv(glGetUniformLocation(program, "tint"), 1, tint);
            glUniform1f(glGetUniformLocation(program, "gain"), .5f + .125f*arrays);
            if (kind == 3) {
                /* Short attributes supply zero XYZ and unit W defaults;
                 * alternating shared contexts must bind their own arrays. */
                glVertexAttribPointer(6, 1 + arrays % 4, GL_FLOAT, GL_FALSE,
                                      sizeof(shades[0]), shades);
                glTexCoordPointer(1 + arrays % 4, GL_FLOAT,
                                  sizeof(texcoords[0]), texcoords);
            } else {
                glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, 0, shades);
                glTexCoordPointer(4, GL_FLOAT, 0, texcoords);
            }
            glShadeModel(flat ? GL_FLAT : GL_SMOOTH);
            glFrontFace(face ? GL_CW : GL_CCW);
            if (arrays & 1) glEnableClientState(GL_COLOR_ARRAY);
            else glDisableClientState(GL_COLOR_ARRAY);
            if (arrays & 2) glEnableVertexAttribArray(6);
            else glDisableVertexAttribArray(6);
            if (arrays & 4) glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            else glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            glColor4fv(color);
            glVertexAttrib4fv(6, shade);
            glMultiTexCoord4fv(GL_TEXTURE0, texcoord);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            glGenQueries(1, &query);
            glBeginQuery(GL_SAMPLES_PASSED, query);
            for (band = 0; band < 4; ++band) {
                if (kind == 3) {
                    GLfloat warp[16] = {
                        .125f, .0625f, .03125f, .25f,
                        .25f, .125f, .0625f, .03125f,
                        .03125f, .25f, .125f, .0625f,
                        .0625f, .03125f, .25f, .125f
                    };
                    /* Refresh coefficients without rebuilding the program.
                     * These large cancelling terms also distinguish a
                     * balanced DP4 from a left-associated component sum. */
                    if (band == 1) {
                        warp[0] = 33554432.0f; warp[1] = 1.0f;
                        warp[2] = -33554432.0f; warp[3] = 1.0f;
                    }
                    warp[5] += .03125f * (band + arrays);
                    glUniformMatrix4fv(glGetUniformLocation(program, "warp"),
                                       1, GL_FALSE, warp);
                    glMatrixMode(GL_MODELVIEW);
                    glLoadIdentity();
                    glTranslatef(.0078125f * band, -.00390625f * arrays, .015625f);
                }
                for (i = 0; i < counts[primitive]; ++i) {
                    const unsigned corner = corners[primitive][i];
                    const GLfloat w = .625f + .125f*i;
                    const GLfloat x = xy[corner][0] * (band & 1 ? 2 : 1);
                    positions[i][0] = (x + (band == 2 && special == 1 ? 3 : 0))*w;
                    positions[i][1] = (xy[corner][1] - .75f + .5f*band)*w;
                    positions[i][2] = (-.375f + .0625f*i)*w;
                    positions[i][3] = w;
                }
                glDrawArrays(primitives[primitive], 0, counts[primitive]);
            }
            glEndQuery(GL_SAMPLES_PASSED);
            glGetQueryObjectuiv(query, GL_QUERY_RESULT, &images[enabled].samples);
            glDeleteQueries(1, &query);
            hash = snapshot(images + enabled);
            if (trace && fwrite(&hash, sizeof(hash), 1, trace) != 1) goto cleanup;
            if (glGetError() != GL_NO_ERROR || !images[enabled].samples) {
                fprintf(stderr, "case %u plan %u: no samples or GL error\n", cases, enabled);
                goto cleanup;
            }
        }
        if (memcmp(images[0].color, images[1].color, sizeof(images[0].color)) ||
            memcmp(images[0].depth, images[1].depth, sizeof(images[0].depth)) ||
            images[0].samples != images[1].samples) {
            fprintf(stderr, "case %u: type %u arithmetic %u primitive %u flat %u face %u special %u arrays %u\n",
                    cases, type, kind, primitive, flat, face, special, arrays);
            goto cleanup;
        }
        ++cases;
    }
    printf("%s: %u paired four-draw snapshots matched\n", disable, cases);
    failed = 0;
cleanup:
    for (enabled = 0; enabled < 2; ++enabled)
        if (contexts[enabled] && buffers[enabled] &&
            OSMesaMakeCurrent(contexts[enabled], buffers[enabled], GL_FLOAT, WIDTH, HEIGHT))
            glUseProgram(0);
    if (OSMesaGetCurrentContext()) {
        for (kind = 0; kind < programCount; ++kind)
            glDeleteProgram(programs[kind]);
    }
    OSMesaMakeCurrent(NULL, NULL, 0, 0, 0);
    if (contexts[1]) OSMesaDestroyContext(contexts[1]);
    if (contexts[0]) OSMesaDestroyContext(contexts[0]);
    free(buffers[0]); free(buffers[1]); free(images);
    if (trace && fclose(trace)) failed = 1;
    return failed;
}
