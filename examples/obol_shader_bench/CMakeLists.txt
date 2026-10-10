cmake_minimum_required(VERSION 3.16)
project(obol_shader_bench LANGUAGES CXX)

# This optional consumer benchmark is built separately. Obol's C++ API
# adds no dependency or C++ requirement to the osmesa library build.
set(OBOL_SOURCE_DIR "" CACHE PATH "Obol source checkout")
set(OBOL_BUILD_DIR "" CACHE PATH "Matching Obol software-renderer build")
set(OSMESA_LIBRARY "" CACHE FILEPATH "osmesa library to link")
set(OSMESA_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../include" CACHE PATH
    "Directory containing OSMesa headers")
find_library(OBOL_LIBRARY NAMES Obol-swrast
    PATHS "${OBOL_BUILD_DIR}/lib" NO_DEFAULT_PATH)
if(NOT EXISTS "${OBOL_SOURCE_DIR}/src/cad/CadShaderSources.h" OR
   NOT EXISTS "${OBOL_SOURCE_DIR}/src/glue/glp.h" OR
   NOT EXISTS "${OBOL_BUILD_DIR}/src/config.h" OR
   NOT EXISTS "${OBOL_BUILD_DIR}/include/Inventor/system/gl-headers.h" OR
   NOT OBOL_LIBRARY OR NOT EXISTS "${OSMESA_LIBRARY}")
    message(FATAL_ERROR "Set OBOL_SOURCE_DIR, OBOL_BUILD_DIR and OSMESA_LIBRARY")
endif()

add_executable(obol_shader_bench main.cpp)
add_executable(obol_cad_bench cad.cpp)
add_library(obol_bench_scene STATIC cad_scene.cpp)
target_link_libraries(obol_cad_bench PRIVATE obol_bench_scene)
set(consumer_targets obol_shader_bench obol_cad_bench obol_bench_scene)
include(CTest)
if(BUILD_TESTING)
    add_executable(obol_cad_scene_test cad_scene_test.cpp)
    target_link_libraries(obol_cad_scene_test PRIVATE obol_bench_scene)
    list(APPEND consumer_targets obol_cad_scene_test)
endif()
foreach(benchmark IN LISTS consumer_targets)
    target_compile_features(${benchmark} PRIVATE cxx_std_17)
    target_compile_definitions(${benchmark} PRIVATE USE_MGL_NAMESPACE)
    set_target_properties(${benchmark} PROPERTIES CXX_EXTENSIONS OFF)
    target_include_directories(${benchmark} PRIVATE
        "${OBOL_BUILD_DIR}/include" "${OBOL_SOURCE_DIR}/include"
        "${OBOL_SOURCE_DIR}/src" "${OSMESA_INCLUDE_DIR}")
    target_link_libraries(${benchmark} PRIVATE "${OBOL_LIBRARY}" "${OSMESA_LIBRARY}")
endforeach()
# The CAD draw audit uses Obol's private dispatch table only outside timing.
target_compile_definitions(obol_cad_bench PRIVATE OBOL_INTERNAL)
target_include_directories(obol_cad_bench PRIVATE "${OBOL_BUILD_DIR}/src")

if(BUILD_TESTING)
    add_test(NAME cad_import_transforms COMMAND obol_cad_scene_test
        "${CMAKE_CURRENT_SOURCE_DIR}/import_transform.iv")
    # Use Obol's own asset in place, without vendoring it or making Mentor
    # examples a requirement for this consumer.
    set(import_scene "${OBOL_SOURCE_DIR}/examples/Mentor/data/parkbench.iv")
    foreach(route glsl classic)
        foreach(normals authored face)
            foreach(updates static material)
                foreach(views static orbit)
                    add_test(NAME cad_${route}_${normals}_${updates}_${views}
                        COMMAND obol_cad_bench --route ${route} --normals ${normals}
                            --updates ${updates} --views ${views} --segments 16 --instances 2
                            --size 128 --frames 7 --warmup 1)
                    if(EXISTS "${import_scene}")
                        add_test(NAME cad_import_${route}_${normals}_${updates}_${views}
                            COMMAND obol_cad_bench --route ${route} --normals ${normals}
                                --updates ${updates} --views ${views} --scene "${import_scene}"
                                --instances 2 --size 128 --frames 7 --warmup 1)
                    endif()
                endforeach()
            endforeach()
        endforeach()
    endforeach()
endif()
