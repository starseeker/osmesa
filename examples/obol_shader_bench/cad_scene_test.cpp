/* SPDX-License-Identifier: MIT */
#include "cad_scene.h"
#include <Inventor/SoDB.h>
#include <GL/osmesa.h>
#include <cmath>
#include <cstdio>
#include <stdexcept>

static void require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    SoDB::init(nullptr);
    int result = 0;
    try {
        require(OSMesaGetCurrentContext() == nullptr, "import fixture must start without GL");
        const auto authored = read_scene_mesh(argv[1], true);
        const auto face = read_scene_mesh(argv[1], false);
        require(OSMesaGetCurrentContext() == nullptr, "import must not create a GL context");
        require(authored.triangleCount() == 4 && authored.positions.size() == 6,
                "lost or duplicated imported triangles");
        require(authored.normals.size() == 6 && face.normals.empty(), "normal selection");
        require(face.positions == authored.positions && face.indices == authored.indices,
                "normal omission changed geometry");
        // Bounds before normalization are (-7,-4,6) to (7,0,7).
        const float expected[] = {.88f, 1.76f/7, 1.76f/28};
        for (int i = 0; i < 3; ++i) {
            require(std::fabs(authored.bounds.getMin()[i]+expected[i]) < 2e-6f,
                    "incorrect transformed minimum");
            require(std::fabs(authored.bounds.getMax()[i]-expected[i]) < 2e-6f,
                    "incorrect transformed maximum");
        }
        const float unit = 1/std::sqrt(21.f);
        for (size_t i = 0; i < 6; ++i) {
            const SbVec3f &n = authored.normals[i];
            require(std::fabs(n[0]-(i < 3 ? unit : -unit)) < 2e-6f &&
                    std::fabs(n[1]-2*unit) < 2e-6f && std::fabs(n[2]-4*unit) < 2e-6f,
                    "normal must use inverse transpose, including reflection");
        }
        for (size_t i = 0; i < 12; i += 3) {
            const auto a = authored.indices[i], b = authored.indices[i+1], c = authored.indices[i+2];
            const SbVec3f cross = (authored.positions[b]-authored.positions[a]).cross(
                                  authored.positions[c]-authored.positions[a]);
            require(cross.dot(authored.normals[a]) > 0, "mirrored triangle winding");
        }
        for (size_t i = 0; i < 3; ++i)
            require(authored.indices[i] == authored.indices[i+3] &&
                    authored.indices[i] == authored.indices[i+6],
                    "repeated and clockwise triangles must share vertices/winding");
        std::puts("PASS: imported transforms, bounds, inverse-transpose normals and winding");
    } catch (const std::exception &e) {
        std::fprintf(stderr, "%s\n", e.what());
        result = 1;
    }
    SoDB::finish();
    return result;
}
