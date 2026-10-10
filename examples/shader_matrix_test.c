/* SPDX-License-Identifier: MIT
 * Check named mat2/mat3/mat4 products against a scalar column-major result.
 * Uniform, local and indexed matrices can carry padded storage sizes even
 * though only the declared components participate in the multiplication.
 */
#define GL_GLEXT_PROTOTYPES
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "OSMesa/gl.h"
#include "OSMesa/glext.h"
#include "OSMesa/osmesa.h"

#define POINTS 7

static GLuint
program_for(unsigned dimension, unsigned storage)
{
    const char *fragment =
        "#version 110\nvarying vec4 result; void main(){gl_FragColor=result;}";
    const char *expression[] = {"matrix", "local", "matrices[which]", "locals[which]"};
    const char *swizzle[] = {"", "", "wz", "wzy", "wzyx"};
    char vertex[1024];
    GLuint program = glCreateProgram(), i;
    snprintf(vertex, sizeof(vertex),
        "#version 110\nuniform mat%u matrix, matrices[2]; uniform int which;"
        "attribute vec4 value; varying vec4 result; void main(){"
        "mat%u local=matrix; mat%u locals[2];"
        "locals[0]=matrix; locals[1]=matrices[1];"
        "vec%u product=%s*value.%s;"
        "result=vec4(product%s); gl_Position=ftransform();}",
        dimension, dimension, dimension, dimension, expression[storage],
        swizzle[dimension], dimension == 2 ? ",0.25,1.0" :
                            dimension == 3 ? ",1.0" : "");
    for (i = 0; i < 2; ++i) {
        const char *source = i ? fragment : vertex;
        GLuint shader = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        GLint ok;
        glShaderSource(shader, 1, &source, NULL);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[2048];
            glGetShaderInfoLog(shader, sizeof(log), NULL, log);
            fprintf(stderr, "mat%u storage %u: %s\n", dimension, storage, log);
            glDeleteShader(shader);
            glDeleteProgram(program);
            return 0;
        }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glBindAttribLocation(program, 6, "value");
    glLinkProgram(program);
    {
        GLint ok;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[2048];
            glGetProgramInfoLog(program, sizeof(log), NULL, log);
            fprintf(stderr, "mat%u storage %u link: %s\n", dimension, storage, log);
            glDeleteProgram(program);
            return 0;
        }
    }
    return program;
}

static void
upload(unsigned dimension, GLint location, GLsizei count, const GLfloat *matrix)
{
    if (dimension == 2) glUniformMatrix2fv(location, count, GL_FALSE, matrix);
    else if (dimension == 3) glUniformMatrix3fv(location, count, GL_FALSE, matrix);
    else glUniformMatrix4fv(location, count, GL_FALSE, matrix);
}

int main(void)
{
    OSMesaContext ctx = OSMesaCreateContextExt(OSMESA_RGBA, 24, 0, 0, NULL);
    GLfloat buffer[POINTS][4], pixels[POINTS][4], positions[POINTS][2];
    GLfloat values[POINTS][4];
    /* A non-uniform affine transform exercises matrix classification while
     * preserving XY, making each point's pixel independently predictable. */
    const GLfloat transform[16] = {
        1,0,0,0, 0,1,0,0, 0,0,2,0, 0,0,.25f,1
    };
    unsigned dimension, storage, update, i, c, cases = 0;
    int failed = 1;
    GLuint program = 0;
    if (!ctx || !OSMesaMakeCurrent(ctx, buffer, GL_FLOAT, POINTS, 1)) goto cleanup;
    glViewport(0, 0, POINTS, 1);
    glDisable(GL_DITHER);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(transform);
    for (i = 0; i < POINTS; ++i) {
        positions[i][0] = 2.0f * (i+.5f) / POINTS - 1.0f;
        positions[i][1] = 0;
        for (c = 0; c < 4; ++c) values[i][c] = (1+i+c) * .0625f;
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, positions);
    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, 0, values);
    for (dimension = 2; dimension <= 4; ++dimension)
    for (storage = 0; storage < 4; ++storage) {
        program = program_for(dimension, storage);
        if (!program) goto cleanup;
        glUseProgram(program);
        for (update = 0; update < 6; ++update) {
            GLfloat matrices[32];
            const unsigned size = dimension * dimension;
            const unsigned which = update % 2;
            const unsigned offset = storage >= 2 ? which * size : 0;
            for (i = 0; i < 2*size; ++i)
                matrices[i] = (1 + (i*3+update*5)%13) * .015625f;
            upload(dimension, glGetUniformLocation(program, "matrix"), 1, matrices);
            upload(dimension, glGetUniformLocation(program, "matrices[0]"), 2, matrices);
            glUniform1i(glGetUniformLocation(program, "which"), which);
            glClear(GL_COLOR_BUFFER_BIT);
            glDrawArrays(GL_POINTS, 0, POINTS);
            glReadPixels(0, 0, POINTS, 1, GL_RGBA, GL_FLOAT, pixels);
            if (glGetError() != GL_NO_ERROR) goto cleanup;
            for (i = 0; i < POINTS; ++i)
            for (c = 0; c < 4; ++c) {
                GLfloat expected = c == 3 ? 1.0f : .25f;
                if (c < dimension) {
                    unsigned column;
                    expected = 0;
                    for (column = 0; column < dimension; ++column)
                        expected += matrices[offset+column*dimension+c] * values[i][3-column];
                }
                if (fabsf(pixels[i][c]-expected) > 0.000001f) {
                    fprintf(stderr, "mat%u storage %u update %u point %u component %u: %.9g != %.9g\n",
                            dimension, storage, update, i, c, pixels[i][c], expected);
                    goto cleanup;
                }
            }
            ++cases;
        }
        glUseProgram(0);
        glDeleteProgram(program);
        program = 0;
    }
    printf("shader matrices: %u draws, %u checked components\n", cases, cases*POINTS*4);
    failed = 0;
cleanup:
    if (ctx) {
        if (program) glDeleteProgram(program);
        OSMesaDestroyContext(ctx);
    }
    return failed;
}
