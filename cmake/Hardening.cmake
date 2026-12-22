# Hardening.cmake
#
# Applies the "recommended" baseline of the OpenSSF Compiler Options Hardening
# Guide for C and C++ to every target defined after this file is included
# (https://best.openssf.org/Compiler-Hardening-Guides/Compiler-Options-Hardening-Guide-for-C-and-C++.html).
# Every flag is probed and silently skipped when the toolchain does not support it.

include_guard(GLOBAL)
include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)

function(_data_cube_add_compile_flag flag)
  string(MAKE_C_IDENTIFIER "DATA_CUBE_HARDENING_CXX_${flag}" cache_var)
  check_cxx_compiler_flag("${flag}" ${cache_var})
  if(${cache_var})
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:${flag}>)
  endif()
endfunction()

function(_data_cube_add_link_flag flag)
  string(MAKE_C_IDENTIFIER "DATA_CUBE_HARDENING_LD_${flag}" cache_var)
  check_linker_flag(CXX "${flag}" ${cache_var})
  if(${cache_var})
    add_link_options(${flag})
  endif()
endfunction()

# Same as _data_cube_add_link_flag but only for executables.
function(_data_cube_add_exe_link_flag flag)
  string(MAKE_C_IDENTIFIER "DATA_CUBE_HARDENING_LD_${flag}" cache_var)
  check_linker_flag(CXX "${flag}" ${cache_var})
  if(${cache_var})
    add_link_options("$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,EXECUTABLE>:${flag}>")
  endif()
endfunction()

if(MSVC)
  foreach(flag IN ITEMS /sdl /GS /guard:cf)
    _data_cube_add_compile_flag(${flag})
  endforeach()
  foreach(flag IN ITEMS /guard:cf /DYNAMICBASE /NXCOMPAT)
    _data_cube_add_link_flag(${flag})
  endforeach()
else()
  foreach(flag IN ITEMS -fstack-protector-strong
                        -fno-delete-null-pointer-checks -fno-strict-overflow
                        -fno-strict-aliasing -ftrivial-auto-var-init=zero)
    _data_cube_add_compile_flag(${flag})
  endforeach()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    _data_cube_add_compile_flag(-fstack-clash-protection)
  endif()
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    _data_cube_add_compile_flag(-fcf-protection=full)
  elseif(NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    # On macOS, use the platform's default branch protection.
    _data_cube_add_compile_flag(-mbranch-protection=standard)
  endif()
  # _FORTIFY_SOURCE requires optimizations.
  add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<CONFIG:Debug>>>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3>")
  add_compile_definitions(_GLIBCXX_ASSERTIONS)
  if(NOT APPLE)
    foreach(flag IN ITEMS -Wl,-z,noexecstack -Wl,-z,relro -Wl,-z,now)
      _data_cube_add_link_flag(${flag})
    endforeach()
    # A shared object marked nodlopen cannot be imported by Python.
    _data_cube_add_exe_link_flag(-Wl,-z,nodlopen)
  endif()
endif()
