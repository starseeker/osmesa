/* Varying register spans and cross-stage declaration matching. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"%d: %s\n",__LINE__,#x); return 1; } } while (0)

static GLuint shader(GLenum type,const char *source)
{
    GLint ok;
    char log[4096];
    GLuint s=glCreateShader(type);
    glShaderSource(s,1,&source,NULL);glCompileShader(s);
    glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if (!ok) {
        glGetShaderInfoLog(s,sizeof(log),NULL,log);
        fprintf(stderr,"%s\n%s\n",source,log);
        glDeleteShader(s);return 0;
    }
    return s;
}
static int positive(unsigned test)
{
    static const char *vertex[]={
        "varying vec4 a[2];void main(){gl_Position=gl_Vertex;"
        "a[0]=vec4(.25,0.,0.,.5);a[1]=vec4(0.,.5,.75,.5);}",
        "varying float a[2];varying vec2 b;void main(){gl_Position=gl_Vertex;"
        "a[0]=.25;a[1]=.75;b=vec2(.5,.125);}",
        "varying mat3 a;void main(){gl_Position=gl_Vertex;"
        "a=mat3(.25,0.,0.,0.,.5,0.,0.,0.,.75);}",
        "varying mat2 a[2];void main(){gl_Position=gl_Vertex;"
        "a[0]=mat2(.25,0.,0.,.5);a[1]=mat2(.125,0.,0.,.75);}",
        "varying vec3 a[3];void main(){gl_Position=gl_Vertex;"
        "a[0]=vec3(0.);a[1]=vec3(.125);a[2]=vec3(.25,.5,.75);}",
        "varying vec4 a[3];void main(){gl_Position=gl_Vertex;"
        "a[0]=vec4(.125);a[1]=vec4(.25,.5,.75,1.);a[2]=vec4(.875);}",
        "varying vec4 a[8];void main(){gl_Position=gl_Vertex;"
        "a[0]=vec4(0.);a[1]=vec4(.125);a[2]=vec4(.25);a[3]=vec4(.375);"
        "a[4]=vec4(.5);a[5]=vec4(.625);a[6]=vec4(.75);a[7]=vec4(.25,.5,.75,1.);}",
        "varying vec4 a[2];uniform int idx;void main(){gl_Position=gl_Vertex;"
        "a[0]=vec4(0.);a[1]=vec4(0.);a[idx]=vec4(.25,.5,.75,1.);}",
        "varying mat2 a[2];uniform int idx;void main(){gl_Position=gl_Vertex;"
        "a[0]=mat2(0.);a[1]=mat2(0.);a[idx][idx].y=.75;"
        "a[0][0].x=.25;a[0][1].y=.5;}",
        "varying vec4 a[2];varying float calls;uniform int idx;"
        "vec4 color(inout float v){v+=1.;return vec4(.25,.5,.75,1.);}"
        "void main(){gl_Position=gl_Vertex;a[0]=vec4(0.);a[1]=vec4(0.);"
        "float v=0.;int j=idx;a[j++]=color(v);calls=v*float(j-idx);}",
        "varying vec4 unused[12];varying vec4 a;void main(){gl_Position=gl_Vertex;"
        "unused[0]=vec4(.125);unused[11]=vec4(.875);a=vec4(.25,.5,.75,1.);}",
        "varying mat2 a[2];void main(){gl_Position=gl_Vertex;"
        "a[0]=mat2(.25,0.,0.,.5);a[1]=mat2(.125,0.,0.,.75);}",
        "varying vec4 unused[2];varying vec4 a;uniform int idx;"
        "void main(){gl_Position=gl_Vertex;unused[0]=vec4(.125);"
        "unused[1]=vec4(.25,.5,.75,1.);a=unused[idx];}",
        "varying vec4 dead[129];varying vec4 a;void main(){gl_Position=gl_Vertex;"
        "a=vec4(.25,.5,.75,1.);}"
    };
    static const char *fragment[]={
        "varying vec4 a[2];void main(){gl_FragColor=a[0]+a[1];}",
        "varying vec2 b;varying float a[2];void main(){gl_FragColor=vec4(a[0],b.x,a[1],1.);}",
        "varying mat3 a;void main(){gl_FragColor=vec4(a[0][0],a[1][1],a[2][2],1.);}",
        "varying mat2 a[2];void main(){gl_FragColor=vec4(a[0][0].x,a[0][1].y,a[1][1].y,1.);}",
        "varying vec3 a[3];void main(){gl_FragColor=vec4(a[2],1.);}",
        "varying vec4 a[3];uniform int idx;void main(){gl_FragColor=a[idx];}",
        "varying vec4 a[8];void main(){gl_FragColor=a[7];}",
        "varying vec4 a[2];void main(){gl_FragColor=a[1];}",
        "varying mat2 a[2];void main(){gl_FragColor=vec4(a[0][0].x,a[0][1].y,a[1][1].y,1.);}",
        "varying float calls;varying vec4 a[2];void main(){gl_FragColor=a[1]*calls;}",
        "varying vec4 a;varying vec4 dead[12];void main(){gl_FragColor=a;}",
        "varying mat2 a[2];uniform int idx;void main(){"
        "gl_FragColor=vec4(a[0][0].x,a[0][1].y,a[idx][idx].y,1.);}",
        "varying vec4 a;void main(){gl_FragColor=a;}",
        "varying vec4 a;void main(){gl_FragColor=a;}"
    };
    GLuint v=shader(GL_VERTEX_SHADER,vertex[test]);
    GLuint f=shader(GL_FRAGMENT_SHADER,fragment[test]),p;
    GLint linked;GLubyte pixel[4];char log[4096];unsigned i;
    CHECK(v && f);p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);
    glLinkProgram(p);glGetProgramiv(p,GL_LINK_STATUS,&linked);
    glGetProgramInfoLog(p,sizeof(log),NULL,log);
    if (!linked) { fprintf(stderr,"case %u: %s\n",test,log);return 1; }
    glUseProgram(p);glUniform1i(glGetUniformLocation(p,"idx"),1);
    glClearColor(1,0,0,0);glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_QUADS);glVertex2f(-1,-1);glVertex2f(1,-1);
    glVertex2f(1,1);glVertex2f(-1,1);glEnd();
    glReadPixels(2,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
    for (i=0;i<4;i++) {
        const int expected[4]={64,128,191,255};
        if (abs((int)pixel[i]-expected[i])>1) {
            fprintf(stderr,"case %u channel %u: %u expected %d\n",test,i,pixel[i],expected[i]);
            return 1;
        }
    }
    CHECK(glGetError()==GL_NO_ERROR);
    glUseProgram(0);glDeleteProgram(p);glDeleteShader(v);glDeleteShader(f);
    return 0;
}
static int mismatch(const char *vdecl,const char *fdecl,const char *vbody,const char *fbody)
{
    char vs[1024],fs[1024],log[4096];GLuint v,f,p;GLint linked;
    snprintf(vs,sizeof(vs),"%s void main(){gl_Position=gl_Vertex;%s}",vdecl,vbody);
    snprintf(fs,sizeof(fs),"%s void main(){%s}",fdecl,fbody);
    v=shader(GL_VERTEX_SHADER,vs);f=shader(GL_FRAGMENT_SHADER,fs);CHECK(v && f);
    p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);glLinkProgram(p);
    glGetProgramiv(p,GL_LINK_STATUS,&linked);glGetProgramInfoLog(p,sizeof(log),NULL,log);
    CHECK(!linked && strstr(log,"Varying"));
    glDeleteProgram(p);glDeleteShader(v);glDeleteShader(f);return 0;
}
static int register_limit(void)
{
    const char *vs="varying vec4 a[9];void main(){gl_Position=gl_Vertex;"
        "a[0]=vec4(1.);a[1]=vec4(1.);a[2]=vec4(1.);a[3]=vec4(1.);"
        "a[4]=vec4(1.);a[5]=vec4(1.);a[6]=vec4(1.);a[7]=vec4(1.);a[8]=vec4(1.);}";
    const char *fs="varying vec4 a[9];void main(){"
        "gl_FragColor=a[0]+a[1]+a[2]+a[3]+a[4]+a[5]+a[6]+a[7]+a[8];}";
    GLuint v=shader(GL_VERTEX_SHADER,vs),f=shader(GL_FRAGMENT_SHADER,fs),p;
    GLint linked;char log[4096];
    CHECK(v && f);p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);
    glLinkProgram(p);glGetProgramiv(p,GL_LINK_STATUS,&linked);
    glGetProgramInfoLog(p,sizeof(log),NULL,log);
    CHECK(!linked && strstr(log,"Too many active varying registers"));
    glDeleteProgram(p);glDeleteShader(v);glDeleteShader(f);return 0;
}

int main(int argc, char **argv)
{
    GLubyte pixels[64];unsigned i;
    OSMesaContext ctx=OSMesaCreateContextExt(OSMESA_RGBA,0,0,0,NULL);
    CHECK(ctx && OSMesaMakeCurrent(ctx,pixels,GL_UNSIGNED_BYTE,4,4));
    for (i=0;i<14;i++) {
        if (argc > 1 && i != (unsigned) atoi(argv[1])) continue;
        CHECK(!positive(i));
    }
    CHECK(!mismatch("varying vec3 a;","varying vec4 a;","a=vec3(1.);","gl_FragColor=a;"));
    CHECK(!mismatch("varying mat2 a;","varying vec4 a[2];","a=mat2(1.);","gl_FragColor=a[0]+a[1];"));
    CHECK(!mismatch("varying vec4 a[2];","varying vec4 a[3];","a[0]=vec4(1.);a[1]=vec4(1.);","gl_FragColor=a[2];"));
    CHECK(!mismatch("varying vec4 a;","varying vec4 a[1];","a=vec4(1.);","gl_FragColor=a[0];"));
    CHECK(!register_limit());
    OSMesaDestroyContext(ctx);
    puts("Varying arrays, matrices, register remapping, indexing, and type checks passed");
    return 0;
}
