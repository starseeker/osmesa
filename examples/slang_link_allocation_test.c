/* Failed relinks must preserve the installed program and permit retry. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
GLAPI void _mesa_test_slang_phase_fail_after(GLint, GLint);
GLAPI GLint _mesa_test_slang_phase_allocation_count(void);
GLAPI GLboolean _mesa_test_slang_parameter_recovery(void);
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); return 1; } } while (0)
static GLuint shader(GLenum type, const char *source)
{
    GLint status;
    GLuint s=glCreateShader(type);
    glShaderSource(s,1,&source,NULL);glCompileShader(s);
    glGetShaderiv(s,GL_COMPILE_STATUS,&status);
    return status?s:0;
}
static int draw(void)
{
    GLubyte pixel[4];
    glClearColor(1,0,0,0);glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_QUADS);
    glVertex2f(-1,-1);glVertex2f(1,-1);glVertex2f(1,1);glVertex2f(-1,1);
    glEnd();
    glReadPixels(2,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
    if (pixel[0]!=64 || pixel[1]!=128 || pixel[2]!=191 || pixel[3]!=255) {
        fprintf(stderr,"draw pixel %u,%u,%u,%u\n",pixel[0],pixel[1],pixel[2],pixel[3]);
        return 1;
    }
    return glGetError()!=GL_NO_ERROR;
}
static int setup(GLuint p)
{
    GLint index=glGetAttribLocation(p,"automatic");
    if (index<0 || index==1 || index==2) return 1;
    glUniform4f(glGetUniformLocation(p,"materials[1].tint"),0.25f,0.5f,0.75f,1);
    glVertexAttrib4f(1,0,0,0,0); glVertexAttrib4f(2,0,0,0,0);
    glVertexAttrib4f(index,1,1,1,1);
    glUniform1f(glGetUniformLocation(p,"materials[1].weights[1]"),1);
    return glGetError()!=GL_NO_ERROR;
}
int main(void)
{
    GLubyte pixels[4*4*4]; GLint linked,count,i;char log[4096];
    GLuint v,f,p;
    OSMesaContext ctx=OSMesaCreateContextExt(OSMESA_RGBA,24,0,0,NULL);
    CHECK(ctx && OSMesaMakeCurrent(ctx,pixels,GL_UNSIGNED_BYTE,4,4));
    CHECK(_mesa_test_slang_parameter_recovery());
    v=shader(GL_VERTEX_SHADER,"attribute vec4 bound1,bound2,automatic;varying vec4 color;void main(){gl_Position=gl_Vertex;color=bound1+bound2+automatic;}");
    f=shader(GL_FRAGMENT_SHADER,"struct Material{vec4 tint;float weights[2];};uniform Material materials[2];varying vec4 color;void main(){gl_FragColor=color*materials[1].tint*materials[1].weights[1];}");
    CHECK(v && f);p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);
    glBindAttribLocation(p,1,"bound1");glBindAttribLocation(p,2,"bound2");
    _mesa_test_slang_phase_fail_after(3,-1); glLinkProgram(p);
    glGetProgramiv(p,GL_LINK_STATUS,&linked);CHECK(linked);
    count=_mesa_test_slang_phase_allocation_count();CHECK(count>0 && count<4096);
    glUseProgram(p);CHECK(!setup(p) && !draw());
    for (i=0;i<count;i++) {
        _mesa_test_slang_phase_fail_after(3,i);glLinkProgram(p);
        glGetProgramiv(p,GL_LINK_STATUS,&linked);
        glGetProgramInfoLog(p,sizeof(log),NULL,log);
        if (linked || !strstr(log,"Out of memory")) {
            fprintf(stderr,"link allocation %d/%d: status=%d %s\n",i,count,linked,log);return 1;
        }
        CHECK(!draw()); /* Still installed: old code and uniform values. */
        _mesa_test_slang_phase_fail_after(3,-1);glLinkProgram(p);
        glGetProgramiv(p,GL_LINK_STATUS,&linked);CHECK(linked);
        CHECK(!setup(p) && !draw());
    }
    {
        const char *mismatch = "varying vec4 color[2];void main(){gl_FragColor=color[0]+color[1];}";
        glShaderSource(f,1,&mismatch,NULL);glCompileShader(f);
        glGetShaderiv(f,GL_COMPILE_STATUS,&linked);CHECK(linked);
        glLinkProgram(p);glGetProgramiv(p,GL_LINK_STATUS,&linked);CHECK(!linked);
        glGetProgramInfoLog(p,sizeof(log),NULL,log);
        CHECK(strstr(log,"Varying declarations") && !draw());
        glUseProgram(0);glUseProgram(p);
        CHECK(glGetError()==GL_INVALID_OPERATION);
    }
    glUseProgram(0);glDeleteProgram(p);glDeleteShader(v);glDeleteShader(f);
    CHECK(glGetError()==GL_NO_ERROR);OSMesaDestroyContext(ctx);
    printf("%d failed relinks preserved code, values, and bindings; retries passed\n",count);
    return 0;
}
