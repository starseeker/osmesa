/* SPDX-License-Identifier: MIT
 * Compare invariant shading, direct interpolation, cached bindings or
 * reduced triangle setup with the ordinary adapter. Read colors as floats too, so
 * framebuffer quantization cannot hide errors. --scalar compares decoded
 * scalar fragment execution with the reference interpreter. --native-fragment
 * compares fused native gathering/output with the ordinary packet adapter.
 * --triangle-batch compares ordered batches with individual raster calls.
 * --compact-vertices compares packed and ordinary vertex records.
 * --prepared-vertices compares reused vertices with/without prepared X/Y.
 * --offset-triangles compares deferred compact offset with ordinary setup.
 * --prepared-offset compares offset records with/without prepared X/Y.
 * --geometry-packets compares packed sorting/area with scalar setup.
 * --single-row compares direct one-row triangles with the edge walker.
 * --short-coverage compares bounded empty-triangle rejection with the walker.
 * --fragment-packets compares cross-triangle shading with ordinary spans.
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

#define WIDTH 97
#define HEIGHT 65
#define PIXELS (WIDTH * HEIGHT)
#define CASES 39
#define MAX_VERTICES 36
#ifndef PACKET_DRAW_FINGERPRINTS
#define PACKET_DRAW_FINGERPRINTS 1
#endif
#ifndef PACKET_WIDE_EDGE
#define PACKET_WIDE_EDGE 4.25f
#endif

static const char *names[CASES] = {
    "constant inputs", "affine derivatives", "varying input",
    "perspective X", "perspective Y", "alpha boundary",
    "blending and order", "stencil/scissor/stipple", "shader depth",
    "discard", "signed zero", "large interpolants", "built-in color",
    "color mask", "byte rounding boundaries", "out-of-range color",
    "observable zero sign", "face normal", "four ambiguous zeros",
    "five ambiguous zeros", "zero sign in float output",
    "observable four-zero combination", "texture-coordinate planes",
    "shared value and derivative input", "secondary color", "fog input",
    "fragment data output", "window coordinates", "uniform input choice",
    "nested uniform input choice", "conditional quad inputs",
    "conditional vertex inputs", "uniform varying groups",
    "uniform varying derivatives", "uniform varying lines",
    "uniform varying points", "uniform varying unfilled triangles",
    "swizzled packet register sources", "scalar fragment input sources"
};

struct snapshot {
    GLfloat rgba[PIXELS][4];
    GLuint depth[PIXELS], samples;
    GLubyte stencil[PIXELS];
    uint64_t draws;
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
program(int test)
{
    const char *vert =
        "#version 110\nvarying vec4 v; varying vec2 uv;"
        "void main() { gl_Position = gl_Vertex; v = gl_MultiTexCoord0;"
        "uv = gl_MultiTexCoord1.xy; gl_FrontColor = gl_Color;"
        "gl_BackColor = gl_Color; gl_TexCoord[0] = gl_MultiTexCoord0;"
        "gl_TexCoord[1] = gl_MultiTexCoord1;"
        "gl_FrontSecondaryColor = gl_Color*0.5;"
        "gl_BackSecondaryColor = gl_Color*0.5;"
        "gl_FogFragCoord = gl_MultiTexCoord0.x; }";
    const char *expression =
        "vec3 n = normalize(v.xyz);"
        "vec4 c = vec4(v.rgb*(0.2 + dot(n, vec3(0.2, 0.3, 0.4))), v.a);"
        "c.r += gl_FrontFacing ? 0.0 : 0.1;";
    char frag[1800];
    GLuint vs, fs, p;
    GLint ok;
    if (test == 10)
        expression = "vec4 c = vec4(1.0/v.x < 0.0 ? 0.25 : 0.75, v.yzw);";
    else if (test == 11)
        expression = "vec4 c = vec4(dFdx(v.x)*1.0e-36, v.yzw);";
    else if (test == 12)
        expression = "vec4 c = gl_Color*0.75;";
    else if (test == 14)
        expression = "vec4 c = v;";
    else if (test == 15)
        expression = "vec4 c = vec4(-0.2, 1.2, 0.3, 1.1);";
    else if (test == 16)
        expression = "vec4 c = vec4(1.0/dFdy(uv.x) < 0.0 ? 0.25 : 0.75, v.yzw);";
    else if (test == 17)
        expression =
            "vec3 p = vec3(uv, 0.0);"
            "vec3 n = normalize(cross(dFdx(p), dFdy(p)));"
            "vec4 c = vec4(abs(n)*0.75, v.a);";
    else if (test == 18)
        expression =
            "vec4 c = abs(dFdy(vec4(v.xyz, uv.x))) + vec4(0.2, 0.3, 0.4, 0.5);";
    else if (test == 19)
        expression =
            "vec4 d = dFdy(vec4(v.xyz, uv.x));"
            "vec4 b = min(max(-vec4(1.0)/d, vec4(0.0)), vec4(1.0));"
            "float r = b.x*b.y*b.z*b.w * min(max(-1.0/dFdy(uv.y), 0.0), 1.0);"
            "vec4 c = vec4(0.75-0.5*r, 0.5, 0.75, 0.5);";
    else if (test == 20)
        expression = "vec4 c = vec4(dFdy(uv.x), v.yzw);";
    else if (test == 21) {
        /* Only four negative zeros make this product one. The final sign
         * assignment must be checked before a constant span is accepted. */
        expression =
            "vec4 d = dFdy(vec4(v.xyz, uv.x));"
            "vec4 b = min(max(-vec4(1.0)/d, vec4(0.0)), vec4(1.0));"
            "vec4 c = vec4(0.75-0.5*b.x*b.y*b.z*b.w, 0.5, 0.75, 0.5);";
    }
    else if (test == 22)
        expression =
            "vec3 c0 = gl_TexCoord[0].xyz*0.5;"
            "c0.xy += vec2(dFdx(gl_TexCoord[1].x), dFdy(gl_TexCoord[1].y))*8.0;"
            "vec4 c = vec4(c0, gl_TexCoord[0].a);";
    else if (test == 23)
        expression =
            "vec4 c = vec4(0.2 + uv.x*0.2 + dFdx(uv.x)*8.0,"
            "              0.3 + dFdy(uv.x)*8.0, 0.4, v.a);";
    else if (test == 24)
        expression = "vec4 c = vec4(gl_SecondaryColor.rgb, v.a);";
    else if (test == 25)
        expression = "vec4 c = vec4(gl_FogFragCoord, v.yzw);";
    else if (test == 27)
        expression = "vec4 c = vec4(gl_FragCoord.xyz*vec3(.01, .015, 1.0), gl_FragCoord.w*.25);";
    else if (test == 28)
        expression =
            "vec4 c = vec4(.2, .3, .4, .5);"
            "if (flags.x != 0.0) c = vec4(v.x, uv.x, dFdx(uv.x)*8.0, v.a);";
    else if (test == 29)
        expression =
            "float shared = v.x + uv.x; vec4 c;"
            "if (flags.x != 0.0) {"
            "  if (flags.y != 0.0) c = vec4(shared, dFdy(uv.y)*8.0, v.z, .5);"
            "  else c = vec4(shared, uv.x > .5 ? v.y : uv.y, .3, .5);"
            "} else c = vec4(shared, .2, .3, .5); c.r *= .5;";
    else if (test == 30)
        expression =
            "vec4 c = vec4(v.x, .2, .3, .5);"
            "if (flags.x != 0.0) c.gb = vec2(dFdx(uv.x*uv.x), dFdy(uv.y*uv.y))*8.0;";
    else if (test == 31) {
        vert =
            "#version 110\nuniform vec2 flags; varying vec4 v; varying vec2 uv;"
            "void main() { gl_Position = gl_Vertex; uv = gl_MultiTexCoord1.xy;"
            "if (flags.x != 0.0) v = gl_MultiTexCoord0;"
            "else v = gl_Color; }";
        expression = "vec4 c = vec4(v.rgb*.5 + vec3(uv, .1)*.25, v.a);";
    }
    else if (test >= 32) {
        /* Reuse one executable while entire varying vectors disappear,
         * switch roles, and return. Include a draw with no varying inputs. */
        expression = test == 33 ?
            "vec4 c = vec4(.2, .3, .4, .5);"
            "if (flags.x != 0.0) c = vec4(dFdx(v.x)*8.0, dFdy(uv.y)*8.0, v.z, v.a);"
            "if (flags.y != 0.0) c.gb = uv;" :
            "vec4 c; if (flags.x > 0.0) c = v;"
            "else if (flags.y > 0.0) c = vec4(uv, .3, .5);"
            "else c = vec4(.2, .3, .4, .5);";
    }
    if (test == 37) {
        /* Mix packet inputs, temporaries, output reads and live uniforms.
         * Reversed/repeated swizzles and modifiers must use the same source
         * components after the VM resolves register addresses at compile time. */
        expression =
            "gl_FragColor = v.wzyx*gain;"
            "vec4 t = -abs(gl_FragColor.zwxy - vec4(.5));"
            "vec4 c = vec4(.75) + t.yxwz*vec4(.5, .25, .125, .5);"
            "if (flags.x != 0.0) c.xy = (gl_Color.zy + abs(t.ww))*.25;";
    }
    if (test == 38) {
        /* Exercise scalar operand fetches directly from varying inputs,
         * including separate POW operands, reciprocal and reciprocal root. */
        expression =
            "vec4 c = vec4(pow(v.y, v.z), inversesqrt(v.w), 1.0/v.x, v.x)*.2;";
    }
    snprintf(frag, sizeof(frag),
        "#version 110\nvarying vec4 v; varying vec2 uv; uniform float gain;"
        "uniform vec2 flags;"
        "void main() { %s %s %s = vec4(c.rgb*gain, c.a); %s }",
        expression,
        test == 1 || test == 3 || test == 4 ?
            "c.rg += vec2(dFdx(uv.x), dFdy(uv.y))*8.0;" : "",
        test == 26 ? "gl_FragData[0]" : "gl_FragColor",
        test == 8 ? "gl_FragDepth = 0.2 + 0.5*uv.x;" :
        test == 9 ? "if (uv.x > 0.45) discard;" : "");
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

struct vertex_data {
    GLfloat position[4], color[4], tex[2][4];
};

static void
vertex(int test, GLfloat x, GLfloat y, int seed, struct vertex_data *data)
{
    const GLfloat u = x / WIDTH, v = y / HEIGHT;
    const GLfloat q = test == 3 ? 1.0f + .4f*u :
                      test == 4 ? 1.0f + .4f*v :
                      test >= 22 ? 1.0f + .4f*u + .3f*v : 1.0f;
    struct vertex_data value = {
        {(2*u-1)/q, (2*v-1)/q, (-.8f + .06f*(seed % 23))/q, 1/q},
        {.2f + .6f*u, .3f + .4f*v, .5f, .7f},
        {{.25f + .02f*(seed % 7), .5f, .75f, seed & 1 ? .50001f : .49999f},
         {u, v, 0.0f, 1.0f}}
    };
    if (test == 2) value.tex[0][0] += .4f*u;
    if (test == 10) value.tex[0][0] = -0.0f;
    if (test == 11) value.tex[0][0] = 1.0e38f + 1.0e38f*u;
    if (test == 14) {
        value.tex[0][0] = (seed+.5f)/255;
        value.tex[0][1] = (seed+60.5f)/255;
        value.tex[0][2] = (seed+170.5f)/255;
        value.tex[0][3] = (seed+220.5f)/255;
    }
    if (test == 16 || test == 20) value.tex[1][0] = u - .5f;
    if (test == 18 || test == 19 || test == 21) {
        value.tex[0][0] = u-.5f;
        value.tex[0][1] = 2*u-.5f;
        value.tex[0][2] = 3*u-.5f;
        value.tex[0][3] = .5f;
        value.tex[1][0] = 4*u-.5f;
        value.tex[1][1] = test == 19 ? 5*u-.5f : v;
    }
    if (data) {
        *data = value;
    } else {
        glMultiTexCoord4fv(GL_TEXTURE0, value.tex[0]);
        glMultiTexCoord4fv(GL_TEXTURE1, value.tex[1]);
        glColor4fv(value.color);
        glVertex4fv(value.position);
    }
}

/* Nonzero starts and a permutation of shared storage catch accidentally
 * indexing packed records with the old SWvertex stride. Unused leading
 * vertices stay poisoned; only submitted elements may reach raster setup. */
static void
array_draw(GLenum mode, const struct vertex_data *data, const GLuint *elements,
           GLuint count, int repeat)
{
    GLuint repeated[MAX_VERTICES * 3], i;
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(4, GL_FLOAT, sizeof(*data), data[0].position);
    glColorPointer(4, GL_FLOAT, sizeof(*data), data[0].color);
    glClientActiveTexture(GL_TEXTURE1);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glTexCoordPointer(4, GL_FLOAT, sizeof(*data), data[0].tex[1]);
    glClientActiveTexture(GL_TEXTURE0);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glTexCoordPointer(4, GL_FLOAT, sizeof(*data), data[0].tex[0]);
    if (repeat && elements && mode == GL_TRIANGLES) {
        /* Three ordered uses of the same vertices make preparation eligible.
         * Other draw forms still exercise returning to unsnapped records. */
        for (i = 0; i < count * 3; ++i) repeated[i] = elements[i % count];
        glDrawElements(mode, count * 3, GL_UNSIGNED_INT, repeated);
    }
    else if (elements) glDrawElements(mode, count, GL_UNSIGNED_INT, elements);
    else glDrawArrays(mode, 3, count);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glClientActiveTexture(GL_TEXTURE1);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glClientActiveTexture(GL_TEXTURE0);
}

static uint64_t
fingerprint_draw(struct snapshot *result)
{
    /* The trace contains host-format fingerprints, followed by the sample
     * count at the end of each case. Compare runs of this same executable
     * against two libraries on one host; exclude structure padding. */
    uint64_t hash = UINT64_C(1469598103934665603);
    const void *data[] = {result->rgba, result->depth, result->stencil};
    const size_t sizes[] = {sizeof(result->rgba), sizeof(result->depth), sizeof(result->stencil)};
    unsigned field;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_FLOAT, result->rgba);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, result->depth);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, result->stencil);
    for (field = 0; field < 3; ++field) {
        const unsigned char *bytes = data[field];
        size_t i;
        for (i = 0; i < sizes[field]; ++i) {
            hash ^= bytes[i];
            hash *= UINT64_C(1099511628211);
        }
    }
    return hash;
}

static int
render(GLuint p, int test, struct snapshot *result, int require_zero_branches,
       FILE *trace, int triangle_batch, int compact_vertices, int prepared_vertices,
       int offset_triangles, int fragment_packets, int geometry_packets, int short_coverage)
{
    static const GLfloat shapes[][6] = {
        {0, 0, WIDTH, 0, WIDTH, HEIGHT},
        {0, 0, WIDTH, HEIGHT, 0, HEIGHT},
        {-12, -6, 105, 12, 42, 75},
        {11.1f, 20.1f, 11.8f, 20.1f, 11.1f, 21.7f},
        {12, 10, 75, 58, 90, 15},
        /* Trace mode adds empty halves, empty triangles and thin edges. */
        {5, 20, 42, 20, 15, 55},
        {15, 5, 42, 40, 5, 40},
        {8, 10.125f, 60, 10.25f, 24, 50},
        {24, 5, 8, 40.125f, 60, 40.25f},
        {8, 10.125f, 40, 10.25f, 20, 10.375f},
        {7, 9, 15, 25, 23, 41},
        {35.125f, 3, 35.375f, 59, 35.625f, 20},
        /* Single-row triangles with and without an interior sample. */
        {10.9f, 10.3f, 11.2f, 10.3f, 10.9f, 10.8f},
        {10.2f, 10.2f, 10.9f, 10.2f, 10.2f, 10.9f},
        {10, 10, 11, 10.125f, 10.125f, 11},
        {10, 10, 11, 10.875f, 10, 11},
        /* Bounded multi-row slivers, split edges and the taller fallback. */
        {10.875f, 10, 10.9375f, 10, 10.875f, 12},
        {10.875f, 10, 10.9375f, 11.125f, 10.875f, 13},
        {10.4375f, 10, 10.5625f, 13.75f, 10.4375f, 14},
        {10.875f, 10, 10.9375f, 11.125f, 10.875f, 15},
        {10.4375f, 10, 10.5625f, 14.25f, 10.4375f, 16},
        {10.875f, 10, 10.9375f, 13.125f, 10.875f, 17},
        {10.4375f, 10, 10.5625f, 16.75f, 10.4375f, 17},
        {10.875f, 10, 10.9375f, 13.125f, 10.875f, 18}
    };
    static const unsigned order[6][3] = {
        {0, 1, 2}, {1, 2, 0}, {2, 0, 1},
        {0, 2, 1}, {2, 1, 0}, {1, 0, 2}
    };
    const unsigned permutations = trace || short_coverage ? 6 : 1;
    const unsigned shape_count = trace || short_coverage ? sizeof(shapes)/sizeof(shapes[0]) : 5;
    GLfloat xy[6];
    GLubyte stipple[128];
    GLuint query;
    GLint red_bits = 0;
    unsigned i, j, state = 0x71ae47u;
    result->draws = UINT64_C(1469598103934665603);
    if (fragment_packets) glGetIntegerv(GL_RED_BITS, &red_bits);
    glPolygonMode(GL_FRONT_AND_BACK, test == 36 ? GL_LINE : GL_FILL);
    glDisable(GL_BLEND);
    glDisable(GL_COLOR_LOGIC_OP);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_POLYGON_STIPPLE);
    if (compact_vertices) glDisable(GL_POLYGON_OFFSET_FILL);
    if (offset_triangles) {
        glDisable(GL_CULL_FACE);
        glFrontFace(GL_CCW);
    }
    glDisable(GL_DEPTH_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(~0u);
    glClearColor(.01f, .02f, .03f, .04f);
    glClearDepth(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (test == 5) {
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, .5f);
    }
    if (test == 6) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                            GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    if (test == 7) {
        for (i = 0; i < sizeof(stipple); ++i) stipple[i] = (GLubyte) (i*17 + 39);
        glEnable(GL_POLYGON_STIPPLE);
        glPolygonStipple(stipple);
        glEnable(GL_SCISSOR_TEST);
        glScissor(7, 5, WIDTH-13, HEIGHT-11);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_NOTEQUAL, 1, ~0u);
        glStencilOp(GL_ZERO, GL_INCR, GL_REPLACE);
    }
    if (test == 5 || test == 7 || test == 8 || test == 9) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
    }
    if (test == 13) glColorMask(GL_TRUE, GL_FALSE, GL_TRUE, GL_FALSE);
    glUseProgram(p);
    glGenQueries(1, &query);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    for (i = 0; i < (shape_count + 24)*permutations; ++i) {
        const unsigned shape = i / permutations, permutation = i % permutations;
        const unsigned count = triangle_batch && test != 34 && test != 35 ?
                               (fragment_packets ? 3u * (9 + shape % 4) : 15u) :
                               test == 31 ? 6u : 3u;
        const unsigned arrays = compact_vertices ? shape % 3 : 0;
        struct vertex_data data[MAX_VERTICES + 3];
        GLuint elements[MAX_VERTICES];
        GLenum mode = test == 34 ? GL_LINE_STRIP : test == 35 ? GL_POINTS : GL_TRIANGLES;
        if (compact_vertices && test != 34 && test != 35) {
            /* Switch consumers without changing the program's input set. */
            if (shape % 8 == 1) mode = GL_TRIANGLE_STRIP;
            if (shape % 8 == 2) mode = GL_TRIANGLE_FAN;
            if (shape % 8 == 3) mode = GL_QUADS;
            if (offset_triangles) {
                static const GLfloat factors[] = {0, 1, -1, .3f, -16, 4, 0, .00001f};
                static const GLfloat units[] = {0, 1, -1, .7f, 0, 32, -.75f, 1};
                const unsigned bias = (shape / 3) % 8;
                glPolygonOffset(factors[bias], units[bias]);
                if (shape % 5) glEnable(GL_POLYGON_OFFSET_FILL);
                else glDisable(GL_POLYGON_OFFSET_FILL);
                if (shape % 4 == 1 || shape % 4 == 2) {
                    glEnable(GL_CULL_FACE);
                    glCullFace(shape % 4 == 1 ? GL_BACK : GL_FRONT);
                } else glDisable(GL_CULL_FACE);
                glFrontFace(shape & 4 ? GL_CW : GL_CCW);
            } else {
                glPolygonOffset(.3f, .7f);
                if (shape % 7 == 2) glEnable(GL_POLYGON_OFFSET_FILL);
                else glDisable(GL_POLYGON_OFFSET_FILL);
            }
        }
        if (arrays) memset(data, 0xff, sizeof(data));
        if (shape < shape_count)
            memcpy(xy, shapes[shape], sizeof(xy));
        else if (!permutation)
            for (j = 0; j < 6; ++j) {
                state = state*1664525u + 1013904223u;
                xy[j] = (GLfloat) ((state >> 8) % (j & 1 ? HEIGHT*8 : WIDTH*8))/8;
            }
        /* New uniform values and front/back facing primitives share no
         * constant-result cache; every span must use its own draw state. */
        glUniform1f(glGetUniformLocation(p, "gain"),
                    test == 14 ? 1.0f : .6f + .07f*(shape % 5));
        /* Reuse the executable while entire input groups, individual
         * components and derivatives become live and dead again. */
        glUniform2f(glGetUniformLocation(p, "flags"),
                    shape % 3 == 0 ? -0.0f : shape % 3 == 1 ? 1.0f : -1.0f,
                    shape & 1 ? 1.0f : 0.0f);
        if (fragment_packets && test == 7) {
            glDepthMask(shape & 1 ? GL_TRUE : GL_FALSE);
            glDepthFunc(shape & 2 ? GL_LEQUAL : GL_GREATER);
        }
        if (fragment_packets && test == 13) {
            /* Include query work with every color channel disabled,
             * and destination reads through masks and byte logic ops. */
            glColorMask(shape % 3 != 0, GL_FALSE, shape % 3 != 0, GL_FALSE);
            if (red_bits == 8 && (shape & 1)) glEnable(GL_COLOR_LOGIC_OP);
            else glDisable(GL_COLOR_LOGIC_OP);
            glLogicOp(GL_XOR);
        }
        if (!arrays) glBegin(mode);
        /* Batch comparisons keep several different triangles in one draw,
         * with overlapping coverage and alternating winding. The first
         * triangle validates state; later triangles must reset span state
         * while preserving depth, stencil and blending order. */
        for (j = 0; j < count; ++j) {
            const unsigned t = triangle_batch ? j / 3 : 0;
            const unsigned v = order[permutation][t & 1 ? 2 - j % 3 : j % 3];
            GLfloat x = xy[2*v], y = xy[2*v+1];
            if (t) { x += t * .125f; y -= t * .25f; }
            if (fragment_packets && !short_coverage) {
                /* One-, two- and three-pixel rows, partial tails and
                 * repeated coordinates share a batch. Stipple/depth masks
                 * must survive a packet flush in the middle of a row.
                 * A wide triangle forces a flush before an
                 * ordinary span. Each primitive has different input and
                 * depth planes, including opposite front/back facing. */
                const unsigned pixel = t == 4 ? 2 : t == 8 ? 7 : t;
                const GLfloat edge = t == 6 && (shape & 1) ? PACKET_WIDE_EDGE :
                                     1.25f + (t + shape) % 3;
                x = 10 + (pixel * 5 + shape * 3) % 70 + (v == 1 ? edge : .125f);
                y = 10 + (pixel * 3 + shape * 7) % 42 + (v == 2 ? edge : .125f);
            }
            const unsigned index = 3 + (arrays == 2 ? (j * 7) % count : j);
            elements[j] = index;
            vertex(test, x, y, shape + (fragment_packets ? t : 0), arrays ? data + index : NULL);
        }
        if (!arrays) glEnd();
        else array_draw(mode, data, arrays == 2 ? elements : NULL, count, prepared_vertices);
        /* A per-draw trace catches changes that later overdraw would hide.
         * Run this executable against a saved library and the current one
         * to compare the shared triangle code, not just two current paths. */
        if (trace || ((fragment_packets || geometry_packets) && PACKET_DRAW_FINGERPRINTS)) {
            const uint64_t hash = fingerprint_draw(result);
            result->draws = (result->draws ^ hash) * UINT64_C(1099511628211);
            if (trace && fwrite(&hash, sizeof(hash), 1, trace) != 1) return 1;
        }
    }
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &result->samples);
    if (trace && fwrite(&result->samples, sizeof(result->samples), 1, trace) != 1)
        return 1;
    glDeleteQueries(1, &query);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_FLOAT, result->rgba);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, result->depth);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, result->stencil);
    /* These reachability assertions exercise the SSA zero-sign proof.
     * Setup comparisons also run the older VM, whose zero-sign behavior
     * differs; those runs still require identical colors and zero bits. */
    if (require_zero_branches && (test == 16 || test == 19 || test == 21)) {
        unsigned signs = 0;
        for (i = 0; i < PIXELS; ++i)
            if (result->rgba[i][3] > .4f)
                signs |= result->rgba[i][0] < result->rgba[i][1] ? 1 : 2;
        /* Check that the scene actually exposes both signs through RCP.
         * Uniform gain scales red and green together, so R/G distinguishes
         * the two branches in byte as well as float framebuffers. */
        if (signs != 3) {
            fprintf(stderr, "zero-sign scene did not expose both branches\n");
            return 1;
        }
    }
    return !result->samples || glGetError() != GL_NO_ERROR;
}

int main(int argc, char **argv)
{
    const char *trace_path = argc >= 3 && !strcmp(argv[argc-2], "--snapshot") ? argv[argc-1] : NULL;
    const int nargs = argc - (trace_path ? 2 : 0);
    FILE *trace = NULL;
    struct snapshot *reference = calloc(CASES, sizeof(*reference));
    struct snapshot *actual = malloc(sizeof(*actual));
    void *framebuffer = malloc(PIXELS * 4 * sizeof(GLfloat));
    int floating, enabled, test, failures = 0;
    const int emit = nargs == 2 && !strcmp(argv[1], "--emit");
    const int prune = nargs == 2 && !strcmp(argv[1], "--varyings");
    const int direct = nargs == 2 && !strcmp(argv[1], "--direct");
    const int gather = nargs == 2 && !strcmp(argv[1], "--gather");
    const int plan = nargs == 2 && !strcmp(argv[1], "--plan");
    const int inputs = nargs == 2 && !strcmp(argv[1], "--inputs");
    const int varyingPlans = nargs == 2 && !strcmp(argv[1], "--varying-plans");
    const int setup = nargs == 2 && !strcmp(argv[1], "--setup");
    const int scalar = nargs == 2 && !strcmp(argv[1], "--scalar");
    const int triangleBatch = nargs == 2 && !strcmp(argv[1], "--triangle-batch");
    const int compact = nargs == 2 && !strcmp(argv[1], "--compact-vertices");
    const int preparedOffset = nargs == 2 && !strcmp(argv[1], "--prepared-offset");
    const int prepared = preparedOffset || (nargs == 2 && !strcmp(argv[1], "--prepared-vertices"));
    const int offset = preparedOffset || (nargs == 2 && !strcmp(argv[1], "--offset-triangles"));
    const int geometry = nargs == 2 && !strcmp(argv[1], "--geometry-packets");
    const int singleRow = nargs == 2 && !strcmp(argv[1], "--single-row");
    const int shortCoverage = nargs == 2 && !strcmp(argv[1], "--short-coverage");
    const int packets = shortCoverage || singleRow || (nargs == 2 && !strcmp(argv[1], "--fragment-packets"));
    const int nativeFragment = nargs == 2 && !strcmp(argv[1], "--native-fragment");
    if (nargs > 2 || (nargs == 2 && !direct && !setup && !plan && !gather && !emit && !prune && !inputs && !varyingPlans && !scalar && !nativeFragment && !triangleBatch && !compact && !prepared && !offset && !packets && !geometry)) {
        fprintf(stderr, "usage: %s [--direct|--setup|--plan|--gather|--emit|--varyings|--inputs|--varying-plans|--scalar|--native-fragment|--triangle-batch|--compact-vertices|--prepared-vertices|--offset-triangles|--prepared-offset|--fragment-packets|--geometry-packets|--single-row|--short-coverage] [--snapshot FILE]\n", argv[0]);
        return 1;
    }
    if (!reference || !actual || !framebuffer) return 1;
    if (trace_path && !(trace = fopen(trace_path, "wb"))) {
        perror(trace_path);
        return 1;
    }
    for (floating = 0; floating < 2; ++floating) {
        printf("%s framebuffer\n", floating ? "float" : "byte");
        for (enabled = 0; enabled < 2; ++enabled) {
            OSMesaContext ctx;
#ifdef _WIN32
            if (geometry) _putenv_s("OSMESA_DISABLE_TRIANGLE_GEOMETRY_PACKETS", enabled ? "0" : "1");
            if (singleRow) _putenv_s("OSMESA_DISABLE_SINGLE_ROW_TRIANGLES", enabled ? "0" : "1");
            /* This also disables prior zero/one-row culling: the test
             * checks complete culling policy equivalence, not isolated cost. */
            if (shortCoverage) _putenv_s("OSMESA_DISABLE_EMPTY_TRIANGLE_CULL", enabled ? "0" : "1");
            if (packets && !singleRow && !shortCoverage) _putenv_s("OSMESA_DISABLE_FRAGMENT_PACKETS", enabled ? "0" : "1");
            if (offset) _putenv_s("OSMESA_DISABLE_OFFSET_TRIANGLES", preparedOffset || enabled ? "0" : "1");
            if (prepared) _putenv_s("OSMESA_DISABLE_PREPARED_VERTICES", enabled ? "0" : "1");
            if (compact) _putenv_s("OSMESA_DISABLE_COMPACT_VERTICES", enabled ? "0" : "1");
            if (triangleBatch) _putenv_s("OSMESA_DISABLE_TRIANGLE_BATCH", enabled ? "0" : "1");
            if (nativeFragment) _putenv_s("OSMESA_DISABLE_NATIVE_FRAGMENT", enabled ? "0" : "1");
            if (scalar) {
                _putenv_s("OSMESA_SHADER_KERNEL", "0");
                _putenv_s("OSMESA_DISABLE_FAST_FRAGMENT_SIMD", "1");
                _putenv_s("OSMESA_DISABLE_FAST_FRAGMENT_VM", enabled ? "0" : "1");
            }
            if (varyingPlans) _putenv_s("OSMESA_DISABLE_VARYING_PLANS", enabled ? "0" : "1");
            if (inputs) _putenv_s("OSMESA_DISABLE_INPUT_PLANS", enabled ? "0" : "1");
            _putenv_s("OSMESA_DISABLE_CONSTANT_SPANS", !direct && !setup && !plan && !gather && !emit && !prune && !inputs && !varyingPlans && !scalar && !nativeFragment && !triangleBatch && !compact && !prepared && !offset && !packets && !geometry && enabled ? "0" : "1");
            _putenv_s("OSMESA_DISABLE_DIRECT_SPANS", (direct && enabled) || plan || emit || prune || inputs || varyingPlans ? "0" : "1");
            if (prune) _putenv_s("OSMESA_DISABLE_VARYING_PRUNE", enabled ? "0" : "1");
            if (emit) _putenv_s("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", enabled ? "0" : "1");
            _putenv_s("OSMESA_DISABLE_GATHER_SPANS", gather && !enabled ? "1" : "0");
            if (!inputs) _putenv_s("OSMESA_DISABLE_SPAN_PLANS", plan && !enabled ? "1" : "0");
            _putenv_s("OSMESA_DISABLE_SHADER_SETUP", setup && !enabled ? "1" : "0");
#else
            if (geometry) setenv("OSMESA_DISABLE_TRIANGLE_GEOMETRY_PACKETS", enabled ? "0" : "1", 1);
            if (singleRow) setenv("OSMESA_DISABLE_SINGLE_ROW_TRIANGLES", enabled ? "0" : "1", 1);
            /* The existing policy includes prior zero/one-row culling. */
            if (shortCoverage) setenv("OSMESA_DISABLE_EMPTY_TRIANGLE_CULL", enabled ? "0" : "1", 1);
            if (packets && !singleRow && !shortCoverage) setenv("OSMESA_DISABLE_FRAGMENT_PACKETS", enabled ? "0" : "1", 1);
            if (offset) setenv("OSMESA_DISABLE_OFFSET_TRIANGLES", preparedOffset || enabled ? "0" : "1", 1);
            if (prepared) setenv("OSMESA_DISABLE_PREPARED_VERTICES", enabled ? "0" : "1", 1);
            if (compact) setenv("OSMESA_DISABLE_COMPACT_VERTICES", enabled ? "0" : "1", 1);
            if (triangleBatch) setenv("OSMESA_DISABLE_TRIANGLE_BATCH", enabled ? "0" : "1", 1);
            if (nativeFragment) setenv("OSMESA_DISABLE_NATIVE_FRAGMENT", enabled ? "0" : "1", 1);
            if (scalar) {
                setenv("OSMESA_SHADER_KERNEL", "0", 1);
                setenv("OSMESA_DISABLE_FAST_FRAGMENT_SIMD", "1", 1);
                setenv("OSMESA_DISABLE_FAST_FRAGMENT_VM", enabled ? "0" : "1", 1);
            }
            if (varyingPlans) setenv("OSMESA_DISABLE_VARYING_PLANS", enabled ? "0" : "1", 1);
            if (inputs) setenv("OSMESA_DISABLE_INPUT_PLANS", enabled ? "0" : "1", 1);
            setenv("OSMESA_DISABLE_CONSTANT_SPANS", !direct && !setup && !plan && !gather && !emit && !prune && !inputs && !varyingPlans && !scalar && !nativeFragment && !triangleBatch && !compact && !prepared && !offset && !packets && !geometry && enabled ? "0" : "1", 1);
            setenv("OSMESA_DISABLE_DIRECT_SPANS", (direct && enabled) || plan || emit || prune || inputs || varyingPlans ? "0" : "1", 1);
            if (prune) setenv("OSMESA_DISABLE_VARYING_PRUNE", enabled ? "0" : "1", 1);
            if (emit) setenv("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", enabled ? "0" : "1", 1);
            setenv("OSMESA_DISABLE_GATHER_SPANS", gather && !enabled ? "1" : "0", 1);
            if (!inputs) setenv("OSMESA_DISABLE_SPAN_PLANS", plan && !enabled ? "1" : "0", 1);
            setenv("OSMESA_DISABLE_SHADER_SETUP", setup && !enabled ? "1" : "0", 1);
#endif
            ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
            if (!ctx || !OSMesaMakeCurrent(ctx, framebuffer,
                    floating ? GL_FLOAT : GL_UNSIGNED_BYTE, WIDTH, HEIGHT))
                return 1;
            glViewport(0, 0, WIDTH, HEIGHT);
            glDisable(GL_DITHER);
            for (test = 0; test < CASES; ++test) {
                GLuint p = program(test);
                unsigned i, c, colors = 0, depths = 0, stencils = 0;
                GLfloat maxDelta = 0;
                struct snapshot *r = reference + test;
                if (!p) return 1;
                /* Emission/pruning also test the legacy VM, whose signed-zero
                 * branches differ. Both sides must still match exactly. */
                failures += render(p, test, enabled ? actual : r, !setup && !emit && !prune && !scalar && !nativeFragment && !triangleBatch && !compact && !prepared && !offset && !packets && !geometry, trace, triangleBatch || compact || prepared || offset || packets || geometry, compact || prepared || offset || packets || geometry, prepared || offset || packets || geometry, offset || packets || geometry, packets, geometry, shortCoverage);
                glUseProgram(0);
                glDeleteProgram(p);
                if (!enabled) continue;
                for (i = 0; i < PIXELS; ++i) {
                    for (c = 0; c < 4; ++c) {
                        GLfloat delta = fabsf(actual->rgba[i][c] - r->rgba[i][c]);
                        /* Native scalar tails may use different RSQ rounding;
                         * bytes remain exact, floats allow a few ulps. Plan,
                         * gather, emit, pruning, input plans, scalar decoding and native
                         * packet fusion keep arithmetic,
                         * so compare bits. */
                        if (plan || gather || emit || prune || inputs || varyingPlans || scalar || nativeFragment || triangleBatch || compact || prepared || offset || packets || geometry ? memcmp(actual->rgba[i] + c, r->rgba[i] + c, sizeof(GLfloat)) != 0 :
                            !(delta <= (floating ? 2e-6f : 0.0f))) ++colors;
                        if (floating && actual->rgba[i][c] == 0.0f && r->rgba[i][c] == 0.0f &&
                            memcmp(actual->rgba[i] + c, r->rgba[i] + c, sizeof(GLfloat)))
                            ++colors;
                        if (delta > maxDelta) maxDelta = delta;
                    }
                    depths += actual->depth[i] != r->depth[i];
                    stencils += actual->stencil[i] != r->stencil[i];
                }
                printf("%s: %u color, %u depth, %u stencil mismatches; "
                       "max delta %g; samples %u/%u\n", names[test], colors,
                       depths, stencils, maxDelta, actual->samples, r->samples);
                if ((packets || geometry) && actual->draws != r->draws) {
                    fprintf(stderr, "%s: per-draw fingerprints differ\n", names[test]);
                    ++failures;
                }
                failures += colors || depths || stencils || actual->samples != r->samples;
            }
            OSMesaDestroyContext(ctx);
        }
    }
    free(reference);
    free(actual);
    free(framebuffer);
    if (trace && fclose(trace)) ++failures;
    return failures != 0;
}
