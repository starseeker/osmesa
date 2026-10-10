/* SPDX-License-Identifier: MIT
 * Private coarse raster workers, included after the captured draw adapter.
 * Each row band preserves draw order and owns its shader/span/index scratch.
 * Only that band's rows may be read or written, even for depth and blending.
 * The submitter retains every captured resource until all bands finish.
 */
#if defined(PTHREADS) || defined(WIN32_THREADS)
#define RASTER_WORKERS_MAX 8

struct raster_job {
    const struct sw_raster_batch *batch;
    struct gl_fragment_snapshot *shader;
    GLboolean cloned;
};

struct raster_band {
    struct sw_raster_pool *pool;
    struct sw_raster_worker *scratch;
    struct raster_job jobs[RASTER_QUEUE_BATCHES];
    GLuint count, capacity;
    GLuint *indices;
    GLint lo, hi;
    GLuint64EXT samples;
    GLboolean failed;
#if defined(PTHREADS)
    pthread_t thread;
#else
    HANDLE thread, start;
#endif
};

struct sw_raster_pool {
    GLuint count, started;
    GLboolean stop;
#if defined(PTHREADS)
    pthread_mutex_t mutex;
    pthread_cond_t start, finish;
    GLuint pending, generation;
#else
    HANDLE finish;
    volatile LONG pending;
#endif
    struct raster_band bands[RASTER_WORKERS_MAX];
    /* Estimated row work, with a difference array to avoid per-triangle
     * binning on the submitting thread. Exact filtering happens per band. */
    GLint64EXT rows[MAX_HEIGHT + 1];
};

static GLint
raster_row_ceil(GLfloat y)
{
    const GLint fixed = (GLint) y;
    return fixed / FIXED_ONE + (fixed % FIXED_ONE > 0);
}

static void
run_raster_band(struct raster_band *band)
{
    GLuint j;
    band->samples = 0;
    band->failed = GL_FALSE;
    for (j = 0; j < band->count; ++j) {
        const struct raster_job *job = &band->jobs[j];
        const struct sw_raster_batch *batch = job->batch;
        const GLuint *elements = batch->elements;
        GLuint count = batch->count;
        GLuint64EXT samples;
        /* Keep the captured order while omitting triangles with no coverage
         * in this band. The ordinary rasterizer still decides exact coverage
         * and interpolation; its framebuffer clip enforces row ownership. */
        if (batch->firstRow < band->lo || batch->lastRow > band->hi) {
            const GLuint stride = 4 * (batch->attributeCount + 1) +
                                  (batch->polygon.OffsetFill ? 2 : 0);
            GLuint i;
            count = 0;
            for (i = 0; i < batch->count; i += 3) {
                const GLuint a = elements ? elements[i] : i;
                const GLuint b = elements ? elements[i+1] : i+1;
                const GLuint c = elements ? elements[i+2] : i+2;
                const GLfloat y0 = batch->vertices[(size_t) a * stride + 1];
                const GLfloat y1 = batch->vertices[(size_t) b * stride + 1];
                const GLfloat y2 = batch->vertices[(size_t) c * stride + 1];
                const GLint lo = raster_row_ceil(MIN2(MIN2(y0,y1),y2));
                const GLint hi = raster_row_ceil(MAX2(MAX2(y0,y1),y2));
                if (hi > band->lo && lo < band->hi) {
                    band->indices[count++] = a;
                    band->indices[count++] = b;
                    band->indices[count++] = c;
                }
            }
            elements = band->indices;
        }
        if (!count) continue;
        if (!execute_raster_region(band->scratch, batch, job->shader, elements,
                                    count, band->lo, band->hi, &samples))
            band->failed = GL_TRUE;
        else band->samples += samples;
    }
}

#if defined(PTHREADS)
static void *
raster_band_main(void *data)
{
    struct raster_band *band = (struct raster_band *) data;
    struct sw_raster_pool *pool = band->pool;
    GLuint generation = 0;
    pthread_mutex_lock(&pool->mutex);
    for (;;) {
        while (!pool->stop && generation == pool->generation)
            pthread_cond_wait(&pool->start, &pool->mutex);
        if (pool->stop) break;
        generation = pool->generation;
        pthread_mutex_unlock(&pool->mutex);
        run_raster_band(band);
        pthread_mutex_lock(&pool->mutex);
        if (!--pool->pending) pthread_cond_signal(&pool->finish);
    }
    pthread_mutex_unlock(&pool->mutex);
    return NULL;
}
#else
static DWORD WINAPI
raster_band_main(void *data)
{
    struct raster_band *band = (struct raster_band *) data;
    struct sw_raster_pool *pool = band->pool;
    for (;;) {
        WaitForSingleObject(band->start, INFINITE);
        if (pool->stop) break;
        run_raster_band(band);
        if (!InterlockedDecrement(&pool->pending)) SetEvent(pool->finish);
    }
    return 0;
}
#endif

static void
clear_raster_jobs(struct sw_raster_pool *pool)
{
    GLuint i, j;
    for (i = 0; i < pool->count; ++i) {
        struct raster_band *band = &pool->bands[i];
        for (j = 0; j < band->count; ++j)
            if (band->jobs[j].cloned)
                _mesa_destroy_fragment_snapshot(band->jobs[j].shader);
        band->count = 0;
    }
}

void
_swrast_destroy_raster_pool(struct sw_raster_pool *pool)
{
    GLuint i;
    if (!pool) return;
#if defined(PTHREADS)
    pthread_mutex_lock(&pool->mutex);
    pool->stop = GL_TRUE;
    pthread_cond_broadcast(&pool->start);
    pthread_mutex_unlock(&pool->mutex);
    for (i = 1; i <= pool->started; ++i) pthread_join(pool->bands[i].thread, NULL);
    pthread_cond_destroy(&pool->finish);
    pthread_cond_destroy(&pool->start);
    pthread_mutex_destroy(&pool->mutex);
#else
    pool->stop = GL_TRUE;
    for (i = 1; i <= pool->started; ++i) {
        SetEvent(pool->bands[i].start);
        WaitForSingleObject(pool->bands[i].thread, INFINITE);
        CloseHandle(pool->bands[i].thread);
    }
    for (i = 1; i < pool->count; ++i)
        if (pool->bands[i].start) CloseHandle(pool->bands[i].start);
    if (pool->finish) CloseHandle(pool->finish);
#endif
    clear_raster_jobs(pool);
    for (i = 0; i < pool->count; ++i) {
        free(pool->bands[i].indices);
        if (i) _swrast_destroy_raster_worker(pool->bands[i].scratch);
    }
    free(pool);
}

static struct sw_raster_pool *
create_raster_pool(SWcontext *swrast)
{
    struct sw_raster_pool *pool = (struct sw_raster_pool *) calloc(1, sizeof(*pool));
    GLuint i;
    if (!pool) return NULL;
#if defined(PTHREADS)
    if (pthread_mutex_init(&pool->mutex, NULL)) { free(pool); return NULL; }
    if (pthread_cond_init(&pool->start, NULL)) {
        pthread_mutex_destroy(&pool->mutex); free(pool); return NULL;
    }
    if (pthread_cond_init(&pool->finish, NULL)) {
        pthread_cond_destroy(&pool->start);
        pthread_mutex_destroy(&pool->mutex); free(pool); return NULL;
    }
#else
    pool->finish = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (!pool->finish) { free(pool); return NULL; }
#endif
    pool->count = swrast->RasterWorkers;
    /* The caller participates with its existing serial replay scratch.
     * Only background threads need additional private contexts. */
    pool->bands[0].scratch = swrast->RasterWorker;
    for (i = 1; i < pool->count; ++i) {
        struct raster_band *band = &pool->bands[i];
        band->pool = pool;
        band->scratch = _swrast_create_raster_worker();
        if (!band->scratch) break;
#if defined(PTHREADS)
        if (pthread_create(&band->thread, NULL, raster_band_main, band)) break;
#else
        band->start = CreateEvent(NULL, FALSE, FALSE, NULL);
        if (!band->start) break;
        band->thread = CreateThread(NULL, 0, raster_band_main, band, 0, NULL);
        if (!band->thread) break;
#endif
        ++pool->started;
    }
    if (i != pool->count) { _swrast_destroy_raster_pool(pool); return NULL; }
    return pool;
}

static GLboolean
prepare_raster_jobs(struct sw_raster_pool *pool, struct sw_raster_batch *head)
{
    const struct sw_raster_batch *batch;
    GLint cuts[RASTER_WORKERS_MAX+1], y, last = 0;
    GLint64EXT work = 0, total = 0, sum = 0;
    GLuint i;
    memset(pool->rows, 0, sizeof(pool->rows));
    for (batch = head; batch; batch = batch->next) {
        const GLint lo = batch->firstRow, hi = batch->lastRow;
        GLint64EXT density;
        if (!batch->parallelRows || batch->height > MAX_HEIGHT) return GL_FALSE;
        if (hi <= lo) continue;
        density = (GLint64EXT) batch->count * 1024 / (hi - lo) + 1;
        pool->rows[lo] += density; pool->rows[hi] -= density;
        total += density * (hi - lo);
        last = MAX2(last, hi);
    }
    if (!total) return GL_FALSE;
    cuts[0] = 0; cuts[pool->count] = last;
    i = 1;
    for (y = 0; y < last; ++y) {
        work += pool->rows[y]; sum += work;
        while (i < pool->count && sum >= total * i / pool->count) cuts[i++] = y + 1;
    }
    for (i = 0; i < pool->count; ++i) {
        pool->bands[i].lo = cuts[i]; pool->bands[i].hi = cuts[i+1];
    }
    /* Complete every allocation before any framebuffer write. A failed
     * clone or index resize can then fall back to ordered serial replay.
     * Captured geometry/bindings are immutable, but shader scratch is not:
     * lend the original to one band and clone it for all other consumers. */
    for (batch = head; batch; batch = batch->next) {
        GLboolean original = GL_TRUE;
        for (i = 0; i < pool->count; ++i) {
            struct raster_band *band = &pool->bands[i];
            struct raster_job *job;
            if (band->lo == band->hi || batch->lastRow <= band->lo || batch->firstRow >= band->hi)
                continue;
            job = &band->jobs[band->count++];
            job->batch = batch; job->cloned = !original;
            job->shader = original ? batch->shader : _mesa_clone_fragment_snapshot(batch->shader);
            original = GL_FALSE;
            if (!job->shader) return GL_FALSE;
            if ((batch->firstRow < band->lo || batch->lastRow > band->hi) &&
                band->capacity < batch->count) {
                GLuint *indices = (GLuint *) malloc((size_t) batch->count * sizeof(*indices));
                if (!indices) return GL_FALSE;
                free(band->indices); band->indices = indices; band->capacity = batch->count;
            }
        }
    }
    return GL_TRUE;
}

static GLboolean
execute_raster_queue_parallel(GLcontext *ctx, struct sw_raster_batch *head, GLuint count)
{
    SWcontext *swrast = SWRAST_CONTEXT(ctx);
    struct sw_raster_pool *pool;
    GLuint i;
    GLuint64EXT samples = 0;
    if (swrast->RasterWorkers < 2 || count < 2) return GL_FALSE;
    {
        const struct sw_raster_batch *batch;
        for (batch = head; batch; batch = batch->next)
            if (!batch->parallelRows) return GL_FALSE;
    }
    if (!swrast->RasterPool) swrast->RasterPool = create_raster_pool(swrast);
    pool = swrast->RasterPool;
    if (!pool) return GL_FALSE;
    if (!prepare_raster_jobs(pool, head)) { clear_raster_jobs(pool); return GL_FALSE; }
    /* Publish one complete drain, rather than waking/joining per draw.
     * Threads never access the source context or change resource ownership. */
#if defined(PTHREADS)
    pthread_mutex_lock(&pool->mutex);
    pool->pending = pool->started; ++pool->generation;
    pthread_cond_broadcast(&pool->start);
    pthread_mutex_unlock(&pool->mutex);
#else
    pool->pending = pool->started;
    for (i = 1; i < pool->count; ++i) SetEvent(pool->bands[i].start);
#endif
    run_raster_band(&pool->bands[0]);
#if defined(PTHREADS)
    pthread_mutex_lock(&pool->mutex);
    while (pool->pending) pthread_cond_wait(&pool->finish, &pool->mutex);
    pthread_mutex_unlock(&pool->mutex);
#else
    WaitForSingleObject(pool->finish, INFINITE);
#endif
    for (i = 0; i < pool->count; ++i) {
        struct raster_band *band = &pool->bands[i];
        samples += band->samples;
        swrast->RasterParallelJobs += band->count;
        /* Some rows may already be written on a platform FP failure. Report
         * it on the caller without replaying and double-applying blending. */
        if (band->failed) _mesa_error(ctx, GL_INVALID_OPERATION, "raster worker FP environment");
    }
    if (ctx->Query.CurrentOcclusionObject) ctx->Query.CurrentOcclusionObject->Result += samples;
    ++swrast->RasterParallelDrains;
    clear_raster_jobs(pool);
    return GL_TRUE;
}
#else
void _swrast_destroy_raster_pool(struct sw_raster_pool *pool) { (void) pool; }
static GLboolean
execute_raster_queue_parallel(GLcontext *ctx, struct sw_raster_batch *head, GLuint count)
{
    (void) ctx; (void) head; (void) count;
    return GL_FALSE;
}
#endif
