/* SPDX-License-Identifier: MIT
 * Reuse the public span comparisons with wider flush spans, and require
 * actual capture/replay dispatch. Private access only inspects counters;
 * all rendering, state changes and image/query checks use the public API.
 */
#define _POSIX_C_SOURCE 200809L
#include "glheader.h"
#include "s_context.h"
#include "s_compact.h"
#include "OSMesa/osmesa.h"

static unsigned long long replayed_batches;

static void
checked_destroy(OSMesaContext osmesa)
{
    const GLcontext *ctx = (const GLcontext *) osmesa;
    const SWcontext *swrast = SWRAST_CONTEXT(ctx);
    replayed_batches += swrast->RasterSnapshotBatches;
    if (!swrast->RasterSnapshotReplay ||
        (!swrast->FragProgPacketsDisabled && SWRAST_PREPARED_COMPACT_COORDS &&
         !swrast->RasterSnapshotBatches)) {
        fprintf(stderr, "raster snapshot test did not execute captured draws\n");
        abort();
    }
    OSMesaDestroyContext(osmesa);
}

#define PACKET_WIDE_EDGE 41.25f
#define OSMesaDestroyContext checked_destroy
#define main span_test_main
#include "shader_span_test.c"
#undef main
#undef OSMesaDestroyContext

int main(void)
{
    char name[] = "raster_snapshot_test", mode[] = "--fragment-packets";
    char *args[] = {name, mode, NULL};
    int result;
#ifdef _WIN32
    _putenv_s("OSMESA_RASTER_SNAPSHOTS", "1");
#else
    setenv("OSMESA_RASTER_SNAPSHOTS", "1", 1);
#endif
    result = span_test_main(2, args);
    printf("Captured raster batches executed: %llu\n", replayed_batches);
    return result;
}
