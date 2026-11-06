/* Public-domain deterministic compile-failure and recovery regressions. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"
GLAPI void _mesa_test_slang_fail_after(GLint allocation);
GLAPI GLint _mesa_test_slang_allocation_count(void);
GLAPI void _mesa_test_slang_mode(GLint mode);
GLAPI GLboolean _mesa_test_slang_subroutines(void);

static int compile(GLuint shader, GLint expected)
{
    GLint status;
    char log[4096];
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    glGetShaderInfoLog(shader, sizeof(log), NULL, log);
    if (status != expected || (!status && !strstr(log, "Out of memory"))) {
        fprintf(stderr, "compile status %d expected %d: %s\n",status,expected,log);
        return 1;
    }
    return 0;
}

int main(void)
{
    static const struct { GLenum type; const char *name, *source; } cases[] = {
        {GL_FRAGMENT_SHADER,"global-initializer",
         "float a=0.25;uniform float x;void main(){gl_FragColor=vec4(a*x);}"},
        {GL_FRAGMENT_SHADER,"arithmetic",
         "uniform float x;void main(){float a=x*0.25;gl_FragColor=vec4(a,a+x,a*a,1.0);}"},
        {GL_FRAGMENT_SHADER,"control-flow",
         "uniform float x;void main(){float a=0.0;for(int i=0;i<4;i++){"
         "if(i==1)continue;if(x>float(i))a+=0.1;else a=clamp(a*0.9,0.0,1.0);"
         "if(a>0.8)break;}gl_FragColor=vec4(a);}"},
        {GL_FRAGMENT_SHADER,"texture",
         "uniform sampler2D tex;void main(){gl_FragColor=texture2D(tex,gl_TexCoord[0].xy);}"},
        {GL_VERTEX_SHADER,"dynamic-matrix",
         "uniform mat4 m[2];uniform int i;void main(){gl_Position=m[i]*gl_Vertex;gl_FrontColor=gl_Color;}"},
        {GL_VERTEX_SHADER,"builtin-matrix",
         "void main(){gl_Position=gl_ModelViewProjectionMatrix*gl_Vertex;}"},
        {GL_FRAGMENT_SHADER,"vector-compare",
         "uniform float x;void main(){vec4 a=vec4(x);vec4 b=vec4(x+1.0);"
         "if(a==b)gl_FragColor=vec4(0.0);else gl_FragColor=vec4(x);}"}
    };
    GLubyte pixels[4*4*4];
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA,24,0,0,NULL);
    unsigned mode, c;
    unsigned failures = 0;
    if (!ctx || !OSMesaMakeCurrent(ctx,pixels,GL_UNSIGNED_BYTE,4,4)) return 1;
    for (mode=0;mode<3;mode++) {
        _mesa_test_slang_mode(mode);
        for (c=0;c<sizeof(cases)/sizeof(cases[0]);c++) {
            GLuint shader = glCreateShader(cases[c].type);
            const char *source = cases[c].source;
            GLint count, i;
            glShaderSource(shader,1,&source,NULL);
            _mesa_test_slang_fail_after(-1);
            if (compile(shader,GL_TRUE)) return 1;
            _mesa_test_slang_fail_after(-1);
            if (compile(shader,GL_TRUE)) return 1;
            count = _mesa_test_slang_allocation_count();
            if (count<=0 || count>4096) return 1;
            for (i=0;i<count;i++) {
                _mesa_test_slang_fail_after(i);
                if (compile(shader,GL_FALSE)) {
                    fprintf(stderr,"mode %u %s allocation %d/%d\n",mode,cases[c].name,i,count);
                    return 1;
                }
                _mesa_test_slang_fail_after(-1);
                if (compile(shader,GL_TRUE)) return 1;
                failures++;
            }
            printf("mode %u %s: %d allocation failures and recoveries passed\n",
                   mode,cases[c].name,count);
            glDeleteShader(shader);
        }
        {
            GLint count, i;
            _mesa_test_slang_fail_after(-1);
            if (!_mesa_test_slang_subroutines()) return 1;
            count = _mesa_test_slang_allocation_count();
            for (i=0;i<count;i++) {
                _mesa_test_slang_fail_after(i);
                if (_mesa_test_slang_subroutines()) return 1;
                _mesa_test_slang_fail_after(-1);
                if (!_mesa_test_slang_subroutines()) return 1;
                failures++;
            }
            printf("mode %u nested subroutines: %d failures and recoveries passed\n",mode,count);
        }
    }
    _mesa_test_slang_fail_after(-1);
    if (glGetError()!=GL_NO_ERROR) return 1;
    OSMesaDestroyContext(ctx);
    printf("%u injected allocation failures passed without memory pressure\n",failures);
    return 0;
}
