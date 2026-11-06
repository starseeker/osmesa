/* Small, deterministic failures: no process-wide memory limits or stress. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <string.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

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
    " gl_FragColor=clamp(mix(v,vec4(1.0),sin(v)),0.0,1.0); }"
};

static int compile(GLuint shader)
{
    GLint status;
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    return status;
}

int main(void)
{
    OSMesaContext ctx;
    GLubyte pixels[64];
    unsigned s;
    GLint phase, i, count, total = 0;
    ctx = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    CHECK(ctx && OSMesaMakeCurrent(ctx, pixels, GL_UNSIGNED_BYTE, 4, 4));
    CHECK(_mesa_test_slang_pool_recovery());
    for (s = 0; s < sizeof(sources) / sizeof(sources[0]); s++) {
        for (phase = 1; phase <= 4; phase++) {
            GLuint shader;
            if (phase == 3) continue; /* Separate relink test. */
            shader = glCreateShader(GL_FRAGMENT_SHADER);
            glShaderSource(shader, 1, &sources[s], NULL);
            _mesa_test_slang_phase_fail_after(phase, -1);
            CHECK(compile(shader));
            count = _mesa_test_slang_phase_allocation_count();
            glDeleteShader(shader);
            CHECK(count > 0 && count < 4096);
            /* Pool coverage here is creation; growth is tested separately. */
            if (phase == 4) count = 2;
            for (i = 0; i < count; i++) {
                char log[4096];
                shader = glCreateShader(GL_FRAGMENT_SHADER);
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
    CHECK(glGetError() == GL_NO_ERROR);
    OSMesaDestroyContext(ctx);
    printf("%d parser/inliner/pool failure and retry pairs passed\n", total);
    return 0;
}
