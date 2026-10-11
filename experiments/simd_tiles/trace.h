/* SPDX-License-Identifier: MIT
 * Private replay format. These captures are local to one source revision,
 * compiler ABI and machine; they are not an application or file-format API.
 */
#ifndef OSMESA_PROTOTYPE_TRACE_H
#define OSMESA_PROTOTYPE_TRACE_H
#include <stdint.h>
#include "shader/prog_kernel.h"

struct prototype_kernel_header {
    uint32_t magic, count, uniform_count, input_count, input_groups;
    uint32_t guards, stages, derivatives, quad, output[4];
};
struct prototype_triangle {
    float win[3][4];
    float backface, cull;
};
struct prototype_geometry_header {
    uint32_t magic, width, height, frame;
};
void prototype_trace_clear(unsigned width, unsigned height);
void prototype_trace_triangles(const float *vertices, unsigned stride,
    const unsigned *elements, unsigned count, float backface, float cull);
void prototype_trace_kernel(const struct mesa_kernel *k, const float (*values)[4]);
#endif
