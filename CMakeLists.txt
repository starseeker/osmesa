# Minimum required version of CMake
cmake_minimum_required(VERSION 3.18)

# Set CMake project name
project(OSMESA)

include(CheckCXXCompilerFlag)
check_cxx_compiler_flag(-O2 O2_COMPILER_FLAG)
check_cxx_compiler_flag(-O3 O3_COMPILER_FLAG)
option(OSMESA_FAST "Use faster math (with reduced consistency cross platform)" ON)
option(OSMESA_ENABLE_SHADER_JIT
  "Build the optional experimental C/DynASM shader backend" OFF)

find_package(Threads REQUIRED)
if (WIN32)
  add_definitions(-DWIN32_THREADS)
elseif (CMAKE_USE_PTHREADS_INIT)
  add_definitions(-DPTHREADS)
endif ()

include(CheckLibraryExists)
check_library_exists(m cos "" HAVE_M_LIBRARY)
if (HAVE_M_LIBRARY)
  set(M_LIBRARY m)
endif (HAVE_M_LIBRARY)

# The point is to be separate from system OpenGL, so define the mangling
# headers to produce mgl prefixing by default.  The glew example doesn't like
# the mangling, so to build glew you must disable this option.
option(OSMESA_NAME_MANGLING "Use OpenGL name prefixing to avoid conflicts.  (Note - incompatible with glew example.)" ON)
if (OSMESA_NAME_MANGLING)
  add_definitions(-DUSE_MGL_NAMESPACE)
endif ()

# The primary libosmesa library
if (OSMESA_ENABLE_SHADER_JIT)
  include(cmake/OSMesaShaderJit.cmake)
endif ()
add_subdirectory(src)
add_subdirectory(include)

# For testing purposes, the build defines a number
# of (relatively) self-contained OpenGL examples.
# These are very much optional - in case a distribution
# does not wish to include them, allow for the examples
# directory to have been removed
if (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/examples)
  option(OSMESA_BUILD_EXAMPLES "Build example programs" ON)
  if (OSMESA_BUILD_EXAMPLES)
    enable_testing()
    add_subdirectory(examples)
  endif (OSMESA_BUILD_EXAMPLES)
endif (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/examples)

# Local Variables:
# tab-width: 8
# mode: cmake
# indent-tabs-mode: t
# End:
# ex: shiftwidth=2 tabstop=8
