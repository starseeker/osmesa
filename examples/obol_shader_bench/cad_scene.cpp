/* SPDX-License-Identifier: MIT */
#include "cad_scene.h"
#include <Inventor/SoDB.h>
#include <Inventor/SoInput.h>
#include <Inventor/SoPrimitiveVertex.h>
#include <Inventor/actions/SoCallbackAction.h>
#include <Inventor/nodes/SoSeparator.h>
#include <Inventor/nodes/SoShape.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {
struct MeshBuilder {
    Obol::TriMesh mesh;
    bool normals;
    std::map<std::array<uint32_t, 6>, uint32_t> vertices;
};

void triangle(void *data, SoCallbackAction *action, const SoPrimitiveVertex *a,
              const SoPrimitiveVertex *b, const SoPrimitiveVertex *c)
{
    auto &builder = *static_cast<MeshBuilder *>(data);
    const SbMatrix &model = action->getModelMatrix();
    const float determinant = model.det3();
    if (!std::isfinite(determinant) || determinant == 0)
        throw std::runtime_error("scene has a singular/nonfinite shape transform");
    const SbMatrix normalMatrix = builder.normals ? model.inverse().transpose() : SbMatrix::identity();
    const SoPrimitiveVertex *vertices[] = {a, b, c};
    // Retain authored orientation through mirrored transforms and explicit
    // clockwise shape hints. Unknown ordering uses the callback's winding;
    // imported meshes render two-sided in the benchmark.
    if ((determinant < 0) != (action->getVertexOrdering() == SoShapeHints::CLOCKWISE))
        std::swap(vertices[1], vertices[2]);
    for (const auto *vertex : vertices) {
        SbVec3f p, n(0, 0, 0);
        model.multVecMatrix(vertex->getPoint(), p);
        if (builder.normals) {
            normalMatrix.multDirMatrix(vertex->getNormal(), n);
            if (n.normalize() == 0)
                throw std::runtime_error("scene has a zero authored normal");
        }
        std::array<uint32_t, 6> key;
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(p[i]) || !std::isfinite(n[i]))
                throw std::runtime_error("scene has a nonfinite position/normal");
            std::memcpy(&key[i], &p[i], sizeof(float));
            std::memcpy(&key[i+3], &n[i], sizeof(float));
        }
        auto found = builder.vertices.find(key);
        if (found == builder.vertices.end()) {
            if (builder.mesh.positions.size() >= std::numeric_limits<uint32_t>::max())
                throw std::runtime_error("scene has too many distinct vertices");
            const auto index = static_cast<uint32_t>(builder.mesh.positions.size());
            found = builder.vertices.emplace(key, index).first;
            builder.mesh.positions.push_back(p);
            if (builder.normals) builder.mesh.normals.push_back(n);
            builder.mesh.bounds.extendBy(p);
        }
        builder.mesh.indices.push_back(found->second);
    }
}
}

Obol::TriMesh read_scene_mesh(const std::string &path, bool authoredNormals)
{
    SoInput input;
    if (!input.openFile(path.c_str())) throw std::runtime_error("cannot open scene: " + path);
    auto *root = SoDB::readAll(&input);
    if (!root) throw std::runtime_error("cannot read scene: " + path);
    root->ref();
    const auto unref = [](SoSeparator *p) { p->unref(); };
    std::unique_ptr<SoSeparator, decltype(unref)> owner(root, unref);
    MeshBuilder builder;
    builder.normals = authoredNormals;
    builder.mesh.bounds.makeEmpty();
    SoCallbackAction action;
    action.addTriangleCallback(SoShape::getClassTypeId(), triangle, &builder);
    action.apply(root);
    if (builder.mesh.indices.empty()) throw std::runtime_error("scene has no triangles: " + path);
    const SbVec3f extent = builder.mesh.bounds.getMax()-builder.mesh.bounds.getMin();
    const float largest = std::max({extent[0], extent[1], extent[2]});
    if (!std::isfinite(largest) || largest <= 0)
        throw std::runtime_error("scene has empty/nonfinite bounds: " + path);
    const SbVec3f center = builder.mesh.bounds.getMin()+extent*.5f;
    const float scale = 1.76f/largest;
    if (!std::isfinite(scale) || scale <= 0)
        throw std::runtime_error("scene normalization scale is not representable");
    // Match the procedural part's diameter while preserving aspect ratio.
    // Original transforms and normals are baked in before normalization.
    builder.mesh.bounds.makeEmpty();
    for (auto &p : builder.mesh.positions) {
        p = (p-center)*scale;
        for (int i = 0; i < 3; ++i)
            if (!std::isfinite(p[i])) throw std::runtime_error("scene normalization overflow");
        builder.mesh.bounds.extendBy(p);
    }
    return std::move(builder.mesh);
}
