# Standalone C++ example: reduces a cube like the viewer does with the data_cube C++ library.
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
#   cmake -S examples/reduce_cube -B build/examples/reduce_cube \
#         -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<prefix>
#   cmake --build build/examples/reduce_cube
#   ./build/examples/reduce_cube/reduce_cube

cmake_minimum_required(VERSION 3.26)
project(reduce_cube LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(data_cube CONFIG REQUIRED)

add_executable(reduce_cube main.cc)
target_link_libraries(reduce_cube PRIVATE data_cube::lib_data_cube)

enable_testing()
add_test(NAME reduce_cube COMMAND reduce_cube)
add_test(NAME reduce_cube_csv COMMAND reduce_cube "${CMAKE_CURRENT_SOURCE_DIR}/data.csv")
# The mean over the devices of the sums over the models, for every date.
set_tests_properties(reduce_cube_csv PROPERTIES
    PASS_REGULAR_EXPRESSION "285\\.0.*255\\.0.*170\\.0.*130\\.0")
