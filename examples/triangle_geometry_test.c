/* SPDX-License-Identifier: MIT
 * Compare prepared geometry packets with the scalar triangle sort, edge
 * differences, area, facing and rejection rules before interpolation,
 * including the ordinary walker's exact empty one-row endpoint test.
 */
#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "swrast/s_compact.h"
#include "swrast/s_shorttri.h"

#if SWRAST_PREPARED_GEOMETRY_PACKETS
struct reference_geometry {
    GLuint order, facing;
    GLfloat dx[3], dy[3], inverseArea;
};
static GLuint emptyOneRow, coveredOneRow, topMinor, bottomMinor;
static GLuint packedShortEmpty, packedShortCovered, packedShortLate, packedShortUnknown;
static GLuint packedShortUnknownSigns;

/* Wide row traces retain the walker's modulo-32-bit edge representation,
 * then use mathematical floor instead of its biased arithmetic shift. */
static int64_t
short_row_x(int64_t edge)
{
    const uint32_t bits = (uint32_t) (edge - FIXED_EPSILON);
    const int64_t biased = bits > INT_MAX ? (int64_t) bits - INT64_C(4294967296) : bits;
    return biased / FIXED_ONE - (biased < 0 && biased % FIXED_ONE != 0);
}

static int
reference_geometry(const GLfloat *v[3], GLfloat bf, GLfloat cull,
                   struct reference_geometry *result)
{
    const GLint y0 = (GLint) v[0][1], y1 = (GLint) v[1][1], y2 = (GLint) v[2][1];
    GLuint lo, mid, hi;
    GLint x[3], y[3];
    GLfloat area;
    if (y0 <= y1) {
        if (y1 <= y2) { lo = 0; mid = 1; hi = 2; }
        else if (y2 <= y0) { lo = 2; mid = 0; hi = 1; }
        else { lo = 0; mid = 2; hi = 1; bf = -bf; }
    } else {
        if (y0 <= y2) { lo = 1; mid = 0; hi = 2; bf = -bf; }
        else if (y2 <= y1) { lo = 2; mid = 1; hi = 0; bf = -bf; }
        else { lo = 1; mid = 2; hi = 0; }
    }
    x[0] = (GLint) v[lo][0]; x[1] = (GLint) v[mid][0]; x[2] = (GLint) v[hi][0];
    y[0] = (GLint) v[lo][1]; y[1] = (GLint) v[mid][1]; y[2] = (GLint) v[hi][1];
    if ((GLuint) y[2] - (GLuint) y[0] <= ((0u - (GLuint) y[0]) & FIXED_FRAC_MASK))
        return 0;
    result->dx[0] = FixedToFloat(x[2] - x[0]);
    result->dy[0] = FixedToFloat(y[2] - y[0]);
    result->dx[1] = FixedToFloat(x[2] - x[1]);
    result->dy[1] = FixedToFloat(y[2] - y[1]);
    result->dx[2] = FixedToFloat(x[1] - x[0]);
    result->dy[2] = FixedToFloat(y[1] - y[0]);
    area = result->dx[0] * result->dy[2] - result->dx[2] * result->dy[0];
    if (IS_INF_OR_NAN(area) || area == 0.0F || area * bf * cull < 0.0)
        return 0;
    result->inverseArea = 1.0F / area;
    result->facing = result->inverseArea * bf > 0.0F;
    result->order = lo | (mid << 2) | (hi << 4);
    {
        const GLuint first = ((GLuint) y[0] + FIXED_FRAC_MASK) & FIXED_INT_MASK;
        const GLint majorRows = (GLint) (((GLuint) y[2] - first + FIXED_FRAC_MASK) &
                                        FIXED_INT_MASK) >> FIXED_SHIFT;
        if (majorRows == 1) {
            const GLint bottomRows = (GLint) (((GLuint) y[1] - first + FIXED_FRAC_MASK) &
                                             FIXED_INT_MASK) >> FIXED_SHIFT;
            const GLuint edge = bottomRows ? 2 : 1, lower = bottomRows ? 0 : 1;
            if (bottomRows) ++bottomMinor;
            else ++topMinor;
            const GLuint otherFirst = ((GLuint) y[lower] + FIXED_FRAC_MASK) & FIXED_INT_MASK;
            const GLfloat majorSlope = result->dx[0] / result->dy[0];
            const GLfloat otherSlope = result->dx[edge] / result->dy[edge];
            const GLfloat majorAdjy = (GLfloat) (first - (GLuint) y[0]);
            const GLfloat otherAdjy = (GLfloat) (otherFirst - (GLuint) y[lower]);
            const GLfixed majorStart = (GLfixed) ((GLuint) x[0] +
                                       (GLuint) (GLint) (majorAdjy * majorSlope));
            const GLfixed otherStart = (GLfixed) ((GLuint) x[lower] +
                                       (GLuint) (GLint) (otherAdjy * otherSlope));
            const GLfixed left = result->inverseArea < 0.0F ? majorStart : otherStart;
            const GLfixed right = result->inverseArea < 0.0F ? otherStart : majorStart;
            if (((GLint) ((GLuint) right - FIXED_EPSILON) >> FIXED_SHIFT) <=
                ((GLint) ((GLuint) left - FIXED_EPSILON) >> FIXED_SHIFT)) {
                ++emptyOneRow;
                return 0;
            }
            ++coveredOneRow;
        } else if (majorRows > 1 && majorRows <= 7) {
            GLfixed start[3], step[3];
            GLint rows[3], edge, row, firstHit = -1;
            rows[0] = majorRows;
            rows[1] = (GLint) (((GLuint) y[2] -
                (((GLuint) y[1] + FIXED_FRAC_MASK) & FIXED_INT_MASK) + FIXED_FRAC_MASK) &
                FIXED_INT_MASK) >> FIXED_SHIFT;
            rows[2] = (GLint) (((GLuint) y[1] - first + FIXED_FRAC_MASK) &
                                FIXED_INT_MASK) >> FIXED_SHIFT;
            for (edge = 0; edge < 3; ++edge) {
                const GLuint lower = edge == 1 ? 1 : 0;
                if (rows[edge] > 0) {
                    const GLfloat slope = result->dx[edge] / result->dy[edge];
                    const GLfloat scaled = slope * FIXED_SCALE;
                    const GLfloat rounded = scaled >= 0.0F ? scaled + 0.5F : scaled - 0.5F;
                    const GLuint sy = ((GLuint) y[lower] + FIXED_FRAC_MASK) & FIXED_INT_MASK;
                    const GLfloat advance = (GLfloat) (sy - (GLuint) y[lower]) * slope;
                    /* Unknown integer ranges retain the original walker. */
                    if (!(rounded >= -2147483648.0F && rounded < 2147483648.0F &&
                          advance >= -2147483648.0F && advance < 2147483648.0F)) {
                        ++packedShortUnknown;
                        packedShortUnknownSigns |= rounded < 0.0F ? 1u : 2u;
                        return 1;
                    }
                    step[edge] = SignedFloatToFixed(slope);
                    start[edge] = (GLfixed) ((GLuint) x[lower] + (GLuint) (GLint) advance);
                } else start[edge] = step[edge] = 0;
            }
            for (row = 0; row < majorRows; ++row) {
                const GLint other = row < rows[2] ? 2 : 1;
                const GLint offset = row < rows[2] ? row : row - rows[2];
                const int64_t a = short_row_x((int64_t) start[0] + (int64_t) row * step[0]);
                const int64_t b = short_row_x((int64_t) start[other] + (int64_t) offset * step[other]);
                if ((result->inverseArea < 0.0F ? b > a : a > b) && firstHit < 0)
                    firstHit = row;
            }
            packedShortEmpty += firstHit < 0;
            packedShortCovered += firstHit >= 0;
            packedShortLate += firstHit == majorRows - 1;
            if (firstHit < 0) return 0;
        }
    }
    return 1;
}

static uint32_t random_state = UINT32_C(0x29a7dc81);
static uint32_t
random_bits(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

/* Use wide coordinates and mathematical floor, independently of the
 * implementation's biased shifts and modular edge advances. Trace every
 * row before reducing the reference to an any-covered decision. */
static int64_t
sample_x(int64_t edge)
{
    edge -= FIXED_EPSILON;
    return edge / FIXED_ONE - (edge < 0 && edge % FIXED_ONE != 0);
}

static GLuint shortEmpty, shortCovered, shortLate, shortSplit;
static int
compare_short_coverage(GLuint iteration)
{
    const GLint height = 2 + iteration % 6;
    const GLint bottomRows = (iteration / 6) % (height + 1);
    const GLint topRows = height - bottomRows;
    const GLboolean left = (iteration / 42) & 1;
    const GLint margin = 8 * FIXED_ONE;
    const GLint base = iteration % 3 == 0 ? INT_MIN + margin :
                       iteration % 3 == 1 ? INT_MAX - margin : -FIXED_ONE;
    GLfixed major = base + (GLint) (random_bits() % (2 * FIXED_ONE));
    GLfixed bottom = base + (GLint) (random_bits() % (2 * FIXED_ONE));
    GLfixed top = base + (GLint) (random_bits() % (2 * FIXED_ONE));
    const GLfixed majorStep = (GLint) (random_bits() % (2 * FIXED_ONE)) - FIXED_ONE;
    const GLfixed bottomStep = (GLint) (random_bits() % (2 * FIXED_ONE)) - FIXED_ONE;
    const GLfixed topStep = (GLint) (random_bits() % (2 * FIXED_ONE)) - FIXED_ONE;
    int64_t longEdge = major;
    GLint row, first = -1;
    GLboolean actual;
    for (row = 0; row < height; ++row) {
        const int64_t other = row < bottomRows ?
            (int64_t) bottom + (int64_t) row * bottomStep :
            (int64_t) top + (int64_t) (row - bottomRows) * topStep;
        const int64_t a = sample_x(longEdge), b = sample_x(other);
        if ((left ? b > a : a > b) && first < 0) first = row;
        longEdge = (int64_t) major + (int64_t) (row + 1) * majorStep;
    }
    feclearexcept(FE_ALL_EXCEPT);
    feraiseexcept(FE_DIVBYZERO);
    actual = _swrast_short_triangle_coverage(major, majorStep, bottom, bottomStep,
                                      bottomRows, top, topStep, topRows, left);
    if (actual != (first >= 0) || fetestexcept(FE_ALL_EXCEPT) != FE_DIVBYZERO) {
        fprintf(stderr, "short coverage mismatch case %u, height %d, split %d, first %d\n",
                iteration, height, bottomRows, first);
        return 1;
    }
    shortEmpty += first < 0;
    shortCovered += first >= 0;
    shortLate += first == height - 1;
    shortSplit += first >= bottomRows && bottomRows && topRows;
    return 0;
}

static int
compare(GLuint iteration, GLuint *seenMasks, GLuint *seenOrders)
{
    static const GLuint strides[] = {4, 6, 8, 10, 16};
    const GLuint stride = strides[iteration % 5];
    const GLint snapMask = ~((FIXED_ONE / (1 << SUB_PIXEL_BITS)) - 1);
    const GLuint range = iteration & 1 ? 1u << 28 : 2 * FIXED_ONE;
    /* One common translation keeps differences within signed range even
     * after index permutation. Cover both signed endpoints without asking
     * the legacy reference to subtract overflowing fixed coordinates. */
    const GLint base = iteration % 3 == 0 ? INT_MIN : iteration % 3 == 1 ?
                       (INT_MAX - (GLint) range) & snapMask : -(GLint) range / 2;
    GLfloat storage[1 + 14 * 16], saved[1 + 14 * 16];
    GLfloat *vertices = storage + 1; /* deliberately unaligned */
    GLuint elements[12], lane, slot, expected = 0;
    const GLuint *indices = iteration % 3 ? elements : NULL;
    const GLfloat bf = iteration & 2 ? -1.0F : 1.0F;
    const GLfloat cull = (GLfloat) ((GLint) (iteration % 3) - 1);
    struct reference_geometry reference[4];
    struct sw_compact_geometry_packet actual;
    GLuint mask;
    memset(storage, 0xff, sizeof(storage));
    for (slot = 0; slot < 12; ++slot) {
        vertices[slot * stride] = (GLfloat) (base + (GLint) ((random_bits() % range) & snapMask));
        vertices[slot * stride + 1] = (GLfloat) (base + (GLint) ((random_bits() % range) & snapMask));
        /* Tied Y values exercise every branch of the original stable/nonstable
         * tie rules. Equal vertices also supply exact zero-area lanes. */
        if (iteration % 4 == 0 && slot % 3 == 1)
            vertices[slot * stride + 1] = vertices[(slot - 1) * stride + 1];
        if (iteration % 4 == 1 && slot % 3 == 2)
            vertices[slot * stride + 1] = vertices[(slot - 2) * stride + 1];
        if (iteration % 8 == 3) {
            vertices[slot * stride] = (GLfloat) (base + 8 * FIXED_ONE +
                (GLint) ((random_bits() % (FIXED_ONE / 8)) & snapMask));
            vertices[slot * stride + 1] = (GLfloat) (base + 8 * FIXED_ONE +
                (GLint) ((random_bits() % (8 * FIXED_ONE)) & snapMask));
        }
        if (iteration % 64 == 7) {
            /* A shallow bottom half overflows either signed edge-step
             * conversion. Packet admission must leave it to the walker,
             * without executing that conversion or raising FE_INVALID. */
            const GLint origin = (base + 8 * FIXED_ONE) & FIXED_INT_MASK;
            const GLint xOrigin = base > 0 ? base - (1 << 28) : base + (1 << 28);
            const GLint step = iteration & 64 ? -(1 << 28) : 1 << 28;
            vertices[slot * stride] = (GLfloat) (xOrigin +
                (slot % 3 == 1 ? step : slot % 3 == 2 ? FIXED_ONE : 0));
            vertices[slot * stride + 1] = (GLfloat) (origin +
                (slot % 3 == 1 ? FIXED_ONE / 16 : slot % 3 == 2 ? 4 * FIXED_ONE : 0));
        }
        elements[slot] = (slot * 7 + iteration) % 12;
        if (iteration % 7 == 0) elements[slot] = slot / 3;
    }
    memcpy(saved, storage, sizeof(storage));
    for (lane = 0; lane < 4; ++lane) {
        const GLfloat *v[3];
        for (slot = 0; slot < 3; ++slot) {
            const GLuint i = lane * 3 + slot;
            v[slot] = vertices + stride * (indices ? indices[i] : i);
        }
        if (reference_geometry(v, bf, cull, reference + lane)) expected |= 1u << lane;
    }
    feclearexcept(FE_ALL_EXCEPT);
    mask = _swrast_prepare_compact_geometry(vertices, stride, indices, bf, cull, &actual);
    if (fetestexcept(FE_INVALID | FE_DIVBYZERO)) return 1;
    if (mask != expected || memcmp(storage, saved, sizeof(storage))) return 1;
    *seenMasks |= 1u << mask;
    for (lane = 0; lane < 4; ++lane) {
        const struct reference_geometry *r = reference + lane;
        for (slot = 0; slot < 3; ++slot) {
            const GLuint i = lane * 3 + slot;
            if (actual.vertex[lane][slot] != vertices + stride * (indices ? indices[i] : i))
                return 1;
        }
        if (!(mask & (1u << lane))) continue;
        if (actual.order[lane] >= 6 || sw_compact_geometry_order[actual.order[lane]] != r->order ||
            actual.facing[lane] != r->facing ||
            memcmp(actual.inverseArea + lane, &r->inverseArea, sizeof(GLfloat))) return 1;
        *seenOrders |= 1u << actual.order[lane];
        for (slot = 0; slot < 3; ++slot)
            if (memcmp(actual.dx[slot] + lane, r->dx + slot, sizeof(GLfloat)) ||
                memcmp(actual.dy[slot] + lane, r->dy + slot, sizeof(GLfloat))) return 1;
    }
    return 0;
}
#endif

int main(void)
{
#if SWRAST_PREPARED_GEOMETRY_PACKETS
    static const int modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    const int savedRound = fegetround();
    const unsigned savedCSR = _mm_getcsr();
    GLuint mode, ftz, i, masks = 0, orders = 0;
    for (ftz = 0; ftz < 2; ++ftz)
        for (mode = 0; mode < 4; ++mode) {
            if (fesetround(modes[mode])) return 1;
            _mm_setcsr((_mm_getcsr() & ~0x8000u) | (ftz ? 0x8000u : 0));
            for (i = 0; i < 32768; ++i)
                if (compare(i, &masks, &orders) || compare_short_coverage(i)) {
                    fprintf(stderr, "geometry mismatch at case %u, rounding %d, FTZ %u\n",
                            i, modes[mode], ftz);
                    return 1;
                }
        }
    if (fesetround(savedRound)) return 1;
    _mm_setcsr(savedCSR);
    if (masks != 0xffff || orders != 0x3f || !emptyOneRow || !coveredOneRow ||
        !topMinor || !bottomMinor || !shortEmpty || !shortCovered ||
        !shortLate || !shortSplit || !packedShortEmpty ||
        !packedShortCovered || !packedShortLate || !packedShortUnknown ||
        packedShortUnknownSigns != 3) return 1;
    puts("1048576 triangle classifications match; all masks, orders and rounding modes covered");
    printf("%u empty and %u covered one-row triangles; %u top and %u bottom minor edges\n",
           emptyOneRow, coveredOneRow, topMinor, bottomMinor);
    printf("262144 short coverage decisions match wide-coordinate row traces: %u empty, %u covered, %u last-row hits, %u top-half hits\n",
           shortEmpty, shortCovered, shortLate, shortSplit);
    printf("%u empty and %u covered short packed lanes; %u last-row hits, %u unknown ranges, step signs %u\n",
           packedShortEmpty, packedShortCovered, packedShortLate, packedShortUnknown,
           packedShortUnknownSigns);
#else
    puts("Prepared geometry packets unavailable; scalar setup retained");
#endif
    return 0;
}
