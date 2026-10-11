/* SPDX-License-Identifier: MIT
 * Compare packet texture execution with the established interpreter,
 * including sampler changes made after the kernel has been cached.
 */
#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

#define WIDTH 67
#define HEIGHT 43
#define PIXELS (WIDTH * HEIGHT)
#define CASES 37
#define ARB_CASES 3
#define DRAWS 7

static const GLenum targets[] = {
    GL_TEXTURE_2D, GL_TEXTURE_1D, GL_TEXTURE_3D, GL_TEXTURE_CUBE_MAP,
    GL_TEXTURE_2D /* shadow comparison */
};

static unsigned
texture_target(int test)
{
    if (test >= 15 && test <= 18) return test - 14;
    if (test >= 24 && test <= 26) return test - 23;
    return 0;
}

struct snapshot {
    GLfloat rgba[PIXELS][4];
    GLuint depth[PIXELS], samples;
    GLubyte stencil[PIXELS];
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
    static const char *samplers[] = {
        "sampler2D", "sampler1D", "sampler3D", "samplerCube", "sampler2DShadow"
    };
    const char *vertex =
        "#version 110\nvarying vec4 v; void main() {"
        "gl_Position = gl_Vertex; v = gl_MultiTexCoord0;"
        "gl_TexCoord[0] = gl_MultiTexCoord0;"
        "gl_TexCoord[1] = gl_MultiTexCoord0; }";
    static const char *expressions[CASES] = {
        "vec4 c = texture2D(tex0, v.xy);",
        "vec4 c = texture2DProj(tex0, v);",
        "vec4 c = texture2D(tex0, v.xy, bias);",
        "vec4 c = texture2D(tex0, v.yx*0.7+vec2(0.13))*0.75+vec4(0.1);",
        "vec4 a = texture2D(tex0, v.xy); vec4 c = texture2D(tex1, a.yx*0.7+0.13);",
        "vec4 c; if (v.x < 0.45) c = texture2D(tex0, v.xy);"
        "else c = texture2D(tex1, v.xy);",
        "vec4 c = vec4(0.2); if (v.x > 0.5) c = texture2D(tex0, v.xy);"
        "else if (v.x < -100.0) c = texture2D(tex1, v.xy/zero);",
        "vec2 a = texture2D(tex0, v.xy).ga; vec4 c = vec4(a, a.yx);",
        "vec4 c = texture2D(tex0, gl_TexCoord[0].xy);",
        "vec4 c = texture2D(tex0, gl_TexCoord[1].xy, bias);",
        "vec4 c = texture2D(tex0, v.xy)*1.5-0.25;",
        "vec4 c = texture2D(tex0, v.xy); gl_FragDepth = 0.2 + v.y*0.05;",
        "vec4 c = texture2D(tex0, v.xy);",
        "vec4 c = texture2D(tex0, v.xy); if (c.g < 0.5) discard;",
        "vec4 c = vec4(0.0); for (int i=0; i<loops; ++i)"
        "c += texture2D(tex0, v.xy+float(i)*0.07)*0.25;",
        "vec4 c = texture1D(tex0, v.x);",
        "vec4 c = texture3D(tex0, v.xyz);",
        "vec4 c = textureCube(tex0, vec3(v.xy-0.7, v.z-0.2));",
        "vec4 c = shadow2D(tex0, v.xyz);",
        "vec4 c = texture2D(tex0, vec2(0.31,0.63));",
        /* The uniform stays dynamic in the compiled program. At zero,
         * the image also checks the VM fallback for points and lines. */
        "vec4 a = texture2D(tex0, v.xy); vec4 c = a + zero*dFdx(a);",
        /* Packet LODs need not be monotonic. Alternate minification and
         * magnification along spans, across quads and under branch masks. */
        "float b = mod(floor(gl_FragCoord.x),2.0)*4.0-1.25;"
        "vec4 c = texture2D(tex0, v.xy, b);",
        "float b = mod(floor(gl_FragCoord.x)+floor(gl_FragCoord.y),2.0)*4.0-1.25;"
        "vec4 a = texture2D(tex0, v.xy, b); vec4 c = a + zero*dFdx(a);",
        "float b = mod(floor(gl_FragCoord.x),2.0)*4.0-1.25;"
        "vec4 c = vec4(0.2); if (mod(floor(gl_FragCoord.x),3.0) != 1.0)"
        "c = texture2D(tex0, v.xy, b);",
        "float b = mod(floor(gl_FragCoord.x),2.0)*4.0-1.25;"
        "vec4 c = texture1D(tex0, v.x, b);",
        "float b = mod(floor(gl_FragCoord.x),2.0)*4.0-1.25;"
        "vec4 c = texture3D(tex0, v.xyz, b);",
        "float b = mod(floor(gl_FragCoord.x),2.0)*4.0-1.25;"
        "vec4 c = textureCube(tex0, vec3(v.xy-0.7, v.z-0.2), b);",
        /* Generic inputs also permit direct span interpolation. Exercise
         * nonmonotonic bias and branch masks without gl_FragCoord. */
        "float x = floor(v.x*31.0); float b = mod(x,2.0)*4.0-1.25;"
        "vec4 c = vec4(0.2); if (mod(x,3.0) != 1.0)"
        "c = texture2D(tex0, v.xy, b);",
        /* Share each numerator between an input and an analytic derivative
         * before sampling, then use the input again after the callback. */
        "vec2 p = v.xy + vec2(dFdx(v.x),dFdy(v.y));"
        "vec4 c = texture2D(tex0, p)*0.75 + vec4(v.xy, v.yx)*0.05;",
        /* Direct sampler spans must retain source aliases, changing
         * uniform coordinate expressions, and per-pixel bias. */
        "vec4 c = texture2D(tex0, v.yx);",
        "vec4 c = texture2D(tex0, v.xx);",
        "vec4 c = texture2D(tex0, uv.xy*0.75+vec2(0.1));",
        "vec4 c = texture2D(tex0, v.xy, v.w);",
        "vec4 c = texture2DProj(tex0, vec4(v.xy, v.z, uv.w));",
        /* Block slots share uniforms, fixed interpolants and facing only
         * within the current draw/span; later invocations refresh them. */
        "vec4 c = texture2D(tex0, uv.xy)*0.75 + uv.zzzz;",
        "vec4 c = texture2DProj(tex0, v)*vec4(v.zzz, 0.75);",
        "vec4 c = texture2D(tex0, v.xy)*(gl_FrontFacing ? 0.75 : 0.5);"
    };
    char fragment[2000];
    GLuint vs, fs, p;
    GLint ok;
    snprintf(fragment, sizeof(fragment),
        "#version 110\nvarying vec4 v; uniform %s tex0, tex1;"
        "uniform float bias, zero; uniform vec4 uv; uniform int loops; void main() { %s %s = c; }",
        samplers[texture_target(test)],
        test < CASES ? expressions[test] : test == CASES ?
            "vec4 c = vec4(0.5 + 0.25*dFdx(texture2D(tex0, v.xy).rgb), 1.0);" :
            "vec4 c = vec4(0.5 + 0.25*dFdy(texture2D(tex0, v.xy).rgb), 1.0);",
        test == 12 ? "gl_FragData[0]" : "gl_FragColor");
    vs = compile(GL_VERTEX_SHADER, vertex);
    fs = compile(GL_FRAGMENT_SHADER, fragment);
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

/* GLSL lowering currently copies texture operands through temporaries.
 * Direct assembly inputs ensure the analytic-LOD callbacks also run. */
static GLuint
analytic_program(int test)
{
    static const char *opcodes[ARB_CASES] = {"TEX", "TXP", "TXB"};
    char source[160];
    GLuint p;
    snprintf(source, sizeof(source),
        "!!ARBfp1.0\n%s result.color, fragment.texcoord[0], texture[0], 2D;\nEND\n",
        opcodes[test]);
    glGenProgramsARB(1, &p);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p);
    glProgramStringARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB,
                       strlen(source), source);
    if (glGetError() != GL_NO_ERROR) {
        fprintf(stderr, "ARB texture program: %s\n", glGetString(GL_PROGRAM_ERROR_STRING_ARB));
        glDeleteProgramsARB(1, &p);
        return 0;
    }
    return p;
}

static void
textures(GLuint objects[2], int floating, GLenum target, int shadow)
{
    GLuint unit, level, face, i, c;
    glGenTextures(2, objects);
    for (unit = 0; unit < 2; ++unit) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(target, objects[unit]);
        glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT);
        if (shadow) {
            glTexParameteri(target, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_R_TO_TEXTURE);
            glTexParameteri(target, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
            glTexParameteri(target, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE);
        }
        for (level = 0; level < 4; ++level) {
            const GLuint size = 8 >> level;
            const GLuint count = target == GL_TEXTURE_1D ? size :
                target == GL_TEXTURE_3D ? size*size*size : size*size;
            GLubyte bytes[8*8*8*4];
            GLfloat values[8*8*8*4], depth[8*8];
            GLenum type = floating ? GL_FLOAT : GL_UNSIGNED_BYTE;
            GLint format = floating ? GL_RGBA32F_ARB : GL_RGBA;
            const void *data = floating ? (const void *) values : (const void *) bytes;
            for (i = 0; i < count; ++i)
                for (c = 0; c < 4; ++c) {
                    bytes[4*i+c] = (GLubyte) (i*37+c*53+unit*41+level*29);
                    values[4*i+c] = bytes[4*i+c]/255.0f*1.5f-0.25f;
                }
            if (shadow) {
                for (i = 0; i < count; ++i) depth[i] = bytes[4*i]/255.0f;
                glTexImage2D(target, level, GL_DEPTH_COMPONENT16, size, size, 0,
                             GL_DEPTH_COMPONENT, GL_FLOAT, depth);
            } else if (target == GL_TEXTURE_1D) {
                glTexImage1D(target, level, format, size, 0, GL_RGBA, type, data);
            } else if (target == GL_TEXTURE_3D) {
                glTexImage3D(target, level, format, size, size, size, 0, GL_RGBA, type, data);
            } else if (target == GL_TEXTURE_CUBE_MAP) {
                for (face = 0; face < 6; ++face) {
                    for (i = 0; i < count*4; ++i) {
                        bytes[i] = (GLubyte) (bytes[i] + 31);
                        values[i] = bytes[i]/255.0f*1.5f-0.25f;
                    }
                    glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, level,
                                 format, size, size, 0, GL_RGBA, type, data);
                }
            } else {
                glTexImage2D(target, level, format, size, size, 0, GL_RGBA, type, data);
            }
        }
    }
    glActiveTexture(GL_TEXTURE0);
}

static void
vertex(GLfloat x, GLfloat y, int perspective)
{
    GLfloat w = perspective ? 1.0f + .35f*x + .2f*y : 1.0f;
    glMultiTexCoord4f(GL_TEXTURE0, x*1.4f+.13f, y*1.3f+.17f, .4f, .65f+.3f*x);
    glVertex4f((2*x-1)*w, (2*y-1)*w, -.5f*w, w);
}

static int
render(GLuint p, const GLuint objects[2], GLenum target, int shadow,
       int draw, int arb, int singleRow, struct snapshot *out)
{
    GLuint query, i;
    GLubyte stipple[128];
    static const GLenum minFilter[DRAWS] = {
        GL_NEAREST, GL_LINEAR, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR_MIPMAP_LINEAR,
        GL_NEAREST_MIPMAP_NEAREST, GL_LINEAR, GL_NEAREST
    };
    static const GLenum magFilter[DRAWS] = {
        GL_NEAREST, GL_LINEAR, GL_LINEAR, GL_LINEAR, GL_LINEAR, GL_NEAREST, GL_NEAREST
    };
    static const GLfloat minLod[DRAWS] = {3.75f, -3, -.5f, 1.3f, 0, -2, 4};
    static const GLfloat maxLod[DRAWS] = {4, -1, 2.25f, 1.75f, 2, 3, 5};
    static const GLfloat shapes[][6] = {
        {0,0, 1,0, 1,1}, {0,0, 1,1, 0,1},
        {-.1f,.1f, .82f,.03f, .6f,1.1f},
        {.16f,.31f, .18f,.34f, .19f,.31f},
        {.32f,.51f, .39f,.58f, .38f,.5f}
    };
    /* Keep this batch inside clip space so even legacy texture inputs
     * reach the batch walker. A one-pixel viewport makes the surviving
     * triangles exercise initial interpolation without any row steps. */
    static const GLfloat rowShapes[][6] = {
        {0,0, 1,0, 1,1}, {0,0, 1,1, 0,1},
        {.05f,.05f, .9f,.1f, .6f,.95f},
        {.16f,.31f, .18f,.34f, .19f,.31f},
        {.32f,.45f, .39f,.75f, .38f,.1f}
    };
    const GLfloat (*drawShapes)[6] = singleRow ? rowShapes : shapes;
    glViewport(0, 0, WIDTH, singleRow ? 1 : HEIGHT);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_POLYGON_STIPPLE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClearColor(.01f,.02f,.03f,.04f);
    glClearDepth(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (arb) {
        glUseProgram(0);
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p);
        glEnable(GL_FRAGMENT_PROGRAM_ARB);
    } else {
        glDisable(GL_FRAGMENT_PROGRAM_ARB);
        glUseProgram(p);
        /* Change sampler units, bindings and filters without relinking. */
        glUniform1i(glGetUniformLocation(p, "tex0"), draw & 1);
        glUniform1i(glGetUniformLocation(p, "tex1"), 1-(draw & 1));
        glUniform1f(glGetUniformLocation(p, "bias"), draw == 3 ? -1.0f : 1.25f);
        glUniform1f(glGetUniformLocation(p, "zero"), 0);
        glUniform4f(glGetUniformLocation(p, "uv"), .13f+.11f*draw, .83f-.07f*draw,
                    .05f*(draw % 3), (GLfloat) (draw % 3 - 1));
        glUniform1i(glGetUniformLocation(p, "loops"), 3);
    }
    for (i = 0; i < 2; ++i) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(target, objects[(i + (draw >> 1)) & 1]);
        /* Move between matched filters, mipmaps and different non-mipmap
         * filters without relinking. Positive/negative LOD clamps and both
         * bias sources matter only when the selected sampler consumes LOD. */
        glTexParameteri(target, GL_TEXTURE_MAG_FILTER, magFilter[draw]);
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, minFilter[draw]);
        glTexParameterf(target, GL_TEXTURE_MIN_LOD, minLod[draw]);
        glTexParameterf(target, GL_TEXTURE_MAX_LOD, maxLod[draw]);
        glTexParameterf(target, GL_TEXTURE_LOD_BIAS, draw & 1 ? -.5f : .75f);
        glTexEnvf(GL_TEXTURE_FILTER_CONTROL, GL_TEXTURE_LOD_BIAS, .25f*i);
        if (draw == 2 && target == GL_TEXTURE_2D && !shadow) {
            const GLfloat texel[4] = {.2f, .8f, .4f, .6f};
            glTexSubImage2D(target, 0, 2, 5, 1, 1, GL_RGBA, GL_FLOAT, texel);
        }
    }
    glActiveTexture(GL_TEXTURE0);
    if (draw == 1) {
        glEnable(GL_ALPHA_TEST);
        glAlphaFunc(GL_GREATER, .45f);
    } else if (draw == 2) {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA,
                            GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    } else if (draw == 3) {
        for (i = 0; i < sizeof(stipple); ++i) stipple[i] = (GLubyte) (i*17+39);
        glEnable(GL_POLYGON_STIPPLE);
        glPolygonStipple(stipple);
        glEnable(GL_SCISSOR_TEST);
        glScissor(3, singleRow ? 0 : 2, WIDTH-7, singleRow ? 1 : HEIGHT-5);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_NOTEQUAL, 1, ~0u);
        glStencilOp(GL_ZERO, GL_INCR, GL_REPLACE);
    }
    glGenQueries(1, &query);
    glBeginQuery(GL_SAMPLES_PASSED, query);
    if (singleRow) glBegin(GL_TRIANGLES);
    for (i = 0; i < sizeof(shapes)/sizeof(shapes[0]); ++i) {
        GLuint j;
        if (!singleRow) glBegin(GL_TRIANGLES);
        for (j = 0; j < 3; ++j) vertex(drawShapes[i][2*j], drawShapes[i][2*j+1], draw & 1);
        if (!singleRow) glEnd();
    }
    if (singleRow) glEnd();
    /* Exercise the single-invocation adapters as well as triangle packets. */
    glBegin(GL_POINTS);
    vertex(.27f,.43f,0); vertex(.78f,.23f,1);
    glEnd();
    glBegin(GL_LINES);
    vertex(.1f,.73f,1); vertex(.9f,.73f,1);
    glEnd();
    glEndQuery(GL_SAMPLES_PASSED);
    glGetQueryObjectuiv(query, GL_QUERY_RESULT, &out->samples);
    glDeleteQueries(1, &query);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0,0,WIDTH,HEIGHT,GL_RGBA,GL_FLOAT,out->rgba);
    glReadPixels(0,0,WIDTH,HEIGHT,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,out->depth);
    glReadPixels(0,0,WIDTH,HEIGHT,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,out->stencil);
    return glGetError() != GL_NO_ERROR;
}

/* The old VM does not model computed derivatives as spatial quads. Compare
 * these shaders with finite differences of a separate unmodified texture
 * image, using complete 2x2 groups and identical affine input planes. */
static void
gradient_vertex(GLfloat x, GLfloat y)
{
    glMultiTexCoord4f(GL_TEXTURE0, .91f*x+.13f, 1.3f*y+.17f, 0, 1);
    glVertex2f(2*x-1, 2*y-1);
}

static int
texture_gradients(const GLuint objects[2])
{
    GLfloat (*reference)[4] = malloc(PIXELS * 4 * sizeof(GLfloat));
    GLfloat (*actual)[4] = malloc(PIXELS * 4 * sizeof(GLfloat));
    GLfloat image[8*8*4];
    int axis, failures = 0;
    if (!reference || !actual) { free(reference); free(actual); return 1; }
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_POLYGON_STIPPLE);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, objects[0]);
    /* Readback can clamp negative values before differencing. Keep this
     * independent reference in [0,1]; ordinary comparisons above use HDR. */
    for (axis = 0; axis < 8*8*4; ++axis)
        image[axis] = (GLfloat) ((axis*43+17) % 251)/255;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F_ARB, 8, 8, 0, GL_RGBA, GL_FLOAT, image);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (axis = -1; axis < 2; ++axis) {
        GLuint p = program(axis < 0 ? 0 : CASES + axis);
        int x, y, c, changed = 0;
        if (!p) { failures = 1; break; }
        glUseProgram(p);
        glUniform1i(glGetUniformLocation(p, "tex0"), 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_TRIANGLES);
        gradient_vertex(0,0); gradient_vertex(1,0); gradient_vertex(1,1);
        gradient_vertex(0,0); gradient_vertex(1,1); gradient_vertex(0,1);
        glEnd();
        glReadPixels(0,0,WIDTH,HEIGHT,GL_RGBA,GL_FLOAT,
                     axis < 0 ? reference : actual);
        if (axis >= 0)
            for (y = 0; y < HEIGHT-1; ++y)
                for (x = 0; x < WIDTH-1; ++x) {
                    int low = axis ? (y & ~1)*WIDTH + x : y*WIDTH + (x & ~1);
                    int high = low + (axis ? WIDTH : 1);
                    for (c = 0; c < 3; ++c) {
                        GLfloat want = .5f + .25f*(reference[high][c]-reference[low][c]);
                        changed += reference[high][c] != reference[low][c];
                        if (!(fabsf(actual[y*WIDTH+x][c]-want) <= 2e-6f)) {
                            if (failures < 8)
                                fprintf(stderr, "gradient %d (%d,%d,%d): got %g, want %g from %g/%g\n",
                                    axis, x, y, c, actual[y*WIDTH+x][c], want,
                                    reference[high][c], reference[low][c]);
                            ++failures;
                        }
                    }
                }
        if (axis >= 0 && !changed) {
            fprintf(stderr, "Texture derivative fixture has no changes on axis %d\n", axis);
            ++failures;
        }
        glUseProgram(0);
        glDeleteProgram(p);
    }
    failures += glGetError() != GL_NO_ERROR;
    if (failures) fprintf(stderr, "Texture quad derivatives: %d mismatches\n", failures);
    free(reference);
    free(actual);
    return failures != 0;
}

int main(int argc, char **argv)
{
    struct snapshot *reference = calloc((CASES+ARB_CASES)*DRAWS, sizeof(*reference));
    struct snapshot *actual = malloc(sizeof(*actual));
    void *framebuffer = malloc(PIXELS*4*sizeof(GLfloat));
    int floating, enabled, test, draw, failures = 0;
    int scalar = argc == 2 && !strcmp(argv[1], "--scalar");
    int direct = argc == 2 && !strcmp(argv[1], "--direct");
    int span = argc == 2 && !strcmp(argv[1], "--span");
    int gather = argc == 2 && !strcmp(argv[1], "--gather");
    int plan = argc == 2 && !strcmp(argv[1], "--plan");
    int emit = argc == 2 && !strcmp(argv[1], "--emit");
    int prune = argc == 2 && !strcmp(argv[1], "--varyings");
    int blocks = argc == 2 && !strcmp(argv[1], "--blocks");
    int sampler = argc == 2 && !strcmp(argv[1], "--sampler");
    int filter = argc == 2 && !strcmp(argv[1], "--filter");
    int repeat = argc == 2 && !strcmp(argv[1], "--repeat");
    int lod = argc == 2 && !strcmp(argv[1], "--lod");
    int singleRow = argc == 2 && !strcmp(argv[1], "--single-row");
    int automatic = argc == 2 && !strcmp(argv[1], "--automatic");
    if (argc != 1 && !scalar && !direct && !span && !blocks && !plan && !gather && !emit && !prune && !sampler && !filter && !lod && !repeat && !singleRow && !automatic) {
        fprintf(stderr, "usage: %s [--scalar|--direct|--span|--blocks|--plan|--gather|--emit|--varyings|--sampler|--filter|--lod|--repeat|--single-row|--automatic]\n", argv[0]);
        return 1;
    }
    if (!reference || !actual || !framebuffer) return 1;
    if (gather) {
#ifdef _WIN32
        _putenv_s("OSMESA_DISABLE_DIRECT_SPANS", "1");
        _putenv_s("OSMESA_DISABLE_CONSTANT_SPANS", "1");
#else
        setenv("OSMESA_DISABLE_DIRECT_SPANS", "1", 1);
        setenv("OSMESA_DISABLE_CONSTANT_SPANS", "1", 1);
#endif
    }
    if (scalar) {
#ifdef _WIN32
        _putenv_s("OSMESA_DISABLE_FAST_FRAGMENT_SIMD", "1");
#else
        setenv("OSMESA_DISABLE_FAST_FRAGMENT_SIMD", "1", 1);
#endif
    }
    for (floating = 0; floating < 2; ++floating) {
        for (enabled = 0; enabled < 2; ++enabled) {
            OSMesaContext ctx;
            GLuint objects[5][2];
            unsigned target;
            const char *selection = automatic ? (enabled ? "auto" : "0") :
                (enabled || direct || span || blocks || plan || gather ? "1" : "0");
#ifdef _WIN32
            if (!sampler && !filter && !lod && !repeat && !emit && !prune && !singleRow) _putenv_s("OSMESA_SHADER_KERNEL", selection);
            if (singleRow) _putenv_s("OSMESA_DISABLE_SINGLE_ROW_TRIANGLES", enabled ? "0" : "1");
            if (prune) _putenv_s("OSMESA_DISABLE_VARYING_PRUNE", enabled ? "0" : "1");
            if (emit) _putenv_s("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", enabled ? "0" : "1");
            if (direct) _putenv_s("OSMESA_DISABLE_DIRECT_SPANS", enabled ? "0" : "1");
            if (span) _putenv_s("OSMESA_DISABLE_TEXTURE_SPAN", enabled ? "0" : "1");
            if (gather) _putenv_s("OSMESA_DISABLE_GATHER_SPANS", enabled ? "0" : "1");
            if (plan) _putenv_s("OSMESA_DISABLE_SPAN_PLANS", enabled ? "0" : "1");
            if (blocks) _putenv_s("OSMESA_DISABLE_TEXTURE_BLOCKS", enabled ? "0" : "1");
            if (sampler) _putenv_s("OSMESA_DISABLE_DIRECT_TEXELS", enabled ? "0" : "1");
            if (filter) _putenv_s("OSMESA_DISABLE_TEXTURE_SIMD", enabled ? "0" : "1");
            if (repeat) _putenv_s("OSMESA_DISABLE_REPEAT_SAMPLER", enabled ? "0" : "1");
            if (lod) _putenv_s("OSMESA_FORCE_TEXTURE_LOD", enabled ? "0" : "1");
#else
            if (!sampler && !filter && !lod && !repeat && !emit && !prune && !singleRow) setenv("OSMESA_SHADER_KERNEL", selection, 1);
            if (singleRow) setenv("OSMESA_DISABLE_SINGLE_ROW_TRIANGLES", enabled ? "0" : "1", 1);
            if (prune) setenv("OSMESA_DISABLE_VARYING_PRUNE", enabled ? "0" : "1", 1);
            if (emit) setenv("OSMESA_DISABLE_FLOAT_VERTEX_EMIT", enabled ? "0" : "1", 1);
            if (direct) setenv("OSMESA_DISABLE_DIRECT_SPANS", enabled ? "0" : "1", 1);
            if (span) setenv("OSMESA_DISABLE_TEXTURE_SPAN", enabled ? "0" : "1", 1);
            if (gather) setenv("OSMESA_DISABLE_GATHER_SPANS", enabled ? "0" : "1", 1);
            if (plan) setenv("OSMESA_DISABLE_SPAN_PLANS", enabled ? "0" : "1", 1);
            if (blocks) setenv("OSMESA_DISABLE_TEXTURE_BLOCKS", enabled ? "0" : "1", 1);
            if (sampler) setenv("OSMESA_DISABLE_DIRECT_TEXELS", enabled ? "0" : "1", 1);
            if (filter) setenv("OSMESA_DISABLE_TEXTURE_SIMD", enabled ? "0" : "1", 1);
            if (repeat) setenv("OSMESA_DISABLE_REPEAT_SAMPLER", enabled ? "0" : "1", 1);
            if (lod) setenv("OSMESA_FORCE_TEXTURE_LOD", enabled ? "0" : "1", 1);
#endif
            ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 8, 0, NULL);
            if (!ctx || !OSMesaMakeCurrent(ctx, framebuffer,
                    floating ? GL_FLOAT : GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) return 1;
            glViewport(0,0,WIDTH,HEIGHT);
            glDisable(GL_DITHER);
            for (target = 0; target < 5; ++target)
                textures(objects[target], floating, targets[target], target == 4);
            for (test = 0; test < CASES + (lod || gather || emit || prune || singleRow ? ARB_CASES : 0); ++test) {
                GLuint p = test < CASES ? program(test) : analytic_program(test-CASES);
                target = texture_target(test);
                if (!p) return 1;
                for (draw = 0; draw < DRAWS; ++draw) {
                    struct snapshot *r = reference + test*DRAWS + draw;
                    unsigned i, c, colors = 0, depths = 0, stencils = 0;
                    failures += render(p, objects[target], targets[target], target == 4,
                                       draw, test >= CASES, singleRow, enabled ? actual : r);
                    if (!enabled) continue;
                    for (i = 0; i < PIXELS; ++i) {
                        for (c = 0; c < 4; ++c)
                            if (span || blocks || plan || gather || emit || prune || singleRow ? memcmp(&r->rgba[i][c], &actual->rgba[i][c], sizeof(GLfloat)) != 0 :
                                !(fabsf(r->rgba[i][c]-actual->rgba[i][c]) <= (floating ? 2e-6f : 0.0f))) {
                                if (colors < 4)
                                    fprintf(stderr, "pixel (%u,%u) channel %u: %g/%g\n",
                                            i % WIDTH, i / WIDTH, c,
                                            actual->rgba[i][c], r->rgba[i][c]);
                                ++colors;
                            }
                        depths += r->depth[i] != actual->depth[i];
                        stencils += r->stencil[i] != actual->stencil[i];
                    }
                    if (colors || depths || stencils || r->samples != actual->samples) {
                        fprintf(stderr, "%s case %d draw %d: %u colors, %u depth, %u stencil, samples %u/%u\n",
                            floating ? "float" : "byte", test, draw, colors, depths,
                            stencils, actual->samples, r->samples);
                        ++failures;
                    }
                }
                glUseProgram(0);
                if (test >= CASES) {
                    glDisable(GL_FRAGMENT_PROGRAM_ARB);
                    glDeleteProgramsARB(1, &p);
                } else glDeleteProgram(p);
            }
            if (floating && enabled && !scalar && !automatic) {
                const char *kernel = getenv("OSMESA_SHADER_KERNEL");
                glViewport(0, 0, WIDTH, HEIGHT);
                /* The ordinary VM's sampler comparison does not opt into
                 * spatial derivatives; those belong to the kernel executor. */
                if (kernel && kernel[0] && kernel[0] != '0')
                    failures += texture_gradients(objects[0]);
            }
            for (target = 0; target < 5; ++target) glDeleteTextures(2, objects[target]);
            OSMesaDestroyContext(ctx);
        }
    }
    free(reference);
    free(actual);
    free(framebuffer);
    printf("Texture packet comparisons: %d failures\n", failures);
    return failures != 0;
}
