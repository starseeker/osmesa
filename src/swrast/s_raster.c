/* SPDX-License-Identifier: MIT
 * Own only the state consumed by prepared pure-color triangle rasterization.
 * A persistent private context supplies the existing span/depth/stencil/blend
 * machinery; no complete context is copied or kept as the source of a draw.
 */
#include "glheader.h"
#include "context.h"
#include "imports.h"
#include "macros.h"
#include "s_raster.h"
#include "s_context.h"
#include "s_fragprog.h"
#include "s_blend.h"
#include "prog_execute.h"
#include "renderbuffer.h"
#include "framebuffer.h"
#include <fenv.h>
#include <limits.h>
#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#define RASTER_SSE_ENVIRONMENT 1
#endif
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define RASTER_BOUNDS_PACKETS 1
#endif

/* Bounds cover retained batches and their shader scratch. An oversized draw
 * executes immediately after earlier work. Include each vertex allocation
 * once, even when several primitive groups share it. The producer may retain
 * the current allocation while a full queue drains; capture still permits
 * one transient additional draw. */
#define RASTER_QUEUE_BYTES (16u * 1024u * 1024u)
#define RASTER_QUEUE_BATCHES 256u

struct sw_raster_vertices {
    GLuint references, queuedReferences, count, stride;
    size_t bytes;
    GLfloat *data;
};

struct sw_raster_batch {
    struct sw_raster_batch *next;
    size_t bytes;
    struct gl_colorbuffer_attrib color;
    struct gl_depthbuffer_attrib depth;
    struct gl_stencil_attrib stencil;
    struct gl_polygon_attrib polygon;
    GLuint stipple[32];
    GLbitfield rasterMask, inputs;
    GLfloat backfaceSign, backfaceCullSign;
    GLuint attributes[FRAG_ATTRIB_MAX], attributeCount;
    GLboolean emptyCullDisabled, finalRowDisabled, geometryDisabled, singleRowDisabled;
    GLboolean query;
    GLuint width, height, depthMax;
    GLint xmin, xmax, ymin, ymax, depthBits, stencilBits;
    GLfloat depthMaxF, mrd;
    /* Retain attachments, not the share group that owns their names. Its
     * final teardown must be preceded by completion of queued rendering. */
    struct gl_framebuffer *framebuffer;
    struct gl_renderbuffer *colorBuffer, *depthBuffer, *stencilBuffer;
    struct gl_fragment_snapshot *shader;
    GLfloat *vertices;
    struct sw_raster_vertices *storage;
    GLuint *elements, count;
    GLint firstRow, lastRow;
    GLboolean parallelRows;
    fenv_t environment;
#ifdef RASTER_SSE_ENVIRONMENT
    GLuint mxcsr;
#endif
};

struct sw_raster_worker {
    GLcontext context;
    SWcontext swrast;
    struct gl_framebuffer framebuffer;
    struct gl_query_object query;
};

static void
release_raster_vertices(struct sw_raster_vertices *storage)
{
    /* Workers only borrow immutable records. Reference changes and the last
     * release occur on the submitting thread after all workers have joined. */
    if (!storage) return;
    ASSERT(storage->references);
    if (!--storage->references) {
        ASSERT(!storage->queuedReferences);
        ALIGN_FREE(storage);
    }
}

GLfloat *
_swrast_alloc_raster_vertices(GLcontext *ctx, GLuint count, GLuint stride)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct sw_raster_vertices *storage;
    const size_t header = (sizeof(*storage) + 31) & ~(size_t) 31;
    size_t bytes;
    ASSERT(!swrast->RasterVertexStorage);
    if (!swrast->RasterQueueEnabled || swrast->OwnedRasterVerticesDisabled ||
        !swrast->Driver.IndependentSpanCallbacks ||
        swrast->Driver.SpanRenderStart || swrast->Driver.SpanRenderFinish ||
        swrast->FragProgStatsEnabled || !ctx->Visual.rgbMode ||
        !count || !stride || count > ((size_t) -1 - header - 32 - sizeof(void *)) / stride)
        return NULL;
    bytes = header + (size_t) count * stride;
    /* Avoid replacing the emitter with a giant allocation for a draw that
     * cannot remain queued. Account for the portable aligned allocator too. */
    if (bytes > RASTER_QUEUE_BYTES - 32 - sizeof(void *)) return NULL;
    storage = (struct sw_raster_vertices *) ALIGN_MALLOC(bytes, 32);
    if (!storage) return NULL;
    storage->references = 1;
    storage->queuedReferences = 0;
    storage->count = count;
    storage->stride = stride;
    storage->bytes = bytes + 32 + sizeof(void *);
    storage->data = (GLfloat *) ((GLubyte *) storage + header);
    swrast->RasterVertexStorage = storage;
    return storage->data;
}

void
_swrast_release_raster_vertices(GLcontext *ctx)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    release_raster_vertices(swrast->RasterVertexStorage);
    swrast->RasterVertexStorage = NULL;
}

#ifdef RASTER_BOUNDS_PACKETS
/* Reduce referenced index/Y bounds together. Compact emitter indices fit
 * exactly in binary32; reject a larger direct caller's chunk before any
 * conversion, then use the scalar reduction below without changing the
 * caller's FP exception state. The comparison never affects raster math. */
static GLboolean
capture_index_bounds(const GLfloat *vertices, size_t stride,
    const GLuint *elements, GLuint count, GLuint *first, GLuint *last,
    GLfloat *low, GLfloat *high)
{
    const __m128i zero = _mm_setzero_si128();
    __m128 indexLow, indexHigh, bottom, top;
    GLuint i;
    if (elements[0] > 0xffffffu) return GL_FALSE;
    indexLow = indexHigh = _mm_set1_ps((GLfloat) elements[0]);
    bottom = top = _mm_set1_ps(vertices[(size_t) elements[0] * stride + 1]);
    for (i = 0; count - i >= 4; i += 4) {
        const __m128i indices = _mm_loadu_si128((const __m128i *) (elements + i));
        __m128 packed, y;
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(_mm_srli_epi32(indices, 24), zero)) != 0xffff)
            return GL_FALSE;
        packed = _mm_cvtepi32_ps(indices);
        y = _mm_set_ps(vertices[(size_t) elements[i+3] * stride + 1],
                       vertices[(size_t) elements[i+2] * stride + 1],
                       vertices[(size_t) elements[i+1] * stride + 1],
                       vertices[(size_t) elements[i] * stride + 1]);
        indexLow = _mm_min_ps(indexLow, packed); indexHigh = _mm_max_ps(indexHigh, packed);
        bottom = _mm_min_ps(bottom, y); top = _mm_max_ps(top, y);
    }
#define REDUCE_BOUNDS(value, op) do { \
    (value) = op((value), _mm_movehl_ps((value), (value))); \
    (value) = op((value), _mm_shuffle_ps((value), (value), _MM_SHUFFLE(1,1,1,1))); \
} while (0)
    REDUCE_BOUNDS(indexLow, _mm_min_ps); REDUCE_BOUNDS(indexHigh, _mm_max_ps);
    REDUCE_BOUNDS(bottom, _mm_min_ps); REDUCE_BOUNDS(top, _mm_max_ps);
#undef REDUCE_BOUNDS
    *first = (GLuint) _mm_cvtss_f32(indexLow); *last = (GLuint) _mm_cvtss_f32(indexHigh);
    *low = _mm_cvtss_f32(bottom); *high = _mm_cvtss_f32(top);
    for (; i < count; ++i) {
        const GLuint index = elements[i];
        const GLfloat y = vertices[(size_t) index * stride + 1];
        *first = MIN2(*first, index); *last = MAX2(*last, index);
        *low = MIN2(*low, y); *high = MAX2(*high, y);
    }
    return GL_TRUE;
}
#endif

void
_swrast_destroy_raster_batch(struct sw_raster_batch *batch)
{
    if (!batch) return;
    _mesa_destroy_fragment_snapshot(batch->shader);
    _mesa_reference_renderbuffer(&batch->colorBuffer, NULL);
    _mesa_reference_renderbuffer(&batch->depthBuffer, NULL);
    _mesa_reference_renderbuffer(&batch->stencilBuffer, NULL);
    _mesa_unreference_framebuffer(&batch->framebuffer);
    if (batch->storage) release_raster_vertices(batch->storage);
    else free(batch->vertices);
    free(batch->elements);
    free(batch);
}

static struct sw_raster_batch *
capture_raster_batch(GLcontext *ctx, const GLfloat *vertices,
                    const GLuint *elements, GLuint count,
                    struct sw_raster_vertices *storage)
{
    const SWcontext *swrast = SWRAST_CONTEXT(ctx);
    const struct gl_framebuffer *fb = ctx->DrawBuffer;
    struct sw_fragment_packet packet;
    struct sw_raster_batch *batch;
    GLuint i, first = 0, last;
    size_t records, stride;
    GLfloat low = 0, high = 0;
    count -= count % 3;
    if (!count || !_swrast_CanPrepareCompactCoordinates() ||
        !swrast->Driver.IndependentSpanCallbacks ||
        swrast->Driver.SpanRenderStart || swrast->Driver.SpanRenderFinish ||
        swrast->FragProgStatsEnabled || !ctx->Visual.rgbMode)
        return NULL;
    _swrast_begin_fragment_packets(ctx, &packet);
    if (!packet.program) return NULL;
    batch = (struct sw_raster_batch *) calloc(1, sizeof(*batch));
    if (!batch) return NULL;
    if (fegetenv(&batch->environment)) goto fail;
#ifdef RASTER_SSE_ENVIRONMENT
    batch->mxcsr = _mm_getcsr();
#endif
    batch->shader = _mesa_capture_fragment_snapshot(packet.program, swrast->_FragmentInputsRead);
    if (!batch->shader) goto fail;
    stride = 4 * (swrast->_NumActiveAttribs + 1) + (ctx->Polygon.OffsetFill ? 2 : 0);
    batch->parallelRows = swrast->RasterWorkers > 1 && swrast->Driver.ParallelRows &&
        swrast->Driver.ParallelRows(ctx);
    last = count - 1;
    if (elements) {
        first = last = elements[0];
        if (batch->parallelRows) {
#ifdef RASTER_BOUNDS_PACKETS
            if (!swrast->CaptureBoundsPacketsDisabled &&
                capture_index_bounds(vertices, stride, elements, count,
                                      &first, &last, &low, &high)) goto bounds_done;
#endif
            /* Only referenced vertices contribute to bounds. Fold this
             * gather into the index-range pass instead of walking again. */
            first = last = elements[0];
            low = high = vertices[(size_t) first * stride + 1];
            for (i = 1; i < count; ++i) {
                const GLuint index = elements[i];
                const GLfloat y = vertices[(size_t) index * stride + 1];
                first = MIN2(first, index); last = MAX2(last, index);
                low = MIN2(low, y); high = MAX2(high, y);
            }
        } else {
            for (i = 1; i < count; ++i) {
                first = MIN2(first, elements[i]);
                last = MAX2(last, elements[i]);
            }
        }
#ifdef RASTER_BOUNDS_PACKETS
bounds_done:
#endif
        if ((size_t) count > (size_t) -1 / sizeof(*elements)) goto fail;
        batch->elements = (GLuint *) malloc(count * sizeof(*elements));
        if (!batch->elements) goto fail;
        for (i = 0; i < count; ++i) batch->elements[i] = elements[i] - first;
    } else if (batch->parallelRows) {
        low = high = vertices[1];
        for (i = 1; i < count; ++i) {
            const GLfloat y = vertices[(size_t) i * stride + 1];
            low = MIN2(low, y); high = MAX2(high, y);
        }
    }
    if (last - first == UINT_MAX) goto fail;
    records = (size_t) (last - first) + 1;
    if (records > (size_t) -1 / (stride * sizeof(*vertices))) goto fail;
    if (storage) {
        const uintptr_t base = (uintptr_t) storage->data, address = (uintptr_t) vertices;
        const size_t size = stride * sizeof(*vertices);
        size_t offset;
        if (storage->stride != size || address < base || (address - base) % size)
            goto fail;
        offset = (address - base) / size;
        if (offset >= storage->count || last >= storage->count - offset) goto fail;
        batch->vertices = storage->data + (offset + first) * stride;
        batch->storage = storage;
        ++storage->references;
    } else {
        batch->vertices = (GLfloat *) malloc(records * stride * sizeof(*vertices));
        if (!batch->vertices) goto fail;
        memcpy(batch->vertices, vertices + (size_t) first * stride,
               records * stride * sizeof(*vertices));
    }
    batch->bytes = sizeof(*batch) + (storage ? 0 : records * stride * sizeof(*vertices)) +
        (elements ? (size_t) count * sizeof(*elements) : 0) +
        _mesa_fragment_snapshot_size(batch->shader);
    batch->count = count;
    batch->color = ctx->Color;
    batch->depth = ctx->Depth;
    batch->stencil = ctx->Stencil;
    batch->polygon = ctx->Polygon;
    memcpy(batch->stipple, ctx->PolygonStipple, sizeof(batch->stipple));
    batch->rasterMask = swrast->_RasterMask;
    batch->inputs = swrast->_FragmentInputsRead;
    batch->backfaceSign = swrast->_BackfaceSign;
    batch->backfaceCullSign = swrast->_BackfaceCullSign;
    batch->attributeCount = swrast->_NumActiveAttribs;
    memcpy(batch->attributes, swrast->_ActiveAttribs,
           batch->attributeCount * sizeof(batch->attributes[0]));
    batch->emptyCullDisabled = swrast->EmptyTriangleCullDisabled;
    batch->finalRowDisabled = swrast->FinalRowSkipDisabled;
    batch->geometryDisabled = swrast->TriangleGeometryPacketsDisabled;
    batch->singleRowDisabled = swrast->SingleRowTrianglesDisabled;
    batch->query = ctx->Query.CurrentOcclusionObject != NULL;
    batch->width = fb->Width; batch->height = fb->Height;
    batch->xmin = fb->_Xmin; batch->xmax = fb->_Xmax;
    batch->ymin = fb->_Ymin; batch->ymax = fb->_Ymax;
    batch->depthBits = fb->Visual.depthBits;
    batch->stencilBits = fb->Visual.stencilBits;
    batch->depthMax = fb->_DepthMax;
    batch->depthMaxF = fb->_DepthMaxF;
    batch->mrd = fb->_MRD;
    _mesa_reference_framebuffer(&batch->framebuffer, ctx->DrawBuffer);
    _mesa_reference_renderbuffer(&batch->colorBuffer, fb->_ColorDrawBuffers[0][0]);
    _mesa_reference_renderbuffer(&batch->depthBuffer, fb->_DepthBuffer);
    _mesa_reference_renderbuffer(&batch->stencilBuffer, fb->_StencilBuffer);
    if (batch->parallelRows) {
        /* Prepared coordinates are exact signed fixed-point values. Integer
         * division computes ceil without overflowing at either endpoint. */
        {
            const GLint a = (GLint) low, b = (GLint) high;
            batch->firstRow = MAX2(batch->ymin, a / FIXED_ONE + (a % FIXED_ONE > 0));
            batch->lastRow = MIN2(batch->ymax, b / FIXED_ONE + (b % FIXED_ONE > 0));
        }
    }
    return batch;
fail:
    _swrast_destroy_raster_batch(batch);
    return NULL;
}

struct sw_raster_batch *
_swrast_capture_raster_batch(GLcontext *ctx, const GLfloat *vertices,
                            const GLuint *elements, GLuint count)
{
    /* Direct snapshot callers supply borrowed arrays and retain copy
     * semantics, independently of the setup emitter's current destination. */
    return capture_raster_batch(ctx, vertices, elements, count, NULL);
}

struct sw_raster_worker *
_swrast_create_raster_worker(void)
{
    struct sw_raster_worker *worker = (struct sw_raster_worker *) calloc(1, sizeof(*worker));
    SWspanarrays *arrays;
    if (!worker) return NULL;
    arrays = worker->swrast.SpanArrays = (SWspanarrays *) calloc(1, sizeof(*arrays));
    if (!arrays) { free(worker); return NULL; }
    arrays->ChanType = CHAN_TYPE;
#if CHAN_TYPE == GL_UNSIGNED_BYTE
    arrays->rgba = arrays->color.sz1.rgba;
    arrays->spec = arrays->color.sz1.spec;
#elif CHAN_TYPE == GL_UNSIGNED_SHORT
    arrays->rgba = arrays->color.sz2.rgba;
    arrays->spec = arrays->color.sz2.spec;
#else
    arrays->rgba = arrays->attribs[FRAG_ATTRIB_COL0];
    arrays->spec = arrays->attribs[FRAG_ATTRIB_COL1];
#endif
    worker->context.swrast_context = &worker->swrast;
    worker->context.DrawBuffer = &worker->framebuffer;
    worker->context.Visual.rgbMode = GL_TRUE;
    worker->swrast._NumColorOutputs = 1;
    worker->swrast._ColorOutputsMask = 1;
    worker->framebuffer._NumColorDrawBuffers[0] = 1;
    return worker;
}

void
_swrast_destroy_raster_worker(struct sw_raster_worker *worker)
{
    if (!worker) return;
    free(worker->swrast.SpanArrays);
    free(worker);
}

static GLboolean
execute_raster_region(struct sw_raster_worker *worker,
    const struct sw_raster_batch *batch, struct gl_fragment_snapshot *shader,
    const GLuint *elements, GLuint count, GLint lo, GLint hi, GLuint64EXT *samples)
{
    GLcontext *ctx = &worker->context;
    SWcontext *swrast = &worker->swrast;
    struct gl_framebuffer *fb = &worker->framebuffer;
    fenv_t caller;
#ifdef RASTER_SSE_ENVIRONMENT
    const GLuint callerMxcsr = _mm_getcsr();
#endif
    if (fegetenv(&caller)) return GL_FALSE;
    if (fesetenv(&batch->environment)) {
        fesetenv(&caller);
#ifdef RASTER_SSE_ENVIRONMENT
        _mm_setcsr(callerMxcsr);
#endif
        return GL_FALSE;
    }
#ifdef RASTER_SSE_ENVIRONMENT
    _mm_setcsr(batch->mxcsr);
#endif
    ctx->Color = batch->color;
    ctx->Depth = batch->depth;
    ctx->Stencil = batch->stencil;
    ctx->Polygon = batch->polygon;
    memcpy(ctx->PolygonStipple, batch->stipple, sizeof(batch->stipple));
    ctx->Query.CurrentOcclusionObject = batch->query ? &worker->query : NULL;
    worker->query.Result = 0;
    swrast->_RasterMask = batch->rasterMask;
    swrast->_FragmentInputsRead = batch->inputs;
    swrast->_BackfaceSign = batch->backfaceSign;
    swrast->_BackfaceCullSign = batch->backfaceCullSign;
    swrast->_NumActiveAttribs = batch->attributeCount;
    memcpy(swrast->_ActiveAttribs, batch->attributes,
           batch->attributeCount * sizeof(batch->attributes[0]));
    swrast->EmptyTriangleCullDisabled = batch->emptyCullDisabled;
    swrast->FinalRowSkipDisabled = batch->finalRowDisabled;
    swrast->TriangleGeometryPacketsDisabled = batch->geometryDisabled;
    swrast->SingleRowTrianglesDisabled = batch->singleRowDisabled;
    fb->Width = batch->width; fb->Height = batch->height;
    fb->_Xmin = batch->xmin; fb->_Xmax = batch->xmax;
    fb->_Ymin = batch->ymin; fb->_Ymax = batch->ymax;
    if (lo > fb->_Ymin || hi < fb->_Ymax) {
        fb->_Ymin = MAX2(fb->_Ymin, lo);
        fb->_Ymax = MIN2(fb->_Ymax, hi);
        swrast->_RasterMask |= CLIP_BIT;
    }
    fb->Visual.depthBits = batch->depthBits;
    fb->Visual.stencilBits = batch->stencilBits;
    fb->_DepthMax = batch->depthMax;
    fb->_DepthMaxF = batch->depthMaxF;
    fb->_MRD = batch->mrd;
    fb->_ColorDrawBuffers[0][0] = batch->colorBuffer;
    fb->_DepthBuffer = batch->depthBuffer;
    fb->_StencilBuffer = batch->stencilBuffer;
    if (ctx->Color.BlendEnabled)
        _swrast_choose_blend_func(ctx, batch->colorBuffer->DataType);
    _swrast_render_snapshot_triangles(ctx, batch->vertices, elements, count, shader);
    *samples = worker->query.Result;
    /* Only scalar state remains in scratch between draws. Resource pointers
     * are borrowed from the batch and may be released immediately afterward. */
    fb->_ColorDrawBuffers[0][0] = fb->_DepthBuffer = fb->_StencilBuffer = NULL;
    fesetenv(&caller);
#ifdef RASTER_SSE_ENVIRONMENT
    _mm_setcsr(callerMxcsr);
#endif
    return GL_TRUE;
}

GLboolean
_swrast_execute_raster_batch(struct sw_raster_worker *worker,
                            struct sw_raster_batch *batch, GLuint64EXT *samples)
{
    return execute_raster_region(worker, batch, batch->shader, batch->elements,
                                 batch->count, batch->ymin, batch->ymax, samples);
}

GLboolean
_swrast_replay_raster_batch(GLcontext *ctx, const GLfloat *vertices,
                           const GLuint *elements, GLuint count)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct sw_raster_batch *batch = _swrast_capture_raster_batch(ctx, vertices, elements, count);
    GLuint64EXT samples;
    GLboolean executed = GL_FALSE;
    if (!batch) return GL_FALSE;
    if (!swrast->RasterWorker) swrast->RasterWorker = _swrast_create_raster_worker();
    if (swrast->RasterWorker)
        executed = _swrast_execute_raster_batch(swrast->RasterWorker, batch, &samples);
    if (executed) {
        if (ctx->Query.CurrentOcclusionObject) ctx->Query.CurrentOcclusionObject->Result += samples;
        ++swrast->RasterSnapshotBatches;
    }
    _swrast_destroy_raster_batch(batch);
    return executed;
}

#include "s_raster_workers.h"

void
_swrast_flush_raster_queue(GLcontext *ctx)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct sw_raster_batch *batch = swrast->RasterQueueHead;
    GLboolean parallel;
    if (!batch) return;
    ++swrast->RasterQueueDrains;
    parallel = execute_raster_queue_parallel(ctx, batch, swrast->RasterQueueCount);
    swrast->RasterQueueHead = swrast->RasterQueueTail = NULL;
    swrast->RasterQueueCount = 0;
    swrast->RasterQueueBytes = 0;
    while (batch) {
        struct sw_raster_batch *next = batch->next;
        GLuint64EXT samples;
        if (parallel) {
            ++swrast->RasterSnapshotBatches;
        } else if (_swrast_execute_raster_batch(swrast->RasterWorker, batch, &samples)) {
            if (batch->query) {
                /* Begin/EndQuery drain before replacing the current object. */
                ASSERT(ctx->Query.CurrentOcclusionObject);
                ctx->Query.CurrentOcclusionObject->Result += samples;
            }
            ++swrast->RasterSnapshotBatches;
        } else {
            /* Serial replay needs no allocations. Its only remaining
             * failure is an unusable saved FP environment. */
            _mesa_error(ctx, GL_INVALID_OPERATION, "raster queue FP environment");
            swrast->RasterQueueEnabled = GL_FALSE;
        }
        if (batch->storage) {
            ASSERT(batch->storage->queuedReferences);
            --batch->storage->queuedReferences;
        }
        _swrast_destroy_raster_batch(batch);
        batch = next;
    }
}

GLboolean
_swrast_queue_raster_batch(GLcontext *ctx, const GLfloat *vertices,
                          const GLuint *elements, GLuint count)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct sw_raster_batch *batch;
    size_t bytes;
    if (!swrast->RasterWorker) swrast->RasterWorker = _swrast_create_raster_worker();
    if (!swrast->RasterWorker) return GL_FALSE;
    batch = capture_raster_batch(ctx, vertices, elements, count, swrast->RasterVertexStorage);
    if (!batch) return GL_FALSE;
    bytes = batch->bytes;
    if (batch->storage && !batch->storage->queuedReferences) bytes += batch->storage->bytes;
    if (bytes > RASTER_QUEUE_BYTES ||
        swrast->RasterQueueBytes > RASTER_QUEUE_BYTES - bytes ||
        swrast->RasterQueueCount == RASTER_QUEUE_BATCHES) {
        _swrast_flush_raster_queue(ctx);
        /* A preceding group could have paid for this allocation in the
         * old queue. The new queue must now account for the whole storage. */
        bytes = batch->bytes + (batch->storage ? batch->storage->bytes : 0);
    }
    if (swrast->RasterQueueTail) swrast->RasterQueueTail->next = batch;
    else swrast->RasterQueueHead = batch;
    swrast->RasterQueueTail = batch;
    swrast->RasterQueueBytes += bytes;
    if (batch->storage) {
        ++batch->storage->queuedReferences;
        ++swrast->RasterOwnedVertexBatches;
    }
    ++swrast->RasterQueuedBatches;
    ++swrast->RasterQueueCount;
    swrast->RasterQueuePeak = MAX2(swrast->RasterQueuePeak, swrast->RasterQueueCount);
    if (bytes > RASTER_QUEUE_BYTES) _swrast_flush_raster_queue(ctx);
    return GL_TRUE;
}

void
_swrast_flush_snapshot_packet(GLcontext *ctx, struct sw_snapshot_packet *packet)
{
    SWspan span;
    GLfloat colors[4][4];
    GLenum oldType;
    GLuint i;
    if (!packet->count) return;
    _mesa_execute_fragment_snapshot(packet->shader, packet->count, colors);
    INIT_SPAN(span, GL_POLYGON, packet->count, 0,
              SPAN_RGBA | SPAN_MASK | SPAN_XY | SPAN_SHADED | SPAN_TESTED);
    span.x = span.y = 0;
    oldType = span.array->ChanType;
    span.array->ChanType = GL_FLOAT;
    for (i = 0; i < packet->count; ++i) {
        span.array->x[i] = packet->x[i];
        span.array->y[i] = packet->y[i];
        span.array->mask[i] = 1;
        COPY_4V(span.array->attribs[FRAG_ATTRIB_COL0][i], colors[i]);
    }
    _swrast_write_rgba_span(ctx, &span);
    span.array->ChanType = oldType;
    packet->count = 0;
}

void
_swrast_snapshot_span(GLcontext *ctx, struct sw_snapshot_packet *packet, SWspan *span)
{
    const GLbitfield originalInterp = span->interpMask, originalArray = span->arrayMask;
    const GLenum originalType = span->array->ChanType;
    struct gl_fragment_span_inputs planes;
    GLubyte mask[4];
    GLuint i, column;
    ASSERT((span->interpMask & SPAN_W) && !span->arrayMask);
    if (span->end > 3) _swrast_flush_snapshot_packet(ctx, packet);
    memset(span->array->mask, 1, span->end);
    span->arrayMask |= SPAN_MASK;
    if (!_swrast_test_fragment_span(ctx, span) || !*((const GLuint *) ctx->Color.ColorMask))
        goto done;
    planes.start = span->attrStart;
    planes.stepX = span->attrStepX;
    planes.stepY = span->attrStepY;
    planes.available = ~0u; /* Capture proved the frozen active bindings. */
    planes.facing = 1.0f - span->facing;
    if (span->end == 1) {
        for (i = 0; i < packet->count; ++i)
            if (packet->x[i] == span->x && packet->y[i] == span->y) {
                _swrast_flush_snapshot_packet(ctx, packet);
                break;
            }
        _mesa_snapshot_fragment_lane(packet->shader, &planes, packet->count);
        packet->x[packet->count] = span->x;
        packet->y[packet->count] = span->y;
        if (++packet->count == 4) _swrast_flush_snapshot_packet(ctx, packet);
    } else if (span->end <= 3) {
        /* Flushes share the span arrays, so retain this row's tested mask
         * before admitting any column that might complete a packet. */
        memcpy(mask, span->array->mask, sizeof(mask));
        for (column = 0; column < span->end; ++column) {
            const GLint x = span->x + column;
            if (!mask[column]) continue;
            for (i = 0; i < packet->count; ++i)
                if (packet->x[i] == x && packet->y[i] == span->y) {
                    _swrast_flush_snapshot_packet(ctx, packet);
                    break;
                }
            _mesa_snapshot_fragment_column(packet->shader, &planes, packet->count, column);
            packet->x[packet->count] = x;
            packet->y[packet->count] = span->y;
            if (++packet->count == 4) _swrast_flush_snapshot_packet(ctx, packet);
        }
    } else {
        _mesa_execute_fragment_snapshot_span(packet->shader, &planes,
            span->array->mask, span->end, span->array->attribs[FRAG_ATTRIB_COL0]);
        span->interpMask &= ~SPAN_RGBA;
        span->arrayMask |= SPAN_RGBA | SPAN_SHADED;
        span->array->ChanType = GL_FLOAT;
        _swrast_write_rgba_span(ctx, span);
    }
done:
    span->interpMask = originalInterp;
    span->arrayMask = originalArray;
    span->array->ChanType = originalType;
}
