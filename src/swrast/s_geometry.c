/* SPDX-License-Identifier: MIT */
#include "s_compact.h"

#if SWRAST_PREPARED_GEOMETRY_PACKETS
/* Keep packed preparation in one translation unit, linked after shared
 * rendering code. Admission and all surviving arithmetic retain the
 * original strict geometry contract from s_compact.h. */
static INLINE __m128
sw_compact_select(__m128 mask, __m128 yes, __m128 no)
{
    return _mm_or_ps(_mm_and_ps(mask, yes), _mm_andnot_ps(mask, no));
}

static INLINE void
sw_compact_load_xy(const GLfloat *const vertex[4][3], GLuint slot,
                   __m128 *x, __m128 *y)
{
    const __m128 zero = _mm_setzero_ps();
    const __m128 a = _mm_loadl_pi(zero, (const __m64 *) vertex[0][slot]);
    const __m128 b = _mm_loadl_pi(zero, (const __m64 *) vertex[1][slot]);
    const __m128 c = _mm_loadl_pi(zero, (const __m64 *) vertex[2][slot]);
    const __m128 d = _mm_loadl_pi(zero, (const __m64 *) vertex[3][slot]);
    const __m128 ab = _mm_movelh_ps(a, b), cd = _mm_movelh_ps(c, d);
    *x = _mm_shuffle_ps(ab, cd, _MM_SHUFFLE(2, 0, 2, 0));
    *y = _mm_shuffle_ps(ab, cd, _MM_SHUFFLE(3, 1, 3, 1));
}

/* Apply the walker's exact first-row endpoint test before materializing
 * scalar edge records. Only one-row triangles can use these endpoints
 * without advances; taller triangles retain the ordinary stepping rules.
 * Rejected lanes divide zero by one and cannot introduce FP exceptions. */
static INLINE __m128
sw_compact_one_row_coverage(__m128 live, __m128 inverseArea,
    __m128 mx, __m128 my, __m128 bx, __m128 by, __m128 tx, __m128 ty,
    __m128i minX, __m128i midX, __m128i minY, __m128i midY, __m128i maxY)
{
    const __m128i frac = _mm_set1_epi32(FIXED_FRAC_MASK);
    const __m128i first = _mm_andnot_si128(frac, _mm_add_epi32(minY, frac));
    const __m128i rows = _mm_srai_epi32(_mm_andnot_si128(frac,
        _mm_add_epi32(_mm_sub_epi32(maxY, first), frac)), FIXED_SHIFT);
    const __m128 single = _mm_and_ps(live,
        _mm_castsi128_ps(_mm_cmpeq_epi32(rows, _mm_set1_epi32(1))));
    const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0F);
    __m128 bottom, majorSlope, otherSlope, majorAdjy, otherAdjy;
    __m128i otherX, otherY, majorStart, otherStart, left, right;
    __m128 covered, majorLeft;
    if (!_mm_movemask_ps(single)) return live;
    /* With only one major row, the nonempty minor edge starts at the same
     * integer Y. The bottom edge has that row exactly when midY > first. */
    bottom = _mm_castsi128_ps(_mm_cmpgt_epi32(midY, first));
    otherX = _mm_castps_si128(sw_compact_select(bottom,
        _mm_castsi128_ps(minX), _mm_castsi128_ps(midX)));
    otherY = _mm_castps_si128(sw_compact_select(bottom,
        _mm_castsi128_ps(minY), _mm_castsi128_ps(midY)));
    majorSlope = _mm_div_ps(sw_compact_select(single, mx, zero),
                            sw_compact_select(single, my, one));
    otherSlope = _mm_div_ps(sw_compact_select(single,
        sw_compact_select(bottom, bx, tx), zero), sw_compact_select(single,
        sw_compact_select(bottom, by, ty), one));
    majorAdjy = _mm_cvtepi32_ps(_mm_and_si128(_mm_castps_si128(single),
                                            _mm_sub_epi32(first, minY)));
    otherAdjy = _mm_cvtepi32_ps(_mm_and_si128(_mm_castps_si128(single),
                                            _mm_sub_epi32(first, otherY)));
    majorStart = _mm_add_epi32(minX, _mm_cvttps_epi32(_mm_mul_ps(majorAdjy, majorSlope)));
    otherStart = _mm_add_epi32(otherX, _mm_cvttps_epi32(_mm_mul_ps(otherAdjy, otherSlope)));
    majorLeft = _mm_cmplt_ps(inverseArea, zero);
    left = _mm_castps_si128(sw_compact_select(majorLeft,
        _mm_castsi128_ps(majorStart), _mm_castsi128_ps(otherStart)));
    right = _mm_castps_si128(sw_compact_select(majorLeft,
        _mm_castsi128_ps(otherStart), _mm_castsi128_ps(majorStart)));
    left = _mm_srai_epi32(_mm_sub_epi32(left, _mm_set1_epi32(FIXED_EPSILON)), FIXED_SHIFT);
    right = _mm_srai_epi32(_mm_sub_epi32(right, _mm_set1_epi32(FIXED_EPSILON)), FIXED_SHIFT);
    covered = _mm_castsi128_ps(_mm_cmpgt_epi32(right, left));
    return _mm_andnot_ps(_mm_andnot_ps(covered, single), live);
}

/* Reject empty short lanes before building their scalar edge records.
 * Keep the walker's exact divisions, signed half-away rounding for edge
 * steps, truncated first advances and biased integer endpoints. No edge
 * data or proof flags are retained: survivors use the existing pretest.
 * Out-of-range conversions keep their original scalar handling; mask them
 * before conversion so this pretest cannot introduce FE_INVALID. */
static INLINE __m128
sw_compact_short_coverage(__m128 live, __m128 inverseArea,
    __m128 mx, __m128 my, __m128 bx, __m128 by, __m128 tx, __m128 ty,
    __m128i minX, __m128i midX, __m128i minY, __m128i midY, __m128i maxY)
{
    const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0F);
    const __m128 limit = _mm_set1_ps(2147483648.0F);
    const __m128i frac = _mm_set1_epi32(FIXED_FRAC_MASK);
    const __m128i first = _mm_andnot_si128(frac, _mm_add_epi32(minY, frac));
    const __m128i middle = _mm_andnot_si128(frac, _mm_add_epi32(midY, frac));
    __m128i rows[3], start[3], step[3], longEdge, shortEdge;
    __m128 dx[3], dy[3], eligible;
    GLuint edge, row;
    rows[0] = _mm_srai_epi32(_mm_andnot_si128(frac,
        _mm_add_epi32(_mm_sub_epi32(maxY, first), frac)), FIXED_SHIFT);
    eligible = _mm_and_ps(live, _mm_castsi128_ps(_mm_and_si128(
        _mm_cmpgt_epi32(rows[0], _mm_set1_epi32(1)),
        _mm_cmpgt_epi32(_mm_set1_epi32(8), rows[0]))));
    if (!_mm_movemask_ps(eligible)) return live;
    rows[1] = _mm_srai_epi32(_mm_andnot_si128(frac,
        _mm_add_epi32(_mm_sub_epi32(maxY, middle), frac)), FIXED_SHIFT);
    rows[2] = _mm_srai_epi32(_mm_andnot_si128(frac,
        _mm_add_epi32(_mm_sub_epi32(midY, first), frac)), FIXED_SHIFT);
    dx[0] = mx; dx[1] = tx; dx[2] = bx;
    dy[0] = my; dy[1] = ty; dy[2] = by;
    for (edge = 0; edge < 3; ++edge) {
        const __m128 active = _mm_and_ps(eligible,
            _mm_castsi128_ps(_mm_cmpgt_epi32(rows[edge], _mm_setzero_si128())));
        const __m128 slope = _mm_div_ps(_mm_and_ps(active, dx[edge]),
                                       sw_compact_select(active, dy[edge], one));
        const __m128 scaled = _mm_mul_ps(slope, _mm_set1_ps(FIXED_SCALE));
        const __m128 rounded = _mm_add_ps(scaled,
            sw_compact_select(_mm_cmplt_ps(scaled, zero),
                              _mm_set1_ps(-0.5F), _mm_set1_ps(0.5F)));
        const __m128i y = edge == 1 ? midY : minY;
        const __m128i sy = edge == 1 ? middle : first;
        const __m128 advance = _mm_mul_ps(slope,
            _mm_cvtepi32_ps(_mm_and_si128(_mm_castps_si128(active),
                                         _mm_sub_epi32(sy, y))));
        const __m128 valid = _mm_and_ps(
            _mm_and_ps(_mm_cmpge_ps(rounded, _mm_sub_ps(zero, limit)),
                       _mm_cmplt_ps(rounded, limit)),
            _mm_and_ps(_mm_cmpge_ps(advance, _mm_sub_ps(zero, limit)),
                       _mm_cmplt_ps(advance, limit)));
        eligible = _mm_andnot_ps(_mm_andnot_ps(valid, active), eligible);
        step[edge] = _mm_cvttps_epi32(_mm_and_ps(valid, rounded));
        start[edge] = _mm_add_epi32(edge == 1 ? midX : minX,
            _mm_cvttps_epi32(_mm_and_ps(valid, advance)));
    }
    longEdge = _mm_sub_epi32(start[0], _mm_set1_epi32(FIXED_EPSILON));
    shortEdge = _mm_sub_epi32(start[2], _mm_set1_epi32(FIXED_EPSILON));
    for (row = 0; row < 7 && _mm_movemask_ps(eligible); ++row) {
        const __m128i index = _mm_set1_epi32(row);
        const __m128 bottom = _mm_castsi128_ps(_mm_cmpgt_epi32(rows[2], index));
        const __m128 split = _mm_castsi128_ps(_mm_cmpeq_epi32(rows[2], index));
        __m128i a, b;
        __m128 covered, done;
        shortEdge = _mm_castps_si128(sw_compact_select(split,
            _mm_castsi128_ps(_mm_sub_epi32(start[1], _mm_set1_epi32(FIXED_EPSILON))),
            _mm_castsi128_ps(shortEdge)));
        a = _mm_srai_epi32(longEdge, FIXED_SHIFT);
        b = _mm_srai_epi32(shortEdge, FIXED_SHIFT);
        covered = sw_compact_select(_mm_cmplt_ps(inverseArea, zero),
            _mm_castsi128_ps(_mm_cmpgt_epi32(b, a)),
            _mm_castsi128_ps(_mm_cmpgt_epi32(a, b)));
        eligible = _mm_andnot_ps(covered, eligible);
        done = _mm_castsi128_ps(_mm_cmpeq_epi32(rows[0], _mm_set1_epi32(row + 1)));
        live = _mm_andnot_ps(_mm_and_ps(done, eligible), live);
        eligible = _mm_andnot_ps(done, eligible);
        longEdge = _mm_add_epi32(longEdge, step[0]);
        shortEdge = _mm_add_epi32(shortEdge, _mm_castps_si128(
            sw_compact_select(bottom, _mm_castsi128_ps(step[2]), _mm_castsi128_ps(step[1]))));
    }
    return live;
}

/* Prepare four complete triangles from immutable snapped records. A live
 * lane retains the scalar sort's tie rules, integer edge differences,
 * rounded area operations and exact division. The ordinary walker still
 * computes slopes, sample endpoints, offset and interpolation planes for
 * surviving lanes. Exact empty one-row and bounded short coverage are
 * rejected here first.
 * No reciprocal approximation or replacement coverage rule is involved. */
GLuint
_swrast_prepare_compact_geometry(const GLfloat *vertices, GLuint stride,
    const GLuint *elements, GLfloat backfaceSign, GLfloat cullSign,
    struct sw_compact_geometry_packet *packet)
{
    __m128 x0, x1, x2, y0, y1, y2;
    GLuint lane, slot, mask;
    for (lane = 0; lane < 4; ++lane)
        for (slot = 0; slot < 3; ++slot) {
            const GLuint i = lane * 3 + slot;
            packet->vertex[lane][slot] = vertices + stride * (elements ? elements[i] : i);
        }
    sw_compact_load_xy(packet->vertex, 0, &x0, &y0);
    sw_compact_load_xy(packet->vertex, 1, &x1, &y1);
    sw_compact_load_xy(packet->vertex, 2, &x2, &y2);
    {
        const __m128 order01 = _mm_cmple_ps(y0, y1);
        const __m128 lowY = _mm_min_ps(y0, y1), highY = _mm_max_ps(y0, y1);
        const __m128 atEnd = _mm_cmple_ps(highY, y2);
        const __m128 atStart = _mm_andnot_ps(atEnd, _mm_cmple_ps(y2, lowY));
        const __m128 lowX = sw_compact_select(order01, x0, x1);
        const __m128 highX = sw_compact_select(order01, x1, x0);
        const __m128i minX = _mm_cvttps_epi32(sw_compact_select(atStart, x2, lowX));
        const __m128i midX = _mm_cvttps_epi32(sw_compact_select(atEnd, highX,
                                              sw_compact_select(atStart, lowX, x2)));
        const __m128i maxX = _mm_cvttps_epi32(sw_compact_select(atEnd, x2, highX));
        const __m128i minY = _mm_cvttps_epi32(_mm_min_ps(lowY, y2));
        const __m128i midY = _mm_cvttps_epi32(_mm_min_ps(highY, _mm_max_ps(lowY, y2)));
        const __m128i maxY = _mm_cvttps_epi32(_mm_max_ps(highY, y2));
        const __m128 scale = _mm_set1_ps(1.0F / FIXED_SCALE);
        const __m128 mx = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxX, minX)), scale);
        const __m128 my = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxY, minY)), scale);
        const __m128 bx = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(midX, minX)), scale);
        const __m128 by = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(midY, minY)), scale);
        const __m128 tx = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxX, midX)), scale);
        const __m128 ty = _mm_mul_ps(_mm_cvtepi32_ps(_mm_sub_epi32(maxY, midY)), scale);
        const __m128 area = _mm_sub_ps(_mm_mul_ps(mx, by), _mm_mul_ps(bx, my));
        const __m128 sign = _mm_set1_ps(-0.0F);
        const __m128 flip = _mm_xor_ps(order01, _mm_or_ps(atEnd, atStart));
        const __m128 bf = _mm_xor_ps(_mm_set1_ps(backfaceSign), _mm_and_ps(flip, sign));
        const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0F);
        const __m128 infinity = _mm_castsi128_ps(_mm_set1_epi32(0x7f800000));
        const __m128 finite = _mm_cmplt_ps(_mm_andnot_ps(sign, area), infinity);
        const __m128 culled = _mm_cmplt_ps(_mm_mul_ps(_mm_mul_ps(area, bf),
                                                     _mm_set1_ps(cullSign)), zero);
        const __m128i height = _mm_sub_epi32(maxY, minY);
        const __m128i first = _mm_and_si128(_mm_sub_epi32(_mm_setzero_si128(), minY),
                                          _mm_set1_epi32(FIXED_FRAC_MASK));
        const __m128i bias = _mm_set1_epi32(INT_MIN);
        const __m128 rows = _mm_castsi128_ps(_mm_cmpgt_epi32(_mm_xor_si128(height, bias),
                                                           _mm_xor_si128(first, bias)));
        __m128 live = _mm_and_ps(rows, _mm_andnot_ps(culled,
                                    _mm_and_ps(finite, _mm_cmpneq_ps(area, zero))));
        __m128 inv;
        __m128i order, facing;
        mask = (GLuint) _mm_movemask_ps(live);
        if (!mask) return 0;
        /* Rejected lanes never divide by zero or a nonfinite area. */
        inv = _mm_div_ps(one, sw_compact_select(live, area, one));
        live = sw_compact_one_row_coverage(live, inv, mx, my, bx, by, tx, ty,
                                           minX, midX, minY, midY, maxY);
        live = sw_compact_short_coverage(live, inv, mx, my, bx, by, tx, ty,
                                         minX, midX, minY, midY, maxY);
        mask = (GLuint) _mm_movemask_ps(live);
        if (!mask) return 0;
        facing = _mm_and_si128(_mm_castps_si128(_mm_cmpgt_ps(_mm_mul_ps(inv, bf), zero)),
                               _mm_set1_epi32(1));
        order = _mm_or_si128(_mm_and_si128(_mm_castps_si128(order01), _mm_set1_epi32(1)),
                 _mm_or_si128(_mm_and_si128(_mm_castps_si128(atEnd), _mm_set1_epi32(2)),
                              _mm_and_si128(_mm_castps_si128(atStart), _mm_set1_epi32(4))));
        _mm_storeu_si128((__m128i *) packet->order, order);
        _mm_storeu_si128((__m128i *) packet->facing, facing);
        _mm_storeu_ps(packet->inverseArea, inv);
        _mm_storeu_ps(packet->dx[0], mx);
        _mm_storeu_ps(packet->dy[0], my);
        _mm_storeu_ps(packet->dx[1], tx);
        _mm_storeu_ps(packet->dy[1], ty);
        _mm_storeu_ps(packet->dx[2], bx);
        _mm_storeu_ps(packet->dy[2], by);
    }
    return mask;
}
#endif
