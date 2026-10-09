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
   NOT EXISTS "${OBOL_BUILD_DIR}/include/Inventor/system/gl-headers.h" OR
   NOT OBOL_LIBRARY OR NOT EXISTS "${OSMESA_LIBRARY}")
    message(FATAL_ERROR "Set OBOL_SOURCE_DIR, OBOL_BUILD_DIR and OSMESA_LIBRARY")
endif()

add_executable(obol_shader_bench main.cpp)
target_compile_features(obol_shader_bench PRIVATE cxx_std_17)
target_compile_definitions(obol_shader_bench PRIVATE USE_MGL_NAMESPACE)
set_target_properties(obol_shader_bench PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(obol_shader_bench PRIVATE
    "${OBOL_BUILD_DIR}/include" "${OBOL_SOURCE_DIR}/include"
    "${OBOL_SOURCE_DIR}/src" "${OSMESA_INCLUDE_DIR}")
target_link_libraries(obol_shader_bench PRIVATE "${OBOL_LIBRARY}" "${OSMESA_LIBRARY}")
