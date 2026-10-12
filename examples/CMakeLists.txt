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
add_test(NAME osmesa_glsl COMMAND gl2_ext_test)
add_test(NAME osmesa_glsl_decoded COMMAND gl2_ext_test)
set_tests_properties(osmesa_glsl_decoded PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_glsl_reference COMMAND gl2_ext_test)
set_tests_properties(osmesa_glsl_reference PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
add_test(NAME osmesa_glsl_kernel COMMAND gl2_ext_test)
set_tests_properties(osmesa_glsl_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_glsl_kernel_portable COMMAND gl2_ext_test)
set_tests_properties(osmesa_glsl_kernel_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")

add_executable(shader_point_size_test shader_point_size_test.c)
target_link_libraries(shader_point_size_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_point_size_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_point_size COMMAND shader_point_size_test)
add_test(NAME osmesa_shader_point_size_reference COMMAND shader_point_size_test)
set_tests_properties(osmesa_shader_point_size_reference PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
add_test(NAME osmesa_shader_point_size_kernel COMMAND shader_point_size_test)
set_tests_properties(osmesa_shader_point_size_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_point_size_portable COMMAND shader_point_size_test)
set_tests_properties(osmesa_shader_point_size_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_minilua_table_keys
    COMMAND "${_osmesa_minilua_command}"
      "${CMAKE_CURRENT_SOURCE_DIR}/minilua_table_test.lua")
  add_test(NAME osmesa_shader_point_size_native COMMAND shader_point_size_test)
  set_tests_properties(osmesa_shader_point_size_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_executable(shader_float_blend_test shader_float_blend_test.c)
target_link_libraries(shader_float_blend_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_float_blend_test PRIVATE GL_DLL_IMPORTS)
foreach (variant reference portable sse2 native)
  if (variant STREQUAL "native" AND NOT OSMESA_ENABLE_SHADER_JIT)
    continue ()
  endif ()
  add_test(NAME osmesa_shader_float_blend_${variant} COMMAND shader_float_blend_test)
endforeach ()
set_tests_properties(osmesa_shader_float_blend_reference PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1;OSMESA_SHADER_KERNEL=0")
set_tests_properties(osmesa_shader_float_blend_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
set_tests_properties(osmesa_shader_float_blend_sse2 PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
if (OSMESA_ENABLE_SHADER_JIT)
  set_tests_properties(osmesa_shader_float_blend_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_executable(shader_matrix_test shader_matrix_test.c)
target_link_libraries(shader_matrix_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_matrix_test PRIVATE GL_DLL_IMPORTS)
foreach(variant automatic reference decoded portable sse2 native)
  if(variant STREQUAL "native" AND NOT OSMESA_ENABLE_SHADER_JIT)
    continue()
  endif()
  add_test(NAME osmesa_shader_matrices_${variant} COMMAND shader_matrix_test)
endforeach()

set_tests_properties(osmesa_shader_matrices_reference PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
set_tests_properties(osmesa_shader_matrices_decoded PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
set_tests_properties(osmesa_shader_matrices_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
set_tests_properties(osmesa_shader_matrices_sse2 PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
if(OSMESA_ENABLE_SHADER_JIT)
  set_tests_properties(osmesa_shader_matrices_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif()

# Compile the internal backend directly: its symbols remain private in
# libosmesa, and the portable executor can be tested without a GL context.
add_executable(kernel_test kernel_test.c ../src/shader/prog_kernel.c
  ../src/shader/prog_kernel_cache.c ../src/shader/prog_kernel_jit.c
  ../src/glapi/glthread.c)
if (OSMESA_ENABLE_SHADER_JIT)
  target_compile_definitions(kernel_test PRIVATE OSMESA_ENABLE_SHADER_JIT)
  osmesa_use_shader_codegen(kernel_test)
  add_test(NAME osmesa_kernel_native COMMAND kernel_test)
  set_tests_properties(osmesa_kernel_native PROPERTIES
    ENVIRONMENT "OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_glsl_kernel_native COMMAND gl2_ext_test)
  set_tests_properties(osmesa_glsl_kernel_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()
target_include_directories(kernel_test PRIVATE
  ../src/main ../src/glapi ../src/shader)
target_link_libraries(kernel_test ${M_LIBRARY} Threads::Threads)
add_test(NAME osmesa_kernel COMMAND kernel_test)
set_tests_properties(osmesa_kernel PROPERTIES ENVIRONMENT "OSMESA_KERNEL_JIT=0")

# Include the production packet adapter in the fixture to inject allocation
# failures without exposing private library entry points or allocator hooks.
add_executable(fragment_snapshot_test fragment_snapshot_test.c
  ../src/shader/prog_kernel.c ../src/shader/prog_kernel_cache.c
  ../src/shader/prog_kernel_jit.c ../src/shader/prog_vertex_transform.c
  ../src/shader/prog_instruction.c ../src/shader/slang/slang_library_noise.c
  ../src/main/imports.c ../src/glapi/glthread.c)
target_include_directories(fragment_snapshot_test PRIVATE
  ../src/main ../src/glapi ../src/shader ../src/shader/slang)
target_link_libraries(fragment_snapshot_test ${M_LIBRARY} Threads::Threads)
add_test(NAME osmesa_fragment_snapshots_portable COMMAND fragment_snapshot_test)
set_tests_properties(osmesa_fragment_snapshots_portable PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_KERNEL_SIMD=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_fragment_snapshots_sse2 COMMAND fragment_snapshot_test)
set_tests_properties(osmesa_fragment_snapshots_sse2 PROPERTIES
  ENVIRONMENT "OSMESA_KERNEL_JIT=0")
if (OSMESA_ENABLE_SHADER_JIT)
  target_compile_definitions(fragment_snapshot_test PRIVATE OSMESA_ENABLE_SHADER_JIT)
  osmesa_use_shader_codegen(fragment_snapshot_test)
  add_test(NAME osmesa_fragment_snapshots_native COMMAND fragment_snapshot_test)
  set_tests_properties(osmesa_fragment_snapshots_native PROPERTIES
    ENVIRONMENT "OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_fragment_snapshots_native_packet_c COMMAND fragment_snapshot_test)
  set_tests_properties(osmesa_fragment_snapshots_native_packet_c PROPERTIES
    ENVIRONMENT "OSMESA_KERNEL_JIT=1;OSMESA_DISABLE_NATIVE_PACKET_INPUTS=1")

  # Exercise actual generated interpolation, including the helper-call ABI.
  # Unsupported native architectures/programs report an explicit skip.
  add_executable(native_span_test native_span_test.c
    ../src/shader/prog_kernel.c ../src/shader/prog_kernel_cache.c
    ../src/shader/prog_kernel_jit.c ../src/shader/prog_vertex_transform.c
    ../src/shader/prog_instruction.c ../src/shader/slang/slang_library_noise.c
    ../src/main/imports.c ../src/glapi/glthread.c)
  target_include_directories(native_span_test PRIVATE
    ../src/main ../src/glapi ../src/shader ../src/shader/slang)
  target_link_libraries(native_span_test ${M_LIBRARY} Threads::Threads)
  target_compile_definitions(native_span_test PRIVATE OSMESA_ENABLE_SHADER_JIT)
  osmesa_use_shader_codegen(native_span_test)
  if (CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(native_span_test PRIVATE -O3)
  endif ()
  add_executable(native_span8_test native_span8_test.c
    ../src/shader/prog_kernel.c ../src/shader/prog_kernel_cache.c
    ../src/shader/prog_kernel_jit.c ../src/shader/prog_vertex_transform.c
    ../src/shader/prog_instruction.c ../src/shader/slang/slang_library_noise.c
    ../src/main/imports.c ../src/glapi/glthread.c)
  target_include_directories(native_span8_test PRIVATE
    ../src/main ../src/glapi ../src/shader ../src/shader/slang)
  target_link_libraries(native_span8_test ${M_LIBRARY} Threads::Threads)
  target_compile_definitions(native_span8_test PRIVATE OSMESA_ENABLE_SHADER_JIT)
  osmesa_use_shader_codegen(native_span8_test)
  if (CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(native_span8_test PRIVATE -O3)
  endif ()
  foreach (variant guarded mixed unconditional pressure pow pressure-pow
                   auto-pressure policy ops pressure-uncached pressure-c-tails)
    add_test(NAME osmesa_native_span8_${variant}
      COMMAND native_span8_test ${variant})
    set_tests_properties(osmesa_native_span8_${variant} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach ()
  foreach (variant cached uncached pow pow_uncached disabled tails_disabled
                   mixed mixed_uncached unconditional unconditional_uncached
                   pressure pressure_uncached pressure_pow pressure_pow_uncached
                   init_disabled init_disabled_uncached)
    set(span_options)
    if (variant MATCHES "pow")
      list(APPEND span_options --pow)
    endif ()
    if (variant MATCHES "uncached")
      list(APPEND span_options --uncached)
    endif ()
    if (variant STREQUAL "disabled")
      list(APPEND span_options --disabled)
    endif ()
    if (variant STREQUAL "tails_disabled")
      list(APPEND span_options --tails-disabled)
    endif ()
    if (variant MATCHES "init_disabled")
      list(APPEND span_options --init-disabled)
    endif ()
    if (variant MATCHES "pressure")
      list(APPEND span_options --register-pressure)
    endif ()
    if (variant MATCHES "mixed")
      list(APPEND span_options --mixed-guards)
    endif ()
    if (variant MATCHES "unconditional")
      list(APPEND span_options --unconditional)
    endif ()
    add_test(NAME osmesa_native_span_${variant}
      COMMAND native_span_test ${span_options})
    set_tests_properties(osmesa_native_span_${variant} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach ()
endif ()

# Exercise private parameter storage with tight allocations, without
# exporting internal functions or requiring a rendering context.
add_executable(parameter_test parameter_test.c
  ../src/shader/prog_parameter.c ../src/main/imports.c)
target_include_directories(parameter_test PRIVATE ../src/main ../src/glapi)
target_link_libraries(parameter_test ${M_LIBRARY})
add_test(NAME osmesa_parameters COMMAND parameter_test)

add_executable(triangle_coverage_test triangle_coverage_test.c)
target_include_directories(triangle_coverage_test PRIVATE
  ../src/main ../src/glapi ../src/shader)
target_link_libraries(triangle_coverage_test ${M_LIBRARY})
add_test(NAME osmesa_triangle_coverage COMMAND triangle_coverage_test)

add_executable(clip_test clip_test.c)
target_include_directories(clip_test PRIVATE ../src/main ../src/glapi)
target_link_libraries(clip_test ${M_LIBRARY})
add_test(NAME osmesa_clip COMMAND clip_test)

foreach (bits 8 16 32)
  add_executable(triangle_step_test_${bits} triangle_step_test.c
    ../src/swrast/s_shorttri.c ../src/swrast/s_geometry.c)
  target_include_directories(triangle_step_test_${bits} PRIVATE
    ../src/main ../src/glapi ../src/shader)
  target_compile_definitions(triangle_step_test_${bits} PRIVATE CHAN_BITS=${bits})
  target_link_libraries(triangle_step_test_${bits} ${M_LIBRARY})
  add_test(NAME osmesa_triangle_steps_${bits} COMMAND triangle_step_test_${bits})
endforeach ()

add_executable(shader_loop_test shader_loop_test.c)
target_link_libraries(shader_loop_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_loop_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_loops_reference COMMAND shader_loop_test)
set_tests_properties(osmesa_shader_loops_reference PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
add_test(NAME osmesa_shader_loops COMMAND shader_loop_test)
add_test(NAME osmesa_shader_loops_kernel COMMAND shader_loop_test)
set_tests_properties(osmesa_shader_loops_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0;OSMESA_KERNEL_INTERPRET_LOOPS=1")
add_test(NAME osmesa_shader_loops_portable COMMAND shader_loop_test)
set_tests_properties(osmesa_shader_loops_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1;OSMESA_KERNEL_INTERPRET_LOOPS=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_loops_native COMMAND shader_loop_test)
  set_tests_properties(osmesa_shader_loops_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

# Compile the private color converter independently so overlap, masks and
# allocation boundaries can be checked without exporting library symbols.
add_executable(color_convert_test color_convert_test.c ../src/main/color.c)
target_include_directories(color_convert_test PRIVATE ../src/main ../src/glapi)
target_link_libraries(color_convert_test ${M_LIBRARY})
add_test(NAME osmesa_color_convert COMMAND color_convert_test)
foreach (variant scalar debug)
  add_executable(color_convert_test_${variant} color_convert_test.c ../src/main/color.c)
  target_include_directories(color_convert_test_${variant} PRIVATE ../src/main ../src/glapi)
  if (variant STREQUAL "scalar")
    target_compile_definitions(color_convert_test_${variant} PRIVATE MESA_COLOR_SCALAR=1)
  else ()
    target_compile_definitions(color_convert_test_${variant} PRIVATE DEBUG=1)
  endif ()
  target_link_libraries(color_convert_test_${variant} ${M_LIBRARY})
  add_test(NAME osmesa_color_convert_${variant} COMMAND color_convert_test_${variant})
endforeach ()

# Compare private vertex emitters directly, including float defaults,
# overlapping records and the color conversions retained by the fallback.
if (CMAKE_C_COMPILER_ID MATCHES "Clang")
  # Exception flags and dynamic rounding are observable in this fixture.
  include(CheckCCompilerFlag)
  check_c_compiler_flag("-ffp-model=strict" OSMESA_VERTEX_TEST_STRICT_FP)
endif ()
foreach (bits 8 16 32 scalar)
  add_executable(vertex_emit_test_${bits}
    vertex_emit_test.c ../src/tnl/t_vertex_generic.c)
  target_include_directories(vertex_emit_test_${bits} PRIVATE
    ../src/main ../src/glapi ../src/tnl)
  if (bits STREQUAL "scalar")
    target_compile_definitions(vertex_emit_test_${bits} PRIVATE
      CHAN_BITS=8 MESA_VERTEX_EMIT_SCALAR=1)
  else ()
    target_compile_definitions(vertex_emit_test_${bits} PRIVATE CHAN_BITS=${bits})
  endif ()
  target_link_libraries(vertex_emit_test_${bits} ${M_LIBRARY})
  if (CMAKE_C_COMPILER_ID MATCHES "Clang" AND OSMESA_VERTEX_TEST_STRICT_FP)
    target_compile_options(vertex_emit_test_${bits} PRIVATE -ffp-model=strict)
  endif ()
  add_test(NAME osmesa_vertex_emit_${bits} COMMAND vertex_emit_test_${bits})
endforeach ()

# Exercise the real C sampler with padded rows and driver fetch overrides
# without exposing private library symbols. Cover all GLchan layouts and
# compile the 8-bit fallback without any SIMD intrinsics.
foreach (bits 8 16 32 scalar)
  add_executable(texture_filter_test_${bits}
    texture_filter_test.c ../src/swrast/s_texfilter.c)
  target_include_directories(texture_filter_test_${bits} PRIVATE
    ../src/main ../src/glapi ../src/shader)
  if (bits STREQUAL "scalar")
    target_compile_definitions(texture_filter_test_${bits} PRIVATE
      CHAN_BITS=8 MESA_TEXTURE_SCALAR=1)
  else ()
    target_compile_definitions(texture_filter_test_${bits} PRIVATE CHAN_BITS=${bits})
  endif ()
  target_link_libraries(texture_filter_test_${bits} ${M_LIBRARY})
  add_test(NAME osmesa_texture_filter_${bits} COMMAND texture_filter_test_${bits})
endforeach ()

# Compare the SIMD preparation contract directly with scalar triangle setup.
add_executable(triangle_geometry_test triangle_geometry_test.c
  ../src/swrast/s_shorttri.c ../src/swrast/s_geometry.c)
target_include_directories(triangle_geometry_test PRIVATE
  ../src ../src/main ../src/glapi ../src/shader)
target_link_libraries(triangle_geometry_test ${M_LIBRARY})
add_test(NAME osmesa_triangle_geometry COMMAND triangle_geometry_test)

add_executable(raster_filter_test raster_filter_test.c)
target_include_directories(raster_filter_test PRIVATE ../src ../src/main ../src/glapi)
target_link_libraries(raster_filter_test ${M_LIBRARY})
if (CMAKE_C_COMPILER_ID MATCHES "Clang" AND OSMESA_VERTEX_TEST_STRICT_FP)
  target_compile_options(raster_filter_test PRIVATE -ffp-model=strict)
endif ()
add_test(NAME osmesa_raster_filter COMMAND raster_filter_test)

add_executable(shader_quad_test shader_quad_test.c)
target_link_libraries(shader_quad_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_quad_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_quad COMMAND shader_quad_test)
set_tests_properties(osmesa_shader_quad PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_quad_portable COMMAND shader_quad_test)
set_tests_properties(osmesa_shader_quad_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_quad_native COMMAND shader_quad_test)
  set_tests_properties(osmesa_shader_quad_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_executable(shader_tile_test shader_tile_test.c)
target_link_libraries(shader_tile_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_tile_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_tiles COMMAND shader_tile_test)
set_tests_properties(osmesa_shader_tiles PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_tiles_portable COMMAND shader_tile_test)
set_tests_properties(osmesa_shader_tiles_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_tiles_native COMMAND shader_tile_test)
  set_tests_properties(osmesa_shader_tiles_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_executable(shader_color_copy_test shader_color_copy_test.c)
target_link_libraries(shader_color_copy_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_color_copy_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_automatic_copies COMMAND shader_color_copy_test --automatic)
add_test(NAME osmesa_shader_color_copy COMMAND shader_color_copy_test)
set_tests_properties(osmesa_shader_color_copy PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_color_copy_portable COMMAND shader_color_copy_test)
set_tests_properties(osmesa_shader_color_copy_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_color_copy_native COMMAND shader_color_copy_test)
  set_tests_properties(osmesa_shader_color_copy_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_test(NAME osmesa_shader_color_setup COMMAND shader_color_copy_test --setup)
set_tests_properties(osmesa_shader_color_setup PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_color_setup_portable COMMAND shader_color_copy_test --setup)
set_tests_properties(osmesa_shader_color_setup_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_color_setup_native COMMAND shader_color_copy_test --setup)
  set_tests_properties(osmesa_shader_color_setup_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_test(NAME osmesa_shader_color_batch COMMAND shader_color_copy_test --batch)
set_tests_properties(osmesa_shader_color_batch PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_color_batch_portable COMMAND shader_color_copy_test --batch)
set_tests_properties(osmesa_shader_color_batch_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_color_batch_native COMMAND shader_color_copy_test --batch)
  set_tests_properties(osmesa_shader_color_batch_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_executable(shader_span_test shader_span_test.c)
target_link_libraries(shader_span_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_span_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_scalar_sources COMMAND shader_span_test --scalar)
add_test(NAME osmesa_shader_spans COMMAND shader_span_test)
set_tests_properties(osmesa_shader_spans PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_spans_portable COMMAND shader_span_test)
set_tests_properties(osmesa_shader_spans_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_direct COMMAND shader_span_test --direct)
set_tests_properties(osmesa_shader_direct PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_span_plan COMMAND shader_span_test --plan)
set_tests_properties(osmesa_shader_span_plan PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_varying_plans COMMAND shader_span_test --varying-plans)
set_tests_properties(osmesa_shader_varying_plans PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_varying_plans_portable COMMAND shader_span_test --varying-plans)
set_tests_properties(osmesa_shader_varying_plans_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_inputs COMMAND shader_span_test --inputs)
set_tests_properties(osmesa_shader_inputs PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_inputs_portable COMMAND shader_span_test --inputs)
set_tests_properties(osmesa_shader_inputs_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_span_gather COMMAND shader_span_test --gather)
set_tests_properties(osmesa_shader_span_gather PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_direct_portable COMMAND shader_span_test --direct)
set_tests_properties(osmesa_shader_direct_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_span_plan_portable COMMAND shader_span_test --plan)
set_tests_properties(osmesa_shader_span_plan_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_span_gather_portable COMMAND shader_span_test --gather)
set_tests_properties(osmesa_shader_span_gather_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_setup COMMAND shader_span_test --setup)
add_executable(raster_snapshot_test raster_snapshot_test.c)
target_include_directories(raster_snapshot_test PRIVATE ../src/main ../src/glapi ../src/shader ../src/swrast ../src)
target_link_libraries(raster_snapshot_test osmesa ${M_LIBRARY})
add_executable(raster_queue_test raster_queue_test.c)
target_include_directories(raster_queue_test PRIVATE ../src/main ../src/glapi ../src/shader ../src/swrast ../src)
target_link_libraries(raster_queue_test osmesa ${M_LIBRARY})
add_executable(raster_workers_test raster_queue_test.c)
target_include_directories(raster_workers_test PRIVATE ../src/main ../src/glapi ../src/shader ../src/swrast ../src)
target_compile_definitions(raster_workers_test PRIVATE RASTER_REQUIRE_WORKERS=4)
target_link_libraries(raster_workers_test osmesa ${M_LIBRARY})
foreach (variant portable sse2)
  add_test(NAME osmesa_raster_snapshots_${variant} COMMAND raster_snapshot_test)
  add_test(NAME osmesa_raster_queue_${variant} COMMAND raster_queue_test)
  add_test(NAME osmesa_raster_workers_${variant} COMMAND raster_workers_test)
endforeach ()
set_tests_properties(osmesa_raster_snapshots_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1;OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_raster_snapshots_sse2 PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_raster_queue_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1;OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_raster_queue_sse2 PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_raster_workers_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1;OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_raster_workers_sse2 PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_raster_workers_scalar_bounds COMMAND raster_workers_test)
set_tests_properties(osmesa_raster_workers_scalar_bounds PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1;OSMESA_DISABLE_CAPTURE_BOUNDS_PACKETS=1")
add_test(NAME osmesa_raster_workers_copied_vertices COMMAND raster_workers_test)
set_tests_properties(osmesa_raster_workers_copied_vertices PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1;OSMESA_DISABLE_OWNED_RASTER_VERTICES=1")
add_test(NAME osmesa_raster_workers_separate_preparation COMMAND raster_workers_test)
set_tests_properties(osmesa_raster_workers_separate_preparation PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1;OSMESA_DISABLE_FUSED_PREPARED_EMIT=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_raster_snapshots_native COMMAND raster_snapshot_test)
  set_tests_properties(osmesa_raster_snapshots_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_raster_queue_native COMMAND raster_queue_test)
  add_test(NAME osmesa_raster_workers_native COMMAND raster_workers_test)
  set_tests_properties(osmesa_raster_queue_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  set_tests_properties(osmesa_raster_workers_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()
foreach (variant default kernel portable)
  add_test(NAME osmesa_triangle_batch_${variant} COMMAND shader_span_test --triangle-batch)
  add_test(NAME osmesa_compact_vertices_${variant} COMMAND shader_span_test --compact-vertices)
  add_test(NAME osmesa_prepared_vertices_${variant} COMMAND shader_span_test --prepared-vertices)
  add_test(NAME osmesa_offset_triangles_${variant} COMMAND shader_span_test --offset-triangles)
  add_test(NAME osmesa_prepared_offset_${variant} COMMAND shader_span_test --prepared-offset)
  add_test(NAME osmesa_fragment_packets_${variant} COMMAND shader_span_test --fragment-packets)
  add_test(NAME osmesa_geometry_packets_${variant} COMMAND shader_span_test --geometry-packets)
  add_test(NAME osmesa_single_row_${variant} COMMAND shader_span_test --single-row)
  add_test(NAME osmesa_short_coverage_${variant} COMMAND shader_span_test --short-coverage)
endforeach ()
set_tests_properties(osmesa_triangle_batch_kernel osmesa_compact_vertices_kernel osmesa_prepared_vertices_kernel osmesa_offset_triangles_kernel osmesa_prepared_offset_kernel osmesa_fragment_packets_kernel osmesa_geometry_packets_kernel osmesa_single_row_kernel osmesa_short_coverage_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_triangle_batch_portable osmesa_compact_vertices_portable osmesa_prepared_vertices_portable osmesa_offset_triangles_portable osmesa_prepared_offset_portable osmesa_fragment_packets_portable osmesa_geometry_packets_portable osmesa_single_row_portable osmesa_short_coverage_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
# Exercise the public automatic policy, including its VM fallback when
# native code is disabled. Keep explicit kernel tests on their old executor.
foreach (variant default disabled portable)
  add_test(NAME osmesa_shader_automatic_${variant} COMMAND shader_span_test --setup)
  set(automatic_environment "OSMESA_SHADER_KERNEL=auto")
  if (variant STREQUAL "disabled")
    string(APPEND automatic_environment ";OSMESA_KERNEL_JIT=0")
  elseif (variant STREQUAL "portable")
    string(APPEND automatic_environment ";OSMESA_DISABLE_KERNEL_SIMD=1")
  endif ()
  set_tests_properties(osmesa_shader_automatic_${variant} PROPERTIES
    ENVIRONMENT "${automatic_environment}")
endforeach ()
add_test(NAME osmesa_shader_setup_kernel COMMAND shader_span_test --setup)
set_tests_properties(osmesa_shader_setup_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_setup_portable COMMAND shader_span_test --setup)
set_tests_properties(osmesa_shader_setup_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_native_fragments COMMAND shader_span_test --native-fragment)
  set_tests_properties(osmesa_shader_native_fragments PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_spans_native COMMAND shader_span_test)
  set_tests_properties(osmesa_shader_spans_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_direct_native COMMAND shader_span_test --direct)
  set_tests_properties(osmesa_shader_direct_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_span_plan_native COMMAND shader_span_test --plan)
  set_tests_properties(osmesa_shader_span_plan_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_varying_plans_native COMMAND shader_span_test --varying-plans)
  set_tests_properties(osmesa_shader_varying_plans_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_inputs_native COMMAND shader_span_test --inputs)
  set_tests_properties(osmesa_shader_inputs_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_span_gather_native COMMAND shader_span_test --gather)
  set_tests_properties(osmesa_shader_span_gather_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_emit_native COMMAND shader_span_test --emit)
  set_tests_properties(osmesa_shader_emit_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_setup_native COMMAND shader_span_test --setup)
  set_tests_properties(osmesa_shader_setup_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_triangle_batch_native COMMAND shader_span_test --triangle-batch)
  add_test(NAME osmesa_compact_vertices_native COMMAND shader_span_test --compact-vertices)
  add_test(NAME osmesa_prepared_vertices_native COMMAND shader_span_test --prepared-vertices)
  add_test(NAME osmesa_offset_triangles_native COMMAND shader_span_test --offset-triangles)
  add_test(NAME osmesa_prepared_offset_native COMMAND shader_span_test --prepared-offset)
  add_test(NAME osmesa_fragment_packets_native COMMAND shader_span_test --fragment-packets)
  add_test(NAME osmesa_geometry_packets_native COMMAND shader_span_test --geometry-packets)
  add_test(NAME osmesa_single_row_native COMMAND shader_span_test --single-row)
  add_test(NAME osmesa_short_coverage_native COMMAND shader_span_test --short-coverage)
  set_tests_properties(osmesa_triangle_batch_native osmesa_compact_vertices_native osmesa_prepared_vertices_native osmesa_offset_triangles_native osmesa_prepared_offset_native osmesa_fragment_packets_native osmesa_geometry_packets_native osmesa_single_row_native osmesa_short_coverage_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_test(NAME osmesa_shader_emit COMMAND shader_span_test --emit)
set_tests_properties(osmesa_shader_emit PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_shader_emit_kernel COMMAND shader_span_test --emit)
set_tests_properties(osmesa_shader_emit_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_emit_portable COMMAND shader_span_test --emit)
set_tests_properties(osmesa_shader_emit_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")

add_executable(shader_texture_test shader_texture_test.c)
target_link_libraries(shader_texture_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_texture_test PRIVATE GL_DLL_IMPORTS)
foreach (variant default kernel portable)
  add_test(NAME osmesa_single_row_texture_${variant} COMMAND shader_texture_test --single-row)
endforeach ()
set_tests_properties(osmesa_single_row_texture_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_single_row_texture_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
# Automatic sampling shortcuts must work without native arithmetic code.
foreach(variant default portable native)
  if(variant STREQUAL "native" AND NOT OSMESA_ENABLE_SHADER_JIT)
    continue()
  endif()
  add_test(NAME osmesa_shader_texture_automatic_${variant}
    COMMAND shader_texture_test --automatic)
endforeach()
set_tests_properties(osmesa_shader_texture_automatic_default PROPERTIES
  ENVIRONMENT "OSMESA_KERNEL_JIT=0")
set_tests_properties(osmesa_shader_texture_automatic_portable PROPERTIES
  ENVIRONMENT "OSMESA_KERNEL_JIT=0;OSMESA_DISABLE_KERNEL_SIMD=1")
if(OSMESA_ENABLE_SHADER_JIT)
  set_tests_properties(osmesa_shader_texture_automatic_native PROPERTIES
    ENVIRONMENT "OSMESA_KERNEL_JIT=1")
endif()
add_test(NAME osmesa_shader_texture COMMAND shader_texture_test)
add_test(NAME osmesa_shader_texture_scalar COMMAND shader_texture_test --scalar)
add_test(NAME osmesa_shader_texture_portable COMMAND shader_texture_test)
set_tests_properties(osmesa_shader_texture_portable PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_texture_unbatched COMMAND shader_texture_test)
set_tests_properties(osmesa_shader_texture_unbatched PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_TEXTURE_BATCH=1")
add_test(NAME osmesa_shader_texture_direct COMMAND shader_texture_test --direct)
add_test(NAME osmesa_shader_texture_span COMMAND shader_texture_test --span)
add_test(NAME osmesa_shader_texture_blocks COMMAND shader_texture_test --blocks)
add_test(NAME osmesa_shader_texture_plan COMMAND shader_texture_test --plan)
set_tests_properties(osmesa_shader_texture_plan PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_texture_gather COMMAND shader_texture_test --gather)
set_tests_properties(osmesa_shader_texture_gather PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_texture_emit COMMAND shader_texture_test --emit)
set_tests_properties(osmesa_shader_texture_emit PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_shader_texture_emit_kernel COMMAND shader_texture_test --emit)
set_tests_properties(osmesa_shader_texture_emit_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_texture_emit_portable COMMAND shader_texture_test --emit)
set_tests_properties(osmesa_shader_texture_emit_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_texture_blocks_portable COMMAND shader_texture_test --blocks)
set_tests_properties(osmesa_shader_texture_blocks_portable PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_texture_plan_portable COMMAND shader_texture_test --plan)
set_tests_properties(osmesa_shader_texture_plan_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_texture_gather_portable COMMAND shader_texture_test --gather)
set_tests_properties(osmesa_shader_texture_gather_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_texture_span_portable COMMAND shader_texture_test --span)
set_tests_properties(osmesa_shader_texture_span_portable PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_texture_direct_portable COMMAND shader_texture_test --direct)
set_tests_properties(osmesa_shader_texture_direct_portable PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_texture_sampler COMMAND shader_texture_test --sampler)
set_tests_properties(osmesa_texture_sampler PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_texture_sampler_kernel COMMAND shader_texture_test --sampler)
set_tests_properties(osmesa_texture_sampler_kernel PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_texture_simd COMMAND shader_texture_test --filter)
set_tests_properties(osmesa_texture_simd PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_texture_simd_kernel COMMAND shader_texture_test --filter)
set_tests_properties(osmesa_texture_simd_kernel PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_texture_repeat COMMAND shader_texture_test --repeat)
set_tests_properties(osmesa_texture_repeat PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_texture_repeat_kernel COMMAND shader_texture_test --repeat)
set_tests_properties(osmesa_texture_repeat_kernel PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_texture_lod COMMAND shader_texture_test --lod)
set_tests_properties(osmesa_texture_lod PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_texture_lod_kernel COMMAND shader_texture_test --lod)
set_tests_properties(osmesa_texture_lod_kernel PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_texture_lod_unbatched COMMAND shader_texture_test --lod)
set_tests_properties(osmesa_texture_lod_unbatched PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0;OSMESA_DISABLE_TEXTURE_BATCH=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_single_row_texture_native COMMAND shader_texture_test --single-row)
  set_tests_properties(osmesa_single_row_texture_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_texture_native COMMAND shader_texture_test)
  set_tests_properties(osmesa_shader_texture_native PROPERTIES
    ENVIRONMENT "OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_texture_direct_native COMMAND shader_texture_test --direct)
  add_test(NAME osmesa_shader_texture_span_native COMMAND shader_texture_test --span)
  add_test(NAME osmesa_shader_texture_blocks_native COMMAND shader_texture_test --blocks)
  set_tests_properties(osmesa_shader_texture_blocks_native PROPERTIES
    ENVIRONMENT "OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_texture_plan_native COMMAND shader_texture_test --plan)
  set_tests_properties(osmesa_shader_texture_plan_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_texture_gather_native COMMAND shader_texture_test --gather)
  set_tests_properties(osmesa_shader_texture_gather_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_shader_texture_emit_native COMMAND shader_texture_test --emit)
  set_tests_properties(osmesa_shader_texture_emit_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  set_tests_properties(osmesa_shader_texture_span_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  set_tests_properties(osmesa_shader_texture_direct_native PROPERTIES
    ENVIRONMENT "OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_texture_sampler_native COMMAND shader_texture_test --sampler)
  set_tests_properties(osmesa_texture_sampler_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_texture_simd_native COMMAND shader_texture_test --filter)
  set_tests_properties(osmesa_texture_simd_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_texture_repeat_native COMMAND shader_texture_test --repeat)
  set_tests_properties(osmesa_texture_repeat_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  add_test(NAME osmesa_texture_lod_native COMMAND shader_texture_test --lod)
  set_tests_properties(osmesa_texture_lod_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

# Both programs are linked under the same backend; only the unused-varying
# proof differs. Include the complete interpreter as well as its fast plan.
foreach (variant vm reference kernel portable native)
  if (variant STREQUAL "native" AND NOT OSMESA_ENABLE_SHADER_JIT)
    continue ()
  endif ()
  set(varying_environment "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
  if (variant STREQUAL "vm")
    set(varying_environment "OSMESA_SHADER_KERNEL=0")
  elseif (variant STREQUAL "reference")
    set(varying_environment "OSMESA_SHADER_KERNEL=0;OSMESA_DISABLE_FAST_PROGRAM_VM=1")
  elseif (variant STREQUAL "portable")
    set(varying_environment "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
  elseif (variant STREQUAL "native")
    set(varying_environment "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  endif ()
  foreach (fixture span texture)
    add_test(NAME osmesa_shader_${fixture}_varyings_${variant}
      COMMAND shader_${fixture}_test --varyings)
    set_tests_properties(osmesa_shader_${fixture}_varyings_${variant} PROPERTIES
      ENVIRONMENT "${varying_environment}")
  endforeach ()
endforeach ()

add_executable(shader_vertex_input_test shader_vertex_input_test.c)
target_link_libraries(shader_vertex_input_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_vertex_input_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_vertex_inputs COMMAND shader_vertex_input_test)
set_tests_properties(osmesa_shader_vertex_inputs PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_vertex_inputs_portable COMMAND shader_vertex_input_test)
set_tests_properties(osmesa_shader_vertex_inputs_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_vertex_inputs_native COMMAND shader_vertex_input_test)
  set_tests_properties(osmesa_shader_vertex_inputs_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

add_executable(shader_vertex_output_test shader_vertex_output_test.c)
target_link_libraries(shader_vertex_output_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_vertex_output_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_vertex_batches COMMAND shader_vertex_output_test --batch)
set_tests_properties(osmesa_shader_vertex_batches PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_shader_vertex_transforms
  COMMAND shader_vertex_output_test --transforms)
set_tests_properties(osmesa_shader_vertex_transforms PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_shader_vertex_transform_outputs
  COMMAND shader_vertex_output_test --transform-outputs)
set_tests_properties(osmesa_shader_vertex_transform_outputs PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
foreach (variant portable sse2 native)
  if (variant STREQUAL "native" AND NOT OSMESA_ENABLE_SHADER_JIT)
    continue ()
  endif ()
  set(output_environment "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
  if (variant STREQUAL "portable")
    list(APPEND output_environment "OSMESA_DISABLE_KERNEL_SIMD=1")
  elseif (variant STREQUAL "native")
    set(output_environment "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
  endif ()
  add_test(NAME osmesa_shader_vertex_output_arrays_${variant}
    COMMAND shader_vertex_input_test --outputs)
  set_tests_properties(osmesa_shader_vertex_output_arrays_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  add_test(NAME osmesa_shader_vertex_outputs_${variant}
    COMMAND shader_vertex_output_test)
  set_tests_properties(osmesa_shader_vertex_outputs_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  add_test(NAME osmesa_shader_vertex_outputs_scalar_${variant}
    COMMAND shader_vertex_output_test)
  set_tests_properties(osmesa_shader_vertex_outputs_scalar_${variant} PROPERTIES
    ENVIRONMENT "${output_environment};OSMESA_DISABLE_FAST_VERTEX_BATCH=1")
  add_test(NAME osmesa_shader_constant_emit_arrays_${variant}
    COMMAND shader_vertex_input_test --emit)
  set_tests_properties(osmesa_shader_constant_emit_arrays_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  add_test(NAME osmesa_shader_constant_emit_${variant}
    COMMAND shader_vertex_output_test --emit)
  set_tests_properties(osmesa_shader_constant_emit_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  add_test(NAME osmesa_shader_viewport_emit_arrays_${variant}
    COMMAND shader_vertex_input_test --viewport)
  add_test(NAME osmesa_shader_viewport_emit_${variant}
    COMMAND shader_vertex_output_test --viewport)
  set_tests_properties(osmesa_shader_viewport_emit_arrays_${variant}
    osmesa_shader_viewport_emit_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  add_test(NAME osmesa_shader_vertex_stores_arrays_${variant}
    COMMAND shader_vertex_input_test --stores)
  set_tests_properties(osmesa_shader_vertex_stores_arrays_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  add_test(NAME osmesa_shader_vertex_stores_partial_${variant}
    COMMAND shader_vertex_input_test --stores --partial)
  set_tests_properties(osmesa_shader_vertex_stores_partial_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  add_test(NAME osmesa_shader_vertex_stores_${variant}
    COMMAND shader_vertex_output_test --stores)
  set_tests_properties(osmesa_shader_vertex_stores_${variant} PROPERTIES
    ENVIRONMENT "${output_environment}")
  if (variant STREQUAL "native")
    add_test(NAME osmesa_shader_native_vertices_arrays
      COMMAND shader_vertex_input_test --native-batch)
    add_test(NAME osmesa_shader_native_vertices_partial
      COMMAND shader_vertex_input_test --native-batch --partial)
    add_test(NAME osmesa_shader_native_vertices
      COMMAND shader_vertex_output_test --native-batch)
    set_tests_properties(osmesa_shader_native_vertices_arrays
      osmesa_shader_native_vertices_partial osmesa_shader_native_vertices
      PROPERTIES ENVIRONMENT "${output_environment}")
  endif ()
endforeach ()

add_executable(shader_lifecycle_test shader_lifecycle_test.c)
target_link_libraries(shader_lifecycle_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_lifecycle_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_lifecycle COMMAND shader_lifecycle_test)
add_test(NAME osmesa_shader_lifecycle_auto COMMAND shader_lifecycle_test)
set_tests_properties(osmesa_shader_lifecycle_auto PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=auto;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_shader_lifecycle_decoded COMMAND shader_lifecycle_test)
set_tests_properties(osmesa_shader_lifecycle_decoded PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_shader_lifecycle_reference COMMAND shader_lifecycle_test)
set_tests_properties(osmesa_shader_lifecycle_reference PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
add_test(NAME osmesa_shader_lifecycle_kernel COMMAND shader_lifecycle_test)
set_tests_properties(osmesa_shader_lifecycle_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")

add_executable(shader_recompile_test shader_recompile_test.c)
target_link_libraries(shader_recompile_test osmesa ${M_LIBRARY})
target_compile_definitions(shader_recompile_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_shader_recompile COMMAND shader_recompile_test)
add_test(NAME osmesa_shader_recompile_decoded COMMAND shader_recompile_test)
set_tests_properties(osmesa_shader_recompile_decoded PROPERTIES ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_shader_recompile_reference COMMAND shader_recompile_test)
set_tests_properties(osmesa_shader_recompile_reference PROPERTIES
  ENVIRONMENT "OSMESA_DISABLE_FAST_PROGRAM_VM=1")
add_test(NAME osmesa_shader_recompile_kernel COMMAND shader_recompile_test)
set_tests_properties(osmesa_shader_recompile_kernel PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
add_test(NAME osmesa_shader_recompile_portable COMMAND shader_recompile_test)
set_tests_properties(osmesa_shader_recompile_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_shader_recompile_native COMMAND shader_recompile_test)
  set_tests_properties(osmesa_shader_recompile_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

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

# Check the private split callback contract without exposing library symbols.
add_executable(vbo_split_range_test vbo_split_range_test.c
  ../src/vbo/vbo_split.c ../src/vbo/vbo_split_copy.c
  ../src/vbo/vbo_split_inplace.c)
target_include_directories(vbo_split_range_test PRIVATE ../src/main ../src/glapi)
target_link_libraries(vbo_split_range_test ${M_LIBRARY})
add_test(NAME osmesa_vbo_split_ranges COMMAND vbo_split_range_test)

# Capacity changes exercise both split and unsplit production pipelines.
add_executable(vertex_batch_size_test vertex_batch_size_test.c)
target_link_libraries(vertex_batch_size_test osmesa ${M_LIBRARY})
target_compile_definitions(vertex_batch_size_test PRIVATE GL_DLL_IMPORTS)
add_test(NAME osmesa_vertex_batch_size_vm COMMAND vertex_batch_size_test)
set_tests_properties(osmesa_vertex_batch_size_vm PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=0")
add_test(NAME osmesa_vertex_batch_size_portable COMMAND vertex_batch_size_test)
set_tests_properties(osmesa_vertex_batch_size_portable PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_DISABLE_KERNEL_SIMD=1")
add_test(NAME osmesa_vertex_batch_size_sse2 COMMAND vertex_batch_size_test)
set_tests_properties(osmesa_vertex_batch_size_sse2 PROPERTIES
  ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=0")
if (OSMESA_ENABLE_SHADER_JIT)
  add_test(NAME osmesa_vertex_batch_size_native COMMAND vertex_batch_size_test)
  set_tests_properties(osmesa_vertex_batch_size_native PROPERTIES
    ENVIRONMENT "OSMESA_SHADER_KERNEL=1;OSMESA_KERNEL_JIT=1")
endif ()

# OSMesa promotes its current context and dispatch pointers from process-global
# storage to thread-local storage after observing a second rendering thread.
# Keep a direct regression for core GL entry points after that transition.
add_executable(thread_context_test thread_context_test.c)
target_link_libraries(thread_context_test osmesa ${M_LIBRARY} Threads::Threads)
set_property(TARGET thread_context_test APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
add_test(NAME osmesa_thread_context COMMAND thread_context_test)

# Constant-material lighting must match per-vertex material processing even
# when a flat batch repeats its normals.  Also accepts grid/frame counts as
# arguments for local throughput measurements without a timing-based CI gate.
add_executable(lighting_reuse_test lighting_reuse_test.c)
target_link_libraries(lighting_reuse_test osmesa ${M_LIBRARY})
set_property(TARGET lighting_reuse_test APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
add_test(NAME osmesa_lighting_reuse COMMAND lighting_reuse_test)

# TODO -see if we can adapt this as an example:
# https://github.com/danginsburg/opengles3-book/blob/master/Chapter_2/Hello_Triangle/Hello_Triangle.c

if (NOT OSMESA_NAME_MANGLING)
  add_subdirectory(glew)
endif()

# TODO - do a version of the Tcl multithreading test using FLTK and C++ threading
find_package(FLTK)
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

# Local Variables:
# tab-width: 8
# mode: cmake
# indent-tabs-mode: t
# End:
# ex: shiftwidth=2 tabstop=8
