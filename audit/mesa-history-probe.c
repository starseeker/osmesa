/* Public-domain diagnostic probes for the Mesa history audit. */
#define GL_GLEXT_PROTOTYPES
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef PROBE_PTHREADS
#include <pthread.h>
static void *thread_start(void *arg) { return arg; }
#endif

static GLuint
shader(GLenum type, const char *source)
{
    GLuint s = glCreateShader(type);
    GLint ok;
    char log[4096];
    glShaderSource(s, 1, &source, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        printf("compile failed: %s\n", log);
        return 0;
    }
    return s;
}

static void
quad(void)
{
    glBegin(GL_QUADS);
    glVertex2f(-1, -1); glVertex2f(1, -1);
    glVertex2f(1, 1); glVertex2f(-1, 1);
    glEnd();
}

static int
shader_probe(const char *name)
{
    const char *vs = "void main(){gl_Position=gl_Vertex;}";
    const char *fs = NULL;
    GLuint v, f, p;
    GLint ok;
    GLubyte pixel[4];
    int expected[4] = {255,255,255,255}, i, fail = 0;
    if (!strcmp(name, "normal-matrix")) {
        vs = "varying vec3 n; void main(){gl_Position=gl_Vertex;"
             "n=vec3(gl_NormalMatrix[0][0],gl_NormalMatrix[1][1],gl_NormalMatrix[2][2]);}";
        fs = "varying vec3 n; void main(){gl_FragColor=vec4(n,1.0);}";
        glMatrixMode(GL_MODELVIEW);
        glScalef(2, 4, 8);
        expected[0] = 128; expected[1] = 64; expected[2] = 32;
    } else if (!strcmp(name, "global-initializer")) {
        fs = "float a=0.25;uniform float x;void main(){gl_FragColor=vec4(a*x);}";
        expected[0]=expected[1]=expected[2]=expected[3]=64;
    } else if (!strcmp(name, "matrix-padding")) {
        vs = "uniform float x; varying vec3 n; void main(){"
             "mat3 nm=gl_NormalMatrix;mat2 m=mat2(x*0.25,0.0,0.0,x*0.125);"
             "n=vec3(m*vec2(1.0,2.0),(nm*vec3(0.5)).z*0.5);"
             "gl_Position=gl_Vertex;}";
        fs = "varying vec3 n;void main(){gl_FragColor=vec4(n,1.0);}";
        expected[0]=expected[1]=expected[2]=64;
    } else if (!strcmp(name, "texture-q-derivative")) {
        GLuint tex; int level,i;
        const GLubyte colors[4][4]={{255,0,0,255},{0,255,0,255},{0,0,255,255},{255,255,255,255}};
        GLubyte pixels[8*8*4];
        glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
        for(level=0;level<4;level++) {
            int side=8>>level;
            for(i=0;i<side*side;i++) memcpy(pixels+4*i,colors[level],4);
            glTexImage2D(GL_TEXTURE_2D,level,GL_RGBA,side,side,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        }
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST_MIPMAP_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        vs="varying vec4 tc; void main(){gl_Position=gl_Vertex;tc=vec4(0.5,0.5,gl_Vertex.y*32.0,1.0);}";
        fs="uniform sampler2D tex; varying vec4 tc; void main(){gl_FragColor=texture2DProj(tex,tc);}";
        expected[0]=255; expected[1]=expected[2]=0;
    } else if (!strcmp(name, "rgb-alpha")) {
        GLuint tex; const GLubyte rgb[3]={200,100,50};
        glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,1,1,0,GL_RGB,GL_UNSIGNED_BYTE,rgb);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        fs = "uniform sampler2D tex; void main(){gl_FragColor=texture2D(tex,vec2(0.5));}";
        expected[0]=200; expected[1]=100; expected[2]=50;
    } else if (!strcmp(name, "texture-matrix")) {
        glActiveTexture(GL_TEXTURE1); glMatrixMode(GL_TEXTURE); glScalef(5,6,7);
        glActiveTexture(GL_TEXTURE0); glMatrixMode(GL_MODELVIEW);
        vs = "varying vec3 n; void main(){gl_Position=gl_Vertex;n=gl_TextureMatrix[1][2].xyz/10.0;}";
        fs = "varying vec3 n; void main(){gl_FragColor=vec4(n,1.0);}";
        expected[0]=0; expected[1]=0; expected[2]=179;
    } else if (!strcmp(name, "atan")) {
        fs = "uniform float x; void main(){gl_FragColor=vec4(atan(0.0,-x)/3.14159265);}";
    } else if (!strcmp(name, "aa-no-texture")) {
        vs = "void main(){gl_Position=gl_Vertex;gl_TexCoord[0]=vec4(0.25,0.5,0.75,1.0);}";
        fs = "void main(){gl_FragColor=gl_TexCoord[0];}";
    } else if (!strcmp(name, "struct-single")) {
        fs = "struct S {float f;}; uniform float x; void main(){float a=x*0.25;S s;s.f=x*0.5;gl_FragColor=vec4(a,s.f,a+s.f,1.0);}";
        expected[0]=64; expected[1]=128; expected[2]=191;
    } else if (!strcmp(name, "degrees")) {
        fs = "uniform float x; void main(){gl_FragColor=vec4(degrees(vec3(x))/degrees(x),1.0);}";
    } else if (!strcmp(name, "asin")) {
        fs = "uniform float x; void main(){gl_FragColor=asin(vec4(x))/1.57079632679;}";
        expected[0] = expected[1] = expected[2] = expected[3] = 85;
    } else if (!strcmp(name, "macro")) {
        fs = "#define SECOND(a,b) (b)\n"
             "void main(){gl_FragColor=vec4(SECOND(vec2(0.0,1.0),1.0));}";
    } else if (!strcmp(name, "macro-simple")) {
        fs = "#define SECOND(a,b) (b)\nvoid main(){gl_FragColor=vec4(SECOND(0.0,1.0));}";
    } else if (!strcmp(name, "continue-nested")) {
        fs = "void main(){float a=0.0;for(int i=0;i<4;i++){for(int j=0;j<3;j++){if(j==1)continue;a+=0.05;}}gl_FragColor=vec4(a,a,a,1.0);}";
        expected[0]=expected[1]=expected[2]=102;
    } else if (!strcmp(name, "continue-do")) {
        fs = "void main(){float a=0.0;int i=0;do{i++;if(i<3)continue;a+=0.25;}while(i<4);gl_FragColor=vec4(a,a,a,1.0);}";
        expected[0]=expected[1]=expected[2]=128;
    } else if (!strcmp(name, "break-else")) {
        fs = "void main(){float a=0.0;for(int i=0;i<4;i++){if(i>1)break;else a+=0.25;}gl_FragColor=vec4(a,a,a,1.0);}";
        expected[0]=expected[1]=expected[2]=128;
    } else if (!strcmp(name, "continue")) {
        fs = "void main(){float a=0.0;for(int i=0;i<4;i++){if(i<2)continue;a+=0.25;}"
             "gl_FragColor=vec4(a,a,a,1.0);}";
        expected[0] = expected[1] = expected[2] = 128;
    } else return 2;
    v = shader(GL_VERTEX_SHADER, vs);
    f = shader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 1;
    p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { printf("link failed\n"); return 1; }
    glUseProgram(p);
    glUniform1f(glGetUniformLocation(p, "x"), !strcmp(name,"asin") ? 0.5f : 1.0f);
    if (!strcmp(name,"aa-no-texture")) {
        glEnable(GL_LINE_SMOOTH); glBegin(GL_LINES);
        glVertex2f(-0.75f,0); glVertex2f(0.75f,0); glEnd();
    } else quad();
    glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    if (!strcmp(name,"aa-no-texture")) printf("aa-no-texture: draw completed\n");
    else printf("%s: rgba=%u,%u,%u,%u expected=%d,%d,%d,%d\n",name,
           pixel[0],pixel[1],pixel[2],pixel[3],expected[0],expected[1],expected[2],expected[3]);
    if (strcmp(name,"aa-no-texture"))
        for (i=0;i<4;i++) if (abs((int)pixel[i]-expected[i])>1) fail=1;
    glUseProgram(0); glDeleteProgram(p); glDeleteShader(v); glDeleteShader(f);
    return fail;
}

static int
blit_probe(GLenum filter, GLboolean flip)
{
    PFNGLBLITFRAMEBUFFEREXTPROC blit = (PFNGLBLITFRAMEBUFFEREXTPROC) OSMesaGetProcAddress("glBlitFramebufferEXT");
    GLuint fb[2], rb[2];
    int i;
    GLubyte row[8];
    if (!blit) return 2;
    glGenFramebuffersEXT(2,fb); glGenRenderbuffersEXT(2,rb);
    for(i=0;i<2;i++) {
        glBindFramebufferEXT(GL_FRAMEBUFFER,fb[i]);
        glBindRenderbufferEXT(GL_RENDERBUFFER,rb[i]);
        glRenderbufferStorageEXT(GL_RENDERBUFFER,GL_RGBA8,i?2:3,1);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,rb[i]);
        glDrawBuffer(GL_COLOR_ATTACHMENT0); glReadBuffer(GL_COLOR_ATTACHMENT0);
        if(glCheckFramebufferStatusEXT(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) return 2;
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER,fb[0]); glEnable(GL_SCISSOR_TEST);
    for(i=0;i<3;i++) {
        glScissor(i,0,1,1); glClearColor(i*100.0f/255,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
    }
    glDisable(GL_SCISSOR_TEST);
    glBindFramebufferEXT(GL_READ_FRAMEBUFFER,fb[0]);
    glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER,fb[1]);
    blit(0,0,3,1,flip?2:0,0,flip?0:2,1,GL_COLOR_BUFFER_BIT,filter);
    glBindFramebufferEXT(GL_READ_FRAMEBUFFER,fb[1]);
    glReadPixels(0,0,2,1,GL_RGBA,GL_UNSIGNED_BYTE,row);
    if (flip) { GLubyte tmp=row[0]; row[0]=row[4]; row[4]=tmp; }
    printf("blit-%s: red=%u,%u expected=%s\n",filter==GL_NEAREST?"nearest":"linear",
           row[0],row[4],filter==GL_NEAREST?"0,200":"25,175");
    glBindFramebufferEXT(GL_FRAMEBUFFER,0); glDeleteFramebuffersEXT(2,fb); glDeleteRenderbuffersEXT(2,rb);
    return filter==GL_NEAREST ? (row[0]!=0 || row[4]!=200) :
        (abs((int)row[0]-25)>1 || abs((int)row[4]-175)>1);
}

int
main(int argc, char **argv)
{
    OSMesaContext ctx;
    GLubyte image[8*8*4];
    GLfloat float_image[8*8*4];
    const char *name;
    int result = 2;
    setvbuf(stdout,NULL,_IONBF,0);
    if(argc!=2) { fprintf(stderr,"supply a probe name\n"); return 2; }
    name=argv[1];
    ctx=OSMesaCreateContextExt(OSMESA_RGBA,24,8,0,NULL);
    if(!ctx || !OSMesaMakeCurrent(ctx,!strcmp(name,"float-blend")?(void *)float_image:(void *)image,
            !strcmp(name,"float-blend")?GL_FLOAT:GL_UNSIGNED_BYTE,8,8)) return 2;
    glViewport(0,0,8,8);
    if(!strcmp(name,"clip-restore")) {
        glEnable(GL_CLIP_PLANE0); glPushAttrib(GL_TRANSFORM_BIT);
        glDisable(GL_CLIP_PLANE0); glEnable(GL_CLIP_PLANE1); glPopAttrib();
        printf("clip-restore: plane0=%d plane1=%d expected=1,0\n",
               glIsEnabled(GL_CLIP_PLANE0),glIsEnabled(GL_CLIP_PLANE1));
        result=!glIsEnabled(GL_CLIP_PLANE0) || glIsEnabled(GL_CLIP_PLANE1);
    } else if(!strcmp(name,"transform-flags")) {
        glEnable(GL_NORMALIZE); glEnable(GL_RESCALE_NORMAL);
        glPushAttrib(GL_TRANSFORM_BIT);
        glDisable(GL_NORMALIZE); glDisable(GL_RESCALE_NORMAL); glPopAttrib();
        result=!glIsEnabled(GL_NORMALIZE) || !glIsEnabled(GL_RESCALE_NORMAL);
        printf("transform-flags: normalize=%d rescale=%d expected=1,1\n",glIsEnabled(GL_NORMALIZE),glIsEnabled(GL_RESCALE_NORMAL));
    } else if(!strcmp(name,"half-float-store")) {
        GLuint tex; GLushort h[4]; const GLfloat f[4]={-2,0.5f,0.25f,1};
        glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F_ARB,1,1,0,GL_RGBA,GL_FLOAT,f);
        glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_HALF_FLOAT_ARB,h);
        printf("half-float-store: %x,%x,%x,%x expected=c000,3800,3400,3c00\n",h[0],h[1],h[2],h[3]);
        result=h[0]!=0xc000 || h[1]!=0x3800 || h[2]!=0x3400 || h[3]!=0x3c00;
        glGetTexImage(GL_TEXTURE_2D,0,GL_LUMINANCE_ALPHA,GL_HALF_FLOAT_ARB,h);
        printf("half-float-luminance: %x,%x expected=bd00,3c00\n",h[0],h[1]);
        result |= h[0]!=0xbd00 || h[1]!=0x3c00;
        glDeleteTextures(1,&tex);
    } else if(!strcmp(name,"srgb-enable-restore")) {
        glEnable(GL_FRAMEBUFFER_SRGB); glPushAttrib(GL_ENABLE_BIT);
        glDisable(GL_FRAMEBUFFER_SRGB); glPopAttrib();
        printf("srgb-enable-restore: enabled=%d expected=1\n",glIsEnabled(GL_FRAMEBUFFER_SRGB));
        result=!glIsEnabled(GL_FRAMEBUFFER_SRGB);
    } else if(!strcmp(name,"depth-bounds-restore")) {
        PFNGLDEPTHBOUNDSEXTPROC bounds = (PFNGLDEPTHBOUNDSEXTPROC) OSMesaGetProcAddress("glDepthBoundsEXT");
        GLdouble b[2];
        if(!bounds) return 2;
        bounds(0.2,0.8); glEnable(GL_DEPTH_BOUNDS_TEST_EXT);
        glPushAttrib(GL_DEPTH_BUFFER_BIT);
        bounds(0.3,0.7); glDisable(GL_DEPTH_BOUNDS_TEST_EXT); glPopAttrib();
        glGetDoublev(GL_DEPTH_BOUNDS_EXT,b);
        printf("depth-bounds-restore: enabled=%d bounds=%g,%g expected=1 0.2,0.8\n",glIsEnabled(GL_DEPTH_BOUNDS_TEST_EXT),b[0],b[1]);
        result=!glIsEnabled(GL_DEPTH_BOUNDS_TEST_EXT) ||
            !(b[0]>0.199999 && b[0]<0.200001 && b[1]>0.799999 && b[1]<0.800001);
    } else if(!strcmp(name,"depth-texture-restore")) {
        GLuint tex; GLint mode,func,depth;
        glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
        glPushAttrib(GL_TEXTURE_BIT);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,GL_COMPARE_R_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_FUNC,GL_GREATER);
        glTexParameteri(GL_TEXTURE_2D,GL_DEPTH_TEXTURE_MODE,GL_ALPHA);
        glPopAttrib();
        glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_MODE,&mode);
        glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_COMPARE_FUNC,&func);
        glGetTexParameteriv(GL_TEXTURE_2D,GL_DEPTH_TEXTURE_MODE,&depth);
        printf("depth-texture-restore: mode=0x%x func=0x%x depth=0x%x expected=0,0x203,0x1909\n",mode,func,depth);
        result=mode!=GL_NONE || func!=GL_LEQUAL || depth!=GL_LUMINANCE;
        glDeleteTextures(1,&tex);
    } else if(!strcmp(name,"half-float")) {
        GLuint tex; GLfloat pixel[4];
        const GLushort half[4]={0x3c00,0x3800,0x3400,0x3c00};
        glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F_ARB,1,1,0,GL_RGBA,GL_HALF_FLOAT_ARB,half);
        glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_FLOAT,pixel);
        printf("half-float: rgba=%g,%g,%g,%g expected=1,0.5,0.25,1\n",pixel[0],pixel[1],pixel[2],pixel[3]);
        result=!(pixel[0]==1 && pixel[1]==0.5f && pixel[2]==0.25f && pixel[3]==1);
        glDeleteTextures(1,&tex);
    } else if(!strcmp(name,"float-blend")) {
        GLfloat pixel[4]; int i;
        glClearColor(0.2f,0.4f,0.6f,1); glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_BLEND); glBlendColor(0.5f,0.5f,0.5f,0.5f);
        glBlendFunc(GL_CONSTANT_COLOR,GL_ONE_MINUS_CONSTANT_COLOR);
        glColor4f(0.8f,0.6f,0.4f,1); quad();
        glReadPixels(4,4,1,1,GL_RGBA,GL_FLOAT,pixel);
        printf("float-blend: rgba=%g,%g,%g,%g expected=0.5,0.5,0.5,1\n",pixel[0],pixel[1],pixel[2],pixel[3]);
        result=0;
        for(i=0;i<4;i++) if(!(pixel[i]>(i==3?0.99f:0.49f) && pixel[i]<(i==3?1.01f:0.51f))) result=1;
    } else if(!strcmp(name,"cube-tie") || !strcmp(name,"srgb")) {
        GLuint tex; GLubyte pixel[4]; int i;
        glGenTextures(1,&tex);
        if(!strcmp(name,"cube-tie")) {
            const GLubyte colors[6][4]={{255,0,0,255},{255,0,0,255},{0,255,0,255},{0,255,0,255},{0,0,255,255},{0,0,255,255}};
            glBindTexture(GL_TEXTURE_CUBE_MAP,tex);
            for(i=0;i<6;i++) glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X+i,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,colors[i]);
            glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_CUBE_MAP,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glEnable(GL_TEXTURE_CUBE_MAP); glTexCoord3f(1,1,0);
        } else {
            const GLubyte red[4]={255,0,0,255};
            glBindTexture(GL_TEXTURE_2D,tex);
            glTexImage2D(GL_TEXTURE_2D,0,GL_SRGB8_EXT,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,red);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glEnable(GL_TEXTURE_2D); glTexCoord2f(0.5f,0.5f);
        }
        glTexEnvi(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_REPLACE); quad();
        glReadPixels(4,4,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
        printf("%s: rgba=%u,%u,%u,%u expected=%s\n",name,pixel[0],pixel[1],pixel[2],pixel[3],
               !strcmp(name,"cube-tie")?"red or green (never blue)":"255,0,0,255");
        result=!strcmp(name,"cube-tie") ? (pixel[2]!=0 || (pixel[0]!=255 && pixel[1]!=255)) : (pixel[0]!=255 || pixel[1]!=0 || pixel[2]!=0);
        glDeleteTextures(1,&tex);
    } else if(!strcmp(name,"buffer-replace")) {
        GLuint b; void *map; GLenum e;
        glGenBuffers(1,&b); glBindBuffer(GL_ARRAY_BUFFER,b);
        glBufferData(GL_ARRAY_BUFFER,16,NULL,GL_STATIC_DRAW);
        map=glMapBuffer(GL_ARRAY_BUFFER,GL_WRITE_ONLY);
        if(!map) return 2;
        glBufferData(GL_ARRAY_BUFFER,32,NULL,GL_STATIC_DRAW); e=glGetError();
        printf("buffer-replace: error=0x%x expected=0\n",e);
        result=e!=GL_NO_ERROR; glDeleteBuffers(1,&b);
    } else if(!strcmp(name,"material-face") || !strcmp(name,"material-shininess")) {
        GLenum e; const GLfloat value[4]={129,0,0,0};
        glMaterialfv(!strcmp(name,"material-face")?0xdead:GL_FRONT,
                     GL_SHININESS,value); e=glGetError();
        printf("%s: error=0x%x expected=0x%x\n",name,e,
               !strcmp(name,"material-face")?GL_INVALID_ENUM:GL_INVALID_VALUE);
        result=e!=(!strcmp(name,"material-face")?GL_INVALID_ENUM:GL_INVALID_VALUE);
    } else if(!strcmp(name,"hash-high-name")) {
        GLuint t=0;
#ifdef PROBE_PTHREADS
        pthread_t thread;
        if (pthread_create(&thread,NULL,thread_start,NULL) || pthread_join(thread,NULL)) return 2;
#endif
        glBindTexture(GL_TEXTURE_2D,~0u-1);
        printf("hash-high-name: calling glGenTextures after binding UINT_MAX-1\n");
        glGenTextures(1,&t);
        printf("hash-high-name: returned %u\n",t); result=0;
    } else if(!strcmp(name,"arb-attrib")) {
        const char *p="!!ARBvp1.0\nATTRIB a=vertex.attrib[15];\nMOV result.position,a;\nEND\n";
        GLuint id;
        glGenProgramsARB(1,&id); glBindProgramARB(GL_VERTEX_PROGRAM_ARB,id);
        glProgramStringARB(GL_VERTEX_PROGRAM_ARB,GL_PROGRAM_FORMAT_ASCII_ARB,(GLsizei)strlen(p),p);
        { GLenum e=glGetError(); printf("arb-attrib: error=0x%x expected=0\n",e); result=e!=GL_NO_ERROR; }
        glDeleteProgramsARB(1,&id);
    } else if(!strcmp(name,"shader-destroy")) {
        GLuint sh=glCreateShader(GL_FRAGMENT_SHADER), prog, fillers[1022];
        int i;
        /* Put the program before its deleted attached shader in one hash
         * bucket, so its cleanup callback removes the next walk entry. */
        for (i=0;i<1022;i++) fillers[i]=glCreateProgram();
        prog=glCreateProgram();
        for (i=0;i<1022;i++) glDeleteProgram(fillers[i]);
        glAttachShader(prog,sh); glDeleteShader(sh);
        printf("shader-destroy: releasing program %u with deleted shader %u\n",prog,sh);
        result=0;
    } else if(!strcmp(name,"material-scalar")) {
        GLenum e;
        glMateriali(GL_FRONT,GL_AMBIENT,1);
        e=glGetError();
        printf("material-scalar: error=0x%x expected=0x%x\n",e,GL_INVALID_ENUM);
        result=e!=GL_INVALID_ENUM;
    } else if(!strcmp(name,"blit-nearest")) result=blit_probe(GL_NEAREST,GL_FALSE);
    else if(!strcmp(name,"blit-linear")) result=blit_probe(GL_LINEAR,GL_FALSE);
    else if(!strcmp(name,"blit-nearest-flip")) result=blit_probe(GL_NEAREST,GL_TRUE);
    else if(!strcmp(name,"blit-linear-flip")) result=blit_probe(GL_LINEAR,GL_TRUE);
    else result=shader_probe(name);
    if(glGetError()!=GL_NO_ERROR) { printf("unexpected GL error\n"); result=2; }
    OSMesaDestroyContext(ctx);
    return result;
}
