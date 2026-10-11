/* SPDX-License-Identifier: MIT
 * Ordered direct-coverage prototype on actual post-clip Obol triangles.
 * The oracle instantiates the production coverage template. The tile path
 * bins independently prepared edge equations, then tests pixel coverage
 * directly; it never asks the row walker for coverage. Rounded slopes and
 * biased endpoints deliberately retain the current Mesa raster contract.
 *
 * Replay performs identical integer framebuffer updates to expose ordering
 * errors. It does not replay GLSL, interpolated depth or real blending, and
 * its timings are coverage/binning headroom, not application frame times.
 */
#define _GNU_SOURCE
#include "trace.h"
#include <time.h>
#include <sched.h>
#include <limits.h>
#include <fenv.h>
#include <unistd.h>
#include <emmintrin.h>
#include "main/imports.h"
#include "main/macros.h"
#include "swrast/s_context.h"

struct pixel { uint32_t owner, sequence, visits; };
struct edge { int32_t start, step; int first, rows; };
struct half {
    int first, end, xmin, xmax;
    int32_t left, right, dl, dr;
    unsigned primitive;
};
static unsigned width, height, current_primitive;
static struct pixel *image;
static uint64_t hits, spans;
static uint64_t *primitive_hits, *primitive_pixels;

static uint64_t
now(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) abort();
    return (uint64_t) ts.tv_sec * 1000000000u + ts.tv_nsec;
}

static INLINE void
write_pixel(unsigned x, unsigned y, unsigned primitive)
{
    const unsigned at = y * width + x;
    struct pixel *p = image + at;
    p->owner = primitive + 1;
    p->sequence = (p->sequence * 1664525u + 1013904223u) ^ (primitive + 1);
    ++p->visits;
    ++hits;
    if (primitive_hits) {
        ++primitive_hits[primitive];
        primitive_pixels[primitive] += (uint64_t) (at + 1) * (at + 17);
    }
}

static void
record_span(const SWspan *span)
{
    int x, first = MAX2(0, span->x);
    /* end is unsigned in SWspan. Keep clipping a negative right endpoint
     * signed, rather than wrapping it into a full-width replay row. */
    int end = MIN2((int) width, span->x + (int) span->end);
    if (span->y < 0 || span->y >= (int) height) return;
    ++spans;
    for (x = first; x < end; ++x) write_pixel(x, span->y, current_primitive);
}

#define NAME reference_triangles
#define TRIANGLE_BATCH 1
#define TRIANGLE_COMPACT 1
#define TRIANGLE_PREPARED 1
#define SETUP_CODE current_primitive = (unsigned) ((v0 - vertices) / 12);
#define RENDER_SPAN(span) record_span(&span);
#include "swrast/s_tritemp.h"

static int32_t
advance(int32_t value, int32_t step, unsigned rows)
{
    return (int32_t) ((uint32_t) value + (uint32_t) step * rows);
}

static unsigned
prepare(const struct prototype_triangle *triangle, unsigned primitive, struct half *out)
{
    static const unsigned orders[6][3] = {{0,1,2},{2,0,1},{0,2,1},{1,0,2},{2,1,0},{1,2,0}};
    const float (*v)[4] = triangle->win;
    struct edge edge[3];
    int x[3], y[3], lo, mid, hi, kind, result = 0;
    unsigned order;
    float bf = triangle->backface, dx[3], dy[3], area;
    if (v[0][1] <= v[1][1]) {
        if (v[1][1] <= v[2][1]) order = 0;
        else if (v[2][1] <= v[0][1]) order = 1;
        else { order = 2; bf = -bf; }
    } else {
        if (v[0][1] <= v[2][1]) { order = 3; bf = -bf; }
        else if (v[2][1] <= v[1][1]) { order = 4; bf = -bf; }
        else order = 5;
    }
    lo = orders[order][0]; mid = orders[order][1]; hi = orders[order][2];
    x[0] = (int) v[lo][0]; x[1] = (int) v[mid][0]; x[2] = (int) v[hi][0];
    y[0] = (int) v[lo][1]; y[1] = (int) v[mid][1]; y[2] = (int) v[hi][1];
    memset(edge, 0, sizeof(edge));
    edge[0].first = FixedToInt(FixedCeil(y[0]));
    edge[0].rows = FixedToInt(FixedCeil(y[2] - edge[0].first * FIXED_ONE));
    if (edge[0].rows <= 0) return 0;
    dx[0] = FixedToFloat(x[2] - x[0]); dy[0] = FixedToFloat(y[2] - y[0]);
    dx[1] = FixedToFloat(x[2] - x[1]); dy[1] = FixedToFloat(y[2] - y[1]);
    dx[2] = FixedToFloat(x[1] - x[0]); dy[2] = FixedToFloat(y[1] - y[0]);
    area = dx[0] * dy[2] - dx[2] * dy[0];
    if (IS_INF_OR_NAN(area) || area == 0 || area * bf * triangle->cull < 0) return 0;
    for (kind = 0; kind < 3; ++kind) {
        const unsigned lower = kind == 1;
        const int upper = kind == 2 ? 1 : 2;
        float slope, scaled;
        edge[kind].first = FixedToInt(FixedCeil(y[lower]));
        edge[kind].rows = FixedToInt(FixedCeil(y[upper] - edge[kind].first * FIXED_ONE));
        if (edge[kind].rows <= 0) continue;
        slope = dx[kind] / dy[kind]; scaled = slope * FIXED_SCALE;
        /* Captured clipped coordinates are bounded. Refuse a trace outside
         * that experimental contract instead of silently changing coverage. */
        if (!isfinite(scaled) || scaled <= INT_MIN + 1.0 || scaled >= INT_MAX - 1.0) abort();
        edge[kind].step = SignedFloatToFixed(slope);
        edge[kind].start = (int32_t) ((uint32_t) x[lower] +
            (uint32_t) (int) ((float) (edge[kind].first * FIXED_ONE - y[lower]) * slope) - FIXED_EPSILON);
    }
    for (kind = 2; kind >= 1; --kind) {
        struct half h;
        int offset = kind == 2 ? 0 : edge[2].rows;
        int left0, left1, right0, right1, skip;
        int32_t major;
        if (edge[kind].rows <= 0) continue;
        h.first = edge[kind].first;
        h.end = h.first + edge[kind].rows;
        major = advance(edge[0].start, edge[0].step, offset);
        if (area < 0) {
            h.left = major; h.dl = edge[0].step;
            h.right = edge[kind].start; h.dr = edge[kind].step;
        } else {
            h.left = edge[kind].start; h.dl = edge[kind].step;
            h.right = major; h.dr = edge[0].step;
        }
        if (h.end <= 0 || h.first >= (int) height) continue;
        skip = MAX2(0, -h.first);
        h.left = advance(h.left, h.dl, skip); h.right = advance(h.right, h.dr, skip);
        h.first += skip; h.end = MIN2(h.end, (int) height);
        if (h.end - h.first <= 7) {
            int row, covered = 0;
            int32_t l = h.left, r = h.right;
            /* Preserve the existing cheap short-triangle rejection before
             * paying for records, bin references and tile traversal. */
            for (row = h.first; row < h.end; ++row) {
                covered |= (r >> FIXED_SHIFT) > (l >> FIXED_SHIFT);
                l = advance(l, h.dl, 1); r = advance(r, h.dr, 1);
            }
            if (!covered) continue;
        }
        left0 = h.left >> FIXED_SHIFT;
        left1 = advance(h.left, h.dl, h.end - h.first - 1) >> FIXED_SHIFT;
        right0 = h.right >> FIXED_SHIFT;
        right1 = advance(h.right, h.dr, h.end - h.first - 1) >> FIXED_SHIFT;
        h.xmin = MAX2(0, MIN2(left0, left1));
        h.xmax = MIN2((int) width, MAX2(right0, right1));
        if (h.xmin >= h.xmax) continue;
        h.primitive = primitive;
        out[result++] = h;
    }
    return result;
}

struct workspace {
    struct half *halves;
    unsigned *counts, *starts, *cursor, *references;
    size_t capacity;
};

static void
tiles(const struct prototype_triangle *triangles, unsigned count, unsigned size,
      struct workspace *work)
{
    const unsigned columns = (width + size - 1) / size, rows = (height + size - 1) / size;
    unsigned i, n = 0, x, y, tile, total = 0;
    for (i = 0; i < count; ++i) n += prepare(triangles + i, i, work->halves + n);
    memset(work->counts, 0, columns * rows * sizeof(*work->counts));
    for (i = 0; i < n; ++i) {
        const struct half *h = work->halves + i;
        for (y = h->first / size; y <= (unsigned) (h->end - 1) / size; ++y)
            for (x = h->xmin / size; x <= (unsigned) (h->xmax - 1) / size; ++x)
                ++work->counts[y * columns + x];
    }
    for (tile = 0; tile < columns * rows; ++tile) {
        work->starts[tile] = work->cursor[tile] = total;
        total += work->counts[tile];
    }
    if (total > work->capacity) {
        work->references = realloc(work->references, (size_t) total * sizeof(*work->references));
        if (!work->references) abort();
        work->capacity = total;
    }
    /* Stable filling preserves primitive order within every tile. */
    for (i = 0; i < n; ++i) {
        const struct half *h = work->halves + i;
        for (y = h->first / size; y <= (unsigned) (h->end - 1) / size; ++y)
            for (x = h->xmin / size; x <= (unsigned) (h->xmax - 1) / size; ++x) {
                tile = y * columns + x;
                work->references[work->cursor[tile]++] = i;
            }
    }
    for (tile = 0; tile < columns * rows; ++tile) {
        const unsigned x0 = tile % columns * size, xend = MIN2(width, x0 + size);
        const unsigned y0 = tile / columns * size, yend = MIN2(height, y0 + size);
        unsigned ref;
        for (ref = work->starts[tile]; ref < work->cursor[tile]; ++ref) {
            const struct half *h = work->halves + work->references[ref];
            for (y = MAX2(y0, (unsigned) h->first); y < MIN2(yend, (unsigned) h->end); ++y) {
                int32_t l = advance(h->left, h->dl, y - h->first);
                int32_t r = advance(h->right, h->dr, y - h->first);
                /* Restrict the candidate columns with the independently
                 * evaluated edge equations. A tiny triangle must not pay
                 * for every pixel in a mostly empty tile. */
                const unsigned first = MAX2((int) x0, l >> FIXED_SHIFT);
                const unsigned last = MIN2((int) xend, r >> FIXED_SHIFT);
                if ((int) last <= (int) first) continue;
                for (x = first; x < last; ++x) {
                    /* Retain direct fixed-unit coverage tests, independently
                     * of the production walker and its span callback. */
                    const int32_t edge = (int32_t) ((x + 1) * FIXED_ONE);
                    if (l < edge && r >= edge) write_pixel(x, y, h->primitive);
                }
            }
        }
    }
}

static uint64_t
checksum(const void *data, size_t size)
{
    const unsigned char *p = data;
    uint64_t h = UINT64_C(1469598103934665603);
    while (size--) h = (h ^ *p++) * UINT64_C(1099511628211);
    return h;
}

static int
self_test(void)
{
    static const int rounding[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    struct prototype_triangle triangle;
    struct workspace work = {0};
    static GLcontext ctx;
    static SWcontext swrast;
    struct pixel *expected;
    uint32_t state = 0x752a193b;
    unsigned r, ftz, test, vertex, component, size, cases = 0, saved = _mm_getcsr();
    width = height = 64;
    image = calloc(width * height, sizeof(*image));
    expected = malloc(width * height * sizeof(*expected));
    work.halves = malloc(2 * sizeof(*work.halves));
    work.counts = calloc(width * height, sizeof(*work.counts));
    work.starts = calloc(width * height, sizeof(*work.starts));
    work.cursor = calloc(width * height, sizeof(*work.cursor));
    if (!image || !expected || !work.halves || !work.counts || !work.starts || !work.cursor) abort();
    ctx.swrast_context = &swrast;
    swrast.TriangleGeometryPacketsDisabled = GL_TRUE;
    memset(&triangle, 0, sizeof(triangle));
    for (r = 0; r < 4; ++r) for (ftz = 0; ftz < 2; ++ftz) {
        if (fesetround(rounding[r])) abort();
        _mm_setcsr((_mm_getcsr() & ~0x8040u) | (ftz ? 0x8040u : 0));
        for (test = 0; test < 512; ++test) {
            for (vertex = 0; vertex < 3; ++vertex) for (component = 0; component < 2; ++component) {
                state = state * 1664525u + 1013904223u;
                triangle.win[vertex][component] = ((int) (state % 1281) - 128) * (FIXED_ONE / 16);
            }
            if (test % 8 == 0) triangle.win[2][1] = triangle.win[1][1] = triangle.win[0][1];
            if (test % 8 == 1) memcpy(triangle.win[2], triangle.win[0], sizeof(triangle.win[0]));
            triangle.backface = swrast._BackfaceSign = test % 2 ? 1 : -1;
            triangle.cull = swrast._BackfaceCullSign = (int) (test % 3) - 1;
            memset(image, 0, width * height * sizeof(*image)); hits = 0;
            reference_triangles(&ctx, (const float *) triangle.win, NULL, 3);
            memcpy(expected, image, width * height * sizeof(*image));
            for (size = 4; size <= 16; size *= 2) {
                memset(image, 0, width * height * sizeof(*image)); hits = 0;
                tiles(&triangle, 1, size, &work);
                if (memcmp(expected, image, width * height * sizeof(*image))) {
                    unsigned at, v;
                    fprintf(stderr, "self-test mismatch rounding=%u ftz=%u test=%u tile=%u\n", r, ftz, test, size);
                    for (v = 0; v < 3; ++v) fprintf(stderr, "vertex %u: %.9g %.9g\n", v,
                        triangle.win[v][0], triangle.win[v][1]);
                    for (at = 0; at < width * height; ++at) if (memcmp(expected + at, image + at, sizeof(*image))) {
                        fprintf(stderr, "pixel %u,%u expected visits=%u actual=%u\n", at % width, at / width,
                                expected[at].visits, image[at].visits);
                        break;
                    }
                    return 1;
                }
                ++cases;
            }
        }
    }
    _mm_setcsr(saved); fesetround(FE_TONEAREST);
    free(image); image = NULL; free(expected); free(work.halves);
    free(work.counts); free(work.starts); free(work.cursor); free(work.references);
    printf("VALIDATED %u independent per-triangle framebuffer comparisons, four rounding modes and FTZ\n", cases);
    return 0;
}

int
main(int argc, char **argv)
{
    struct prototype_geometry_header header;
    struct prototype_triangle *triangles;
    struct workspace work = {0};
    static GLcontext ctx;
    static SWcontext swrast;
    float *vertices;
    struct pixel *reference;
    uint64_t *expected_hits, *expected_pixels, begin, end, reference_hits;
    size_t bytes, triangle_bytes;
    unsigned count, i, j, mode, size, iterations, it;
    int cpu_before, cpu_after;
    FILE *in;
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return self_test();
    if (argc != 4) { fprintf(stderr, "usage: %s --self-test | capture scan|scan-scalar|tile4|tile8|tile16 iterations\n", argv[0]); return 2; }
    if (strcmp(argv[2], "scan") && strcmp(argv[2], "scan-scalar") &&
        strcmp(argv[2], "tile4") && strcmp(argv[2], "tile8") && strcmp(argv[2], "tile16")) return 2;
    mode = strncmp(argv[2], "scan", 4) != 0;
    size = !strcmp(argv[2], "tile4") ? 4 : !strcmp(argv[2], "tile8") ? 8 : 16;
    iterations = (unsigned) strtoul(argv[3], NULL, 10);
    in = fopen(argv[1], "rb");
    if (!in || fread(&header, sizeof(header), 1, in) != 1 || header.magic != 0x54494c45) abort();
    fseek(in, 0, SEEK_END); triangle_bytes = ftell(in) - sizeof(header);
    if (triangle_bytes % sizeof(*triangles)) abort();
    count = triangle_bytes / sizeof(*triangles);
    if (!count || !iterations || header.width > 4096 || header.height > 4096) abort();
    width = header.width; height = header.height;
    triangles = malloc(triangle_bytes); vertices = malloc((size_t) count * 12 * sizeof(*vertices));
    fseek(in, sizeof(header), SEEK_SET);
    if (!triangles || !vertices || fread(triangles, 1, triangle_bytes, in) != triangle_bytes || fclose(in)) abort();
    for (i = 0; i < count; ++i) {
        memcpy(vertices + i * 12, triangles[i].win, 12 * sizeof(*vertices));
        if (triangles[i].backface != triangles[0].backface || triangles[i].cull != triangles[0].cull) abort();
    }
    ctx.swrast_context = &swrast;
    swrast._BackfaceSign = triangles[0].backface;
    swrast._BackfaceCullSign = triangles[0].cull;
    swrast.TriangleGeometryPacketsDisabled = !strcmp(argv[2], "scan-scalar");
    bytes = (size_t) width * height * sizeof(*image);
    image = calloc(1, bytes); reference = malloc(bytes);
    primitive_hits = calloc(count, sizeof(*primitive_hits));
    primitive_pixels = calloc(count, sizeof(*primitive_pixels));
    expected_hits = malloc(count * sizeof(*expected_hits)); expected_pixels = malloc(count * sizeof(*expected_pixels));
    work.halves = malloc(2 * (size_t) count * sizeof(*work.halves));
    work.counts = calloc(width * height, sizeof(*work.counts));
    work.starts = calloc(width * height, sizeof(*work.starts));
    work.cursor = calloc(width * height, sizeof(*work.cursor));
    if (!image || !reference || !primitive_hits || !primitive_pixels || !expected_hits ||
        !expected_pixels || !work.halves || !work.counts || !work.starts || !work.cursor) abort();
    reference_triangles(&ctx, vertices, NULL, 3 * count);
    memcpy(reference, image, bytes); reference_hits = hits;
    memcpy(expected_hits, primitive_hits, count * sizeof(*expected_hits));
    memcpy(expected_pixels, primitive_pixels, count * sizeof(*expected_pixels));
    for (j = 4; j <= 16; j *= 2) {
        memset(image, 0, bytes); hits = 0;
        memset(primitive_hits, 0, count * sizeof(*primitive_hits));
        memset(primitive_pixels, 0, count * sizeof(*primitive_pixels));
        tiles(triangles, count, j, &work);
        if (hits != reference_hits || memcmp(image, reference, bytes) ||
            memcmp(primitive_hits, expected_hits, count * sizeof(*expected_hits)) ||
            memcmp(primitive_pixels, expected_pixels, count * sizeof(*expected_pixels))) {
            for (i = 0; i < count; ++i) if (primitive_hits[i] != expected_hits[i] ||
                primitive_pixels[i] != expected_pixels[i]) {
                fprintf(stderr, "coverage mismatch size=%u primitive=%u expected=%llu actual=%llu\n", j, i,
                    (unsigned long long) expected_hits[i], (unsigned long long) primitive_hits[i]);
                break;
            }
            return 1;
        }
    }
    printf("VALIDATED %u triangles, %llu covered samples, all per-primitive coverage sums and ordered framebuffer bytes match at tile sizes 4/8/16\n", count, (unsigned long long) reference_hits);
    free(primitive_hits); free(primitive_pixels); primitive_hits = primitive_pixels = NULL;
    usleep(40000); /* Give the observer an untimed bracket on either side. */
    cpu_before = sched_getcpu(); begin = now();
    printf("BENCH_WINDOW begin_ns=%llu cpu=%d\n", (unsigned long long) begin, cpu_before); fflush(stdout);
    for (it = 0; it < iterations; ++it) {
        memset(image, 0, bytes); hits = spans = 0;
        if (mode) tiles(triangles, count, size, &work);
        else reference_triangles(&ctx, vertices, NULL, 3 * count);
    }
    end = now(); cpu_after = sched_getcpu();
    printf("BENCH_WINDOW end_ns=%llu cpu=%d\n", (unsigned long long) end, cpu_after);
    fflush(stdout); usleep(40000);
    if (memcmp(image, reference, bytes) || hits != reference_hits) abort();
    printf("{\"mode\":\"%s\",\"triangles\":%u,\"pixels\":%llu,\"iterations\":%u,\"ms_per_replay\":%.6f,\"bin_capacity\":%zu,\"image_hash\":\"%016llx\"}\n",
        argv[2], count, (unsigned long long) hits, iterations, (double) (end - begin) / iterations / 1e6,
        work.capacity, (unsigned long long) checksum(image, bytes));
    free(triangles); free(vertices); free(image); free(reference); free(expected_hits); free(expected_pixels);
    free(work.halves); free(work.counts); free(work.starts); free(work.cursor); free(work.references);
    return cpu_before == cpu_after ? 0 : 1;
}
