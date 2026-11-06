/* Built-in structure fields must retain fixed-function state storage. */
#define GL_GLEXT_PROTOTYPES
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

static GLuint compile(GLenum type, const char *source)
{
    GLuint s = glCreateShader(type);
    GLint ok;
    char log[4096];
    glShaderSource(s, 1, &source, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "%s\n%s\n", source, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static int run(unsigned test, int vertex)
{
    static const char *expr[] = {
        "gl_FrontMaterial.diffuse", "gl_BackMaterial.diffuse",
        "vec4(gl_FrontMaterial.shininess/128.0)",
        "gl_LightModel.ambient", "gl_FrontLightModelProduct.sceneColor",
        "gl_BackLightModelProduct.sceneColor", "gl_LightSource[1].diffuse",
        "gl_FrontLightProduct[1].diffuse", "gl_BackLightProduct[1].diffuse",
        "0.5*(u.material.diffuse+gl_FrontMaterial.diffuse)"
    };
    const char *declarations =
        "struct Material {vec4 diffuse;};"
        "struct User {Material material;};uniform User u;varying vec4 color;";
    char vs[1024], fs[1024];
    GLuint v, f, p;
    GLint ok;
    int pass, component;
    snprintf(vs, sizeof(vs), "%s void main(){gl_Position=gl_Vertex;%s%s;}",
             declarations, vertex ? "color=" : "", vertex ? expr[test] : "");
    snprintf(fs, sizeof(fs), "%s void main(){gl_FragColor=%s;}",
             declarations, vertex ? "color" : expr[test]);
    v = compile(GL_VERTEX_SHADER, vs);
    f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 1;
    p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) return 1;
    glUseProgram(p);
    for (pass = 0; pass < 2; pass++) {
        GLfloat a = pass ? 0.5f : 0.25f;
        GLfloat front[4] = {a, 0.5f, 0.75f, 1};
        GLfloat back[4] = {0.75f, a, 0.25f, 1};
        GLfloat light[4] = {0.75f, 0.5f, a, 1};
        GLfloat model[4] = {a, 0.5f, 0.75f, 1};
        GLfloat ambient[4] = {0.5f, 0.5f, 0.5f, 1};
        GLfloat emission[4] = {0.125f, 0.125f, 0.125f, 1};
        GLfloat zero[4] = {0,0,0,1};
        GLfloat expected[4];
        GLubyte pixel[4];
        glMaterialfv(GL_FRONT, GL_DIFFUSE, front);
        glMaterialfv(GL_BACK, GL_DIFFUSE, back);
        glMaterialf(GL_FRONT, GL_SHININESS, a*128);
        glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, ambient);
        glMaterialfv(GL_FRONT, GL_EMISSION, emission);
        glMaterialfv(GL_BACK, GL_EMISSION, zero);
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT, model);
        glLightfv(GL_LIGHT1, GL_DIFFUSE, light);
        glUniform4fv(glGetUniformLocation(p, "u.material.diffuse"), 1, front);
        for (component = 0; component < 4; component++) {
            switch (test) {
            case 0: case 9: expected[component] = front[component]; break;
            case 1: expected[component] = back[component]; break;
            case 2: expected[component] = a; break;
            case 3: expected[component] = model[component]; break;
            case 4: expected[component] = 0.125f + 0.5f*model[component]; break;
            case 5: expected[component] = 0.5f*model[component]; break;
            case 6: expected[component] = light[component]; break;
            case 7: expected[component] = front[component]*light[component]; break;
            default: expected[component] = back[component]*light[component]; break;
            }
        }
        if (test == 4 || test == 5) expected[3] = 1;
        glClearColor(1,0,0,0); glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_QUADS);
        glVertex2f(-1,-1); glVertex2f(1,-1);
        glVertex2f(1,1); glVertex2f(-1,1);
        glEnd();
        glReadPixels(2,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
        if (glGetError() != GL_NO_ERROR) return 1;
        for (component = 0; component < 4; component++) {
            if (fabs(pixel[component] - expected[component]*255) > 1) {
                fprintf(stderr, "%s stage=%d pass=%d channel=%d: %u expected %.1f\n",
                        expr[test], vertex, pass, component,
                        pixel[component], expected[component]*255);
                return 1;
            }
        }
    }
    glUseProgram(0); glDeleteProgram(p); glDeleteShader(v); glDeleteShader(f);
    return 0;
}

int main(void)
{
    GLubyte pixels[64];
    unsigned test;
    int vertex;
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA,0,0,0,NULL);
    if (!ctx || !OSMesaMakeCurrent(ctx,pixels,GL_UNSIGNED_BYTE,4,4)) return 1;
    for (test = 0; test < 10; test++)
        for (vertex = 0; vertex < 2; vertex++)
            if (run(test, vertex)) return 1;
    OSMesaDestroyContext(ctx);
    puts("Built-in structure fields and nested user uniforms: 40 draws passed");
    return 0;
}
