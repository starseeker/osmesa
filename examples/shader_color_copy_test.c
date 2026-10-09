/* SPDX-License-Identifier: MIT
 * Compare primary-color passthrough with the established float adapter,
 * or compare color-only triangle setup with the general setup (--setup),
 * or batch validation with per-span validation (--batch).
 * --automatic compares automatic kernel selection with the decoded VM.
 * Snapshot every draw so later overdraw cannot hide a mismatch. Reuse and
 * relink the same program across accepted and rejected output contracts.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#if defined(__SSE__) || defined(_M_X64) || \
    (defined(_MSC_VER) && defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define TEST_SSE_ROUNDING 1
#else
#define TEST_SSE_ROUNDING 0
#endif

#define WIDTH 67
#define HEIGHT 49
#define PIXELS (WIDTH * HEIGHT)
#define DRAWS 8

enum test_case {
    SMOOTH, FLAT, BLEND, MASKED, DEPTH, LOGIC, ALPHA_GREATER, ALPHA_EQUAL,
    POINTS, LINES, POINT_COVERAGE, LINE_COVERAGE, POLYGON_COVERAGE,
    SHADER_DEPTH, DISCARD, UNIFORM, RESTORED, DEAD_INPUTS, PIXELS_DRAW, PIXELS_UNIFORM, PIXELS_COPY,
    BITMAP, FOG, ROUND_UP, ROUND_DOWN, ROUND_ZERO, ROUND_SSE,
    ROUND_BATCH, ROUND_PIXELS, BUFFER_BATCH, CASES
};
static const char *names[CASES] = {
    "smooth", "flat", "blend", "masked", "depth", "logic",
    "alpha greater", "alpha equal", "points", "lines", "point coverage",
    "line coverage", "polygon coverage", "shader depth", "discard",
    "uniform", "restored copy", "dead inputs", "draw pixels", "uniform pixels", "copy pixels", "bitmap", "ARB fog",
    "round upward", "round downward", "round toward zero", "independent SSE rounding",
    "rounding between batches", "rounding between geometry and pixels", "buffer type between batches"
};

struct snapshot {
    GLfloat rgba[PIXELS][4];
    GLuint depth[PIXELS], samples;
    GLubyte stencil[PIXELS];
};

static int
link_program(GLuint p, GLuint *vertexShader, GLuint *fragmentShader, int test)
{
    GLuint vs, fs;
    const char *vertex = test == DEAD_INPUTS ?
        "#version 110\nvarying vec4 unused; void main() { gl_Position=gl_Vertex;"
        "gl_FrontColor=gl_Color; gl_BackColor=gl_Color.bgra;"
        "gl_FrontSecondaryColor=gl_SecondaryColor; gl_BackSecondaryColor=gl_SecondaryColor;"
        "gl_FogFragCoord=0.4; gl_TexCoord[0]=gl_MultiTexCoord0; unused=gl_MultiTexCoord1; }" :
        "#version 110\nvoid main() { gl_Position=gl_Vertex;"
        "gl_FrontColor=gl_Color; gl_BackColor=gl_Color.bgra; }";
    const char *extra = test == SHADER_DEPTH ? "gl_FragDepth=0.35;" :
        test == DISCARD ? "if (gl_FragCoord.x > 31.0) discard;" :
        test == UNIFORM || test == PIXELS_UNIFORM ? "gl_FragColor.rb *= gain;" : "";
    char fragment[512], log[2048];
    const GLchar *source = fragment;
    GLint ok;
    /* Keep both shader objects as their source and output contracts change.
     * Recompilation and relinking must discard every previous copy proof. */
    if (!*vertexShader) {
        *vertexShader = glCreateShader(GL_VERTEX_SHADER);
        *fragmentShader = glCreateShader(GL_FRAGMENT_SHADER);
        glAttachShader(p, *vertexShader);
        glAttachShader(p, *fragmentShader);
    }
    vs = *vertexShader;
    fs = *fragmentShader;
    snprintf(fragment, sizeof(fragment),
        "#version 110\nuniform float gain;"
        "void main() { gl_FragColor=gl_Color; %s }", extra);
    if (test == DEAD_INPUTS) {
        /* The compiled output proof can remove these input dependencies
         * even while the original program's input metadata retains them. */
        source = "#version 110\nvarying vec4 unused; void main() {"
            "gl_FragColor=unused+gl_SecondaryColor+vec4(gl_FogFragCoord)+gl_TexCoord[0];"
            "gl_FragColor=gl_Color; }";
    }
    glShaderSource(vs, 1, &vertex, NULL);
    glCompileShader(vs);
    glGetShaderiv(vs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(vs, sizeof(log), NULL, log);
        fprintf(stderr, "vertex compile: %s\n", log);
        return 0;
    }
    glShaderSource(fs, 1, &source, NULL);
    glCompileShader(fs);
    glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(fs, sizeof(log), NULL, log);
        fprintf(stderr, "fragment compile: %s\n", log);
        return 0;
    }
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "link: %s\n", log);
    }
    return ok;
}

static void
state(int test)
{
    GLubyte stipple[128];
    unsigned i;
    const GLenum enables[] = {GL_BLEND, GL_ALPHA_TEST, GL_SCISSOR_TEST,
        GL_STENCIL_TEST, GL_POLYGON_STIPPLE, GL_DEPTH_TEST, GL_COLOR_LOGIC_OP,
        GL_POINT_SMOOTH, GL_LINE_SMOOTH, GL_POLYGON_SMOOTH, GL_FOG,
        GL_FRAGMENT_PROGRAM_ARB};
    for (i = 0; i < sizeof(enables)/sizeof(enables[0]); ++i) glDisable(enables[i]);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glShadeModel(test == FLAT ? GL_FLAT : GL_SMOOTH);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(~0u);
    glClearColor(.03f, .05f, .07f, .09f);
    glClearDepth(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (test == BLEND) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
    }
    if (test == MASKED) {
        glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
        glEnable(GL_SCISSOR_TEST);
        glScissor(3, 5, WIDTH-9, HEIGHT-11);
        glEnable(GL_POLYGON_STIPPLE);
        for (i = 0; i < sizeof(stipple); ++i) stipple[i] = (GLubyte) (39 + 17*i);
        glPolygonStipple(stipple);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_NOTEQUAL, 1, ~0u);
        glStencilOp(GL_ZERO, GL_INCR, GL_REPLACE);
    }
    if (test == DEPTH || test == MASKED || test == SHADER_DEPTH || test == DISCARD) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
    }
    if (test == LOGIC) {
        glEnable(GL_COLOR_LOGIC_OP);
        glLogicOp(GL_XOR);
    }
    if (test == ALPHA_GREATER || test == ALPHA_EQUAL) {
        glEnable(GL_ALPHA_TEST);
        /* Between byte values: rounding the reference would change the
         * result of EQUAL for alpha=128, so the float fallback is required. */
        glAlphaFunc(test == ALPHA_EQUAL ? GL_EQUAL : GL_GREATER, 128.1f/255);
    }
    /* Force the float adapter while omitted planes are still named by the
     * original fragment instructions. The output proof must suffice. */
    if (test == DEAD_INPUTS) {
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, .2f);
    }
    if (test == POINT_COVERAGE) glEnable(GL_POINT_SMOOTH);
    if (test == LINE_COVERAGE) glEnable(GL_LINE_SMOOTH);
    if (test == POLYGON_COVERAGE) glEnable(GL_POLYGON_SMOOTH);
    glPointSize(3.5f);
    glLineWidth(2.5f);
}

static void
draw(int test, unsigned index)
{
    static const GLfloat shapes[][6] = {
        {0, 0, WIDTH, 0, WIDTH, HEIGHT}, {0, 0, WIDTH, HEIGHT, 0, HEIGHT},
        {-8, -4, WIDTH+10, 11, 19, HEIGHT+7}, {2.1f, 20.1f, 55.8f, 20.1f, 2.1f, 21.7f},
        {10.9f, 10.3f, 11.2f, 10.3f, 10.9f, 10.8f},
        {8, 10.125f, 60, 10.25f, 24, 44}, {35.125f, 3, 35.375f, 45, 35.625f, 20},
        {12, 10, 60, 41, 55, 15}
    };
    unsigned i;
    if (test == ROUND_PIXELS) test = index & 1 ? PIXELS_DRAW : SMOOTH;
    if (test == ROUND_BATCH) {
        static GLfloat vertices[3][4] = {
            {-1, -1, 0, 1}, {1, -1, 0, 1}, {-1, 1, 0, 1}
        };
        static const GLfloat colors[3][4] = {
            {.13f, .83f, .18f, .2f}, {.9f, .83f, .18f, .8f}, {.13f, .21f, .79f, .2f}
        };
        /* Configure client arrays once, then change their backing memory
         * and fenv without intervening GL state updates or readbacks. */
        if (!index) {
            glEnableClientState(GL_VERTEX_ARRAY);
            glEnableClientState(GL_COLOR_ARRAY);
            glVertexPointer(4, GL_FLOAT, 0, vertices);
            glColorPointer(4, GL_FLOAT, 0, colors);
        }
#if defined(FE_TONEAREST) && defined(FE_UPWARD) && defined(FE_DOWNWARD) && defined(FE_TOWARDZERO)
        {
            const int saved = fegetround();
            const int rounds[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
            unsigned cell;
            /* Disjoint cells keep a later draw from covering a stale
             * rounding decision. The enclosing query covers all cells. */
            for (cell = 0; cell < 4; ++cell) {
                vertices[0][0] = vertices[2][0] = -1 + .5f*cell;
                vertices[1][0] = vertices[0][0] + .5f;
                if (fesetround(rounds[(index + cell) % 4]) != 0) exit(1);
                glDrawArrays(GL_TRIANGLES, 0, 3);
            }
            if (saved != -1 && fesetround(saved) != 0) exit(1);
        }
#else
        glDrawArrays(GL_TRIANGLES, 0, 3);
#endif
        return;
    }
    if (test == PIXELS_DRAW || test == PIXELS_UNIFORM || test == PIXELS_COPY ||
        test == BITMAP) {
        GLubyte pixels[256][4], bitmap[32];
        for (i = 0; i < 256; ++i) {
            pixels[i][0] = (GLubyte) i;
            pixels[i][1] = (GLubyte) (255-i);
            pixels[i][2] = (GLubyte) (i*37);
            pixels[i][3] = (GLubyte) (i*17);
        }
        memset(bitmap, 0xa5, sizeof(bitmap));
        glColor4ub(119, 61, 231, 128);
        glRasterPos2f(-.9f + .07f*index, -.8f + .05f*index);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (test == BITMAP) glBitmap(32, 8, 0, 0, 0, 0, bitmap);
        else if (test == PIXELS_DRAW || test == PIXELS_UNIFORM || !index)
            glDrawPixels(32, 8, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        else glCopyPixels(3, 5, 32, 8, GL_COLOR);
        return;
    }
    glBegin(test == POINTS || test == POINT_COVERAGE ? GL_POINTS :
            test == LINES || test == LINE_COVERAGE ? GL_LINE_STRIP : GL_TRIANGLES);
    for (i = 0; i < 3; ++i) {
        const unsigned corner = index & 1 ? 2-i : i;
        const GLfloat u = shapes[index][2*corner] / WIDTH;
        const GLfloat v = shapes[index][2*corner+1] / HEIGHT;
        const GLfloat w = 1.0f / (1.1f + .3f*u + .2f*v);
        glColor4f(.13f + .77f*u, .83f - .62f*v, .18f + .61f*v,
            test == ALPHA_EQUAL ? 128.0f/255 : .2f + .6f*u);
        glVertex4f((2*u-1)*w, (2*v-1)*w, (-.7f + .15f*(index % 4))*w, w);
    }
    glEnd();
}

static uint64_t
snapshot(struct snapshot *s)
{
    const void *fields[] = {s->rgba, s->depth, s->stencil, &s->samples};
    const size_t sizes[] = {sizeof(s->rgba), sizeof(s->depth), sizeof(s->stencil), sizeof(s->samples)};
    uint64_t hash = UINT64_C(14695981039346656037);
    unsigned field;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_FLOAT, s->rgba);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, s->depth);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, s->stencil);
    for (field = 0; field < 4; ++field) {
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
    static const char *typeNames[] = {"byte", "ushort", "float"};
    struct snapshot *reference = calloc(CASES*DRAWS, sizeof(*reference));
    struct snapshot *actual = calloc(1, sizeof(*actual));
    void *buffer = malloc(PIXELS*4*sizeof(GLfloat));
    FILE *trace = NULL;
    const char *toggle = "OSMESA_DISABLE_COLOR_PASSTHROUGH";
    int arg;
    unsigned type, enabled, test, index, failures = 0;
    unsigned firstCase = 0, lastCase = CASES;
    const int savedRounding = fegetround();
#if TEST_SSE_ROUNDING
    const unsigned savedSse = _mm_getcsr();
#endif
    for (arg = 1; arg < argc; ++arg) {
        if (!strcmp(argv[arg], "--setup")) toggle = "OSMESA_DISABLE_SHADER_SETUP";
        else if (!strcmp(argv[arg], "--batch")) toggle = "OSMESA_DISABLE_COLOR_BATCH";
        else if (!strcmp(argv[arg], "--automatic")) toggle = "OSMESA_SHADER_KERNEL";
        else if (!strcmp(argv[arg], "--rounding-only")) {
            firstCase = ROUND_BATCH;
            lastCase = ROUND_BATCH + 1;
        }
        else if (!strcmp(argv[arg], "--snapshot") && arg + 1 < argc && !trace) {
            trace = fopen(argv[++arg], "wb");
            if (!trace) return 1;
        } else return 1;
    }
    if (!reference || !actual || !buffer) return 1;
    for (type = 0; type < 3; ++type) {
        for (enabled = 0; enabled < 2; ++enabled) {
            OSMesaContext ctx;
            GLuint p, vs, fs, arb;
            const char *fog = "!!ARBfp1.0\nOPTION ARB_fog_linear;\n"
                              "MOV result.color, fragment.color;\nEND\n";
            const char *value = !strcmp(toggle, "OSMESA_SHADER_KERNEL") ?
                (enabled ? "auto" : "0") : (enabled ? "0" : "1");
#ifdef _WIN32
            _putenv_s(toggle, value);
#else
            setenv(toggle, value, 1);
#endif
            ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
            if (!ctx || !OSMesaMakeCurrent(ctx, buffer, types[type], WIDTH, HEIGHT)) return 1;
            glViewport(0, 0, WIDTH, HEIGHT);
            glDisable(GL_DITHER);
            p = glCreateProgram();
            vs = fs = 0;
            glGenProgramsARB(1, &arb);
            glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, arb);
            glProgramStringARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB,
                               (GLsizei) strlen(fog), fog);
            for (test = firstCase; test < lastCase; ++test) {
                unsigned changed = 0, mismatch = 0;
                if (!link_program(p, &vs, &fs, test)) return 1;
                state(test);
                glUseProgram(test == FOG ? 0 : p);
                if (test == FOG) {
                    const GLfloat color[4] = {.3f, .1f, .7f, 1};
                    glEnable(GL_FRAGMENT_PROGRAM_ARB);
                    glFogfv(GL_FOG_COLOR, color);
                    glFogf(GL_FOG_START, 0);
                    glFogf(GL_FOG_END, 1);
                }
                /* Prepare the executable under ordinary rounding first.
                 * Then change rounding without relinking: the cached copy
                 * proof must not bypass the converter's rounding behavior. */
                if (test >= ROUND_UP) {
                    draw(test, 0);
                    glFinish();
                    state(test);
                }
#if defined(FE_UPWARD) && defined(FE_DOWNWARD) && defined(FE_TOWARDZERO)
                if (test >= ROUND_UP && test <= ROUND_ZERO) {
                    const int rounds[] = {FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
                    if (fesetround(rounds[test - ROUND_UP]) != 0) return 1;
                }
#endif
#if TEST_SSE_ROUNDING
                if (test == ROUND_SSE)
                    _mm_setcsr((savedSse & ~_MM_ROUND_MASK) | _MM_ROUND_UP);
#endif
                for (index = 0; index < DRAWS; ++index) {
                    struct snapshot *r = reference + test*DRAWS + index;
                    struct snapshot *s = enabled ? actual : r;
                    GLuint query;
                    uint64_t hash;
#if defined(FE_TONEAREST) && defined(FE_UPWARD) && defined(FE_DOWNWARD) && defined(FE_TOWARDZERO)
                    /* Neither changing fenv nor switching between geometry
                     * and pixels may reuse the preceding batch's eligibility. */
                    if (test == ROUND_BATCH || test == ROUND_PIXELS) {
                        const int rounds[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
                        if (fesetround(rounds[index % 4]) != 0) return 1;
                    }
#endif
                    if (test == BUFFER_BATCH) {
                        const GLenum bufferType = index & 1 ? GL_FLOAT : types[type];
                        if (!OSMesaMakeCurrent(ctx, buffer, bufferType, WIDTH, HEIGHT)) return 1;
                        state(test);
                    }
                    if (test == UNIFORM || test == PIXELS_UNIFORM)
                        glUniform1f(glGetUniformLocation(p, "gain"), index & 1 ? .3f : 1.0f);
                    glGenQueries(1, &query);
                    glBeginQuery(GL_SAMPLES_PASSED, query);
                    draw(test, index);
                    glEndQuery(GL_SAMPLES_PASSED);
                    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &s->samples);
                    glDeleteQueries(1, &query);
                    hash = snapshot(s);
                    if (trace && fwrite(&hash, sizeof(hash), 1, trace) != 1) return 1;
                    if (enabled && (memcmp(s->rgba, r->rgba, sizeof(s->rgba)) ||
                        memcmp(s->depth, r->depth, sizeof(s->depth)) ||
                        memcmp(s->stencil, r->stencil, sizeof(s->stencil)) ||
                        s->samples != r->samples)) ++mismatch;
                    if (glGetError() != GL_NO_ERROR) return 1;
                    changed += s->samples != 0;
                }
                /* EQUAL against an in-between reference must reject the
                 * constant byte alpha; every other scene must cover samples. */
                failures += test == ALPHA_EQUAL ? changed != 0 : changed == 0;
                failures += mismatch != 0;
                if (enabled) printf("%s %s: %u draw mismatches\n", typeNames[type], names[test], mismatch);
                if (savedRounding != -1) fesetround(savedRounding);
#if TEST_SSE_ROUNDING
                _mm_setcsr(savedSse);
#endif
            }
            glUseProgram(0);
            glDeleteProgram(p);
            glDeleteShader(vs);
            glDeleteShader(fs);
            glDeleteProgramsARB(1, &arb);
            OSMesaDestroyContext(ctx);
        }
    }
    free(reference);
    free(actual);
    free(buffer);
    if (trace && fclose(trace)) ++failures;
    return failures != 0;
}
