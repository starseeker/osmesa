/* SPDX-License-Identifier: MIT
 * Instantiate the shared sampling rules with a compile-time scratch bound.
 * Separate packet and span functions keep large buffers and their register
 * allocation out of the frequent four-sample callback. Intentionally no
 * include guard: s_fragprog.c includes this once for each batch size.
 */

/* The span samplers accept arrays, but assume ordered LODs when dividing
 * minification from magnification. When LOD matters, submit only monotonic
 * runs: packets can contain arbitrary branches, coordinates and biases.
 * Unordered (NaN) LODs remain single samples, preserving scalar behavior. */
static void
TEXTURE_BATCH_FUNCTION(GLcontext *ctx, GLuint unit, GLuint count,
             const GLfloat texcoords[][4], const GLfloat lodBias[],
             const GLfloat *texdx, const GLfloat *texdy, GLfloat colors[][4])
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_texture_object *texObj = ctx->Texture.Unit[unit]._Current;
    const GLboolean floating = texObj && texObj->Image[0][texObj->BaseLevel] &&
        texObj->Image[0][texObj->BaseLevel]->TexFormat->DataType == GL_FLOAT &&
        swrast->TextureSampleF[unit];
    const GLboolean needLambda = texture_needs_lod(swrast, texObj);
    GLfloat lambda[TEXTURE_BATCH_CAPACITY];
    GLchan rgba[TEXTURE_BATCH_CAPACITY][4];
    GLuint i, c, first, end;
    ASSERT(count >= TEXTURE_BATCH_MINIMUM && count <= TEXTURE_BATCH_CAPACITY);
    if (needLambda) {
        if (texdx && texObj) {
            const struct gl_texture_image *image = texObj->Image[0][texObj->BaseLevel];
            for (i = 0; i < count; ++i) {
                const GLfloat *coord = texcoords[i];
                /* Match fetch_texel_deriv, including its existing plane contract. */
                lambda[i] = _swrast_compute_lambda(texdx[0], texdy[0], texdx[1], texdy[1],
                    texdx[3], texdy[2], (GLfloat) image->WidthScale, (GLfloat) image->HeightScale,
                    coord[0], coord[1], coord[3], 1.0f / coord[3]) + lodBias[i];
            }
        } else {
            for (i = 0; i < count; ++i) lambda[i] = texdx ? 0.0f : lodBias[i];
        }
        if (texObj)
            for (i = 0; i < count; ++i)
                lambda[i] = CLAMP(lambda[i], texObj->MinLod, texObj->MaxLod);
    }
    for (first = 0; first < count; first = end) {
        /* Without LOD, one call handles even nonmonotonic per-lane bias.
         * Samplers which choose a filter or mip level retain ordered runs. */
        const GLfloat *lod = needLambda ? lambda + first : NULL;
        end = needLambda ? first + 1 : count;
        if (end < count && lambda[end] >= lambda[first]) {
            do { ++end; } while (end < count && lambda[end] >= lambda[end - 1]);
        } else if (end < count && lambda[end] <= lambda[first]) {
            do { ++end; } while (end < count && lambda[end] <= lambda[end - 1]);
        }
        if (floating)
            swrast->TextureSampleF[unit](ctx, texObj, end - first,
                texcoords + first, lod, colors + first);
        else
            swrast->TextureSample[unit](ctx, texObj, end - first,
                texcoords + first, lod, rgba + first);
    }
    if (!floating)
        for (i = 0; i < count; ++i)
            for (c = 0; c < 4; ++c) colors[i][c] = CHAN_TO_FLOAT(rgba[i][c]);
}


#undef TEXTURE_BATCH_FUNCTION
#undef TEXTURE_BATCH_CAPACITY
#undef TEXTURE_BATCH_MINIMUM
