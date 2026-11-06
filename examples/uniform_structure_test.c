/* Public-domain uniform aggregate, reflection and API regression. */
#define GL_GLEXT_PROTOTYPES
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)
static const char declarations[] =
    "struct Inner{float weights[3];vec2 pair[2];mat2 basis[2];};"
    "struct Light{vec4 color;Inner inner;};uniform Light lights[2];"
    "uniform int which;";
static GLuint shader(GLenum type, const char *prefix, const char *body)
{
    GLuint s = glCreateShader(type);
    GLint ok;
    const char *source[] = {prefix, body};
    char log[4096];
    glShaderSource(s, 2, source, NULL); glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "compile: %s\n%s\n%s\n", log, prefix, body);
        glDeleteShader(s); return 0;
    }
    return s;
}
static GLuint program(const char *vdecl, const char *vertex,
                      const char *fdecl, const char *fragment, int success)
{
    GLuint v = shader(GL_VERTEX_SHADER, vdecl, vertex);
    GLuint f = shader(GL_FRAGMENT_SHADER, fdecl, fragment);
    GLuint p;
    GLint ok;
    char log[4096];
    if (!v || !f) return 0;
    p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f);
    glLinkProgram(p); glGetProgramiv(p, GL_LINK_STATUS, &ok);
    glGetProgramInfoLog(p, sizeof(log), NULL, log);
    glDeleteShader(v); glDeleteShader(f);
    if (!!ok != success || (!success && !strstr(log, "Uniform declarations"))) {
        fprintf(stderr, "link status %d: %s\n", ok, log);
        glDeleteProgram(p); return 0;
    }
    return p;
}
static GLint location(GLuint p, const char *name)
{
    GLint loc = glGetUniformLocation(p, name);
    if (loc < 0) fprintf(stderr, "missing uniform %s\n", name);
    return loc;
}
static int reflection(GLuint p)
{
    GLint count, maxLength;
    unsigned seen = 0;
    int i;
    glGetProgramiv(p, GL_ACTIVE_UNIFORMS, &count);
    glGetProgramiv(p, GL_ACTIVE_UNIFORM_MAX_LENGTH, &maxLength);
    CHECK(count == 9 && maxLength > 25);
    for (i = 0; i < count; i++) {
        char name[128]; GLint size; GLenum type; GLsizei length;
        glGetActiveUniform(p, i, sizeof(name), &length, &size, &type, name);
        CHECK(length == (GLsizei) strlen(name) && length < maxLength);
        CHECK(location(p, name) >= 0);
        if (strstr(name, ".weights[0]")) {
            CHECK(size == 3 && type == GL_FLOAT); seen++;
        } else if (strstr(name, ".pair[0]")) {
            CHECK(size == 2 && type == GL_FLOAT_VEC2); seen++;
        } else if (strstr(name, ".basis[0]")) {
            CHECK(size == 2 && type == GL_FLOAT_MAT2); seen++;
        } else if (strstr(name, ".color")) {
            CHECK(size == 1 && type == GL_FLOAT_VEC4); seen++;
        } else {
            CHECK(!strcmp(name, "which") && size == 1 && type == GL_INT); seen++;
        }
    }
    CHECK(seen == 9);
    CHECK(glGetUniformLocation(p, "lights") == -1);
    CHECK(glGetUniformLocation(p, "lights[1]") == -1);
    CHECK(glGetUniformLocation(p, "lights[2].color") == -1);
    CHECK(glGetUniformLocation(p, "lights[1].inner.weights[3]") == -1);
    CHECK(glGetUniformLocation(p, "lights[1].inner.weights[-1]") == -1);
    CHECK(glGetUniformLocation(p, "lights[1].inner.weights[42949672960]") == -1);
    CHECK(glGetUniformLocation(p, "lights[1].inner.weights[1]x") == -1);
    CHECK(glGetUniformLocation(p, "lights[1].inner.basis[0][0]") == -1);
    CHECK(location(p, "lights[1].inner.weights") ==
          location(p, "lights[1].inner.weights[0]"));
    CHECK(glGetError() == GL_NO_ERROR);
    return 0;
}
static int setup(GLuint p, int which)
{
    static const GLfloat weights[] = {.25f,.5f,.75f};
    static const GLfloat pairs[] = {0,0,.25f,.5f};
    static const GLfloat matrices[] = {0,0,0,0,.75f,.125f,.25f,1};
    static const GLfloat transposed[] = {.75f,.25f,.125f,1};
    static const GLfloat colors[] = {.25f,.5f,.75f,1,0,0,0,0};
    GLfloat values[16];
    int i, j;
    char name[128];
    glUseProgram(p);
    glUniform1i(location(p,"which"), which);
    glUniform4f(location(p,"lights[0].color"),1,1,1,1);
    glUniform4f(location(p,"lights[1].color"),.25f,.5f,.75f,1);
    for (i = 0; i < 2; i++) {
        snprintf(name,sizeof(name),"lights[%d].inner.weights",i);
        glUniform1fv(location(p,name),3,weights);
        snprintf(name,sizeof(name),"lights[%d].inner.pair",i);
        glUniform2fv(location(p,name),2,pairs);
        snprintf(name,sizeof(name),"lights[%d].inner.basis",i);
        glUniformMatrix2fv(location(p,name),2,GL_FALSE,matrices);
        snprintf(name,sizeof(name),"lights[%d].inner.basis[1]",i);
        glGetUniformfv(p,location(p,name),values);
        for (j=0;j<4;j++) CHECK(values[j] == matrices[j+4]);
        glUniformMatrix2fv(location(p,name),1,GL_TRUE,transposed);
        glGetUniformfv(p,location(p,name),values);
        for (j=0;j<4;j++) CHECK(values[j] == matrices[j+4]);
    }
    /* A bulk update at an interior element is clipped to the array end. */
    glUniform1fv(location(p,"lights[1].inner.weights[1]"),3,weights);
    glGetUniformfv(p,location(p,"lights[1].inner.weights[2]"),values);
    CHECK(values[0] == .5f);
    glUniform1fv(location(p,"lights[1].inner.weights"),3,weights);
    CHECK(glGetError() == GL_NO_ERROR);
    glUniform4fv(location(p,"lights[1].color"),2,colors);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    glUniform1f(location(p,"lights[1].color"),0);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    glGetUniformfv(p,location(p,"lights[1].color"),values);
    for (j=0;j<4;j++) CHECK(values[j] == colors[j]);
    glUniformMatrix3fv(location(p,"lights[1].inner.basis"),1,GL_FALSE,colors);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    return 0;
}
static int draw(void)
{
    GLubyte pixel[4]; const int expected[] = {64,128,191,255}; int i;
    glClearColor(1,0,1,0); glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_QUADS);
    glVertex2f(-1,-1); glVertex2f(1,-1); glVertex2f(1,1); glVertex2f(-1,1);
    glEnd(); glReadPixels(2,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
    for (i=0;i<4;i++) if (abs((int)pixel[i]-expected[i])>1) {
        fprintf(stderr,"pixel %u %u %u %u\n",pixel[0],pixel[1],pixel[2],pixel[3]);
        return 1;
    }
    CHECK(glGetError() == GL_NO_ERROR); return 0;
}
static int sampler_arrays(void)
{
    GLuint p, textures[2]; GLint values[2]={0,1}, result, count; unsigned i;
    const GLubyte colors[2][4]={{255,0,0,255},{64,128,191,255}};
    p=program("", "void main(){gl_Position=gl_Vertex;}",
              "struct Surface{sampler2D image[2];vec4 tint;};uniform Surface surface[2];",
              "void main(){gl_FragColor=texture2D(surface[1].image[1],vec2(0.5))*surface[1].tint;}",1);
    CHECK(p);glUseProgram(p);
    glGenTextures(2,textures);
    for(i=0;i<2;i++) {
        glActiveTexture(GL_TEXTURE0+i);glBindTexture(GL_TEXTURE_2D,textures[i]);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,colors[i]);
    }
    glUniform1iv(location(p,"surface[1].image"),2,values);
    glUniform4f(location(p,"surface[1].tint"),1,1,1,1);
    glGetUniformiv(p,location(p,"surface[1].image[1]"),&result);CHECK(result==1);
    glGetProgramiv(p,GL_ACTIVE_UNIFORMS,&count);CHECK(count==4);
    CHECK(!draw());
    glUseProgram(0);glDeleteProgram(p);glDeleteTextures(2,textures);glActiveTexture(GL_TEXTURE0);
    CHECK(glGetError()==GL_NO_ERROR);return 0;
}

static int nested_arrays(void)
{
    GLuint p;GLfloat weights[2]={.25f,.5f};
    const char *decl="struct Part{float weights[2];};struct Whole{Part pieces[2];};uniform Whole whole;uniform int index;";
    p=program(decl,"varying vec4 value;void main(){gl_Position=gl_Vertex;"
              "value=vec4(whole.pieces[index].weights[0],whole.pieces[index].weights[1],0.75,1.0);}",
              "","varying vec4 value;void main(){gl_FragColor=value;}",1);
    CHECK(p);glUseProgram(p);glUniform1i(location(p,"index"),1);
    glUniform1fv(location(p,"whole.pieces[1].weights"),2,weights);CHECK(!draw());
    glUseProgram(0);glDeleteProgram(p);return 0;
}

int main(int argc, char **argv)
{
    static const char *expressions[] = {
        "value=lights[1].color;",
        "value=lights[which].color;",
        "value=vec4(lights[1].inner.weights[which],lights[1].inner.weights[which+1],lights[1].inner.weights[2],1.0);",
        "value=vec4(lights[1].inner.pair[which],lights[1].inner.basis[which][0].x,lights[1].inner.basis[which][1].y);",
        "mat2 m=lights[which].inner.basis[which];value=vec4(lights[which].inner.pair[which],m[0].x,m[1].y);",
        "Light copy=lights[which];value=copy.color;",
        "int i=which;Light copy=lights[i++];value=copy.color*float(i-which);"
    };
    static const char *mismatches[] = {
        "struct Inner{float weights[2];vec2 pair[2];mat2 basis[2];};struct Light{vec4 color;Inner inner;};uniform Light lights[2];",
        "struct Inner{float weights[3];vec2 pair[2];mat2 basis[2];};struct Light{Inner inner;vec4 color;};uniform Light lights[2];",
        "struct Inner{float weights[3];vec2 pair[2];mat2 basis[2];};struct Light{vec4 renamed;Inner inner;};uniform Light lights[2];",
        "struct Inner{float weights[3];vec2 pair[2];mat2 basis[2];};struct Light{vec4 color;Inner inner;};uniform Light lights[1];",
        "struct Inner{float weights[3];vec2 pair[2];mat2 basis[2];};struct OtherLight{vec4 color;Inner inner;};uniform OtherLight lights[2];"
    };
    GLubyte pixels[64]; unsigned i; GLuint p;
    const int fragment_stage = argc > 1 && !strcmp(argv[1], "--fragment");
    const int case_arg = fragment_stage ? 2 : 1;
    OSMesaContext ctx=OSMesaCreateContextExt(OSMESA_RGBA,0,0,0,NULL);
    CHECK(ctx && OSMesaMakeCurrent(ctx,pixels,GL_UNSIGNED_BYTE,4,4));
    for(i=0;i<sizeof(expressions)/sizeof(expressions[0]);i++) {
        char body[2048];
        if(argc>case_arg && (int)i!=atoi(argv[case_arg])) continue;
        if (fragment_stage) {
            snprintf(body,sizeof(body),
                     "varying vec4 forward;void main(){vec4 value;%s"
                     "gl_FragColor=value*forward;}",expressions[i]);
            p=program(declarations,
                      "varying vec4 forward;void main(){gl_Position=gl_Vertex;"
                      "forward=lights[0].color;}",declarations,body,1);
        } else {
            snprintf(body,sizeof(body),
                     "varying vec4 value;void main(){gl_Position=gl_Vertex;%s}",
                     expressions[i]);
            p=program(declarations,body,
                      "uniform int which;struct Inner{float weights[3];vec2 pair[2];mat2 basis[2];};struct Light{vec4 color;Inner inner;};uniform Light lights[2];",
                      "varying vec4 value;void main(){gl_FragColor=value*lights[0].color;}",1);
        }
        CHECK(p && !reflection(p)); CHECK(!setup(p,i==2?0:1));
        if(draw()) {
            fprintf(stderr,"%s stage case %u\n",
                    fragment_stage ? "fragment" : "vertex",i);
            return 1;
        }
        glUseProgram(0); glDeleteProgram(p);
    }
    if (fragment_stage) {
        OSMesaDestroyContext(ctx);
        puts("fragment-stage uniform aggregate rendering and API checks passed");
        return 0;
    }
    for(i=0;i<sizeof(mismatches)/sizeof(mismatches[0]);i++) {
        p=program(declarations,"void main(){gl_Position=gl_Vertex;}",
                  mismatches[i],"void main(){gl_FragColor=vec4(1.0);}",0);
        CHECK(p); glDeleteProgram(p);
    }
    CHECK(!sampler_arrays() && !nested_arrays());
    p=program("uniform vec4 tint;uniform vec4 tint;", "varying vec4 value;void main(){gl_Position=gl_Vertex;value=tint;}",
              "", "varying vec4 value;void main(){gl_FragColor=value;}",1);
    CHECK(p);glUseProgram(p);glUniform4f(location(p,"tint"),.25f,.5f,.75f,1);
    CHECK(!draw());glUseProgram(0);glDeleteProgram(p);
    {
        const char *bad="uniform float values[2];uniform float values[3];void main(){gl_FragColor=vec4(1.0);}";
        GLint status;GLuint f=glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(f,1,&bad,NULL);glCompileShader(f);
        glGetShaderiv(f,GL_COMPILE_STATUS,&status);CHECK(!status);glDeleteShader(f);
    }
    OSMesaDestroyContext(ctx);
    puts("uniform structure arrays, bulk updates, reflection and stage matching passed");
    return 0;
}
