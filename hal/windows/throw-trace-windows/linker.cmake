# Refuses, when the build is configured, what the capture cannot work with: a linker without
# /wrap (Microsoft's link.exe has none, and only warns of an option it does not know) and the
# C++ runtime as a DLL. A script of its own so that its test can run it alone.
if(NOT CMAKE_LINKER_TYPE STREQUAL "LLD" AND NOT CMAKE_CXX_COMPILER_LINKER_ID STREQUAL "LLD")
  message(FATAL_ERROR "throw-trace-windows: needs LLVM's lld-link, whose /wrap option replaces "
    "the C++ runtime's functions. Microsoft's link.exe has no such option. "
    "Set CMAKE_LINKER_TYPE to LLD (decision 0230).")
endif()
if(NOT CMAKE_MSVC_RUNTIME_LIBRARY OR CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")
  message(FATAL_ERROR "throw-trace-windows: needs the static C++ runtime. The calls inside a "
    "runtime DLL cannot be replaced. Set CMAKE_MSVC_RUNTIME_LIBRARY to MultiThreaded "
    "(decision 0230).")
endif()
