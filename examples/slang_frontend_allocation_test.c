/* Small, deterministic failures: no process-wide memory limits or stress. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

GLAPI void _mesa_test_slang_pool_size(GLuint);
GLAPI void _mesa_test_slang_phase_fail_after(GLint, GLint);
GLAPI GLint _mesa_test_slang_phase_allocation_count(void);
GLAPI GLboolean _mesa_test_slang_pool_recovery(void);
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); return 1; } } while (0)

static const char *sources[] = {
    "struct Result { vec4 color; };"
    "vec4 adjust(inout vec4 value, const float scale) {"
    " value *= scale; return value + vec4(0.125); }"
    "void main() { Result result; vec4 v=vec4(0.5);"
    " result.color=adjust(v,0.5); gl_FragColor=result.color+v; }",
    "void main() { vec4 v=vec4(0.25,0.5,0.75,1.0);"
    " gl_FragColor=clamp(mix(v,vec4(1.0),sin(v)),0.0,1.0); }",
    "uniform float x;float adjust(float v){if(v>0.0)return v;return -v;}"
    "void main(){vec4 a=vec4(0.0);for(int j=0;j<2;j++){"
    "if(j==1)continue;a.x+=0.25;}int k=0;do{k++;}while(k<1);"
    "bool b=(x>0.0 && k>0)||(x<0.0);a.y=b?0.5:0.25;"
    "gl_FragColor=vec4(adjust(a.x),a.y,0.75,1.0);if(x>1.0)return;}",
    "varying mat2 a[2];uniform int idx;void main(){gl_Position=gl_Vertex;"
    "a[0]=mat2(0.0);a[1]=mat2(0.0);a[idx][idx].y=0.75;"
    "a[0][0].x=0.25;a[0][1].y=0.5;}",
    "struct Part{float weights[2];mat2 basis[2];};"
    "struct Light{vec4 color;Part part;};uniform Light lights[2];uniform int index;"
    "void main(){Light value=lights[index];mat2 m=lights[index].part.basis[index];"
    "gl_FragColor=value.color*value.part.weights[index]+vec4(m[0],m[1]);}"
};

static int compile(GLuint shader)
{
    GLint status;
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    return status;
}

int main(int argc, char **argv)
{
    OSMesaContext ctx;
    GLubyte pixels[64];
    unsigned s;
    GLint phase, i, count, total = 0;
    ctx = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    CHECK(ctx && OSMesaMakeCurrent(ctx, pixels, GL_UNSIGNED_BYTE, 4, 4));
    CHECK(_mesa_test_slang_pool_recovery());
    for (s = 0; s < sizeof(sources) / sizeof(sources[0]); s++) {
        for (phase = 1; phase <= 5; phase++) {
            GLuint shader;
            if (argc > 1 && phase != atoi(argv[1])) continue;
            if (argc > 2 && s != (unsigned) atoi(argv[2])) continue;
            if (phase == 3) continue; /* Separate relink test. */
            _mesa_test_slang_pool_size(phase == 4 ? 131072 : 0);
            shader = glCreateShader(s == 3 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
            glShaderSource(shader, 1, &sources[s], NULL);
            _mesa_test_slang_phase_fail_after(phase, -1);
            CHECK(compile(shader));
            count = _mesa_test_slang_phase_allocation_count();
            glDeleteShader(shader);
            CHECK(count > 0 && count < 4096);
            printf("source %u phase %d: %d allocation checkpoints\n", s, phase, count);
            fflush(stdout);
            for (i = 0; i < count; i++) {
                char log[4096];
                if (argc > 3 && i < atoi(argv[3])) continue;
                if (argc > 4 && i >= atoi(argv[4])) break;
                /* Built-in parsing is identical: cover every extension in
                 * the first source and the final user-code pools thereafter. */
                if (phase == 4 && s && i < count - 8) continue;
                if (getenv("OSMESA_FAULT_TRACE")) {
                    fprintf(stderr,"source %u phase %d checkpoint %d/%d\n",s,phase,i,count);
                    fflush(stderr);
                }
                shader = glCreateShader(s == 3 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
                glShaderSource(shader, 1, &sources[s], NULL);
                _mesa_test_slang_phase_fail_after(phase, i);
                if (compile(shader)) {
                    fprintf(stderr, "source %u phase %d failure %d/%d compiled\n",
                            s, phase, i, count);
                    return 1;
                }
                glGetShaderInfoLog(shader, sizeof(log), NULL, log);
                CHECK(strstr(log, "Out of memory") || strstr(log, "out of memory"));
                _mesa_test_slang_phase_fail_after(0, -1);
                CHECK(compile(shader));
                glDeleteShader(shader);
                total++;
            }
        }
    }
    _mesa_test_slang_pool_size(0);
    CHECK(glGetError() == GL_NO_ERROR);
    OSMesaDestroyContext(ctx);
    printf("%d parser/inliner/arena/IR failure and retry pairs passed\n", total);
    return 0;
}
