/* Public-domain direct tests for texture updates, shading and attachments.
 * All images are at most 4x4; no scene graph or reference-image files needed.
 */
#define GL_GLEXT_PROTOTYPES
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr,"%d: %s (GL error 0x%x)\n",__LINE__,#x,glGetError()); return 1; } } while (0)
static GLuint shader(GLenum type, const char *source)
{
    GLint ok; char log[4096]; GLuint s=glCreateShader(type);
    glShaderSource(s,1,&source,NULL); glCompileShader(s);
    glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok) {glGetShaderInfoLog(s,sizeof(log),NULL,log);fprintf(stderr,"%s\n",log);glDeleteShader(s);return 0;}
    return s;
}
static GLuint program(const char *fragment)
{
    GLuint v=shader(GL_VERTEX_SHADER,
        "void main(){gl_Position=gl_Vertex;gl_FrontColor=gl_Color;gl_TexCoord[0]=gl_MultiTexCoord0;}");
    GLuint f=shader(GL_FRAGMENT_SHADER,fragment),p; GLint ok;
    if(!v||!f)return 0;
    p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);glLinkProgram(p);
    glGetProgramiv(p,GL_LINK_STATUS,&ok);glDeleteShader(v);glDeleteShader(f);
    if(!ok) {char log[4096];glGetProgramInfoLog(p,sizeof(log),NULL,log);fprintf(stderr,"%s\n",log);glDeleteProgram(p);return 0;}
    return p;
}
static void quad(float z)
{
    glBegin(GL_QUADS);
    glVertex3f(-1,-1,z);glVertex3f(1,-1,z);glVertex3f(1,1,z);glVertex3f(-1,1,z);
    glEnd();
}
static int pixel(int r,int g,int b)
{
    GLubyte p[4];glReadPixels(2,2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,p);
    if(abs((int)p[0]-r)>2||abs((int)p[1]-g)>2||abs((int)p[2]-b)>2) {
        fprintf(stderr,"expected %d %d %d, got %u %u %u\n",r,g,b,p[0],p[1],p[2]);return 1;
    }
    CHECK(glGetError()==GL_NO_ERROR);return 0;
}
static void filtering(GLenum target)
{
    glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(target,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(target,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
}
static int texture3(void)
{
    GLuint t,p;GLubyte data[32],green[16],out[32];unsigned i,mode;
    for(i=0;i<8;i++){data[i*4]=i<4?255:0;data[i*4+1]=0;data[i*4+2]=i<4?0:255;data[i*4+3]=255;}
    for(i=0;i<4;i++){green[i*4]=0;green[i*4+1]=255;green[i*4+2]=0;green[i*4+3]=255;}
    glGenTextures(1,&t);glBindTexture(GL_TEXTURE_3D,t);filtering(GL_TEXTURE_3D);
    glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_WRAP_R,GL_CLAMP_TO_EDGE);
    glTexImage3D(GL_TEXTURE_3D,0,GL_RGBA,2,2,2,0,GL_RGBA,GL_UNSIGNED_BYTE,data);
    p=program("uniform sampler3D image;void main(){gl_FragColor=texture3D(image,gl_TexCoord[0].xyz);}");CHECK(p);
    for(mode=0;mode<2;mode++) {
        glUseProgram(mode?p:0);glEnable(GL_TEXTURE_3D);glTexEnvi(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_REPLACE);
        glTexCoord3f(.25f,.25f,.75f);quad(0);CHECK(!pixel(0,0,255));
        glTexSubImage3D(GL_TEXTURE_3D,0,0,0,1,2,2,1,GL_RGBA,GL_UNSIGNED_BYTE,green);
        glGetTexImage(GL_TEXTURE_3D,0,GL_RGBA,GL_UNSIGNED_BYTE,out);
        CHECK(!memcmp(out,data,16)&&!memcmp(out+16,green,16));
        quad(0);CHECK(!pixel(0,255,0));
        glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexCoord3f(.5f,.5f,.5f);quad(0);CHECK(!pixel(128,128,0));
        filtering(GL_TEXTURE_3D);
        /* Redefine the bound object, rather than generating a new name. */
        glTexImage3D(GL_TEXTURE_3D,0,GL_RGBA,1,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,green);
        quad(0);CHECK(!pixel(0,255,0));
        glTexImage3D(GL_TEXTURE_3D,0,GL_RGBA,2,2,2,0,GL_RGBA,GL_UNSIGNED_BYTE,data);
    }
    glUseProgram(0);glDeleteProgram(p);glDisable(GL_TEXTURE_3D);glDeleteTextures(1,&t);
    return 0;
}
static int bump(void)
{
    GLuint t,p;unsigned pass;
    const GLubyte normals[2][4]={{128,128,255,255},{128,128,0,255}};
    const GLfloat light[4]={.5f,.5f,1,1};
    glGenTextures(1,&t);glBindTexture(GL_TEXTURE_2D,t);filtering(GL_TEXTURE_2D);
    glEnable(GL_TEXTURE_2D);glTexEnvi(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_COMBINE);
    glTexEnvi(GL_TEXTURE_ENV,GL_COMBINE_RGB,GL_DOT3_RGB);
    glTexEnvi(GL_TEXTURE_ENV,GL_SOURCE0_RGB,GL_TEXTURE);
    glTexEnvi(GL_TEXTURE_ENV,GL_SOURCE1_RGB,GL_CONSTANT);
    glTexEnvfv(GL_TEXTURE_ENV,GL_TEXTURE_ENV_COLOR,light);
    p=program("uniform sampler2D normalmap;void main(){"
        "vec3 n=normalize(texture2D(normalmap,gl_TexCoord[0].xy).xyz*2.0-1.0);"
        "float diffuse=max(n.z,0.0);float specular=pow(max(n.z,0.0),8.0);"
        "gl_FragColor=vec4(vec3(0.75*diffuse+0.25*specular),1.0);}");CHECK(p);
    for(pass=0;pass<4;pass++) {
        unsigned tilted=pass&1;
        glUseProgram(pass>=2?p:0);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,normals[tilted]);
        quad(0);CHECK(!pixel(tilted?0:255,tilted?0:255,tilted?0:255));
    }
    glUseProgram(0);glDeleteProgram(p);glDisable(GL_TEXTURE_2D);glDeleteTextures(1,&t);
    return 0;
}
static int attachments(void)
{
    GLuint f,t,d,replacement;GLint name;GLubyte red[4]={255,0,0,255};
    glDeleteRenderbuffersEXT(-1,&d);CHECK(glGetError()==GL_INVALID_VALUE);
    glGenFramebuffersEXT(1,&f);glGenTextures(1,&t);glBindTexture(GL_TEXTURE_2D,t);filtering(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,4,4,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    glGenRenderbuffersEXT(1,&d);glBindRenderbufferEXT(GL_RENDERBUFFER_EXT,d);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT,GL_DEPTH_COMPONENT24,4,4);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,f);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT,GL_COLOR_ATTACHMENT0_EXT,GL_TEXTURE_2D,t,0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT,GL_DEPTH_ATTACHMENT_EXT,GL_RENDERBUFFER_EXT,d);
    CHECK(glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT)==GL_FRAMEBUFFER_COMPLETE_EXT);
    glClearColor(0,1,0,1);glClear(GL_COLOR_BUFFER_BIT);CHECK(!pixel(0,255,0));
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,0);glDeleteTextures(1,&t);CHECK(!glIsTexture(t));
    /* An unbound framebuffer retains its attachment even when its name is reused. */
    replacement=t;glBindTexture(GL_TEXTURE_2D,replacement);filtering(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,red);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,f);
    CHECK(glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT)==GL_FRAMEBUFFER_COMPLETE_EXT);
    CHECK(!pixel(0,255,0));
    glDeleteRenderbuffersEXT(1,&d);
    glGetFramebufferAttachmentParameterivEXT(GL_FRAMEBUFFER_EXT,GL_DEPTH_ATTACHMENT_EXT,
                                             GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT,&name);
    CHECK(name==GL_NONE);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT,GL_COLOR_ATTACHMENT0_EXT,GL_TEXTURE_2D,replacement,0);
    glDeleteTextures(1,&replacement);
    /* Do not query first: queries also flush framebuffer state. */
    glClear(GL_COLOR_BUFFER_BIT);
    CHECK(glGetError()==GL_INVALID_FRAMEBUFFER_OPERATION_EXT);
    glGetFramebufferAttachmentParameterivEXT(GL_FRAMEBUFFER_EXT,GL_COLOR_ATTACHMENT0_EXT,
                                             GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT,&name);
    CHECK(name==GL_NONE);
    CHECK(glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT)!=GL_FRAMEBUFFER_COMPLETE_EXT);
    {
        GLuint other;
        glGenFramebuffersEXT(1,&other);
        glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT,other);
        glGenRenderbuffersEXT(1,&d);glBindRenderbufferEXT(GL_RENDERBUFFER_EXT,d);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT,GL_DEPTH_COMPONENT24,1,1);
        glFramebufferRenderbufferEXT(GL_DRAW_FRAMEBUFFER_EXT,GL_DEPTH_ATTACHMENT_EXT,GL_RENDERBUFFER_EXT,d);
        glFramebufferRenderbufferEXT(GL_READ_FRAMEBUFFER_EXT,GL_DEPTH_ATTACHMENT_EXT,GL_RENDERBUFFER_EXT,d);
        glDeleteRenderbuffersEXT(1,&d);
        glGetFramebufferAttachmentParameterivEXT(GL_DRAW_FRAMEBUFFER_EXT,GL_DEPTH_ATTACHMENT_EXT,
                                                 GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT,&name);
        CHECK(name==GL_NONE);
        glGetFramebufferAttachmentParameterivEXT(GL_READ_FRAMEBUFFER_EXT,GL_DEPTH_ATTACHMENT_EXT,
                                                 GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT,&name);
        CHECK(name==GL_NONE);
        glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT,0);glDeleteFramebuffersEXT(1,&other);
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,0);glDeleteFramebuffersEXT(1,&f);
    CHECK(glGetError()==GL_NO_ERROR);return 0;
}
static int shadow(void)
{
    GLuint f,t,write,read,depth,compare;GLfloat value=.5f;unsigned pass;
    glGenTextures(1,&t);glBindTexture(GL_TEXTURE_2D,t);filtering(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F_ARB,4,4,0,GL_RGBA,GL_FLOAT,NULL);
    glGenFramebuffersEXT(1,&f);glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,f);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT,GL_COLOR_ATTACHMENT0_EXT,GL_TEXTURE_2D,t,0);
    CHECK(glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT)==GL_FRAMEBUFFER_COMPLETE_EXT);
    write=program("uniform float distance;void main(){gl_FragColor=vec4(distance,distance*distance,0.0,1.0);}");CHECK(write);
    glUseProgram(write);glUniform1f(glGetUniformLocation(write,"distance"),.5f);quad(0);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT,0);
    read=program("uniform sampler2D moments;uniform float distance;void main(){"
        "vec2 m=texture2D(moments,vec2(0.5)).xy;float delta=distance-m.x;"
        "float variance=max(m.y-m.x*m.x,0.0)+0.001;"
        "float upper=variance/(variance+delta*delta);"
        "float visibility=max(distance<=m.x?1.0:0.0,upper*smoothstep(0.1,1.0,upper));"
        "gl_FragColor=vec4(vec3(visibility),1.0);}");CHECK(read);
    glUseProgram(read);
    for(pass=0;pass<2;pass++) {
        glUniform1f(glGetUniformLocation(read,"distance"),pass?.8f:.4f);quad(0);
        CHECK(!pixel(pass?0:255,pass?0:255,pass?0:255));
    }
    glGenTextures(1,&depth);glBindTexture(GL_TEXTURE_2D,depth);filtering(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT24,1,1,0,GL_DEPTH_COMPONENT,GL_FLOAT,&value);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_R_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_FUNC,GL_LEQUAL);
    compare=program("uniform sampler2DShadow depthmap;uniform float reference;"
        "void main(){gl_FragColor=shadow2D(depthmap,vec3(0.5,0.5,reference));}");CHECK(compare);
    glUseProgram(compare);
    for(pass=0;pass<2;pass++) {
        glUniform1f(glGetUniformLocation(compare,"reference"),pass?.75f:.25f);quad(0);
        CHECK(!pixel(pass?0:255,pass?0:255,pass?0:255));
    }
    glUseProgram(0);glDeleteProgram(write);glDeleteProgram(read);glDeleteProgram(compare);
    glDeleteTextures(1,&t);glDeleteTextures(1,&depth);glDeleteFramebuffersEXT(1,&f);return 0;
}
static int depth_stencil(void)
{
    GLuint p=program("void main(){gl_FragColor=gl_Color;gl_FragDepth=gl_FragCoord.z;}");
    GLubyte color[2][64],stencil[2][16];GLfloat depth[2][16];unsigned pass,i;CHECK(p);
    glEnable(GL_DEPTH_TEST);glEnable(GL_STENCIL_TEST);glDepthFunc(GL_LESS);
    for(pass=0;pass<2;pass++) {
        glUseProgram(pass?p:0);glClearColor(0,0,0,0);glClearDepth(.9);glClearStencil(0);
        glStencilMask(255);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
        glStencilFunc(GL_ALWAYS,3,255);glStencilOp(GL_KEEP,GL_INCR,GL_REPLACE);
        glColor3f(1,0,0);quad(0);glColor3f(0,1,0);quad(.5f);
        glStencilFunc(GL_EQUAL,4,255);glColor3f(0,0,1);quad(-.5f);
        glStencilFunc(GL_EQUAL,0,255);glStencilOp(GL_INVERT,GL_KEEP,GL_KEEP);
        glColor3f(1,1,0);quad(-.75f);
        glReadPixels(0,0,4,4,GL_RGBA,GL_UNSIGNED_BYTE,color[pass]);
        glReadPixels(0,0,4,4,GL_DEPTH_COMPONENT,GL_FLOAT,depth[pass]);
        glReadPixels(0,0,4,4,GL_STENCIL_INDEX,GL_UNSIGNED_BYTE,stencil[pass]);
        for(i=0;i<16;i++) {
            CHECK(color[pass][4*i]==0&&color[pass][4*i+1]==0&&color[pass][4*i+2]==255);
            CHECK(fabs(depth[pass][i]-.25f)<.00001f&&stencil[pass][i]==251);
        }
    }
    CHECK(!memcmp(color[0],color[1],64)&&!memcmp(stencil[0],stencil[1],16));
    glUseProgram(0);glDeleteProgram(p);glDisable(GL_DEPTH_TEST);glDisable(GL_STENCIL_TEST);
    CHECK(glGetError()==GL_NO_ERROR);return 0;
}
int main(int argc,char **argv)
{
    GLubyte pixels[64];int result=1;
    OSMesaContext ctx=OSMesaCreateContextExt(OSMESA_RGBA,24,8,0,NULL);
    CHECK(ctx&&OSMesaMakeCurrent(ctx,pixels,GL_UNSIGNED_BYTE,4,4));
    if(argc==2) {
        if(!strcmp(argv[1],"texture3"))result=texture3();
        if(!strcmp(argv[1],"bump"))result=bump();
        if(!strcmp(argv[1],"shadow"))result=shadow();
        if(!strcmp(argv[1],"attachments"))result=attachments();
        if(!strcmp(argv[1],"depth-stencil"))result=depth_stencil();
    }
    OSMesaDestroyContext(ctx);
    if(!result)printf("%s direct rendering contract passed\n",argv[1]);
    return result;
}
