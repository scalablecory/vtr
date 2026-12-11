cmake_minimum_required(VERSION 3.28)
project(vtr-crypto VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME crypto KIND portable DEPS core SOURCES src/sha2.cpp src/chacha20_poly1305.cpp
  src/aes_gcm.cpp src/aes_x86.cpp src/aes_arm.cpp)
foreach(t hash aead aes_gcm)
  vtr_test(NAME crypto_${t}_test SOURCES tests/${t}_test.cpp DEPS crypto)
  if(TARGET crypto_${t}_test)
    target_compile_definitions(crypto_${t}_test PRIVATE
      VTR_CRYPTO_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors")
  endif()
endforeach()
# The constant-time check (tests/ct_test.cpp): memcheck with the secrets marked undefined.
# Valgrind cannot run sanitizer builds, so there it is not registered; without valgrind it
# is registered as a skip (exit 77), never as a pass.
if(NOT VTR_FREESTANDING AND VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS MATCHES "sanitize")
  # The library's sources compiled again with the declassify hook active (the library
  # itself has it as a no-op), with the same flags as every target.
  get_target_property(crypto_sources vtr_crypto SOURCES)
  list(TRANSFORM crypto_sources PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
  add_executable(crypto_ct_test tests/ct_test.cpp ${crypto_sources})
  target_include_directories(crypto_ct_test PRIVATE
    $<TARGET_PROPERTY:vtr_crypto,INTERFACE_INCLUDE_DIRECTORIES>)
  target_link_libraries(crypto_ct_test PRIVATE vtr::core)
  target_compile_definitions(crypto_ct_test PRIVATE
    VTR_CRYPTO_CT_HOOK="${CMAKE_CURRENT_SOURCE_DIR}/tests/ct_hook.hpp")
  _vtr_link_common(crypto_ct_test)
  find_program(VTR_VALGRIND valgrind)
  if(VTR_VALGRIND)
    set(vg ${VTR_VALGRIND} -q --error-exitcode=99 --track-origins=yes)
    add_test(NAME crypto_ct_test COMMAND ${vg} $<TARGET_FILE:crypto_ct_test>)
    # The control: a planted secret-dependent branch must make the check fail.
    add_test(NAME crypto_ct_planted COMMAND ${vg} $<TARGET_FILE:crypto_ct_test> --planted)
    set_tests_properties(crypto_ct_planted PROPERTIES WILL_FAIL TRUE)
    set_tests_properties(crypto_ct_test crypto_ct_planted PROPERTIES TIMEOUT 300)
  else()
    add_test(NAME crypto_ct_test COMMAND sh -c "echo 'valgrind not found'; exit 77")
    set_tests_properties(crypto_ct_test PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endif()
vtr_fuzz(NAME crypto_aead_fuzz SOURCES fuzz/aead_fuzz.cpp DEPS crypto CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME crypto_bench SOURCES benchmarks/crypto_bench.cpp DEPS crypto)
vtr_example(NAME crypto_example SOURCES examples/digest.cpp DEPS crypto RUN FOOTPRINT crypto)
