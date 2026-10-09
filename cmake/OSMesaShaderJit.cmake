# DynASM runs on the build host. Its generated header belongs exclusively
# to the build tree and must precede compilation of either backend target.
set(OSMESA_MINILUA_EXECUTABLE "" CACHE FILEPATH
  "Host-runnable minilua for DynASM (optional for native builds)")

if (OSMESA_MINILUA_EXECUTABLE)
  if (NOT EXISTS "${OSMESA_MINILUA_EXECUTABLE}")
    message(FATAL_ERROR
      "OSMESA_MINILUA_EXECUTABLE does not exist: ${OSMESA_MINILUA_EXECUTABLE}")
  endif ()
  set(_osmesa_minilua_command "${OSMESA_MINILUA_EXECUTABLE}")
  set(_osmesa_minilua_dependency "${OSMESA_MINILUA_EXECUTABLE}")
else ()
  if (CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    message(FATAL_ERROR
      "DynASM requires a build-host executable. Build the vendored minilua "
      "with a host C compiler and set OSMESA_MINILUA_EXECUTABLE to its path, "
      "or configure CMAKE_CROSSCOMPILING_EMULATOR. See src/shader/dynasm/README.")
  endif ()
  add_executable(osmesa_minilua EXCLUDE_FROM_ALL
    "${CMAKE_CURRENT_SOURCE_DIR}/src/shader/dynasm/minilua.c")
  target_link_libraries(osmesa_minilua PRIVATE ${M_LIBRARY})
  if (MSVC)
    target_compile_definitions(osmesa_minilua PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif ()
  # Use the target name as COMMAND so CMake can prepend a configured
  # cross-compilation emulator. TARGET_FILE alone would bypass that step.
  set(_osmesa_minilua_command osmesa_minilua)
  set(_osmesa_minilua_dependency osmesa_minilua)
endif ()

set(OSMESA_SHADER_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/shader-generated")
set(_osmesa_shader_source "${CMAKE_CURRENT_SOURCE_DIR}/src/shader")
set(_osmesa_shader_header "${OSMESA_SHADER_GENERATED_DIR}/prog_kernel_x64.h")
add_custom_command(
  OUTPUT "${_osmesa_shader_header}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${OSMESA_SHADER_GENERATED_DIR}"
  COMMAND ${_osmesa_minilua_command} dynasm/dynasm.lua
    -o "${_osmesa_shader_header}.$<CONFIG>.tmp" prog_kernel_x64.dasc
  # Publish only complete output. Separate temporaries also avoid sharing
  # a partially written file between concurrent multi-config builds.
  COMMAND "${CMAKE_COMMAND}" -E rename
    "${_osmesa_shader_header}.$<CONFIG>.tmp" "${_osmesa_shader_header}"
  DEPENDS ${_osmesa_minilua_dependency}
    "${_osmesa_shader_source}/prog_kernel_x64.dasc"
    "${_osmesa_shader_source}/dynasm/dynasm.lua"
    "${_osmesa_shader_source}/dynasm/dasm_x64.lua"
    "${_osmesa_shader_source}/dynasm/dasm_x86.lua"
  WORKING_DIRECTORY "${_osmesa_shader_source}"
  COMMENT "Generating the x64 shader emitter with vendored DynASM"
  VERBATIM)
add_custom_target(osmesa_shader_codegen DEPENDS "${_osmesa_shader_header}")

function(osmesa_use_shader_codegen target)
  add_dependencies(${target} osmesa_shader_codegen)
  target_include_directories(${target} PRIVATE "${OSMESA_SHADER_GENERATED_DIR}")
endfunction()
