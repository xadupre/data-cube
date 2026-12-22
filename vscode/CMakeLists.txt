cmake_minimum_required(VERSION 3.26)
project(data_cube_viewer LANGUAGES CXX)

if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The addon links the C++ core of this repository, without the Python extension.
set(DATA_CUBE_BUILD_PYTHON OFF CACHE BOOL "" FORCE)
set(DATA_CUBE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(DATA_CUBE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/.." data_cube EXCLUDE_FROM_ALL)

add_library(data_cube_viewer SHARED native/addon.cc ${CMAKE_JS_SRC})
target_compile_features(data_cube_viewer PRIVATE cxx_std_20)
target_compile_definitions(data_cube_viewer PRIVATE NAPI_VERSION=8 NAPI_CPP_EXCEPTIONS)
target_include_directories(data_cube_viewer PRIVATE ${CMAKE_JS_INC}
  "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/node-addon-api")
target_link_libraries(data_cube_viewer PRIVATE lib_data_cube ${CMAKE_JS_LIB})
set(_output "${CMAKE_CURRENT_SOURCE_DIR}/dist/native")
set_target_properties(data_cube_viewer PROPERTIES
  PREFIX ""
  SUFFIX ".node"
  LIBRARY_OUTPUT_DIRECTORY "${_output}"
  LIBRARY_OUTPUT_DIRECTORY_RELEASE "${_output}"
  RUNTIME_OUTPUT_DIRECTORY "${_output}"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_output}"
)
if(MSVC)
  target_compile_options(data_cube_viewer PRIVATE /EHsc /W4)
  if(CMAKE_JS_NODELIB_DEF AND CMAKE_JS_NODELIB_TARGET)
    execute_process(
      COMMAND "${CMAKE_AR}" "/def:${CMAKE_JS_NODELIB_DEF}" "/out:${CMAKE_JS_NODELIB_TARGET}"
        ${CMAKE_STATIC_LINKER_FLAGS}
      COMMAND_ERROR_IS_FATAL ANY
    )
  endif()
else()
  target_compile_options(data_cube_viewer PRIVATE -Wall -Wextra -Werror)
endif()
