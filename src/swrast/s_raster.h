/* SPDX-License-Identifier: MIT */
#ifndef S_RASTER_H
#define S_RASTER_H

#include "s_span.h"

struct gl_fragment_snapshot;
struct sw_raster_batch;
struct sw_raster_worker;
struct sw_raster_pool;
struct sw_raster_vertices;

/* Allocate count records with a byte stride, replacing the setup emitter's
 * destination for a validated prepared compact buffer. The producer owns one
 * reference through render finish; queued groups retain it independently.
 * Neither the emitter nor a captured consumer may modify it after submission.
 * A failed allocation leaves the ordinary emitter/copy path available. */
extern GLfloat *
_swrast_alloc_raster_vertices(GLcontext *ctx, GLuint count, GLuint stride);
extern void _swrast_release_raster_vertices(GLcontext *ctx);

/* Capture prepared compact triangles after draw validation. Vertices,
 * indices, scalar raster state and shader state become independently owned.
 * Renderbuffer objects are retained, but their storage and the application's
 * OSMesa color allocation must remain stable until execution completes.
 * Finish all batches before the last context in their share group is
 * destroyed: shared-state teardown force-deletes named framebuffer objects.
 * This is not a resource mutation barrier or an asynchronous submission API. */
extern struct sw_raster_batch *
_swrast_capture_raster_batch(GLcontext *ctx, const GLfloat *vertices,
                            const GLuint *elements, GLuint count);
extern void _swrast_destroy_raster_batch(struct sw_raster_batch *batch);

/* Scratch is allocated once and reused across draws. A worker and a batch
 * each permit one executing caller. No public GL entry point or current
 * context is used. Query samples are returned instead of touching a live
 * query object, and the caller's floating-point environment is restored. */
extern struct sw_raster_worker *_swrast_create_raster_worker(void);
extern void _swrast_destroy_raster_worker(struct sw_raster_worker *worker);
extern GLboolean
_swrast_execute_raster_batch(struct sw_raster_worker *worker,
                            struct sw_raster_batch *batch,
                            GLuint64EXT *samples);
extern GLboolean
_swrast_replay_raster_batch(GLcontext *ctx, const GLfloat *vertices,
                           const GLuint *elements, GLuint count);

/* Submission owns all transient draw inputs. The submitting context retains
 * query ownership until a rendering barrier drains the queue. */
extern GLboolean
_swrast_queue_raster_batch(GLcontext *ctx, const GLfloat *vertices,
                          const GLuint *elements, GLuint count);
extern void _swrast_flush_raster_queue(GLcontext *ctx);
extern void _swrast_destroy_raster_pool(struct sw_raster_pool *pool);

/* Dedicated template adapter: captured draws never consult a live shader.
 * Snapshot span submission reads attrStart/StepX/StepY without modifying
 * them. The rasterizer may keep its row state directly in these planes;
 * consumers must finish gathering before the caller advances that state. */
struct sw_snapshot_packet {
    struct gl_fragment_snapshot *shader;
    GLuint count;
    GLint x[4], y[4];
};
extern void
_swrast_snapshot_span(GLcontext *ctx, struct sw_snapshot_packet *packet,
                      SWspan *span);
extern void
_swrast_flush_snapshot_packet(GLcontext *ctx, struct sw_snapshot_packet *packet);
extern void
_swrast_render_snapshot_triangles(GLcontext *ctx, const GLfloat *vertices,
    const GLuint *elements, GLuint count, struct gl_fragment_snapshot *shader);

#endif
