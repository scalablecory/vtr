# Windows x86-64 (decision 0210): Clang 20 with the Microsoft ABI, cross-compiling from
# Linux (WSL2) against Microsoft's C++ library and the Windows SDK as Visual Studio's Build
# Tools install them. WSL runs the programs on Windows itself, so tests need no emulator.
#
# Where the headers and import libraries are is this machine's affair, never the tree's:
#   VTR_WINDOWS_VC_ROOT      .../VC/Tools/MSVC/<version>   (cache or environment variable)
#   VTR_WINDOWS_SDK_ROOT     .../Windows Kits/10
#   VTR_WINDOWS_SDK_VERSION  10.0.<build>.0
# Unset, the newest of each under a mounted Windows drive (/mnt/<letter>) is taken. That
# file system ignores case, as the SDK's headers need; a copy on one that does not needs a
# case overlay (`-ivfsoverlay`), which this file does not make.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES
  VTR_WINDOWS_VC_ROOT VTR_WINDOWS_SDK_ROOT VTR_WINDOWS_SDK_VERSION VTR_WINDOWS_PLUGIN)

# vtr_windows_find(VAR GLOB...): VAR from the cache, the environment, or the newest match.
function(vtr_windows_find var)
  if(${var})
    return()
  endif()
  if(DEFINED ENV{${var}})
    set(found "$ENV{${var}}")
  else()
    file(GLOB matches LIST_DIRECTORIES true ${ARGN})
    list(SORT matches COMPARE NATURAL ORDER DESCENDING)
    list(POP_FRONT matches found)
  endif()
  if(NOT found)
    message(FATAL_ERROR "${var}: not found under a mounted Windows drive. Install Visual "
      "Studio's Build Tools with the Windows SDK, or set ${var} (${CMAKE_CURRENT_LIST_FILE})")
  endif()
  set(${var} "${found}" CACHE PATH "Windows toolchain (decision 0210)" FORCE)
endfunction()
vtr_windows_find(VTR_WINDOWS_VC_ROOT
  "/mnt/?/Program Files*/Microsoft Visual Studio/*/*/VC/Tools/MSVC/*")
vtr_windows_find(VTR_WINDOWS_SDK_ROOT "/mnt/?/Program Files*/Windows Kits/10")
if(NOT VTR_WINDOWS_SDK_VERSION)
  # The headers' newest version whose import libraries are installed too.
  file(GLOB sdk_libs RELATIVE "${VTR_WINDOWS_SDK_ROOT}/Lib" "${VTR_WINDOWS_SDK_ROOT}/Lib/10.*")
  list(SORT sdk_libs COMPARE NATURAL ORDER DESCENDING)
  foreach(version IN LISTS sdk_libs)
    if(EXISTS "${VTR_WINDOWS_SDK_ROOT}/Include/${version}/um/Windows.h" AND
       EXISTS "${VTR_WINDOWS_SDK_ROOT}/Lib/${version}/um/x64")
      set(VTR_WINDOWS_SDK_VERSION ${version} CACHE STRING "Windows SDK (decision 0210)" FORCE)
      break()
    endif()
  endforeach()
endif()

set(CMAKE_CXX_COMPILER /usr/bin/clang++-20)
set(CMAKE_C_COMPILER /usr/bin/clang-20)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_AR /usr/bin/llvm-ar-20)
set(CMAKE_RANLIB /usr/bin/llvm-ranlib-20)
set(CMAKE_RC_COMPILER /usr/bin/llvm-rc-20)
set(CMAKE_MT /usr/bin/llvm-mt-20)
set(CMAKE_LINKER_TYPE LLD)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
# The static, optimized C runtime in every build type: a program needs no redistributable,
# and the debug runtime's failures open a dialog box instead of ending the process.
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

# The library refuses a compiler that claims an older _MSC_VER than its own: 14.37 is 19.37.
get_filename_component(vc_version "${VTR_WINDOWS_VC_ROOT}" NAME)
string(REGEX MATCH "^14\\.([0-9]+)" _ "${vc_version}")
set(windows_flags
  "-Xmicrosoft-visualc-tools-root \"${VTR_WINDOWS_VC_ROOT}\""
  "-Xmicrosoft-windows-sdk-root \"${VTR_WINDOWS_SDK_ROOT}\""
  "-Xmicrosoft-windows-sdk-version ${VTR_WINDOWS_SDK_VERSION}")
list(JOIN windows_flags " " windows_flags)
set(CMAKE_CXX_FLAGS_INIT "${windows_flags} -fms-compatibility-version=19.${CMAKE_MATCH_1}")
set(CMAKE_C_FLAGS_INIT "${CMAKE_CXX_FLAGS_INIT}")
# The main thread's stack, reserved but not committed: Linux's usual 8 MiB. The linker's
# 1 MiB is too little for tests that keep a server and a client in one frame.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-Xlinker /STACK:8388608")

# Every compile loads catch_on_stack.cpp beside this file, which keeps caught objects on the
# stack and refuses code where one is not (decision 0210 item 9). It is built here, at each
# configure that finds it changed, against the LLVM 20 headers: a plugin works only with the
# compiler version it was built for. VTR_CATCH_ON_STACK tells vtr/core/panic.hpp it is loaded.
# (CMake's own compiler tests get the path in VTR_WINDOWS_PLUGIN.)
if(NOT VTR_WINDOWS_PLUGIN)
  set(plugin_source "${CMAKE_CURRENT_LIST_DIR}/catch_on_stack.cpp")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${plugin_source}")
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} --version
    OUTPUT_VARIABLE compiler_version RESULT_VARIABLE failed)
  file(READ "${plugin_source}" plugin_key)
  string(SHA256 plugin_key "${compiler_version}${plugin_key}")
  string(SUBSTRING "${plugin_key}" 0 12 plugin_key)
  # The name changes with the source and the compiler, so objects are then rebuilt.
  set(VTR_WINDOWS_PLUGIN "${CMAKE_BINARY_DIR}/catch_on_stack-${plugin_key}.so")
  if(NOT EXISTS "${VTR_WINDOWS_PLUGIN}")
    execute_process(COMMAND /usr/bin/llvm-config-20 --includedir
      OUTPUT_VARIABLE llvm_include OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND ${CMAKE_CXX_COMPILER} -std=c++20 -O1 -fPIC -shared -fno-rtti
      -fno-exceptions -isystem "${llvm_include}" "${plugin_source}" -o "${VTR_WINDOWS_PLUGIN}"
      RESULT_VARIABLE failed ERROR_VARIABLE plugin_errors)
    if(failed)
      file(REMOVE "${VTR_WINDOWS_PLUGIN}")
      message(FATAL_ERROR "The Clang plugin ${plugin_source} does not build. It needs LLVM "
        "20's development headers (Ubuntu: llvm-20-dev). Without it, handlers called from "
        "coroutines read garbage (decision 0210 item 9).\n${plugin_errors}")
    endif()
  endif()
endif()
add_compile_options("-fpass-plugin=${VTR_WINDOWS_PLUGIN}")
add_compile_definitions(VTR_CATCH_ON_STACK=1)
