# Standalone C++ example: builds a benchmark report with the data_cube C++ library.
#
# Install data_cube first, from the repository root:
#
#   cmake -S . -B build/install-lib -DCMAKE_BUILD_TYPE=Release \
#         -DDATA_CUBE_BUILD_PYTHON=OFF -DCMAKE_INSTALL_PREFIX=<prefix>
#   cmake --build build/install-lib --parallel
#   cmake --install build/install-lib
#
# Then build and run this example:
#
#   cmake -S examples/benchmark_report -B build/examples/benchmark_report \
#         -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<prefix>
#   cmake --build build/examples/benchmark_report
#   ./build/examples/benchmark_report/benchmark_report

cmake_minimum_required(VERSION 3.26)
project(benchmark_report LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(data_cube CONFIG REQUIRED)

add_executable(benchmark_report main.cc)
target_link_libraries(benchmark_report PRIVATE data_cube::lib_data_cube)
target_compile_definitions(benchmark_report
  PRIVATE DATA_CUBE_EXAMPLE_CSV="${CMAKE_CURRENT_SOURCE_DIR}/data.csv")

enable_testing()
add_test(NAME benchmark_report COMMAND benchmark_report)
