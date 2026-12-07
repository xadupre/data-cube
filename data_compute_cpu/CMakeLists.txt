cmake_minimum_required(VERSION 3.26)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  project(data_compute_cpu LANGUAGES CXX)
  set(_standalone ON)
endif()
include(GNUInstallDirs)

option(DATA_COMPUTE_CPU_BUILD_TESTS "Build standalone CPU kernel tests." ${_standalone})
option(DATA_COMPUTE_CPU_ENABLE_AVX "Build runtime-dispatched x86 AVX kernels." ON)

add_library(data_compute_cpu STATIC src/moments.cc)
add_library(data_compute_cpu::data_compute_cpu ALIAS data_compute_cpu)
target_compile_features(data_compute_cpu PUBLIC cxx_std_20)
target_include_directories(data_compute_cpu PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
set_target_properties(data_compute_cpu PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(DATA_COMPUTE_CPU_ENABLE_AVX AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|MSVC")
  target_sources(data_compute_cpu PRIVATE src/moments_avx.cc)
  target_compile_definitions(data_compute_cpu PRIVATE DATA_COMPUTE_CPU_ENABLE_AVX)
  set_source_files_properties(src/moments_avx.cc PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
  # Disabling FMA in the target attribute conflicts with FMA-enabled baselines.
  if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set_source_files_properties(src/moments_avx.cc PROPERTIES COMPILE_OPTIONS "/clang:-ffp-contract=off")
  elseif(NOT MSVC)
    set_source_files_properties(src/moments_avx.cc PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
  endif()
endif()

if(DATA_COMPUTE_CPU_BUILD_TESTS OR DATA_CUBE_BUILD_TESTS)
  enable_testing()
  add_executable(test_data_compute_cpu tests/test_moments.cc)
  target_link_libraries(test_data_compute_cpu PRIVATE data_compute_cpu)
  add_test(NAME data_compute_cpu.moments COMMAND test_data_compute_cpu)
endif()
