/* SPDX-License-Identifier: MIT
 * Check bounded lighting-style loops against independent per-point results.
 * Reuse linked programs while loop limits and indexed uniforms change.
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

static GLuint
compile(GLenum type, const char *source)
{
    GLuint shader = glCreateShader(type);
    GLint ok;
    glShaderSource(shader, 1, &source, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint
make_program(int nested)
{
    const char *vertex =
        "#version 110\nvarying vec4 v;"
        "void main() { gl_Position=gl_Vertex; v=gl_MultiTexCoord0; }";
    char fragment[2048];
    GLuint vs, fs, program;
    GLint ok;
    snprintf(fragment, sizeof(fragment),
        "#version 110\nvarying vec4 v; uniform int limit; uniform int inner;"
        "uniform vec4 weights[8];"
        "void main() { vec4 c=vec4(0.0); int i=0;"
        "for(i=0; i<8; ++i) {"
        "  if(i>=limit || float(i)>=v.x) break;"
        "  if(i>=2 && v.w>0.5) break;"
        "  c.r += pow(v.y+weights[i].x, weights[i].y)*weights[i].w;"
        "  %s"
        "  c.b += v.z*weights[i].z;"
        "} c.b += float(i)*0.03125; c.a=1.0;"
        "gl_FragColor=vec4(c.rgb*0.0625, c.a); }",
        nested ?
            "for(int j=0; j<3; ++j) { if(j>=inner) break;"
            " c.g += weights[i].z*float(j+1); }" :
            "c.g += weights[i].z;");
    vs = compile(GL_VERTEX_SHADER, vertex);
    fs = compile(GL_FRAGMENT_SHADER, fragment);
    if (!vs || !fs) return 0;
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n", log);
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

int main(void)
{
    const GLint limits[] = {-1, 0, 1, 2, 3, 7, 8, 9};
    OSMesaContext ctx;
    GLfloat buffer[WIDTH][4], image[WIDTH][4], input[WIDTH][4], weights[8][4];
    GLuint programs[2], cases = 0, framebuffer, texture;
    GLint nested, test, inner, p, i, j, c;
    ctx = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    if (!ctx || !OSMesaMakeCurrent(ctx, buffer, GL_FLOAT, WIDTH, 1)) return 1;
    /* The default buffer can still quantize through GLchan. Use an
     * explicitly floating-point attachment so small errors remain visible. */
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F_ARB, WIDTH, 1, 0, GL_RGBA, GL_FLOAT, NULL);
    glGenFramebuffersEXT(1, &framebuffer);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT,
                              GL_TEXTURE_2D, texture, 0);
    if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT)
        return 1;
    glDrawBuffer(GL_COLOR_ATTACHMENT0_EXT);
    glReadBuffer(GL_COLOR_ATTACHMENT0_EXT);
    glViewport(0, 0, WIDTH, 1);
    glDisable(GL_DITHER);
    programs[0] = make_program(0);
    programs[1] = make_program(1);
    if (!programs[0] || !programs[1]) return 1;
    for (p = 0; p < WIDTH; ++p) {
        input[p][0] = (p % 11) - .5f;
        input[p][1] = .25f + .03125f*p;
        input[p][2] = .125f + .015625f*p;
        input[p][3] = p & 1 ? 1 : 0;
    }
    for (nested = 0; nested < 2; ++nested)
        for (test = 0; test < 16; ++test)
            for (inner = 0; inner < 4; ++inner) {
                const GLint limit = limits[test % 8];
                glUseProgram(programs[nested]);
                for (i = 0; i < 8; ++i) {
                    weights[i][0] = .03125f*(i + (test & 1));
                    weights[i][1] = (i + test) % 4 == 0 ? .5f :
                                    (i + test) % 4 == 1 ? -1.0f : 2.0f;
                    weights[i][2] = .015625f*(i + 1);
                    weights[i][3] = .125f + .015625f*test;
                }
                glUniform1i(glGetUniformLocation(programs[nested], "limit"), limit);
                glUniform1i(glGetUniformLocation(programs[nested], "inner"), inner);
                glUniform4fv(glGetUniformLocation(programs[nested], "weights"), 8, &weights[0][0]);
                glClearColor(0, 0, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                glBegin(GL_POINTS);
                for (p = 0; p < WIDTH; ++p) {
                    glMultiTexCoord4fv(GL_TEXTURE0, input[p]);
                    glVertex2f(-1 + 2*(p + .5f)/WIDTH, 0);
                }
                glEnd();
                glReadPixels(0, 0, WIDTH, 1, GL_RGBA, GL_FLOAT, image);
                if (glGetError() != GL_NO_ERROR) return 1;
                for (p = 0; p < WIDTH; ++p) {
                    GLfloat expected[4] = {0, 0, 0, 1};
                    for (i = 0; i < 8; ++i) {
                        GLfloat power, product;
                        if (i >= limit || i >= input[p][0]) break;
                        if (i >= 2 && input[p][3] > .5f) break;
                        power = (GLfloat) pow((double) (input[p][1] + weights[i][0]),
                                             (double) weights[i][1]);
                        product = power * weights[i][3];
                        expected[0] += product;
                        if (nested)
                            for (j = 0; j < 3 && j < inner; ++j)
                                expected[1] += weights[i][2] * (j + 1);
                        else expected[1] += weights[i][2];
                        expected[2] += input[p][2] * weights[i][2];
                    }
                    expected[2] += i*.03125f;
                    for (c = 0; c < 3; ++c) expected[c] *= .0625f;
                    for (c = 0; c < 4; ++c)
                        if (!(fabsf(image[p][c] - expected[c]) <= 2e-6f)) {
                            fprintf(stderr, "nested=%d limit=%d inner=%d point=%d component=%d: %.9g expected %.9g\n",
                                    nested, limit, inner, p, c, image[p][c], expected[c]);
                            return 1;
                        }
                    ++cases;
                }
            }
    glUseProgram(0);
    glDeleteProgram(programs[0]);
    glDeleteProgram(programs[1]);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glDeleteFramebuffersEXT(1, &framebuffer);
    glDeleteTextures(1, &texture);
    OSMesaDestroyContext(ctx);
    printf("Bounded loops, nested exits and changing indexed uniforms: %u points passed\n", cases);
    return 0;
}
