cmake_minimum_required(VERSION 3.25)
project(asryx LANGUAGES CXX)

set(BACKEND cpu CACHE STRING "Inference backend: cpu, cuda or vulkan")
set_property(CACHE BACKEND PROPERTY STRINGS cpu cuda vulkan)
option(BUILD_TESTS "Build the unit tests" OFF)

if(NOT BACKEND MATCHES "^(cpu|cuda|vulkan)$")
  message(FATAL_ERROR "unsupported BACKEND '${BACKEND}', expected cpu, cuda or vulkan")
endif()
string(TOUPPER "${BACKEND}" BACKEND_NAME)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(Warnings)
include(Hardening)
include(Sanitizers)

find_program(CCACHE_PATH ccache)
if(CCACHE_PATH)
  # ccache can't tell which cpu -march=native means, so a cache from another machine crashes here
  execute_process(
    COMMAND "${CMAKE_CXX_COMPILER}" -march=native -dM -E -x c++ /dev/null
    OUTPUT_VARIABLE CPU_FEATURES COMMAND_ERROR_IS_FATAL ANY
  )
  string(SHA256 CPU_ID "${CPU_FEATURES}")
  set(LAUNCHER "${CMAKE_COMMAND}" -E env "CCACHE_NAMESPACE=${CPU_ID}" "${CCACHE_PATH}")
  set(CMAKE_C_COMPILER_LAUNCHER ${LAUNCHER})
  set(CMAKE_CXX_COMPILER_LAUNCHER ${LAUNCHER})
endif()

# ./package/setup puts every pinned dependency here
set(DEPS_DIR "$ENV{HOME}/.local/share/osyx/asryx/deps")
find_package(ryx CONFIG QUIET HINTS "${DEPS_DIR}/ryx/install")
if(NOT ryx_FOUND OR NOT EXISTS "${DEPS_DIR}/whisper.cpp/CMakeLists.txt")
  message(FATAL_ERROR "missing dependencies in ${DEPS_DIR}, run ./package/setup first")
endif()

# forced, so switching BACKEND in an existing build directory takes effect
foreach(gpu CUDA VULKAN)
  if(BACKEND_NAME STREQUAL gpu)
    set(GGML_${gpu} ON CACHE BOOL "" FORCE)
  else()
    set(GGML_${gpu} OFF CACHE BOOL "" FORCE)
  endif()
endforeach()
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(WHISPER_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
add_subdirectory("${DEPS_DIR}/whisper.cpp" "${CMAKE_BINARY_DIR}/whisper.cpp" EXCLUDE_FROM_ALL)

find_program(MOLD_PATH mold)
if(MOLD_PATH)
  add_link_options(-fuse-ld=mold)
endif()

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/*.[ch]pp")
list(REMOVE_ITEM SOURCES "${PROJECT_SOURCE_DIR}/src/main.cpp")
add_library(asryx_core OBJECT ${SOURCES})
target_include_directories(asryx_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_definitions(asryx_core PRIVATE ASRYX_BACKEND_${BACKEND_NAME}=1)
target_link_libraries(asryx_core PUBLIC ryx::ryx whisper)

add_executable(asryx "${PROJECT_SOURCE_DIR}/src/main.cpp")
target_link_libraries(asryx PRIVATE asryx_core)
target_link_options(asryx PRIVATE -Wl,--gc-sections $<$<CONFIG:Release>:-s>)

foreach(target asryx_core asryx)
  target_compile_options(
    ${target}
    PRIVATE -march=native -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections
  )
  set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
  enable_warnings(${target})
  enable_hardening(${target})
  enable_sanitizers(${target})
endforeach()

if(BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests/unit)
endif()
