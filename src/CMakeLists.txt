include_directories(
  ${CMAKE_CURRENT_SOURCE_DIR}/../include
  ${CMAKE_CURRENT_SOURCE_DIR}/main
  ${CMAKE_CURRENT_SOURCE_DIR}/glapi
  ${CMAKE_CURRENT_SOURCE_DIR}/shader
  ${CMAKE_CURRENT_SOURCE_DIR}/drivers/common
  ${CMAKE_CURRENT_SOURCE_DIR}/tnl
  ${CMAKE_CURRENT_SOURCE_DIR}/swrast
  ${CMAKE_CURRENT_SOURCE_DIR}/swrast_setup
  ${CMAKE_CURRENT_SOURCE_DIR}/shader/grammar
  ${CMAKE_CURRENT_SOURCE_DIR}/shader/slang
  ${CMAKE_CURRENT_SOURCE_DIR}/fxaa
  ${CMAKE_CURRENT_SOURCE_DIR}
  )

set(osmesa_srcs
  drivers/common/driverfuncs.c
  drivers/osmesa/osmesa.c
  fxaa/fxaa_cpu.c
  glapi/glapi.c
  glapi/glthread.c
  main/accum.c
  main/api_arrayelt.c
  main/api_loopback.c
  main/api_noop.c
  main/api_validate.c
  main/arrayobj.c
  main/attrib.c
  main/blend.c
  main/bufferobj.c
  main/buffers.c
  main/clip.c
  main/color.c
  main/colortab.c
  main/context.c
  main/convolve.c
  main/debug.c
  main/depth.c
  main/depthstencil.c
  main/dispatch.c
  main/dlist.c
  main/drawpix.c
  main/enable.c
  main/enums.c
  main/eval.c
  main/extensions.c
  main/fbobject.c
  main/feedback.c
  main/fog.c
  main/framebuffer.c
  main/get.c
  main/getstring.c
  main/hash.c
  main/hint.c
  main/histogram.c
  main/image.c
  main/imports.c
  main/light.c
  main/lines.c
  main/matrix.c
  main/mipmap.c
  main/pixel.c
  main/points.c
  main/polygon.c
  main/queryobj.c
  main/rastpos.c
  main/rbadaptors.c
  main/renderbuffer.c
  main/shaders.c
  main/state.c
  main/stencil.c
  main/texcompress.c
  main/texcompress_fxt1.c
  main/texcompress_s3tc.c
  main/texenvprogram.c
  main/texformat.c
  main/teximage.c
  main/texobj.c
  main/texrender.c
  main/texstate.c
  main/texstore.c
  main/varray.c
  main/vtxfmt.c
  math/m_debug_clip.c
  math/m_debug_norm.c
  math/m_debug_xform.c
  math/m_eval.c
  math/m_matrix.c
  math/m_translate.c
  math/m_vector.c
  math/m_xform.c
  shader/arbprogparse.c
  shader/arbprogram.c
  shader/atifragshader.c
  shader/grammar/grammar_mesa.c
  shader/nvfragparse.c
  shader/nvprogram.c
  shader/nvvertparse.c
  shader/prog_instruction.c
  shader/prog_kernel.c
  shader/prog_kernel_cache.c
  shader/prog_kernel_jit.c
  shader/prog_parameter.c
  shader/prog_print.c
  shader/prog_statevars.c
  shader/program.c
  shader/programopt.c
  shader/shader_api.c
  shader/slang/slang_builtin.c
  shader/slang/slang_codegen.c
  shader/slang/slang_compile.c
  shader/slang/slang_compile_function.c
  shader/slang/slang_compile_operation.c
  shader/slang/slang_compile_struct.c
  shader/slang/slang_compile_variable.c
  shader/slang/slang_emit.c
  shader/slang/slang_ir.c
  shader/slang/slang_label.c
  shader/slang/slang_library_noise.c
  shader/slang/slang_link.c
  shader/slang/slang_log.c
  shader/slang/slang_mem.c
  shader/slang/slang_preprocess.c
  shader/slang/slang_print.c
  shader/slang/slang_simplify.c
  shader/slang/slang_storage.c
  shader/slang/slang_typeinfo.c
  shader/slang/slang_utility.c
  shader/slang/slang_vartable.c
  swrast/s_aaline.c
  swrast/s_aatriangle.c
  swrast/s_accum.c
  swrast/s_alpha.c
  swrast/s_atifragshader.c
  swrast/s_bitmap.c
  swrast/s_blend.c
  swrast/s_blit.c
  swrast/s_buffers.c
  swrast/s_context.c
  swrast/s_copypix.c
  swrast/s_depth.c
  swrast/s_drawpix.c
  swrast/s_feedback.c
  swrast/s_fog.c
  swrast/s_fragprog.c
  swrast/s_imaging.c
  swrast/s_lines.c
  swrast/s_logic.c
  swrast/s_masking.c
  swrast/s_points.c
  swrast/s_readpix.c
  swrast/s_span.c
  swrast/s_stencil.c
  swrast/s_texcombine.c
  swrast/s_texfilter.c
  swrast/s_texstore.c
  swrast/s_triangle.c
  swrast/s_zoom.c
  swrast_setup/ss_context.c
  swrast_setup/ss_triangle.c
  tnl/t_context.c
  tnl/t_draw.c
  tnl/t_pipeline.c
  tnl/t_vb_cull.c
  tnl/t_vb_fog.c
  tnl/t_vb_light.c
  tnl/t_vb_normals.c
  tnl/t_vb_points.c
  tnl/t_vb_program.c
  tnl/t_vb_render.c
  tnl/t_vb_texgen.c
  tnl/t_vb_texmat.c
  tnl/t_vb_vertex.c
  tnl/t_vertex.c
  tnl/t_vertex_generic.c
  tnl/t_vp_build.c
  vbo/vbo_context.c
  vbo/vbo_exec.c
  vbo/vbo_exec_api.c
  vbo/vbo_exec_array.c
  vbo/vbo_exec_draw.c
  vbo/vbo_exec_eval.c
  vbo/vbo_rebase.c
  vbo/vbo_save.c
  vbo/vbo_save_api.c
  vbo/vbo_save_draw.c
  vbo/vbo_save_loopback.c
  vbo/vbo_split.c
  vbo/vbo_split_copy.c
  vbo/vbo_split_inplace.c
  # Compile the interpreter independently and after shared rendering code.
  # Its large dispatch loops otherwise couple shader changes to unrelated
  # compiler decisions and the placement of hot raster functions.
  shader/prog_execute.c
  shader/prog_vertex_transform.c
  swrast/s_raster.c
  # Keep bounded shader coverage admission independent and after classic
  # code, without changing the existing context or raster unity batches.
  swrast/s_shorttri.c
  # Isolate packed geometry changes from classic triangle compilation.
  swrast/s_geometry.c
  )

add_library(osmesa SHARED ${osmesa_srcs})
if (OSMESA_ENABLE_SHADER_JIT)
  target_compile_definitions(osmesa PRIVATE OSMESA_ENABLE_SHADER_JIT)
  osmesa_use_shader_codegen(osmesa)
endif ()
set_target_properties(osmesa PROPERTIES UNITY_BUILD ON)
# grammar_mesa.c must not be merged into a unity batch because it directly
# #includes grammar.c (a non-compiled .c file).  Files that use heavy
# X-macro / template-header patterns also need isolation so that the macro
# sequences defined before each template #include do not bleed across
# translation-unit boundaries inside a batch.
set_source_files_properties(
  shader/grammar/grammar_mesa.c
  shader/prog_kernel_jit.c
  shader/prog_execute.c
  shader/prog_vertex_transform.c
  drivers/osmesa/osmesa.c
  math/m_translate.c
  math/m_xform.c
  swrast/s_shorttri.c
  swrast/s_geometry.c
  swrast/s_triangle.c
  swrast/s_points.c
  swrast/s_lines.c
  swrast/s_aaline.c
  swrast/s_aatriangle.c
  swrast_setup/ss_triangle.c
  main/texformat.c
  main/vtxfmt.c
  main/dispatch.c
  glapi/glapi.c
  vbo/vbo_exec_api.c
  vbo/vbo_save_api.c
  PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)
target_link_libraries(osmesa ${M_LIBRARY} Threads::Threads)
install(TARGETS osmesa
  RUNTIME DESTINATION ${BIN_DIR}
  LIBRARY DESTINATION ${LIB_DIR}
  ARCHIVE DESTINATION ${LIB_DIR})
set_property(TARGET osmesa APPEND PROPERTY COMPILE_DEFINITIONS "UTIL_ARCH_LITTLE_ENDIAN=1")
set_property(TARGET osmesa APPEND PROPERTY COMPILE_DEFINITIONS "LIBRARYBUILD")
set_property(TARGET osmesa APPEND PROPERTY COMPILE_DEFINITIONS "GL_DLL_EXPORTS")
set_property(TARGET osmesa APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS "GL_DLL_IMPORTS")
if (MSVC)
  # The library has portable formatting/string wrappers whose APIs predate
  # Microsoft's checked-CRT alternatives.  Keep their cross-platform
  # behavior without treating the CRT deprecation notices as build errors.
  target_compile_definitions(osmesa PRIVATE _CRT_SECURE_NO_WARNINGS)
endif ()
if (OSMESA_FAST AND O3_COMPILER_FLAG)
  target_compile_options(osmesa PRIVATE "-O3")
elseif (O2_COMPILER_FLAG)
  target_compile_options(osmesa PRIVATE "-O2")
endif ()

include(CheckCCompilerFlag)
check_c_compiler_flag(-Werror=c++-compat HAVE_CXX_COMPAT_FLAG)
if (HAVE_CXX_COMPAT_FLAG)
  target_compile_options(osmesa PRIVATE "-Werror=c++-compat")
endif (HAVE_CXX_COMPAT_FLAG)
# MSVC accepts the -Wall spelling, but interprets it as /Wall.  That enables
# several thousand diagnostics about padding, generated/template code, and
# other implementation details that are not enabled by the normal MSVC
# warning level.  Keep these GNU/Clang warnings enabled without turning the
# Windows build into a warning flood.
if (NOT MSVC)
  check_c_compiler_flag(-Wall HAVE_WALL_FLAG)
  if (HAVE_WALL_FLAG)
    target_compile_options(osmesa PRIVATE "-Wall")
  endif (HAVE_WALL_FLAG)
  check_c_compiler_flag(-Wsign-compare HAVE_WSIGN_COMPARE_FLAG)
  if (HAVE_WSIGN_COMPARE_FLAG)
    target_compile_options(osmesa PRIVATE "-Wsign-compare")
  endif (HAVE_WSIGN_COMPARE_FLAG)
endif ()
check_c_compiler_flag(-fvisibility=hidden HAVE_VISIBILITY_HIDDEN_FLAG)
if (HAVE_VISIBILITY_HIDDEN_FLAG)
  target_compile_options(osmesa PRIVATE "-fvisibility=hidden")
endif (HAVE_VISIBILITY_HIDDEN_FLAG)

# Local Variables:
# tab-width: 8
# mode: cmake
# indent-tabs-mode: t
# End:
# ex: shiftwidth=2 tabstop=8
