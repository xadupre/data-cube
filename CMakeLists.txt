cmake_minimum_required(VERSION 3.26)

# Defaults to a Release build when no build type is specified.
get_property(_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _is_multi_config AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING
      "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

project(data_cube VERSION 0.1.1 LANGUAGES C CXX)

set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(DATA_CUBE_BUILD_TESTS "Build C++ unit tests." OFF)
option(DATA_CUBE_BUILD_PYTHON "Build the Python extension." ON)
option(DATA_CUBE_PYTHON_STABLE_ABI "Build the Python extension with CPython's stable ABI." ON)
option(DATA_CUBE_INSTALL "Install the C++ library, headers and CMake package." ON)
option(DATA_CUBE_WERROR "Treat compiler warnings as errors." ON)
option(DATA_CUBE_HARDENING "Enable OpenSSF compiler hardening flags." OFF)
option(DATA_CUBE_WITH_EXCEL "Build the Excel (.xlsx) reader, with vendored miniz." ON)
option(DATA_CUBE_WITH_SQLITE "Build the SQLite reader, with vendored SQLite." ON)
option(DATA_CUBE_WITH_PARQUET "Build the Parquet reader, with vendored miniz and zstd." ON)
option(DATA_CUBE_BUILD_FUZZERS
    "Build the libFuzzer harnesses (fuzz/fuzz_*.cc). Requires Clang." OFF)

if(MSVC)
  add_compile_options(/utf-8)
  if(NOT CMAKE_GENERATOR MATCHES "Ninja")
    add_compile_options(/MP)
  endif()
  if(DATA_CUBE_WERROR)
    add_compile_options(/WX)
  endif()
else()
  add_compile_options(-Wall -Wextra)
  if(DATA_CUBE_WERROR)
    add_compile_options(-Werror)
  endif()
endif()

if(DATA_CUBE_HARDENING)
  include(cmake/Hardening.cmake)
endif()

# Re-enables plain warnings for third-party targets compiled in this tree.
function(data_cube_disable_werror)
  if(NOT DATA_CUBE_WERROR)
    return()
  endif()
  foreach(_target IN LISTS ARGN)
    if(NOT TARGET ${_target})
      continue()
    endif()
    get_target_property(_type ${_target} TYPE)
    if(_type STREQUAL "INTERFACE_LIBRARY" OR _type STREQUAL "UTILITY")
      continue()
    endif()
    if(MSVC)
      target_compile_options(${_target} PRIVATE /WX- /W3)
    else()
      target_compile_options(${_target} PRIVATE -Wno-error)
    endif()
  endforeach()
endfunction()

include(GNUInstallDirs)

add_subdirectory(data_compute_cpu)
if(DATA_CUBE_BUILD_TESTS OR DATA_COMPUTE_CPU_BUILD_TESTS)
  enable_testing()
endif()

# Vendored C libraries used by the file readers, see third_party/README.md.
set(DATA_CUBE_THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
if(DATA_CUBE_WITH_SQLITE)
  set(THREADS_PREFER_PTHREAD_FLAG ON)
  find_package(Threads REQUIRED)
endif()

# Compiles the enabled readers and the vendored libraries they need into a target.
function(data_cube_add_readers target)
  set(_sources)
  set(_definitions)
  if(DATA_CUBE_WITH_EXCEL OR DATA_CUBE_WITH_PARQUET)
    list(APPEND _sources "${DATA_CUBE_THIRD_PARTY_DIR}/miniz/miniz.c")
    list(APPEND _definitions MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
    target_include_directories(${target} SYSTEM PRIVATE "${DATA_CUBE_THIRD_PARTY_DIR}/miniz")
  endif()
  if(DATA_CUBE_WITH_EXCEL)
    list(APPEND _definitions DATA_CUBE_WITH_EXCEL)
  endif()
  if(DATA_CUBE_WITH_SQLITE)
    list(APPEND _sources "${DATA_CUBE_THIRD_PARTY_DIR}/sqlite/sqlite3.c")
    list(APPEND _definitions DATA_CUBE_WITH_SQLITE SQLITE_DQS=0 SQLITE_THREADSAFE=2
         SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_OMIT_LOAD_EXTENSION SQLITE_OMIT_SHARED_CACHE)
    target_include_directories(${target} SYSTEM PRIVATE "${DATA_CUBE_THIRD_PARTY_DIR}/sqlite")
    target_link_libraries(${target} PRIVATE Threads::Threads)
  endif()
  if(DATA_CUBE_WITH_PARQUET)
    list(APPEND _sources "${DATA_CUBE_THIRD_PARTY_DIR}/zstd/zstddeclib.c")
    # Empty visibility macros keep the zstd symbols out of the Python extension.
    list(APPEND _definitions DATA_CUBE_WITH_PARQUET ZSTDLIB_VISIBLE= ZSTDERRORLIB_VISIBLE=)
    target_include_directories(${target} SYSTEM PRIVATE "${DATA_CUBE_THIRD_PARTY_DIR}/zstd")
  endif()
  target_sources(${target} PRIVATE ${_sources})
  target_compile_definitions(${target} PRIVATE ${_definitions})
  if(_sources)
    if(MSVC)
      set_source_files_properties(${_sources} PROPERTIES COMPILE_OPTIONS "/W0;/WX-;/sdl-")
    else()
      # The vendored code is neither linted nor checked by UBSan here.
      set_source_files_properties(${_sources} PROPERTIES
        COMPILE_OPTIONS "-w;-fvisibility=hidden;-fno-sanitize=undefined")
    endif()
  endif()
endfunction()

# C++ library.
set(DATA_CUBE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data_cube")
file(GLOB DATA_CUBE_CORE_HEADERS CONFIGURE_DEPENDS "${DATA_CUBE_SOURCE_DIR}/cube_core/*.h")
file(GLOB DATA_CUBE_CORE_SOURCES CONFIGURE_DEPENDS "${DATA_CUBE_SOURCE_DIR}/cube_core/*.cc")

add_library(lib_data_cube STATIC ${DATA_CUBE_CORE_HEADERS} ${DATA_CUBE_CORE_SOURCES})
add_library(data_cube::lib_data_cube ALIAS lib_data_cube)
target_link_libraries(lib_data_cube PRIVATE data_compute_cpu)
data_cube_add_readers(lib_data_cube)
target_include_directories(lib_data_cube PUBLIC
  $<BUILD_INTERFACE:${DATA_CUBE_SOURCE_DIR}>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/data_cube>)
target_compile_features(lib_data_cube PUBLIC cxx_std_20)
set_target_properties(lib_data_cube PROPERTIES OUTPUT_NAME data_cube)

# Python extension.
if(DATA_CUBE_BUILD_PYTHON)
  set(python_dev_component Development.Module)
  if(DATA_CUBE_PYTHON_STABLE_ABI)
    if(DEFINED SKBUILD_SABI_COMPONENT)
      # scikit-build-core requests the stable ABI exactly when the wheel is abi3.
      list(APPEND python_dev_component ${SKBUILD_SABI_COMPONENT})
    else()
      find_package(Python 3.12 REQUIRED COMPONENTS Interpreter)
      execute_process(
        COMMAND "${Python_EXECUTABLE}" -c
                "import sysconfig; print(sysconfig.get_config_var('Py_GIL_DISABLED') or 0)"
        OUTPUT_VARIABLE python_gil_disabled
        OUTPUT_STRIP_TRAILING_WHITESPACE)
      if(NOT python_gil_disabled)
        # Free-threaded CPython has no stable ABI.
        list(APPEND python_dev_component Development.SABIModule)
      endif()
    endif()
  endif()
  find_package(Python 3.12 REQUIRED COMPONENTS Interpreter ${python_dev_component})

  execute_process(
    COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE NB_DIR)
  list(APPEND CMAKE_PREFIX_PATH "${NB_DIR}")
  find_package(nanobind CONFIG REQUIRED)

  set(_data_cube_nanobind_abi)
  if(DATA_CUBE_PYTHON_STABLE_ABI)
    # nanobind silently drops the flag when the interpreter does not support it.
    list(APPEND _data_cube_nanobind_abi STABLE_ABI)
  endif()
  nanobind_add_module(_cubepy ${_data_cube_nanobind_abi} NB_STATIC
      "${DATA_CUBE_SOURCE_DIR}/cube_py/cube_py.cc")
  target_link_libraries(_cubepy PRIVATE lib_data_cube)
  foreach(_target IN ITEMS nanobind-static nanobind-static-abi3 nanobind-static-ft)
    data_cube_disable_werror(${_target})
  endforeach()
  install(TARGETS _cubepy LIBRARY DESTINATION data_cube/cube_py)
endif()

# C++ unit tests.
# libFuzzer harnesses, every fuzz/fuzz_<name>.cc defines LLVMFuzzerTestOneInput.
# fuzz/make_seed_corpus.cc is a plain executable writing seed inputs.
if(DATA_CUBE_BUILD_FUZZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
      "DATA_CUBE_BUILD_FUZZERS=ON requires Clang (compiler is '${CMAKE_CXX_COMPILER_ID}').")
  endif()
  set(DATA_CUBE_FUZZER_SANITIZERS "address" CACHE STRING
      "Comma-separated sanitizer list for the fuzz harnesses (in addition to 'fuzzer').")
  add_library(lib_data_cube_fuzz STATIC ${DATA_CUBE_CORE_HEADERS} ${DATA_CUBE_CORE_SOURCES})
  target_link_libraries(lib_data_cube_fuzz PRIVATE data_compute_cpu)
  data_cube_add_readers(lib_data_cube_fuzz)
  target_include_directories(lib_data_cube_fuzz PUBLIC "${DATA_CUBE_SOURCE_DIR}")
  target_compile_features(lib_data_cube_fuzz PUBLIC cxx_std_20)
  target_compile_options(lib_data_cube_fuzz PRIVATE
      "-fsanitize=fuzzer-no-link,${DATA_CUBE_FUZZER_SANITIZERS}")
  file(GLOB DATA_CUBE_FUZZ_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/fuzz/fuzz_*.cc")
  foreach(fuzz_source IN LISTS DATA_CUBE_FUZZ_SOURCES)
    get_filename_component(fuzz_target "${fuzz_source}" NAME_WE)
    if((fuzz_target STREQUAL "fuzz_read_excel" AND NOT DATA_CUBE_WITH_EXCEL) OR
       (fuzz_target STREQUAL "fuzz_read_parquet" AND NOT DATA_CUBE_WITH_PARQUET))
      continue()
    endif()
    add_executable(${fuzz_target} "${fuzz_source}")
    target_link_libraries(${fuzz_target} PRIVATE lib_data_cube_fuzz)
    target_compile_definitions(${fuzz_target} PRIVATE
        $<TARGET_PROPERTY:lib_data_cube_fuzz,COMPILE_DEFINITIONS>)
    target_include_directories(${fuzz_target} SYSTEM PRIVATE
        "${DATA_CUBE_THIRD_PARTY_DIR}/miniz")
    target_compile_options(${fuzz_target} PRIVATE
        "-fsanitize=fuzzer-no-link,${DATA_CUBE_FUZZER_SANITIZERS}")
    target_link_options(${fuzz_target} PRIVATE "-fsanitize=fuzzer,${DATA_CUBE_FUZZER_SANITIZERS}")
  endforeach()
  add_executable(make_seed_corpus "${CMAKE_CURRENT_SOURCE_DIR}/fuzz/make_seed_corpus.cc")
endif()

if(DATA_CUBE_BUILD_TESTS)
  if(NOT TARGET GTest::gtest_main)
    find_package(GTest QUIET)
    if(NOT GTest_FOUND)
      include(FetchContent)
      FetchContent_Declare(
          googletest
          GIT_REPOSITORY https://github.com/google/googletest.git
          GIT_TAG v1.17.0)
      set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
      set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
      set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
      FetchContent_MakeAvailable(googletest)
      data_cube_disable_werror(gtest gtest_main)
    endif()
  endif()
  include(GoogleTest)
  file(GLOB DATA_CUBE_TEST_SOURCES CONFIGURE_DEPENDS
      "${CMAKE_CURRENT_SOURCE_DIR}/unittests/cc/test_*.cc")
  add_executable(test_data_cube ${DATA_CUBE_TEST_SOURCES})
  target_link_libraries(test_data_cube PRIVATE lib_data_cube GTest::gtest_main)
  target_compile_definitions(test_data_cube PRIVATE
      DATA_CUBE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/unittests/data"
      # The tests create workbooks and databases with the vendored libraries.
      $<TARGET_PROPERTY:lib_data_cube,COMPILE_DEFINITIONS>)
  target_include_directories(test_data_cube SYSTEM PRIVATE
      "${DATA_CUBE_THIRD_PARTY_DIR}/miniz" "${DATA_CUBE_THIRD_PARTY_DIR}/sqlite")
  gtest_discover_tests(test_data_cube DISCOVERY_TIMEOUT 120 DISCOVERY_MODE PRE_TEST)
endif()

# Installation of the C++ library.
if(DATA_CUBE_INSTALL)
  include(CMakePackageConfigHelpers)
  install(TARGETS lib_data_cube data_compute_cpu
    EXPORT data_cubeTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${DATA_CUBE_CORE_HEADERS}
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/data_cube/cube_core)
  install(DIRECTORY data_compute_cpu/include/data_compute_cpu
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(EXPORT data_cubeTargets
    FILE data_cubeTargets.cmake
    NAMESPACE data_cube::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/data_cube)
  configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/data_cubeConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/data_cubeConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/data_cube)
  write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/data_cubeConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)
  install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/data_cubeConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/data_cubeConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/data_cube)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/data_cube)
  foreach(_library IN ITEMS miniz sqlite zstd)
    install(FILES "${DATA_CUBE_THIRD_PARTY_DIR}/${_library}/LICENSE"
      DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/data_cube/${_library})
  endforeach()
endif()
