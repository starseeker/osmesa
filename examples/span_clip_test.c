/* Public-domain regressions for clipping with arrays and interpolants. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include "main/macros.h"
#include "swrast/s_span.h"
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; \
} } while (0)
int main(void)
{
    GLcontext *ctx = (GLcontext *) calloc(1, sizeof(*ctx));
    GLframebuffer fb = {0};
    struct gl_fragment_program program = {0};
    SWspan span = {0};
    GLuint i, c;
    CHECK(ctx);
    span.array = (SWspanarrays *) calloc(1, sizeof(*span.array));
    CHECK(span.array);
    ctx->DrawBuffer = &fb;
    fb._Xmin = 0; fb._Xmax = 3; fb._Ymin = 0; fb._Ymax = 2;
    ctx->Texture._EnabledCoordUnits = 1;
    ctx->FragmentProgram._Current = &program;
    program.Base.InputsRead = FRAG_BIT_VAR(0);
    span.x = -2; span.y = 0; span.end = 6;
    span.array->ChanType = GL_UNSIGNED_BYTE;
    span.arrayMask = SPAN_RGBA | SPAN_SPEC | SPAN_Z | SPAN_INDEX |
        SPAN_COVERAGE | SPAN_TEXTURE | SPAN_LAMBDA | SPAN_FOG |
        SPAN_W | SPAN_VARYING | SPAN_MASK;
    for (i = 0; i < 6; i++) {
        span.array->mask[i] = i != 3;
        span.array->z[i] = 100 + i;
        span.array->index[i] = 200 + i;
        span.array->coverage[i] = i * 0.125f;
        span.array->lambda[0][i] = i * 0.5f;
        for (c = 0; c < 4; c++) {
            span.array->color.sz1.rgba[i][c] = i * 10 + c;
            span.array->color.sz1.spec[i][c] = i * 20 + c;
            span.array->attribs[FRAG_ATTRIB_TEX0][i][c] = i + c;
            span.array->attribs[FRAG_ATTRIB_FOGC][i][c] = i + 2*c;
            span.array->attribs[FRAG_ATTRIB_VAR0][i][c] = i + 3*c;
            span.array->attribs[FRAG_ATTRIB_WPOS][i][c] = i + 4*c;
        }
    }
    CHECK(_swrast_clip_span(ctx, &span));
    CHECK(span.x == 0 && span.end == 3);
    for (i = 0; i < 3; i++) {
        CHECK(span.array->mask[i] == (i != 1));
        CHECK(span.array->z[i] == 102 + i);
        CHECK(span.array->index[i] == 202 + i);
        CHECK(span.array->coverage[i] == (i + 2) * 0.125f);
        CHECK(span.array->lambda[0][i] == (i + 2) * 0.5f);
        for (c = 0; c < 4; c++) {
            CHECK(span.array->color.sz1.rgba[i][c] == (i + 2)*10 + c);
            CHECK(span.array->color.sz1.spec[i][c] == (i + 2)*20 + c);
            CHECK(span.array->attribs[FRAG_ATTRIB_TEX0][i][c] == i + 2 + c);
            CHECK(span.array->attribs[FRAG_ATTRIB_VAR0][i][c] == i + 2 + 3*c);
            CHECK(span.array->attribs[FRAG_ATTRIB_FOGC][i][c] == i + 2 + 2*c);
            CHECK(span.array->attribs[FRAG_ATTRIB_WPOS][i][c] == i + 2 + 4*c);
        }
    }
    span.x = -2; span.end = 6;
    span.arrayMask = 0;
    span.interpMask = SPAN_RGBA | SPAN_SPEC | SPAN_INDEX | SPAN_Z |
        SPAN_TEXTURE | SPAN_VARYING | SPAN_FOG | SPAN_W | SPAN_INT_TEXTURE;
    span.red = span.green = span.blue = span.alpha = 100;
    span.redStep = span.greenStep = span.blueStep = span.alphaStep = 5;
    span.specRed = span.specGreen = span.specBlue = 20;
    span.specRedStep = span.specGreenStep = span.specBlueStep = 3;
    span.index = 1000; span.indexStep = 20;
    span.z = 1000; span.zStep = -10;
    span.intTex[0] = 10; span.intTexStep[0] = 2;
    span.intTex[1] = 20; span.intTexStep[1] = 3;
    for (i = 0; i < FRAG_ATTRIB_MAX; i++)
        for (c = 0; c < 4; c++) {
            span.attrStart[i][c] = 10 + c;
            span.attrStepX[i][c] = 2 + c;
        }
    CHECK(_swrast_clip_span(ctx, &span));
    CHECK(span.red == 110 && span.alpha == 110 && span.specRed == 26);
    CHECK(span.index == 1040 && span.z == 980);
    CHECK(span.intTex[0] == 14 && span.intTex[1] == 26);
    CHECK(span.attrStart[FRAG_ATTRIB_WPOS][3] == 23);
    CHECK(span.attrStart[FRAG_ATTRIB_FOGC][0] == 14);
    for (c = 0; c < 4; c++) {
        CHECK(span.attrStart[FRAG_ATTRIB_TEX0][c] == 14 + 3*c);
        CHECK(span.attrStart[FRAG_ATTRIB_VAR0][c] == 14 + 3*c);
    }
    for (i = 0; i < 2; i++) {
        span.array->ChanType = i ? GL_FLOAT : GL_UNSIGNED_SHORT;
        span.arrayMask = SPAN_RGBA | SPAN_SPEC;
        span.interpMask = 0;
        span.x = -1; span.end = 3;
        for (c = 0; c < 4; c++) {
            span.array->color.sz2.rgba[1][c] = 200 + c;
            span.array->color.sz2.spec[1][c] = 400 + c;
            span.array->attribs[FRAG_ATTRIB_COL0][1][c] = 0.5f;
            span.array->attribs[FRAG_ATTRIB_COL1][1][c] = 0.25f;
        }
        CHECK(_swrast_clip_span(ctx, &span));
        if (i) CHECK(span.array->attribs[FRAG_ATTRIB_COL0][0][0] == 0.5f &&
                     span.array->attribs[FRAG_ATTRIB_COL1][0][0] == 0.25f);
        else CHECK(span.array->color.sz2.rgba[0][0] == 200 &&
                   span.array->color.sz2.spec[0][0] == 400);
    }
    span.x = INT_MAX; span.end = 2; span.arrayMask = 0;
    CHECK(!_swrast_clip_span(ctx, &span));
    span.x = INT_MIN; span.end = MAX_WIDTH;
    CHECK(!_swrast_clip_span(ctx, &span));
    span.y = 2; span.x = 0; span.end = 2;
    CHECK(!_swrast_clip_span(ctx, &span));
    span.arrayMask = SPAN_XY | SPAN_MASK;
    span.end = 3;
    for (i = 0; i < 3; i++) {
        span.array->x[i] = i - 1; span.array->y[i] = 0;
        span.array->mask[i] = i != 2;
    }
    CHECK(_swrast_clip_span(ctx, &span));
    CHECK(!span.array->mask[0] && span.array->mask[1] && !span.array->mask[2]);
    free(span.array); free(ctx);
    puts("span arrays, interpolants, types, masks, and boundaries passed");
    return 0;
}
