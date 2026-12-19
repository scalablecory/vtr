# Configure the real root with tests disabled; do not build any image or library.
cmake_minimum_required(VERSION 3.28)
execute_process(COMMAND ${CMAKE_COMMAND} -S "${VTR_ROOT}" -B "${VTR_TEST_BINARY}"
  -G Ninja "-DCMAKE_TOOLCHAIN_FILE=${VTR_TOOLCHAIN}" -DVTR_BUILD_TESTS=OFF
  -DVTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS=ON
  RESULT_VARIABLE configured OUTPUT_VARIABLE output ERROR_VARIABLE errors)
if(NOT configured EQUAL 0)
  message(FATAL_ERROR "no-tests configure failed: ${output}\n${errors}")
endif()
file(READ "${VTR_TEST_BINARY}/build.ninja" generated)
foreach(required IN ITEMS vtr_cxxabi throw_causes.elf)
  string(FIND "${generated}" "${required}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "no-tests configuration lost ordinary composition ${required}")
  endif()
endforeach()
foreach(forbidden IN ITEMS vtr_cxxabi_stress vtr_throw_trace_stress_capture
    throw_lifetime throw_default_lifetime)
  string(FIND "${generated}" "${forbidden}" found)
  if(NOT found EQUAL -1)
    message(FATAL_ERROR "no-tests configuration retained ${forbidden}")
  endif()
endforeach()
message("no-tests lifetime selection ok")
