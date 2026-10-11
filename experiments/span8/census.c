/* Diagnostic-only renderer: never use these counters for accepted timing.
 * Consumers run with no raster workers. Counts include capability probes,
 * image audits, warmup and measured frames; they are not timed-only counts.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uint64_t calls[9];
static int registered;

static void
report(void)
{
    printf("SPAN8_CENSUS {\"scope\":\"complete process, including audits and warmup\","
           "\"calls\":{\"1\":%llu,\"2\":%llu,\"3\":%llu,\"4\":%llu,\"8\":%llu}}\n",
           (unsigned long long) calls[1], (unsigned long long) calls[2],
           (unsigned long long) calls[3], (unsigned long long) calls[4],
           (unsigned long long) calls[8]);
}

void
prototype_span8_count(unsigned width)
{
    if (!registered) { atexit(report); registered = 1; }
    if (width < 9) ++calls[width];
}
