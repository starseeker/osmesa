/* SPDX-License-Identifier: MIT
 * Exercise Obol's actual retained CAD renderer, including its vertex shaders,
 * instance uniforms, polygon offset and material/camera edits. Geometry may be
 * procedural or imported through Obol, with import excluded from frame timing.
 */
#include <Inventor/SoDB.h>
#include <Inventor/SoOffscreenRenderer.h>
#include <Inventor/actions/SoGLRenderAction.h>
#include <Inventor/nodes/SoCallback.h>
#include <Inventor/nodes/SoDirectionalLight.h>
#include <Inventor/nodes/SoEnvironment.h>
#include <Inventor/nodes/SoPerspectiveCamera.h>
#include <Inventor/nodes/SoSeparator.h>
#include <Inventor/system/gl.h>
#include <Obol/cad/SoCADAssembly.h>
#include <Obol/cad/SoCADViewState.h>
#include "cad/CadShaderSources.h"
#include "glue/glp.h"
#include "cad_scene.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct Options {
    std::string route = "glsl", normals = "authored", updates = "static";
    std::string views = "static", scene, output;
    int segments = 64, instances = 8, size = 512, frames = 12, warmup = 3;
};

static Options options(int argc, char **argv)
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (++i == argc) throw std::runtime_error("missing option value");
        if (key == "--route") o.route = argv[i];
        else if (key == "--normals") o.normals = argv[i];
        else if (key == "--updates") o.updates = argv[i];
        else if (key == "--views") o.views = argv[i];
        else if (key == "--scene") o.scene = argv[i];
        else if (key == "--output") o.output = argv[i];
        else {
            char *end;
            const long value = std::strtol(argv[i], &end, 10);
            if (!argv[i][0] || *end || value < 1 || value > 4096)
                throw std::runtime_error("numeric options must be in [1,4096]");
            if (key == "--segments") o.segments = static_cast<int>(value);
            else if (key == "--instances") o.instances = static_cast<int>(value);
            else if (key == "--size") o.size = static_cast<int>(value);
            else if (key == "--frames") o.frames = static_cast<int>(value);
            else if (key == "--warmup") o.warmup = static_cast<int>(value);
            else throw std::runtime_error("unknown option: " + key);
        }
    }
    if ((o.route != "glsl" && o.route != "classic") ||
        (o.normals != "authored" && o.normals != "face") ||
        (o.updates != "static" && o.updates != "material") ||
        (o.views != "static" && o.views != "orbit"))
        throw std::runtime_error("invalid route, normals, updates or views (see --help)");
    if (o.segments < 8 || o.segments > 512 || o.instances > 32 || o.size < 64)
        throw std::runtime_error("segments 8..512, instances 1..32, size 64..4096 required");
    return o;
}

static void environment(const char *name, const char *value)
{
#ifdef _WIN32
    const int result = _putenv_s(name, value);
#else
    const int result = setenv(name, value, 1);
#endif
    if (result) throw std::runtime_error(std::string("cannot set ") + name);
}

static uint64_t hash_bytes(const unsigned char *p, size_t size)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < size; ++i) {
        hash ^= p[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

struct Audit {
    bool shader = true, failed = false, initializing = true;
    const char *fragment = nullptr;
    GLuint checkedProgram = 0;
    std::vector<GLuint> matchingPrograms;
    uint64_t draws = 0, triangles = 0, offsetDraws = 0;
    std::string renderer, version, error;

    // Obol detaches and deletes shader objects after linking, so retain the
    // identity of programs whose fragment source matches at link time.
    void linked(GLuint program)
    {
        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (!linked) return;
        GLuint shaders[8];
        GLsizei n = 0;
        glGetAttachedShaders(program, 8, &n, shaders);
        for (GLsizei i = 0; i < n; ++i) {
            GLint type = 0, length = 0;
            glGetShaderiv(shaders[i], GL_SHADER_TYPE, &type);
            glGetShaderiv(shaders[i], GL_SHADER_SOURCE_LENGTH, &length);
            if (type != GL_FRAGMENT_SHADER || length <= 0) continue;
            std::vector<char> source(static_cast<size_t>(length));
            glGetShaderSource(shaders[i], length, nullptr, source.data());
            if (std::strcmp(source.data(), fragment) == 0)
                matchingPrograms.push_back(program);
        }
    }

    void check(GLenum mode, GLsizei count)
    {
        if (initializing) return;
        if (mode != GL_TRIANGLES || count <= 0) {
            failed = true;
            return;
        }
        GLint program = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        if (shader ? !program : program != 0) {
            failed = true;
            error = "unexpected active program " + std::to_string(program);
        }
        if (shader && program && checkedProgram != static_cast<GLuint>(program)) {
            GLint linked = GL_FALSE;
            glGetProgramiv(program, GL_LINK_STATUS, &linked);
            const bool matched = std::find(matchingPrograms.begin(),
                matchingPrograms.end(), static_cast<GLuint>(program)) != matchingPrograms.end();
            if (!linked || !matched) {
                failed = true;
                error = !linked ? "unlinked shader" : "unexpected fragment source";
            }
            checkedProgram = program;
        }
        if (renderer.empty()) {
            const auto *r = glGetString(GL_RENDERER), *v = glGetString(GL_VERSION);
            renderer = r ? reinterpret_cast<const char *>(r) : "unknown";
            version = v ? reinterpret_cast<const char *>(v) : "unknown";
        }
        ++draws;
        triangles += static_cast<unsigned>(count) / 3;
        offsetDraws += glIsEnabled(GL_POLYGON_OFFSET_FILL) != GL_FALSE;
        failed |= glGetError() != GL_NO_ERROR;
    }
};

// Install draw audits only around this consumer's assembly traversal. Obol's
// tier number permits fixed-function fallback, so inspect actual submissions.
// The original dispatch is restored before leaving the audited traversal;
// timed frames never install wrappers. This private glue header, like the
// shader catalog, requires a matching Obol source/build pair.
static thread_local Audit *activeAudit = nullptr;

static void APIENTRY audited_elements(GLenum mode, GLsizei count, GLenum type,
                                     const GLvoid *indices)
{
    if (activeAudit) activeAudit->check(mode, count);
    glDrawElements(mode, count, type, indices);
    if (activeAudit) activeAudit->failed |= glGetError() != GL_NO_ERROR;
}

static void APIENTRY audited_arrays(GLenum mode, GLint first, GLsizei count)
{
    if (activeAudit) activeAudit->check(mode, count);
    glDrawArrays(mode, first, count);
    if (activeAudit) activeAudit->failed |= glGetError() != GL_NO_ERROR;
}

static void APIENTRY audited_link(OBOL_GLhandle program)
{
    glLinkProgram(static_cast<GLuint>(program));
    if (activeAudit) activeAudit->linked(static_cast<GLuint>(program));
}

struct DrawAuditScope {
    SoGLContext *glue = nullptr;
    OBOL_PFNGLDRAWELEMENTSPROC elements = nullptr;
    OBOL_PFNGLDRAWARRAYSPROC arrays = nullptr;
    OBOL_PFNGLLINKPROGRAMARBPROC link = nullptr;

    void restore()
    {
        if (!glue) return;
        glue->glDrawElements = elements;
        glue->glDrawArrays = arrays;
        glue->glLinkProgramARB = link;
        glue = nullptr;
    }
    ~DrawAuditScope() { restore(); }
};

static void begin_audit(void *data, SoAction *action)
{
    if (!activeAudit || !action->isOfType(SoGLRenderAction::getClassTypeId())) return;
    auto &scope = *static_cast<DrawAuditScope *>(data);
    const auto *render = static_cast<SoGLRenderAction *>(action);
    scope.glue = const_cast<SoGLContext *>(SoGLContext_instance(render->getCacheContext()));
    scope.elements = scope.glue->glDrawElements;
    scope.arrays = scope.glue->glDrawArrays;
    scope.link = scope.glue->glLinkProgramARB;
    scope.glue->glDrawElements = audited_elements;
    scope.glue->glDrawArrays = audited_arrays;
    scope.glue->glLinkProgramARB = audited_link;
}

static void end_audit(void *data, SoAction *action)
{
    if (action->isOfType(SoGLRenderAction::getClassTypeId()))
        static_cast<DrawAuditScope *>(data)->restore();
}

static Obol::TriMesh turned_part(int segments, int variant, bool normals)
{
    // A closed, bevelled bushing profile in radius/Z. Duplicate vertices at
    // profile corners preserve hard edges; angular neighbors share indices.
    const float profile[][2] = {
        {.30f, -.26f}, {.82f, -.26f}, {.88f, -.18f}, {.88f, .18f},
        {.82f, .26f}, {.30f, .26f}, {.25f, .20f}, {.25f, -.20f}, {.30f, -.26f}
    };
    Obol::TriMesh mesh;
    mesh.bounds.makeEmpty();
    for (unsigned side = 0; side < 8; ++side) {
        const float dr = profile[side+1][0] - profile[side][0];
        const float dz = profile[side+1][1] - profile[side][1];
        const uint32_t first = static_cast<uint32_t>(mesh.positions.size());
        for (int a = 0; a <= segments; ++a) {
            const float angle = 6.2831853071795864769f * a / segments;
            // Identical seam coordinates avoid a crack from sin(2*pi).
            const float c = a == segments ? 1.0f : std::cos(angle);
            const float s = a == segments ? 0.0f : std::sin(angle);
            for (unsigned edge = 0; edge < 2; ++edge) {
                const float r = profile[side+edge][0] * (1.0f - .08f*variant);
                const float z = profile[side+edge][1] * (1.0f + .5f*variant);
                const SbVec3f p(r*c, r*s, z);
                mesh.positions.push_back(p);
                mesh.bounds.extendBy(p);
                if (normals) {
                    SbVec3f n(dz*c/(1.0f-.08f*variant),
                              dz*s/(1.0f-.08f*variant), -dr/(1.0f+.5f*variant));
                    n.normalize();
                    mesh.normals.push_back(n);
                }
            }
        }
        for (int a = 0; a < segments; ++a) {
            const uint32_t v = first + 2*a;
            const uint32_t indices[] = {v, v+2, v+3, v, v+3, v+1};
            mesh.indices.insert(mesh.indices.end(), indices, indices+6);
        }
    }
    return mesh;
}

static void image(const std::string &name, const std::vector<unsigned char> &pixels,
                  int size)
{
    FILE *file = std::fopen(name.c_str(), "wb");
    if (!file) throw std::runtime_error("cannot open image: " + name);
    bool ok = std::fprintf(file, "P6\n%d %d\n255\n", size, size) > 0;
    for (int y = size-1; y >= 0 && ok; --y)
        ok = std::fwrite(pixels.data()+static_cast<size_t>(y)*size*3,
                         static_cast<size_t>(size)*3, 1, file) == 1;
    if (std::fclose(file) || !ok) throw std::runtime_error("cannot write image: " + name);
}

static int run(const Options &o, SoDB::ContextManager &manager)
{
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    auto *root = new SoSeparator;
    root->ref();
    const auto unref = [](SoSeparator *p) { p->unref(); };
    std::unique_ptr<SoSeparator, decltype(unref)> owner(root, unref);
    root->renderCaching = SoSeparator::OFF;
    auto *camera = new SoPerspectiveCamera;
    root->addChild(camera);
    auto *ambient = new SoEnvironment;
    ambient->ambientIntensity = .3f;
    root->addChild(ambient);
    auto *light = new SoDirectionalLight;
    light->direction.setValue(-.2f, -.3f, -1);
    root->addChild(light);
    auto *view = new SoCADViewState;
    view->drawMode = SoCADViewState::SHADED;
    view->pointProxyPixelThreshold = 0;
    root->addChild(view);
    DrawAuditScope auditScope;
    auto *beforeAssembly = new SoCallback;
    beforeAssembly->setCallback(begin_audit, &auditScope);
    root->addChild(beforeAssembly);
    auto *assembly = new SoCADAssembly;
    root->addChild(assembly);
    auto *afterAssembly = new SoCallback;
    afterAssembly->setCallback(end_audit, &auditScope);
    root->addChild(afterAssembly);
    std::array<Obol::PartId, 3> parts;
    std::vector<Obol::PartUpdate> geometries;
    Obol::TriMesh imported;
    double importMs = 0;
    if (!o.scene.empty()) {
        const auto start = Clock::now();
        imported = read_scene_mesh(o.scene, o.normals == "authored");
        importMs = Milliseconds(Clock::now()-start).count();
    }
    const size_t importedVertices = imported.positions.size();
    const uint64_t partTriangles = o.scene.empty() ? 16ULL*o.segments : imported.triangleCount();
    const int partCount = o.scene.empty() ? 3 : 1;
    for (int i = 0; i < partCount; ++i) {
        parts[i] = Obol::CadIdBuilder::partId(
            std::string(o.scene.empty() ? "bushing-" : "imported-") + std::to_string(i));
        Obol::PartGeometryBuilder geometry;
        geometry.shaded = o.scene.empty() ? turned_part(o.segments, i, o.normals == "authored") :
                                           std::move(imported);
        geometry.shadedCullBackfaces = o.scene.empty();
        auto admitted = Obol::cadAdmitPartGeometry(std::move(geometry));
        if (!admitted) throw std::runtime_error("part admission failed");
        geometries.push_back({parts[i], admitted.geometry});
    }
    std::vector<Obol::InstanceUpdate> occurrences;
    std::array<std::vector<Obol::InstanceStyleUpdate>, 2> styles;
    for (int y = 0; y < o.instances; ++y) {
        for (int x = 0; x < o.instances; ++x) {
            const int n = y*o.instances+x;
            const auto id = Obol::CadIdBuilder::childInstance(
                Obol::CadIdBuilder::rootInstance(), "bushing", n, 0);
            Obol::InstanceRecord record;
            record.part = parts[n%partCount];
            const SbRotation tilt(SbVec3f(1, 0, 0), .35f+.12f*(n%3));
            const SbRotation turn(SbVec3f(0, 0, 1), .31f*(n%5));
            record.localToRoot.setTransform(SbVec3f(2.0f*x, 2.0f*y, .12f*(n%3)),
                                           tilt*turn, SbVec3f(1, .8f+.05f*(n%3), 1));
            record.style.hasColorOverride = true;
            record.style.color = SbColor4f(.65f+.1f*(n%3), .35f, .12f, 1);
            occurrences.push_back({id, record});
            styles[0].push_back({id, record.style});
            record.style.color = SbColor4f(.12f, .45f, .65f+.1f*(n%3), 1);
            styles[1].push_back({id, record.style});
        }
    }
    if (!assembly->replaceScene(geometries, occurrences))
        throw std::runtime_error("assembly publication failed");
    const SbViewportRegion viewport(o.size, o.size);
    camera->viewAll(root, viewport);
    // Three views and two palettes have a six-frame combined period. Both
    // inputs can change every timed frame while visiting every combination.
    const int viewCount = o.views == "orbit" ? 3 : 1;
    std::array<SbVec3f, 3> positions;
    std::array<SbRotation, 3> orientations;
    positions[0] = camera->position.getValue();
    orientations[0] = camera->orientation.getValue();
    SbVec3f forward;
    orientations[0].multVec(SbVec3f(0, 0, -1), forward);
    const SbVec3f center = positions[0] + forward*camera->focalDistance.getValue();
    for (int v = 1; v < viewCount; ++v) {
        const SbRotation yaw(SbVec3f(0, 1, 0), v == 1 ? .23f : -.19f);
        const SbRotation pitch(SbVec3f(1, 0, 0), v == 1 ? .12f : -.10f);
        SbVec3f offset;
        (yaw*pitch).multVec(positions[0]-center, offset);
        positions[v] = center+offset;
        camera->position = positions[v];
        camera->pointAt(center);
        orientations[v] = camera->orientation.getValue();
    }
    const auto set_view = [&](int v) {
        camera->position = positions[v];
        camera->orientation = orientations[v];
    };
    set_view(0);
    SoOffscreenRenderer renderer(&manager, viewport);
    renderer.setComponents(SoOffscreenRenderer::RGB);
    renderer.setBackgroundColor(SbColor(.01f, .02f, .03f));
    const size_t bytes = static_cast<size_t>(o.size)*o.size*3;
    const uint64_t triangles = partTriangles*o.instances*o.instances;
    Audit audit;
    audit.shader = o.route == "glsl";
    audit.fragment = o.normals == "authored" ?
        Obol::internal::kShadedDirectionalNormFS1 : Obol::internal::kShadedDirectionalFaceFS1;
    const auto set_state = [&](int state) {
        if (!assembly->updateInstanceStyles(styles[state]))
            throw std::runtime_error("material update failed");
    };
    const auto draw = [&]() {
        if (!renderer.render(root)) throw std::runtime_error("Obol render failed");
        const auto *pixels = renderer.getBuffer();
        if (!pixels) throw std::runtime_error("missing image");
        return pixels;
    };
    const auto audited_draw = [&]() {
        const uint64_t before = audit.triangles;
        activeAudit = &audit;
        const unsigned char *pixels;
        try { pixels = draw(); }
        catch (...) { auditScope.restore(); activeAudit = nullptr; throw; }
        activeAudit = nullptr;
        if (audit.initializing) return pixels;
        const auto work = assembly->lastRenderedWork();
        if (audit.failed || audit.triangles-before != triangles ||
            assembly->lastRenderTier() != 1 || !work.exact ||
            work.triangleCount != triangles || work.occurrenceCount != occurrences.size())
            throw std::runtime_error("CAD draw audit failed: triangles=" +
                std::to_string(audit.triangles-before) + " expected=" +
                std::to_string(triangles) + " tier=" +
                std::to_string(assembly->lastRenderTier()) + " work=" +
                std::to_string(work.triangleCount) + "/" +
                std::to_string(work.occurrenceCount) + " exact=" +
                std::to_string(work.exact) + " " + audit.error);
        return pixels;
    };
    const auto start = Clock::now();
    // Obol's first render includes its own one-triangle GLSL capability
    // probe. Audit the subsequent assembly submissions, after that probe.
    const auto *first = audited_draw();
    audit.initializing = false;
    const double firstMs = Milliseconds(Clock::now()-start).count();
    std::vector<std::vector<unsigned char>> reference(2*viewCount);
    reference[0].assign(first, first+bytes);
    if (std::memcmp(audited_draw(), reference[0].data(), bytes))
        throw std::runtime_error("audited frame differs from initial image");
    size_t covered = bytes/3, changed = bytes/3, viewChanged = bytes/3;
    for (int v = 0; v < viewCount; ++v) {
        set_view(v);
        for (int state = 0; state < 2; ++state) {
            set_state(state);
            const auto *pixels = audited_draw();
            reference[2*v+state].assign(pixels, pixels+bytes);
        }
        size_t foreground = 0, material = 0;
        for (size_t i = 0; i < bytes; i += 3) {
            foreground += reference[2*v][i] > 20 || reference[2*v][i+1] > 20 ||
                          reference[2*v][i+2] > 20;
            material += std::abs(int(reference[2*v][i])-int(reference[2*v+1][i])) > 10;
        }
        // Imported geometry can have a much smaller projected fill ratio
        // than the closed bushings. Still reject blank/negligible images.
        const size_t minimumCoverage = static_cast<size_t>(o.size)*o.size /
                                       (o.scene.empty() ? 10 : 100);
        if (foreground < minimumCoverage || material < foreground/2)
            throw std::runtime_error("blank assembly or ineffective material change: view=" +
                std::to_string(v) + " foreground=" + std::to_string(foreground) +
                " changed=" + std::to_string(material));
        covered = std::min(covered, foreground);
        changed = std::min(changed, material);
    }
    if (viewCount == 1) viewChanged = 0;
    else for (int v = 0; v < viewCount; ++v) {
        const int previous = (v+viewCount-1)%viewCount;
        size_t motion = 0;
        for (size_t i = 0; i < bytes; i += 3) {
            bool different = false;
            for (int c = 0; c < 3; ++c)
                different |= std::abs(int(reference[2*v][i+c])-int(reference[2*previous][i+c])) > 10;
            motion += different;
        }
        if (motion < covered/10) throw std::runtime_error("ineffective camera change");
        viewChanged = std::min(viewChanged, motion);
    }
    set_state(0);
    set_view(0);
    if (std::memcmp(audited_draw(), reference[0].data(), bytes))
        throw std::runtime_error("restored material/view did not restore image");
    for (int i = 0; i < o.warmup; ++i) {
        if (o.updates == "material") set_state(i%2);
        if (viewCount > 1) set_view(i%viewCount);
        draw();
    }
    // Start every timed material frame with an actual transition, including
    // the first one. Updates belong inside the measured application work.
    set_state(0);
    set_view(0);
    draw();
    std::vector<double> times;
    for (int i = 0; i < o.frames; ++i) {
        const int state = o.updates == "material" ? (i+1)%2 : 0;
        const int v = (i+1)%viewCount;
        const auto begin = Clock::now();
        if (o.updates == "material") set_state(state);
        if (viewCount > 1) set_view(v);
        const auto *pixels = draw();
        times.push_back(Milliseconds(Clock::now()-begin).count());
        // Compare every frame, outside timing, to catch stale uniforms after
        // edits instead of checking only the final state of an even sequence.
        if (std::memcmp(pixels, reference[2*v+state].data(), bytes))
            throw std::runtime_error("image changed during timed material/view sequence");
    }
    for (int v = 0; v < viewCount; ++v) {
        set_view(v);
        for (int state = 0; state < 2; ++state) {
            set_state(state);
            const int index = 2*v+state;
            if (std::memcmp(audited_draw(), reference[index].data(), bytes))
                throw std::runtime_error("final audited image mismatch");
            if (!o.output.empty())
                image(o.output+"-"+std::to_string(index)+".ppm", reference[index], o.size);
        }
    }
    std::sort(times.begin(), times.end());
    const size_t mid = times.size()/2;
    const double median = times.size()%2 ? times[mid] : (times[mid-1]+times[mid])*.5;
    std::printf("renderer=%s\nversion=%s\n", audit.renderer.c_str(), audit.version.c_str());
    std::printf("route=%s normals=%s updates=%s segments=%d instances=%d "
        "occurrences=%zu triangles=%llu size=%d frames=%d first_ms=%.3f "
        "median_ms=%.3f min_ms=%.3f max_ms=%.3f covered=%zu material_changed=%zu "
        "tier=%d audited_draws=%llu offset_draws=%llu image0_hash=%016llx image1_hash=%016llx",
        o.route.c_str(), o.normals.c_str(), o.updates.c_str(), o.segments, o.instances,
        occurrences.size(), static_cast<unsigned long long>(triangles), o.size, o.frames,
        firstMs, median, times.front(), times.back(), covered, changed, assembly->lastRenderTier(),
        static_cast<unsigned long long>(audit.draws), static_cast<unsigned long long>(audit.offsetDraws),
        static_cast<unsigned long long>(hash_bytes(reference[0].data(), bytes)),
        static_cast<unsigned long long>(hash_bytes(reference[1].data(), bytes)));
    std::printf(" views=%s view_changed=%zu reference_states=%zu", o.views.c_str(), viewChanged,
                reference.size());
    for (size_t i = 2; i < reference.size(); ++i)
        std::printf(" image%zu_hash=%016llx", i,
            static_cast<unsigned long long>(hash_bytes(reference[i].data(), bytes)));
    std::printf(" geometry=%s imported_vertices=%zu import_ms=%.3f",
                o.scene.empty() ? "procedural" : "imported", importedVertices, importMs);
    std::putchar('\n');
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--help") == 0) {
        std::puts("Usage: obol_cad_bench [--route glsl|classic] [--normals authored|face]\n"
                  "       [--updates static|material] [--segments 8..512] [--instances 1..32]\n"
                  "       [--views static|orbit]\n"
                  "       [--scene FILE] (Obol-readable triangle geometry; replaces bushings)\n"
                  "       [--size 64..4096] [--frames 1..4096] [--warmup 1..4096]\n"
                  "       [--output PREFIX] (writes PREFIX-N.ppm: 2 static or 6 orbit states)\n"
                  "Defaults: glsl, authored normals, static, 64 segments, 8 instances per axis,\n"
                  "          512 pixels, 12 frames, 3 warmups. Three shared bevelled bushing parts.");
        return 0;
    }
    try {
        const Options o = options(argc, argv);
        environment("OBOL_CAD_SOFTWARE_GLSL", o.route == "glsl" ? "1" : "0");
        environment("OBOL_CAD_FLAT_SHADED", "0");
        environment("OBOL_CAD_INDIRECT", "0");
        std::unique_ptr<SoDB::ContextManager> manager(SoDB::createOSMesaContextManager());
        if (!manager) throw std::runtime_error("Obol lacks OSMesa support");
        SoDB::init(manager.get());
        SoCADAssembly::initClass();
        int result;
        try { result = run(o, *manager); }
        catch (...) { SoDB::finish(); throw; }
        SoDB::finish();
        return result;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "obol_cad_bench: %s\n", e.what());
        return 1;
    }
}
