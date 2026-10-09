/* Public domain. Exercise cached shaders across program/context changes. */
#define GL_GLEXT_PROTOTYPES
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <OSMesa/gl.h>
#include <OSMesa/glext.h>
#include <OSMesa/osmesa.h>

#define WIDTH 33
#define HEIGHT 17

static GLuint
compile(GLenum type, const char *text)
{
    GLuint shader = glCreateShader(type);
    GLint ok;
    glShaderSource(shader, 1, &text, NULL);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "compile: %s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint
make_program(int alternate)
{
    const char *vertex =
        "#version 110\n"
        "varying vec4 v, w, unused; void main() { gl_Position = gl_Vertex;"
        "gl_FrontColor = gl_Color; v = gl_MultiTexCoord0; w = gl_MultiTexCoord1;"
        "unused = normalize(gl_MultiTexCoord0 + vec4(.125)); }\n";
    const char *fragment[4] = {
        "#version 110\n"
        "uniform vec4 tint;\n"
        "void main() { gl_FragColor = gl_Color * tint * gl_LightModel.ambient; }\n",
        "#version 110\n"
        "uniform vec4 tint;\n"
        "void main() { gl_FragColor = gl_Color * tint.bgra * gl_LightModel.ambient; }\n",
        "#version 110\nuniform vec4 tint; uniform sampler2D tex; varying vec4 v;\n"
        "void main() { vec4 c = texture2D(tex, v.xy*0.25+0.1);"
        "gl_FragColor = c*tint*gl_LightModel.ambient; }\n",
        "#version 110\nuniform vec4 tint;"
        "void main() { gl_FragColor = tint.bgra; }\n"
    };
    const char *copyVertex =
        "#version 110\nvoid main() { gl_Position = gl_Vertex; }\n";
    GLuint vs = compile(GL_VERTEX_SHADER, alternate == 3 ? copyVertex : vertex);
    GLuint fs = compile(GL_FRAGMENT_SHADER, fragment[alternate]);
    GLuint program = glCreateProgram();
    GLint ok;
    if (vs && fs) {
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        fprintf(stderr, "link failed\n");
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

static int
draw_and_check(const GLfloat *tint, const GLfloat *ambient, int alternate,
               int pixels)
{
    GLubyte image[WIDTH * HEIGHT * 4];
    GLuint i, c;
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    if (pixels) {
        GLubyte white[WIDTH * HEIGHT * 4];
        for (i = 0; i < sizeof(white); ++i) white[i] = 255;
        glRasterPos2f(-1, -1);
        glDrawPixels(WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, white);
    } else {
        glBegin(GL_QUADS);
        glMultiTexCoord4f(GL_TEXTURE0, 0, 0, .25f, 1);
        glMultiTexCoord4f(GL_TEXTURE1, 0, 0, .4f, .6f);
        glVertex2f(-1, -1);
        glMultiTexCoord4f(GL_TEXTURE0, 1, 0, .25f, 1);
        glVertex2f(1, -1);
        glMultiTexCoord4f(GL_TEXTURE0, 1, 1, .25f, 1);
        glMultiTexCoord4f(GL_TEXTURE1, 0, 1, .4f, .6f);
        glVertex2f(1, 1);
        glMultiTexCoord4f(GL_TEXTURE0, 0, 1, .25f, 1);
        glVertex2f(-1, 1);
        glEnd();
    }
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, image);
    if (glGetError() != GL_NO_ERROR) return 0;
    for (i = 0; i < WIDTH * HEIGHT; ++i)
        for (c = 0; c < 4; ++c) {
            GLuint source = alternate && (c == 0 || c == 2) ? 2 - c : c;
            int want = (int) floor(255.0f * tint[source] * ambient[c] + 0.5f);
            if (abs(image[4 * i + c] - want) > 1) {
                fprintf(stderr, "pixel %u component %u: %u, expected %d\n",
                        i, c, image[4 * i + c], want);
                return 0;
            }
        }
    return 1;
}

static int
check_arb_source(GLenum target, const char *expected)
{
    char source[256];
    GLint length;
    glGetProgramivARB(target, GL_PROGRAM_LENGTH_ARB, &length);
    if (length < 0 || length >= (GLint) sizeof(source) ||
        length != (GLint) strlen(expected)) return 0;
    glGetProgramStringARB(target, GL_PROGRAM_STRING_ARB, source);
    return glGetError() == GL_NO_ERROR && !memcmp(source, expected, length);
}

int
main(void)
{
    OSMesaContext contexts[2] = {NULL, NULL};
    GLubyte buffers[2][WIDTH * HEIGHT * 4];
    GLuint programs[4] = {0, 0, 0, 0}, textures[2] = {0, 0};
    const GLfloat ambient[2][4] = {{1, .5f, .25f, 1}, {.25f, 1, .5f, 1}};
    GLfloat tint[4] = {.8f, .4f, .2f, 1};
    int ctx, pass, failed = 1;
    contexts[0] = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, NULL);
    contexts[1] = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, contexts[0]);
    if (!contexts[0] || !contexts[1]) goto cleanup;
    for (ctx = 0; ctx < 2; ++ctx) {
        if (!OSMesaMakeCurrent(contexts[ctx], buffers[ctx],
                               GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
        glViewport(0, 0, WIDTH, HEIGHT);
        glDisable(GL_DITHER);
        glColor4f(1, 1, 1, 1);
        glLightModelfv(GL_LIGHT_MODEL_AMBIENT, ambient[ctx]);
    }
    programs[0] = make_program(0);
    programs[1] = make_program(1);
    if (!programs[0] || !programs[1]) goto cleanup;

    for (pass = 0; pass < 20; ++pass) {
        int alternate = pass % 2;
        /* Update a shared uniform in context 1. Context 0 must see it on
         * its next draw, together with its own fixed-function state. */
        tint[0] = .1f + .03f * pass;
        for (ctx = 1; ctx >= 0; --ctx) {
            if (!OSMesaMakeCurrent(contexts[ctx], buffers[ctx],
                                   GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
            glUseProgram(programs[alternate]);
            if (ctx == 1)
                glUniform4fv(glGetUniformLocation(programs[alternate], "tint"),
                             1, tint);
            if (!draw_and_check(tint, ambient[ctx], alternate, 0)) goto cleanup;
        }
    }
    /* Keep a program bound while its shared uniform changes elsewhere.
     * There is no glUseProgram state change when context 0 resumes. */
    for (ctx = 1; ctx >= 0; --ctx) {
        if (!OSMesaMakeCurrent(contexts[ctx], buffers[ctx],
                               GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
        if (ctx == 1) {
            tint[1] = .75f;
            glUniform4fv(glGetUniformLocation(programs[1], "tint"), 1, tint);
        }
        if (!draw_and_check(tint, ambient[ctx], 1, 0)) goto cleanup;
    }
    /* Pixel rectangles enter swrast without the TNL render-start hook. */
    glUniform4f(glGetUniformLocation(programs[1], "tint"), .2f, .4f, .6f, 1);
    tint[0] = .2f; tint[1] = .4f; tint[2] = .6f;
    if (!draw_and_check(tint, ambient[0], 1, 1)) goto cleanup;

    /* Relink the same object, then rebind it in each sharing context. The
     * new executable has fresh uniform storage even if allocations reuse
     * the old instruction or program addresses. */
    for (pass = 0; pass < 4; ++pass) {
        GLint linked;
        const GLfloat zero[4] = {0, 0, 0, 0};
        glLinkProgram(programs[1]);
        glGetProgramiv(programs[1], GL_LINK_STATUS, &linked);
        if (!linked) goto cleanup;
        /* A successful relink of the current program takes effect on
         * the next draw, without MakeCurrent or another UseProgram. */
        if (!draw_and_check(zero, ambient[0], 1, 0)) goto cleanup;
        for (ctx = 1; ctx >= 0; --ctx) {
            if (!OSMesaMakeCurrent(contexts[ctx], buffers[ctx],
                                   GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
            if (pass & 1) glUseProgram(0);
            glUseProgram(programs[1]);
            if (ctx == 1)
                glUniform4fv(glGetUniformLocation(programs[1], "tint"), 1, tint);
            if (!draw_and_check(tint, ambient[ctx], 1, 0)) goto cleanup;
        }
    }
    /* Automatic uniform-color kernels must refresh live GLSL uniforms in
     * both contexts, including pixel rectangles and a relink while bound.
     * The pure-copy vertex program also qualifies for automatic selection. */
    programs[3] = make_program(3);
    if (!programs[3]) goto cleanup;
    for (pass = 0; pass < 6; ++pass) {
        const GLfloat white[4] = {1, 1, 1, 1};
        if (pass == 3) {
            GLint linked;
            const GLfloat zero[4] = {0, 0, 0, 0};
            glLinkProgram(programs[3]);
            glGetProgramiv(programs[3], GL_LINK_STATUS, &linked);
            if (!linked || !draw_and_check(zero, white, 1, 0)) goto cleanup;
        }
        tint[0] = .15f + .1f * pass;
        tint[1] = .7f - .05f * pass;
        for (ctx = 1; ctx >= 0; --ctx) {
            if (!OSMesaMakeCurrent(contexts[ctx], buffers[ctx],
                                   GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
            if (pass == 0 || pass == 3) glUseProgram(programs[3]);
            if (ctx == 1)
                glUniform4fv(glGetUniformLocation(programs[3], "tint"), 1, tint);
            if (!draw_and_check(tint, white, 1, pass & 1)) goto cleanup;
        }
    }
    /* One cached textured kernel serves both contexts, but their texture
     * bindings and ambient state differ. Relinking releases the cache's
     * reference while both adapters can still retain compiled code. Generic
     * coordinates let long spans use the direct interpolation adapter too. */
    programs[2] = make_program(2);
    if (!programs[2]) goto cleanup;
    {
        const GLubyte texels[2][4] = {{128,64,192,255}, {32,192,96,255}};
        int unit;
        glGenTextures(2, textures);
        for (unit = 0; unit < 2; ++unit) {
            glBindTexture(GL_TEXTURE_2D, textures[unit]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, texels[unit]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        }
        for (ctx = 1; ctx >= 0; --ctx) {
            if (!OSMesaMakeCurrent(contexts[ctx], buffers[ctx],
                                   GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
            for (unit = 0; unit < 2; ++unit) {
                glActiveTexture(GL_TEXTURE0 + unit);
                glBindTexture(GL_TEXTURE_2D, textures[ctx ^ unit]);
            }
            glActiveTexture(GL_TEXTURE0);
        }
        for (pass = 0; pass < 6; ++pass) {
            if (pass == 3) {
                /* Change the live input components and add derivatives.
                 * Cached span bindings must follow the new executable in
                 * both contexts; no span values may be retained either. */
                const char *replacement =
                    "#version 110\nuniform vec4 tint; uniform sampler2D tex;"
                    "uniform vec2 scale; varying vec4 v, w;"
                    "void main() { vec4 c = texture2D(tex, w.zw*0.25+0.1);"
                    /* The same cached code has different active input and
                     * derivative groups in the two sharing contexts. */
                    "float gain = .5; if (gl_LightModel.ambient.r > .5)"
                    "gain = v.z + dFdx(v.x)*scale.x + dFdy(w.y)*scale.y;"
                    "gl_FragColor = c*tint*gl_LightModel.ambient*gain; }";
                GLuint shaders[2], fs = compile(GL_FRAGMENT_SHADER, replacement);
                GLsizei count, i;
                GLint linked;
                if (!fs) goto cleanup;
                glGetAttachedShaders(programs[2], 2, &count, shaders);
                for (i = 0; i < count; ++i) {
                    GLint type;
                    glGetShaderiv(shaders[i], GL_SHADER_TYPE, &type);
                    if (type == GL_FRAGMENT_SHADER) glDetachShader(programs[2], shaders[i]);
                }
                glAttachShader(programs[2], fs);
                glDeleteShader(fs);
                glLinkProgram(programs[2]);
                glGetProgramiv(programs[2], GL_LINK_STATUS, &linked);
                if (!linked) goto cleanup;
            }
            for (ctx = 1; ctx >= 0; --ctx) {
                GLfloat expected[4];
                int c;
                if (!OSMesaMakeCurrent(contexts[ctx], buffers[ctx],
                                       GL_UNSIGNED_BYTE, WIDTH, HEIGHT)) goto cleanup;
                if (pass == 3) glUseProgram(0);
                glUseProgram(programs[2]);
                if (ctx == 1) {
                    glUniform1i(glGetUniformLocation(programs[2], "tex"), pass & 1);
                    glUniform4fv(glGetUniformLocation(programs[2], "tint"), 1, tint);
                    if (pass >= 3)
                        glUniform2f(glGetUniformLocation(programs[2], "scale"),
                                    WIDTH*.25f, HEIGHT*.25f);
                }
                for (c = 0; c < 4; ++c)
                    expected[c] = tint[c]*(texels[ctx ^ (pass & 1)][c]/255.0f)*
                                  (pass >= 3 ? (ctx ? .5f : .75f) : 1.0f);
                if (!draw_and_check(expected, ambient[ctx], 0, 0)) goto cleanup;
            }
        }
    }
    {
        const GLenum targets[2] = {GL_FRAGMENT_PROGRAM_ARB, GL_VERTEX_PROGRAM_ARB};
        const char *source[2][2] = {
            {"!!ARBfp1.0\nMOV result.color, program.env[0];\nEND\n",
             "!!ARBfp1.0\nMOV result.color, program.local[0];\nEND\n"},
            {"!!ARBvp1.0\nMOV result.position, vertex.position;\nEND\n",
             "!!ARBvp1.0\nTEMP p;\nMOV p, vertex.position;\nMOV result.position, p;\nEND\n"}
        };
        const char *invalid[2] = {
            "!!ARBfp1.0\ninvalid;\nEND\n", "!!ARBvp1.0\ninvalid;\nEND\n"
        };
        const GLfloat colors[2][4] = {{.2f, .4f, .6f, 1}, {.7f, .3f, .1f, 1}};
        const GLfloat white[4] = {1, 1, 1, 1};
        GLuint arb[2];
        int ok = 1, stage;
        glUseProgram(0);
        glGenProgramsARB(2, arb);
        for (stage = 0; stage < 2; ++stage) {
            glBindProgramARB(targets[stage], arb[stage]);
            glEnable(targets[stage]);
        }
        glProgramEnvParameter4fvARB(GL_FRAGMENT_PROGRAM_ARB, 0, colors[0]);
        glProgramLocalParameter4fvARB(GL_FRAGMENT_PROGRAM_ARB, 0, colors[1]);
        for (pass = 0; pass < 8 && ok; ++pass) {
            int version = pass % 2;
            for (stage = 0; stage < 2 && ok; ++stage) {
                GLint error;
                const char *text = source[stage][version];
                glProgramStringARB(targets[stage], GL_PROGRAM_FORMAT_ASCII_ARB,
                                   (GLsizei) strlen(text), text);
                ok = check_arb_source(targets[stage], text);
                /* Replacing a bound program retires its previous source.
                 * A syntax failure preserves both that source and rendering. */
                glProgramStringARB(targets[stage], GL_PROGRAM_FORMAT_ASCII_ARB,
                                   (GLsizei) strlen(invalid[stage]), invalid[stage]);
                ok &= glGetError() == GL_INVALID_OPERATION;
                glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &error);
                ok &= error >= 0 && check_arb_source(targets[stage], text);
            }
            ok = ok && draw_and_check(colors[version], white, 0, 0);
        }
        for (stage = 0; stage < 2; ++stage) glDisable(targets[stage]);
        glDeleteProgramsARB(2, arb);
        if (!ok) goto cleanup;
    }
    failed = 0;
cleanup:
    if (OSMesaGetCurrentContext()) {
        glUseProgram(0);
        glDeleteProgram(programs[0]);
        glDeleteProgram(programs[1]);
        glDeleteProgram(programs[2]);
        glDeleteProgram(programs[3]);
        glDeleteTextures(2, textures);
    }
    OSMesaMakeCurrent(NULL, NULL, 0, 0, 0);
    if (contexts[1]) OSMesaDestroyContext(contexts[1]);
    if (contexts[0]) OSMesaDestroyContext(contexts[0]);
    if (!failed) puts("Shared shader uniforms, textures, state, programs and pixel draws passed");
    return failed;
}
