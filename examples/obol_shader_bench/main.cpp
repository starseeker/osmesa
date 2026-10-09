/* SPDX-License-Identifier: MIT
 * Optional Obol scene-graph benchmark. The shaded fragment sources come from
 * the linked Obol library; the vertex adapter supplies its inputs from
 * Inventor geometry and transforms. Unlit controls compare the same work in
 * both pipelines. This does not select a SoCADAssembly render tier.
 */
#include <Inventor/SoDB.h>
#include <Inventor/SoOffscreenRenderer.h>
#include <Inventor/actions/SoGLRenderAction.h>
#include <Inventor/nodes/SoCallback.h>
#include <Inventor/nodes/SoDirectionalLight.h>
#include <Inventor/nodes/SoEnvironment.h>
#include <Inventor/nodes/SoFragmentShader.h>
#include <Inventor/nodes/SoIndexedFaceSet.h>
#include <Inventor/nodes/SoLightModel.h>
#include <Inventor/nodes/SoMaterial.h>
#include <Inventor/nodes/SoPerspectiveCamera.h>
#include <Inventor/nodes/SoSeparator.h>
#include <Inventor/nodes/SoShaderParameter.h>
#include <Inventor/nodes/SoShaderProgram.h>
#include <Inventor/nodes/SoShapeHints.h>
#include <Inventor/nodes/SoTranslation.h>
#include <Inventor/nodes/SoVertexProperty.h>
#include <Inventor/nodes/SoVertexShader.h>
#include <Inventor/system/gl.h>
#include "cad/CadShaderSources.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct Options {
    std::string mode = "normal", output;
    int grid = 64, instances = 1, frames = 12, warmup = 3, size = 512;
};

// Match the classic unlit transform and primary-color interpolation. These
// controls isolate shader-pipeline cost from the shaded modes' extra lighting.
static const char *unlitVertex =
    "#version 110\n"
    "void main() { gl_Position=ftransform(); gl_FrontColor=gl_Color; }\n";
static const char *unlitFragment =
    "#version 110\n"
    "void main() { gl_FragColor=gl_Color; }\n";

static uint64_t hash_bytes(const void *data, size_t size)
{
    const auto *p = static_cast<const unsigned char *>(data);
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < size; ++i) {
        hash ^= p[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

static Options options(int argc, char **argv)
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (++i == argc) throw std::runtime_error("missing option value");
        if (key == "--mode") o.mode = argv[i];
        else if (key == "--output") o.output = argv[i];
        else {
            char *end;
            long value = std::strtol(argv[i], &end, 10);
            if (!argv[i][0] || *end || value < 1 || value > 4096)
                throw std::runtime_error("numeric options must be in [1,4096]");
            if (key == "--grid") o.grid = static_cast<int>(value);
            else if (key == "--instances") o.instances = static_cast<int>(value);
            else if (key == "--frames") o.frames = static_cast<int>(value);
            else if (key == "--warmup") o.warmup = static_cast<int>(value);
            else if (key == "--size") o.size = static_cast<int>(value);
            else throw std::runtime_error("unknown option: " + key);
        }
    }
    if (o.mode != "normal" && o.mode != "face" && o.mode != "generic" &&
        o.mode != "generic-face" && o.mode != "generic-spot" && o.mode != "classic" &&
        o.mode != "unlit" && o.mode != "classic-unlit")
        throw std::runtime_error("mode must be normal, face, generic, generic-face, generic-spot, classic, unlit or classic-unlit");
    if (o.grid > 512 || o.instances > 32 || o.size < 32)
        throw std::runtime_error("grid <=512, instances <=32, size >=32 required");
    return o;
}

struct Audit {
    bool shader, check = true, failed = false;
    unsigned checks = 0;
    std::string renderer, version;
};

static void audit_program(void *data, SoAction *action)
{
    auto &a = *static_cast<Audit *>(data);
    if (!a.check || !action->isOfType(SoGLRenderAction::getClassTypeId())) return;
    GLint program = 0, linked = GL_FALSE;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    if (program) glGetProgramiv(static_cast<GLuint>(program), GL_LINK_STATUS, &linked);
    if (a.shader ? (!program || !linked) : program != 0) a.failed = true;
    if (glGetError() != GL_NO_ERROR) a.failed = true;
    if (a.renderer.empty()) {
        const auto *r = glGetString(GL_RENDERER), *v = glGetString(GL_VERSION);
        a.renderer = r ? reinterpret_cast<const char *>(r) : "unknown";
        a.version = v ? reinterpret_cast<const char *>(v) : "unknown";
    }
    ++a.checks;
}

static SoShaderParameter3f *parameter3(SoShaderObject *shader, const char *name,
                                     float x, float y, float z)
{
    auto *p = new SoShaderParameter3f;
    p->name = name;
    p->value.setValue(x, y, z);
    shader->parameter.addNode(p);
    return p;
}

static void parameter1(SoShaderObject *shader, const char *name, int value)
{
    auto *p = new SoShaderParameter1i;
    p->name = name;
    p->value = value;
    shader->parameter.addNode(p);
}

static SoShaderParameterArray3f *array3(SoShaderObject *shader, const char *name,
                                      const std::array<SbVec3f, 8> &values)
{
    auto *p = new SoShaderParameterArray3f;
    p->name = name;
    p->value.setValues(0, 8, values.data());
    shader->parameter.addNode(p);
    return p;
}

static SoIndexedFaceSet *surface(int grid)
{
    auto *v = new SoVertexProperty;
    std::vector<SbVec3f> points, normals;
    std::vector<int32_t> indices;
    for (int y = 0; y <= grid; ++y) {
        for (int x = 0; x <= grid; ++x) {
            const float u = static_cast<float>(x) / grid;
            const float w = static_cast<float>(y) / grid;
            const float pi = 3.14159265358979323846f;
            const float z = .12f * std::sin(3*pi*u) * std::cos(2*pi*w);
            SbVec3f n(-.18f*pi*std::cos(3*pi*u)*std::cos(2*pi*w),
                       .12f*pi*std::sin(3*pi*u)*std::sin(2*pi*w), 1);
            n.normalize();
            points.emplace_back(2*u-1, 2*w-1, z);
            normals.push_back(n);
        }
    }
    for (int y = 0; y < grid; ++y) {
        for (int x = 0; x < grid; ++x) {
            const int32_t a = y*(grid+1)+x, b = a+1, c = a+grid+1, d = c+1;
            const int32_t triangle[] = {a,b,d,-1,a,d,c,-1};
            indices.insert(indices.end(), std::begin(triangle), std::end(triangle));
        }
    }
    v->vertex.setValues(0, static_cast<int>(points.size()), points.data());
    v->normal.setValues(0, static_cast<int>(normals.size()), normals.data());
    v->normalBinding = SoVertexProperty::PER_VERTEX_INDEXED;
    auto *mesh = new SoIndexedFaceSet;
    mesh->vertexProperty = v;
    mesh->coordIndex.setValues(0, static_cast<int>(indices.size()), indices.data());
    return mesh;
}

static int run(const Options &o, SoDB::ContextManager *manager)
{
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    auto *root = new SoSeparator;
    root->ref();
    const auto unref = [](SoSeparator *p) { p->unref(); };
    std::unique_ptr<SoSeparator, decltype(unref)> owner(root, unref);
    // Retain geometry/VBO reuse, but execute scene traversal and the audit
    // on every frame instead of replaying a whole-scene display list.
    root->renderCaching = SoSeparator::OFF;
    auto *camera = new SoPerspectiveCamera;
    root->addChild(camera);
    auto *environment = new SoEnvironment;
    environment->ambientIntensity = .3f;
    root->addChild(environment);
    auto *light = new SoDirectionalLight;
    light->direction.setValue(-.2f, -.3f, -1);
    root->addChild(light);
    auto *material = new SoMaterial;
    material->diffuseColor.setValue(.48f, .15f, .06f);
    material->ambientColor.setValue(.16f, .05f, .02f);
    material->specularColor.setValue(.16f, .05f, .02f);
    material->shininess = 0;
    root->addChild(material);
    const bool unlit = o.mode == "unlit" || o.mode == "classic-unlit";
    if (unlit) {
        auto *model = new SoLightModel;
        model->model = SoLightModel::BASE_COLOR;
        root->addChild(model);
    }
    auto *hints = new SoShapeHints;
    hints->vertexOrdering = SoShapeHints::COUNTERCLOCKWISE;
    hints->shapeType = SoShapeHints::SOLID;
    root->addChild(hints);

    Audit audit{};
    audit.shader = o.mode != "classic" && o.mode != "classic-unlit";
    const bool generic = o.mode == "generic" || o.mode == "generic-face" ||
                         o.mode == "generic-spot";
    SoShaderParameter3f *lightColor = nullptr;
    SoShaderParameterArray3f *lightColors = nullptr;
    const char *fragment = unlit ? unlitFragment :
                          o.mode == "face" ? Obol::internal::kShadedDirectionalFaceFS1 :
                          generic ? Obol::internal::kShadedFS1 :
                                              Obol::internal::kShadedDirectionalNormFS1;
    if (o.mode == "unlit") {
        auto *program = new SoShaderProgram;
        auto *vs = new SoVertexShader;
        vs->sourceType = SoShaderObject::GLSL_PROGRAM;
        vs->sourceProgram = unlitVertex;
        auto *fs = new SoFragmentShader;
        fs->sourceType = SoShaderObject::GLSL_PROGRAM;
        fs->sourceProgram = fragment;
        program->shaderObject.addNode(vs);
        program->shaderObject.addNode(fs);
        root->addChild(program);
    } else if (audit.shader) {
        auto *program = new SoShaderProgram;
        auto *vs = new SoVertexShader;
        vs->sourceType = SoShaderObject::GLSL_PROGRAM;
        vs->sourceProgram =
            "#version 110\nuniform vec4 u_color;\n"
            "varying vec3 v_norm, v_worldPos, v_sourceWorldPos; varying vec4 v_color;\n"
            "void main() { gl_Position=ftransform();"
            "v_worldPos=(gl_ModelViewMatrix*gl_Vertex).xyz;"
            "v_sourceWorldPos=v_worldPos; v_norm=gl_NormalMatrix*gl_Normal;"
            "v_color=u_color; }\n";
        auto *color = new SoShaderParameter4f;
        color->name = "u_color";
        color->value.setValue(.8f, .25f, .1f, 1);
        vs->parameter.addNode(color);
        auto *fs = new SoFragmentShader;
        fs->sourceType = SoShaderObject::GLSL_PROGRAM;
        fs->sourceProgram = fragment;
        SbVec3f direction(.2f, .3f, 1); direction.normalize();
        if (generic) {
            // Exercise Obol's dynamically indexed light loop with one
            // directional light and one attenuated positional light.
            parameter1(fs, "u_numLights", 2);
            parameter1(fs, "u_hasNorm", o.mode != "generic-face");
            parameter1(fs, "u_sourceFacingNormal", 0);
            auto *types = new SoShaderParameterArray1i;
            types->name = "u_ltype";
            const int32_t values[8] = {0, o.mode == "generic-spot" ? 2 : 1, 0, 0, 0, 0, 0, 0};
            types->value.setValues(0, 8, values);
            fs->parameter.addNode(types);
            std::array<SbVec3f, 8> vectors;
            vectors.fill(SbVec3f(0, 0, 0));
            vectors[0] = direction;
            vectors[1].setValue(1, 2, 0);
            array3(fs, "u_lvec", vectors);
            vectors[0].setValue(.7f, .7f, .7f);
            vectors[1].setValue(.3f, .3f, .3f);
            lightColors = array3(fs, "u_lcolor", vectors);
            vectors.fill(SbVec3f(1, .02f, .001f));
            array3(fs, "u_latten", vectors);
            vectors.fill(SbVec3f(0, 0, -1));
            array3(fs, "u_laxis", vectors);
            for (const char *name : {"u_lcos", "u_lexponent"}) {
                auto *p = new SoShaderParameterArray1f;
                p->name = name;
                std::array<float, 8> values;
                // Exercise the actual spotlight power law instead of
                // rejecting every sample at the cone boundary.
                values.fill(o.mode != "generic-spot" ? 1.0f :
                            std::strcmp(name, "u_lcos") == 0 ? .5f : 4.0f);
                p->value.setValues(0, 8, values.data());
                fs->parameter.addNode(p);
            }
        } else {
            parameter3(fs, "u_lightVec", direction[0], direction[1], direction[2]);
            lightColor = parameter3(fs, "u_lightColor", 1, 1, 1);
        }
        parameter3(fs, "u_ambient", .3f, .3f, .3f);
        parameter3(fs, "u_eyeWorld", 0, 0, 0);
        parameter3(fs, "u_viewTowardEye", 0, 0, 1);
        parameter1(fs, "u_perspective", 1);
        if (o.mode == "normal") parameter1(fs, "u_sourceFacingNormal", 0);
        program->shaderObject.addNode(vs);
        program->shaderObject.addNode(fs);
        root->addChild(program);
    }
    auto *mesh = surface(o.grid);
    for (int y = 0; y < o.instances; ++y) {
        for (int x = 0; x < o.instances; ++x) {
            auto *part = new SoSeparator;
            part->renderCaching = SoSeparator::OFF;
            auto *translation = new SoTranslation;
            translation->translation.setValue(2.2f*x, 2.2f*y, 0);
            part->addChild(translation);
            auto *callback = new SoCallback;
            callback->setCallback(audit_program, &audit);
            part->addChild(callback);
            part->addChild(mesh);
            root->addChild(part);
        }
    }
    const SbViewportRegion viewport(o.size, o.size);
    camera->viewAll(root, viewport);
    SoOffscreenRenderer renderer(manager, viewport);
    renderer.setComponents(SoOffscreenRenderer::RGB);
    renderer.setBackgroundColor(SbColor(.01f, .02f, .03f));
    const size_t bytes = static_cast<size_t>(o.size)*o.size*3;
    auto draw = [&]() {
        if (!renderer.render(root)) throw std::runtime_error("Obol render failed");
        const auto *p = renderer.getBuffer();
        if (!p || audit.failed) throw std::runtime_error("missing buffer or active shader/link verification failed");
        return p;
    };
    const auto firstStart = Clock::now();
    const auto *first = draw();
    const double firstMs = Milliseconds(Clock::now()-firstStart).count();
    std::vector<unsigned char> reference(first, first+bytes);
    size_t covered = 0;
    for (size_t i = 0; i < bytes; i += 3)
        covered += reference[i] > 20 || reference[i+1] > 20 || reference[i+2] > 20;
    if (!audit.checks || covered < static_cast<size_t>(o.size)*o.size/10)
        throw std::runtime_error("scene is blank or geometry audit did not execute: " +
                                 std::to_string(covered) + " covered pixels, " +
                                 std::to_string(audit.checks) + " program checks");
    size_t changed = 0, materialChanged = 0;
    if (unlit) {
        // Both controls consume the same material through gl_Color. Probe
        // that input instead of adding a shader-only multiply to the work.
        const SbColor original = material->diffuseColor[0];
        material->diffuseColor.setValue(original * .25f);
        const auto *probe = draw();
        for (size_t i = 0; i < bytes; i += 3)
            materialChanged += std::abs(int(probe[i])-int(reference[i])) > 10;
        if (materialChanged < covered/2)
            throw std::runtime_error("unlit material did not affect rendered pixels");
        material->diffuseColor.setValue(original);
        if (std::memcmp(draw(), reference.data(), bytes))
            throw std::runtime_error("restored material did not restore the image");
    } else if (audit.shader) {
        const auto scale_light = [&](float scale) {
            if (lightColor) lightColor->value.setValue(scale, scale, scale);
            if (lightColors) {
                lightColors->value.set1Value(0, SbVec3f(.7f*scale, .7f*scale, .7f*scale));
                lightColors->value.set1Value(1, SbVec3f(.3f*scale, .3f*scale, .3f*scale));
            }
        };
        scale_light(.25f);
        const auto *probe = draw();
        for (size_t i = 0; i < bytes; i += 3)
            changed += std::abs(int(probe[i])-int(reference[i])) > 10;
        if (changed < covered/2) throw std::runtime_error("shader uniform did not affect rendered pixels");
        scale_light(1);
        if (std::memcmp(draw(), reference.data(), bytes))
            throw std::runtime_error("restored uniform did not restore the image");
    }
    audit.check = false;
    for (int i = 0; i < o.warmup; ++i) draw();
    std::vector<double> frameTimes;
    for (int i = 0; i < o.frames; ++i) {
        const auto begin = Clock::now();
        draw();
        frameTimes.push_back(Milliseconds(Clock::now()-begin).count());
    }
    audit.check = true;
    if (std::memcmp(draw(), reference.data(), bytes))
        throw std::runtime_error("image changed across timed frames");
    std::sort(frameTimes.begin(), frameTimes.end());
    const size_t mid = frameTimes.size()/2;
    const double median = frameTimes.size()%2 ? frameTimes[mid] :
                          (frameTimes[mid-1]+frameTimes[mid])*.5;
    if (!o.output.empty()) {
        FILE *file = std::fopen(o.output.c_str(), "wb");
        if (!file) throw std::runtime_error("cannot open output image");
        std::fprintf(file, "P6\n%d %d\n255\n", o.size, o.size);
        bool ok = true;
        // Obol returns lower-left-first pixels; PPM stores the top row first.
        const size_t rowBytes = static_cast<size_t>(o.size)*3;
        for (int y = o.size-1; y >= 0 && ok; --y)
            ok = std::fwrite(reference.data()+y*rowBytes, rowBytes, 1, file) == 1;
        if (std::fclose(file) || !ok) throw std::runtime_error("cannot write output image");
    }
    std::printf("renderer=%s\nversion=%s\n", audit.renderer.c_str(), audit.version.c_str());
    std::printf("mode=%s grid=%d instances=%d triangles=%llu size=%d frames=%d "
                "first_ms=%.3f median_ms=%.3f min_ms=%.3f max_ms=%.3f "
                "covered=%zu uniform_changed=%zu material_changed=%zu program_checks=%u "
                "source_hash=%016llx image_hash=%016llx\n",
                o.mode.c_str(), o.grid, o.instances,
                2ULL*o.grid*o.grid*o.instances*o.instances, o.size, o.frames,
                firstMs, median, frameTimes.front(), frameTimes.back(), covered,
                changed, materialChanged, audit.checks,
                static_cast<unsigned long long>(audit.shader ? hash_bytes(fragment, std::strlen(fragment)) : 0),
                static_cast<unsigned long long>(hash_bytes(reference.data(), bytes)));
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && std::strcmp(argv[1], "--help") == 0) {
        std::puts("Usage: obol_shader_bench [--mode MODE]\n"
                  "       [--grid 1..512] [--instances 1..32] [--size 32..4096]\n"
                  "       [--frames 1..4096] [--warmup 1..4096] [--output image.ppm]\n"
                  "Modes: normal, face, generic, generic-face, generic-spot, classic,\n"
                  "       unlit, classic-unlit.\n"
                  "Defaults: normal, grid 64, 1 instance per axis, 512 pixels,\n"
                  "          12 timed frames, 3 warmups, no image file.");
        return 0;
    }
    try {
        const Options o = options(argc, argv);
        std::unique_ptr<SoDB::ContextManager> manager(SoDB::createOSMesaContextManager());
        if (!manager) throw std::runtime_error("Obol lacks OSMesa context support");
        SoDB::init(manager.get());
        const int result = run(o, manager.get());
        SoDB::finish();
        return result;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "obol_shader_bench: %s\n", e.what());
        return 1;
    }
}
