/* SPDX-License-Identifier: MIT
 * Compare batch-local input plans with packet-by-packet vertex gathering.
 * Reuse a shared program while array formats, current values and uniform
 * input demand change. Check exact colors/depth and independent coverage.
 * With --outputs, compare constant-output storage instead of input plans.
 * --stores checks packet output bindings, including partial vector outputs
 * with --partial. Point size stays disabled, so coverage is independent.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

#define WIDTH 128
#define HEIGHT 64
#define PIXELS (WIDTH * HEIGHT)

struct snapshot {
    GLfloat color[PIXELS][4], depth[PIXELS];
    GLuint samples;
};

static GLuint
make_program(GLboolean partial)
{
    const char *sources[] = {
        "#version 110\nattribute vec4 a, b; uniform float choice, gain, fixedPosition;"
        "varying vec4 v; void main() {"
        "if (fixedPosition>0.0) gl_Position=vec4(0.0,0.0,0.0,1.0);"
        "else gl_Position=gl_Vertex;"
        "vec4 q=vec4(0.25,0.5,0.75,1.0);"
        "if (choice<1.0) q=a; else if (choice<2.0) q=b;"
        "else if (choice<3.0) q=a*0.5+b*0.25;"
        "v=q*gain+gl_Color*0.125;"
        "if (q.x==0.0 && 1.0/q.x<0.0) v.z=0.875;",
        "#version 110\nvarying vec4 v; void main() { gl_FragColor=v; }"
    };
    GLuint program = glCreateProgram(), i;
    GLint ok;
    for (i = 0; i < 2; ++i) {
        GLuint shader = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        const char *vertex[] = {sources[0], partial ?
            "gl_PointSize=gl_Vertex.w*gain+1.0; gl_FogFragCoord=a.x*gain;"
            "gl_TexCoord[7].x=a.x*gain; }" : "}"};
        glShaderSource(shader, i ? 1 : 2, i ? sources + i : vertex, NULL);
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
    glBindAttribLocation(program, 6, "a");
    glBindAttribLocation(program, 7, "b");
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
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_FLOAT, s->depth);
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
    static const unsigned counts[] = {1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17,
                                     63, 64, 65, 1023, 1024, 1025, 4099};
    OSMesaContext contexts[2] = {NULL, NULL};
    GLfloat *buffers[2] = {NULL, NULL};
    struct snapshot *images = calloc(2, sizeof(*images));
    GLfloat *positions = NULL, *a = NULL, *b = NULL;
    GLuint *indices = NULL, program = 0;
    FILE *trace = NULL;
    unsigned config, batch, enabled, i, c, draws = 0;
    int failed = 1;
    GLboolean partial = GL_FALSE;
    const char *disable = "OSMESA_DISABLE_VERTEX_INPUT_PLANS";
    for (i = 1; i < (unsigned) argc; ++i) {
        if (!strcmp(argv[i], "--outputs"))
            disable = "OSMESA_DISABLE_VERTEX_OUTPUT_PLANS";
        else if (!strcmp(argv[i], "--emit"))
            disable = "OSMESA_DISABLE_CONSTANT_VERTEX_EMIT";
        else if (!strcmp(argv[i], "--stores"))
            disable = "OSMESA_DISABLE_VERTEX_STORE_PLANS";
        else if (!strcmp(argv[i], "--native-batch"))
            disable = "OSMESA_DISABLE_NATIVE_VERTEX_BATCH";
        else if (!strcmp(argv[i], "--viewport"))
            disable = "OSMESA_DISABLE_VIEWPORT_VERTEX_EMIT";
        else if (!strcmp(argv[i], "--partial"))
            partial = GL_TRUE;
        else if (!strcmp(argv[i], "--snapshot") && i + 1 < (unsigned) argc && !trace) {
            trace = fopen(argv[++i], "wb");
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
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_ALWAYS);
        glPointSize(1);
        glEnableClientState(GL_VERTEX_ARRAY);
        glClearColor(0, 0, 0, 0);
    }
    program = make_program(partial);
    if (!program) goto cleanup;
    for (config = 0; config < 16; ++config) {
        const unsigned mode = config % 4;
        const unsigned sizeA = 1 + config / 4, sizeB = 1 + (sizeA % 4);
        const unsigned sizeP = 2 + config % 3;
        const unsigned strideA = sizeA + (config & 1 ? 3 : 0);
        const unsigned strideB = sizeB + (config & 2 ? 2 : 0);
        for (batch = 0; batch < sizeof(counts)/sizeof(counts[0]); ++batch) {
            const unsigned count = counts[batch];
            const unsigned choice = (config + batch) % 4;
            const GLfloat gain = .25f + .125f*(batch % 4);
            const GLfloat currentA[4] = {-0.0f, .25f + .0625f*batch, .5f, .75f};
            const GLfloat currentB[4] = {.125f*(batch % 4), .375f, -.125f, 1};
            positions = malloc(count * sizeP * sizeof(*positions));
            /* A client array need not include padding after its last
             * element. Keep the last short vector at the allocation end. */
            a = malloc(((count - 1) * strideA + sizeA) * sizeof(*a));
            b = malloc(((count - 1) * strideB + sizeB) * sizeof(*b));
            indices = malloc(count * sizeof(*indices));
            if (!positions || !a || !b || !indices) goto cleanup;
            for (i = 0; i < count; ++i) {
                const GLfloat w = sizeP == 4 ? .5f + .25f*(i % 3) : 1;
                positions[i*sizeP] = (((2*(i % WIDTH)+1)/(GLfloat) WIDTH)-1)*w;
                positions[i*sizeP+1] = (((2*(i / WIDTH)+1)/(GLfloat) HEIGHT)-1)*w;
                if (sizeP >= 3) positions[i*sizeP+2] = (.125f*(i % 4)-.25f)*w;
                if (sizeP == 4) positions[i*sizeP+3] = w;
                for (c = 0; c < (i + 1 < count ? strideA : sizeA); ++c)
                    a[i*strideA+c] = c < sizeA ? ((i*3+c+batch)%17)*.0625f : -99;
                for (c = 0; c < (i + 1 < count ? strideB : sizeB); ++c)
                    b[i*strideB+c] = c < sizeB ? ((i*5+c+config)%19)*.03125f : -99;
                if (i % 7 == 0) a[i*strideA] = -0.0f;
                indices[i] = (i*13+7)%count;
            }
            for (enabled = 0; enabled < 2; ++enabled) {
                GLuint query;
                uint64_t hash;
                /* Adapters are context-local even when compiled code is
                 * shared. Set the switch before either adapter is created. */
#ifdef _WIN32
                _putenv_s(disable, enabled ? "0" : "1");
#else
                setenv(disable, enabled ? "0" : "1", 1);
#endif
                if (!OSMesaMakeCurrent(contexts[enabled], buffers[enabled], GL_FLOAT, WIDTH, HEIGHT))
                    goto cleanup;
                glUseProgram(program);
                glUniform1f(glGetUniformLocation(program, "choice"), (GLfloat) choice);
                glUniform1f(glGetUniformLocation(program, "gain"), gain);
                glUniform1f(glGetUniformLocation(program, "fixedPosition"),
                            mode == 0 && batch % 3 == 0 ? 1 : 0);
                glColor4f(.125f*batch, .25f, .5f, 1);
                glVertexPointer(sizeP, GL_FLOAT, 0, positions);
                glVertexAttribPointer(6, sizeA, GL_FLOAT, GL_FALSE, strideA*sizeof(GLfloat), a);
                glVertexAttribPointer(7, sizeB, GL_FLOAT, GL_FALSE, strideB*sizeof(GLfloat), b);
                if (mode & 1) glEnableVertexAttribArray(6);
                else glDisableVertexAttribArray(6);
                if (mode & 2) glEnableVertexAttribArray(7);
                else glDisableVertexAttribArray(7);
                glVertexAttrib4fv(6, currentA);
                glVertexAttrib4fv(7, currentB);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                glGenQueries(1, &query);
                glBeginQuery(GL_SAMPLES_PASSED, query);
                if (batch & 1) glDrawElements(GL_POINTS, count, GL_UNSIGNED_INT, indices);
                else glDrawArrays(GL_POINTS, 0, count);
                glEndQuery(GL_SAMPLES_PASSED);
                glGetQueryObjectuiv(query, GL_QUERY_RESULT, &images[enabled].samples);
                glDeleteQueries(1, &query);
                hash = snapshot(images + enabled);
                if (trace && fwrite(&hash, sizeof(hash), 1, trace) != 1) goto cleanup;
                if (glGetError() != GL_NO_ERROR || images[enabled].samples != count) {
                    fprintf(stderr, "config %u count %u plan %u: samples %u or GL error\n",
                            config, count, enabled, images[enabled].samples);
                    goto cleanup;
                }
            }
            if (memcmp(images[0].color, images[1].color, sizeof(images[0].color)) ||
                memcmp(images[0].depth, images[1].depth, sizeof(images[0].depth))) {
                fprintf(stderr, "config %u count %u choice %u: %s mismatch\n", config, count, choice, disable);
                goto cleanup;
            }
            ++draws;
            free(positions); positions = NULL;
            free(a); a = NULL;
            free(b); b = NULL;
            free(indices); indices = NULL;
        }
    }
    printf("%s: %u draw pairs matched\n", disable, draws);
    failed = 0;
cleanup:
    for (enabled = 0; enabled < 2; ++enabled)
        if (contexts[enabled] && buffers[enabled] &&
            OSMesaMakeCurrent(contexts[enabled], buffers[enabled], GL_FLOAT, WIDTH, HEIGHT))
            glUseProgram(0);
    if (OSMesaGetCurrentContext()) glDeleteProgram(program);
    OSMesaMakeCurrent(NULL, NULL, 0, 0, 0);
    if (contexts[1]) OSMesaDestroyContext(contexts[1]);
    if (contexts[0]) OSMesaDestroyContext(contexts[0]);
    free(buffers[0]); free(buffers[1]); free(images);
    free(positions); free(a); free(b); free(indices);
    if (trace && fclose(trace)) failed = 1;
    return failed;
}
