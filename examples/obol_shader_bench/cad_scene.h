/* SPDX-License-Identifier: MIT */
#ifndef OBOL_BENCH_CAD_SCENE_H
#define OBOL_BENCH_CAD_SCENE_H

#include <Obol/cad/CadGeometry.h>
#include <string>

// Flatten Obol-readable triangle geometry into a centered, uniformly scaled
// retained mesh. Materials and scene hierarchy are intentionally not retained.
Obol::TriMesh read_scene_mesh(const std::string &path, bool authoredNormals);

#endif
