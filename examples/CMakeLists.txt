include_directories(
  ${CMAKE_CURRENT_SOURCE_DIR}/../include
  ${CMAKE_CURRENT_SOURCE_DIR}/../src
  ${CMAKE_CURRENT_SOURCE_DIR}
  )

add_executable(osdemo osdemo.c)
target_link_libraries(osdemo osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET osdemo APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")

add_executable(gl2_ext_test gl2_ext_test.c)
target_link_libraries(gl2_ext_test osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET gl2_ext_test APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")

add_executable(texfloat texfloat.c)
target_link_libraries(texfloat osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET texfloat APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")

add_executable(osdemo_fxaa osdemo_fxaa.c)
target_link_libraries(osdemo_fxaa osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET osdemo_fxaa APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")

add_executable(triangle_bench triangle_bench.c)
target_link_libraries(triangle_bench osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET triangle_bench APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
if (O3_COMPILER_FLAG)
  target_compile_options(triangle_bench PRIVATE "-O3")
endif (O3_COMPILER_FLAG)

add_executable(shader_bench shader_bench.c)
target_link_libraries(shader_bench osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET shader_bench APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
if (O3_COMPILER_FLAG)
  target_compile_options(shader_bench PRIVATE "-O3")
endif (O3_COMPILER_FLAG)

add_executable(fragment_bench fragment_bench.c)
target_link_libraries(fragment_bench osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET fragment_bench APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
if (O3_COMPILER_FLAG)
  target_compile_options(fragment_bench PRIVATE "-O3")
endif (O3_COMPILER_FLAG)

# Regression for software-TNL VBO draws whose first vertex is well above
# zero.  CAD wire batches issue many small ranges from one large retained VBO.
add_executable(vbo_range_test vbo_range_test.c)
target_link_libraries(vbo_range_test osmesa ${M_LIBRARY} ${CMAKE_THREAD_LIBS_INIT})
set_property(TARGET vbo_range_test APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")

# OSMesa promotes its current context and dispatch pointers from process-global
# storage to thread-local storage after observing a second rendering thread.
# Keep a direct regression for core GL entry points after that transition.
add_executable(thread_context_test thread_context_test.c)
target_link_libraries(thread_context_test osmesa ${M_LIBRARY} Threads::Threads)
set_property(TARGET thread_context_test APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
add_test(NAME osmesa_thread_context COMMAND thread_context_test)

add_executable(shared_object_test shared_object_test.c)
target_link_libraries(shared_object_test osmesa ${M_LIBRARY} Threads::Threads)
target_compile_definitions(shared_object_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shared_object COMMAND shared_object_test)
set_tests_properties(osmesa_shared_object PROPERTIES TIMEOUT 30)

add_executable(context_cleanup_test context_cleanup_test.c)
target_link_libraries(context_cleanup_test osmesa ${M_LIBRARY})
target_compile_definitions(context_cleanup_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_context_cleanup COMMAND context_cleanup_test)

# Constant-material lighting must match per-vertex material processing even
# when a flat batch repeats its normals.  Also accepts grid/frame counts as
# arguments for local throughput measurements without a timing-based CI gate.
add_executable(lighting_reuse_test lighting_reuse_test.c)
target_link_libraries(lighting_reuse_test osmesa ${M_LIBRARY})
set_property(TARGET lighting_reuse_test APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
add_test(NAME osmesa_lighting_reuse COMMAND lighting_reuse_test)

add_executable(image_layout_test image_layout_test.c ../src/main/image_layout.c)
target_include_directories(image_layout_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/main
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/glapi)
add_test(NAME osmesa_image_layout COMMAND image_layout_test)

add_executable(pixel_store_test pixel_store_test.c)
target_link_libraries(pixel_store_test osmesa ${M_LIBRARY})
target_compile_definitions(pixel_store_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_pixel_store COMMAND pixel_store_test)
set_tests_properties(osmesa_pixel_store PROPERTIES TIMEOUT 15)

add_executable(span_clip_test span_clip_test.c ../src/swrast/s_span_clip.c)
target_include_directories(span_clip_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/main
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/glapi)
add_test(NAME osmesa_span_clip COMMAND span_clip_test)

add_executable(span_render_test span_render_test.c)
target_link_libraries(span_render_test osmesa ${M_LIBRARY})
target_compile_definitions(span_render_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_span_render COMMAND span_render_test)

add_executable(buffer_range_test buffer_range_test.c)
target_link_libraries(buffer_range_test osmesa ${M_LIBRARY})
target_compile_definitions(buffer_range_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_buffer_range COMMAND buffer_range_test)

# Exercise validation without handing large counts to the draw pipeline.
add_executable(draw_validation_test draw_validation_test.c
  ../src/main/api_validate.c)
target_include_directories(draw_validation_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/main
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/glapi)
add_test(NAME osmesa_draw_validation COMMAND draw_validation_test)

add_executable(builtin_uniform_test builtin_uniform_test.c)
target_link_libraries(builtin_uniform_test osmesa ${M_LIBRARY})
target_compile_definitions(builtin_uniform_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_builtin_uniform COMMAND builtin_uniform_test)
add_test(NAME osmesa_builtin_uniform_scalar COMMAND builtin_uniform_test)
set_tests_properties(osmesa_builtin_uniform_scalar PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")

add_executable(render_feature_test render_feature_test.c)
target_link_libraries(render_feature_test osmesa ${M_LIBRARY})
target_compile_definitions(render_feature_test PRIVATE GL_DLL_IMPORTS)
foreach(feature texture3 bump shadow attachments depth-stencil)
  add_test(NAME osmesa_feature_${feature} COMMAND render_feature_test ${feature})
  add_test(NAME osmesa_feature_scalar_${feature} COMMAND render_feature_test ${feature})
  set_tests_properties(osmesa_feature_scalar_${feature} PROPERTIES
    ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
endforeach()

add_executable(uniform_structure_test uniform_structure_test.c)
target_link_libraries(uniform_structure_test osmesa ${M_LIBRARY})
target_compile_definitions(uniform_structure_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_uniform_structure COMMAND uniform_structure_test)
add_test(NAME osmesa_uniform_structure_scalar COMMAND uniform_structure_test)
set_tests_properties(osmesa_uniform_structure_scalar PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
add_test(NAME osmesa_uniform_structure_fragment
  COMMAND uniform_structure_test --fragment)
add_test(NAME osmesa_uniform_structure_fragment_scalar
  COMMAND uniform_structure_test --fragment)
set_tests_properties(osmesa_uniform_structure_fragment_scalar PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")

add_executable(varying_layout_test varying_layout_test.c)
target_link_libraries(varying_layout_test osmesa ${M_LIBRARY})
target_compile_definitions(varying_layout_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_varying_layout COMMAND varying_layout_test)
add_test(NAME osmesa_varying_layout_scalar COMMAND varying_layout_test)
set_tests_properties(osmesa_varying_layout_scalar PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")

if (OSMESA_TEST_ALLOCATIONS)
  target_compile_definitions(context_cleanup_test PRIVATE OSMESA_TEST_ALLOCATIONS)
  target_compile_definitions(shared_object_test PRIVATE OSMESA_TEST_ALLOCATIONS)
  target_sources(osmesa PRIVATE slang_test_support.c)
  add_executable(slang_allocation_test slang_allocation_test.c)
  target_link_libraries(slang_allocation_test osmesa ${M_LIBRARY})
  target_compile_definitions(slang_allocation_test PRIVATE GL_DLL_IMPORTS)
  add_test(NAME osmesa_slang_allocation COMMAND slang_allocation_test)
  set_tests_properties(osmesa_slang_allocation PROPERTIES TIMEOUT 180)
  foreach(stage link frontend)
    add_executable(slang_${stage}_allocation_test slang_${stage}_allocation_test.c)
    target_link_libraries(slang_${stage}_allocation_test osmesa ${M_LIBRARY})
    target_compile_definitions(slang_${stage}_allocation_test PRIVATE GL_DLL_IMPORTS)
    add_test(NAME osmesa_slang_${stage}_allocation
      COMMAND slang_${stage}_allocation_test)
    set_tests_properties(osmesa_slang_${stage}_allocation PROPERTIES TIMEOUT 180)
  endforeach()
  set_tests_properties(osmesa_slang_frontend_allocation PROPERTIES TIMEOUT 600)
endif ()

add_executable(hash_walk_test hash_walk_test.c
  ../src/main/hash.c ../src/glapi/glthread.c)
target_include_directories(hash_walk_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/main
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/glapi)
target_link_libraries(hash_walk_test Threads::Threads ${M_LIBRARY})
add_test(NAME osmesa_hash_walk COMMAND hash_walk_test)
set_tests_properties(osmesa_hash_walk PROPERTIES TIMEOUT 15)

# Keep the upstream-history reproductions as ordinary passing regressions.
# The audit directory is optional for projects embedding a stripped tree.
if (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../audit/mesa-history-probe.c)
  add_executable(mesa_history_test ../audit/mesa-history-probe.c)
  target_link_libraries(mesa_history_test osmesa ${M_LIBRARY})
  target_compile_definitions(mesa_history_test PRIVATE GL_DLL_IMPORTS)
  foreach(case
      arb-attrib material-scalar aa-no-texture struct-single rgb-alpha
      normal-matrix texture-matrix macro continue atan half-float float-blend
      cube-tie blit-nearest blit-linear clip-restore material-face
      material-shininess buffer-replace depth-texture-restore
      srgb-enable-restore depth-bounds-restore degrees asin macro-simple srgb
      continue-nested continue-do break-else half-float-store
      blit-nearest-flip blit-linear-flip transform-flags
      shader-destroy texture-q-derivative matrix-padding global-initializer)
    add_test(NAME osmesa_history_${case} COMMAND mesa_history_test ${case})
    set_tests_properties(osmesa_history_${case} PROPERTIES TIMEOUT 15)
  endforeach()
  foreach(case normal-matrix texture-matrix macro continue continue-nested
      continue-do break-else atan rgb-alpha struct-single matrix-padding)
    add_test(NAME osmesa_history_scalar_${case} COMMAND mesa_history_test ${case})
    set_tests_properties(osmesa_history_scalar_${case} PROPERTIES
      ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1" TIMEOUT 15)
  endforeach()
endif()

# Inactive aliased attributes must release their previous display-list store.
add_executable(display_list_lifetime_test display_list_lifetime_test.c)
target_include_directories(display_list_lifetime_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/main
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/glapi
)
target_link_libraries(display_list_lifetime_test osmesa ${M_LIBRARY})
set_property(TARGET display_list_lifetime_test APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
add_test(NAME osmesa_display_list_lifetime COMMAND display_list_lifetime_test)

# TODO -see if we can adapt this as an example:
# https://github.com/danginsburg/opengles3-book/blob/master/Chapter_2/Hello_Triangle/Hello_Triangle.c

if (NOT OSMESA_NAME_MANGLING)
  add_subdirectory(glew)
endif()

# TODO - do a version of the Tcl multithreading test using FLTK and C++ threading
# Prefer FLTK's package config so its targets carry dependencies such as
# Cairo include directories.  Keep the module fallback for older installs.
find_package(FLTK QUIET CONFIG)
if (NOT FLTK_FOUND)
  find_package(FLTK MODULE)
endif ()
if (FLTK_FOUND)
  if(NOT TARGET fltk::fltk)
    add_library(fltk::fltk INTERFACE IMPORTED)
    set_target_properties(
      fltk::fltk
      PROPERTIES
      INTERFACE_INCLUDE_DIRECTORIES "${FLTK_INCLUDE_DIR}"
      INTERFACE_LINK_LIBRARIES "${FLTK_LIBRARIES}"
      )
  endif()

  add_executable(fltktest fltk.cpp)
  target_link_libraries(fltktest osmesa fltk::fltk ${M_LIBRARY})
  set_property(TARGET fltktest APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")

endif (FLTK_FOUND)

find_package(SDL2)
if (SDL2_FOUND)

  add_subdirectory(fontstash)

  add_executable(texobj texobj.c)
  include_directories(${SDL2_INCLUDE_DIRS})
  target_link_libraries(texobj osmesa ${SDL2_LIBRARIES} ${M_LIBRARY})
  set_property(TARGET texobj APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
  if (O3_COMPILER_FLAG)
    # If we have the O3 flag, use it
    target_compile_options(texobj PRIVATE "-O3")
  endif (O3_COMPILER_FLAG)

  add_executable(gears gears.c)
  target_link_libraries(gears osmesa ${SDL2_LIBRARIES} ${M_LIBRARY})
  set_property(TARGET gears APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
  if (O3_COMPILER_FLAG)
    # If we have the O3 flag, use it
    target_compile_options(gears PRIVATE "-O3")
  endif (O3_COMPILER_FLAG)

  add_executable(triangle triangle.c)
  target_link_libraries(triangle osmesa ${SDL2_LIBRARIES} ${M_LIBRARY})
  set_property(TARGET triangle APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
  if (O3_COMPILER_FLAG)
    # If we have the O3 flag, use it
    target_compile_options(triangle PRIVATE "-O3")
  endif (O3_COMPILER_FLAG)

endif (SDL2_FOUND)

find_package(X11)
if (X11_FOUND)
  find_package(TCL)
  if (TCL_FOUND AND TK_FOUND)
    include_directories(
      ${TCL_INCLUDE_PATH}
      ${X11_INCLUDE_DIR}
      )
    add_executable(tcltest tcl.cpp)
    target_link_libraries(tcltest osmesa ${TCL_LIBRARY} ${TK_LIBRARY} ${M_LIBRARY} ${X11_LIBRARIES})
    set_property(TARGET tcltest APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
  endif ()
endif (X11_FOUND)

# Windows does not search the library's build directory for test DLLs.
# Keep each executable's matching OSMesa beside it, including multi-config
# builds, so CTest works without modifying the runner's global PATH.
if (WIN32)
  get_property(_example_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  foreach(_example_target IN LISTS _example_targets)
    get_target_property(_example_type ${_example_target} TYPE)
    get_target_property(_example_libraries ${_example_target} LINK_LIBRARIES)
    if (_example_type STREQUAL "EXECUTABLE" AND
        "osmesa" IN_LIST _example_libraries)
      add_custom_command(TARGET ${_example_target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          $<TARGET_FILE:osmesa> $<TARGET_FILE_DIR:${_example_target}>)
    endif ()
  endforeach()
endif ()

# Local Variables:
# tab-width: 8
# mode: cmake
# indent-tabs-mode: t
# End:
# ex: shiftwidth=2 tabstop=8
