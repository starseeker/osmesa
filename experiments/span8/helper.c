/* Full-packet arithmetic keeps libm double pow and its final float cast.
 * Uniform operands use lane zero from the ordinary four-lane bank. The
 * separate varying bank is private to each live program or draw snapshot.
 */
static void
span8_pow(GLfloat *result, const GLfloat *a, const GLfloat *b,
           GLuint varying_a, GLuint varying_b)
{
    GLuint lane;
    for (lane = 0; lane < 8; ++lane)
        result[lane] = (GLfloat) pow((double) a[varying_a ? lane : 0],
                                    (double) b[varying_b ? lane : 0]);
}

static GLboolean
span8_enabled(void)
{
#if !defined(_WIN32) && (defined(__GNUC__) || defined(__clang__))
    const char *enable = getenv("OSMESA_EXPERIMENT_SPAN8");
    if (!enable || !enable[0] || enable[0] == '0') return GL_FALSE;
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") != 0;
#else
    return GL_FALSE;
#endif
}
