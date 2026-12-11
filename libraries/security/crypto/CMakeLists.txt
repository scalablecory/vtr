cmake_minimum_required(VERSION 3.28)
project(vtr-crypto VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# One translation unit per algorithm, so a composition links only what it names (decision
# 0045's pay-for-use; crypto_footprint_tls_minimal checks it).
vtr_library(NAME crypto KIND portable DEPS core random SOURCES src/sha2.cpp
  src/chacha20_poly1305.cpp src/aes_gcm.cpp src/aes_x86.cpp src/aes_arm.cpp src/hmac_drbg.cpp
  src/x25519.cpp src/ecdh_p256.cpp src/ecdh_p384.cpp src/ecdsa_p256.cpp src/ecdsa_p384.cpp
  src/ed25519.cpp src/rsa_pkcs1.cpp src/rsa_pss.cpp)
foreach(t hash aead aes_gcm drbg mp x25519 ecdsa ed25519 rsa)
  # The public-key suites run every Wycheproof case at both limb widths: 1.5 minutes in a
  # debug build and longer under ASan on a loaded machine.
  set(timeout 120)
  if(t MATCHES "^(ecdsa|ed25519|rsa)$")
    set(timeout 900)
  endif()
  vtr_test(NAME crypto_${t}_test SOURCES tests/${t}_test.cpp DEPS crypto TIMEOUT ${timeout})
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
  target_link_libraries(crypto_ct_test PRIVATE vtr::core vtr::random)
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
vtr_fuzz(NAME crypto_verify_fuzz SOURCES fuzz/verify_fuzz.cpp DEPS crypto random
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus_verify)
vtr_benchmark(NAME crypto_bench SOURCES benchmarks/crypto_bench.cpp DEPS crypto random)
vtr_example(NAME crypto_example SOURCES examples/digest.cpp DEPS crypto RUN FOOTPRINT crypto)
# Pay-for-use (decision 0045): a composition with X25519 and ECDSA P-256 only links no
# P-384, Ed25519, RSA or AEAD code.
vtr_example(NAME crypto_tls_keys_example SOURCES examples/tls_keys.cpp DEPS crypto random RUN)
if(TARGET crypto_tls_keys_example AND VTR_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME crypto_footprint_tls_minimal COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:crypto_tls_keys_example>
    --forbid "p384_params" --forbid "ed25519" --forbid "rsa_p" --forbid "rsa_public_op"
    --forbid "chacha20" --forbid "aes" --require "x25519" --require "p256_params"
    --require "hmac_drbg")
  set_tests_properties(crypto_footprint_tls_minimal PROPERTIES LABELS footprint TIMEOUT 60)
endif()
