# Builds a small program against an installed data_cube package.
cmake_minimum_required(VERSION 3.26)
project(data_cube_consumer LANGUAGES CXX)
find_package(data_cube CONFIG REQUIRED)
add_executable(consumer consumer.cc)
target_link_libraries(consumer PRIVATE data_cube::lib_data_cube)
enable_testing()
add_test(NAME consumer COMMAND consumer)
