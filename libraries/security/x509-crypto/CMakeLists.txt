cmake_minimum_required(VERSION 3.28)
project(vtr-x509-crypto VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Separate from x509 so x509 keeps no crypto dependency (decision 0045): the verifier
# that maps x509's algorithms onto vtr::crypto (review P10C-6).
vtr_library(NAME x509-crypto KIND portable HEADER_ONLY DEPS x509 crypto)

set(x509_dir ${CMAKE_CURRENT_SOURCE_DIR}/../x509)
# The tests use x509's generated certificates and cross-check with OpenSSL's libcrypto
# when it is there (as x509's tests find it).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  find_package(OpenSSL 3 QUIET COMPONENTS Crypto)
  if(OpenSSL_FOUND)
    set(VTR_X509_CRYPTO_LIBCRYPTO OpenSSL::Crypto)
  else()
    find_library(VTR_X509_CRYPTO_LIBCRYPTO NAMES libcrypto.so.3 crypto)
  endif()
endif()
vtr_test(NAME x509_crypto_test SOURCES tests/verifier_test.cpp DEPS x509-crypto TIMEOUT 300)
if(TARGET x509_crypto_test)
  target_compile_definitions(x509_crypto_test PRIVATE VTR_X509_CERTS="${x509_dir}/tests/certs"
    VTR_X509_LIMBO="${x509_dir}/tests/limbo" VTR_X509_HAVE_CRYPTO=1)
  target_include_directories(x509_crypto_test PRIVATE ${x509_dir}/tests)
  if(VTR_X509_CRYPTO_LIBCRYPTO)
    target_link_libraries(x509_crypto_test PRIVATE ${VTR_X509_CRYPTO_LIBCRYPTO})
    target_compile_definitions(x509_crypto_test PRIVATE VTR_X509_HAVE_OPENSSL=1)
  endif()
endif()
if(TARGET x509_crypto_test AND VTR_COMPILE_TESTS)
  # A dropped answer about a certificate draws a warning: tests/x509_crypto_dropped.cpp.
  set(dropped_flags ${CMAKE_CURRENT_BINARY_DIR}/x509_crypto_dropped.rsp)
  file(GENERATE OUTPUT ${dropped_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:x509_crypto_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  foreach(n 0 1 2 3 4 5 6)
    add_test(NAME x509_crypto_dropped_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/x509_crypto_dropped.cpp)
    set_tests_properties(x509_crypto_dropped_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/x509_crypto_dropped.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(x509_crypto_dropped_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "nodiscard")
    endif()
  endforeach()
  # What must not compile: tests/x509_crypto_refused.cpp.
  set(refused_1 "gives the same bytes again after a restart")
  set(refused_2 "judged_at")
  foreach(n 0 1 2)
    add_test(NAME x509_crypto_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/x509_crypto_refused.cpp)
    set_tests_properties(x509_crypto_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/x509_crypto_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(x509_crypto_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${refused_${n}}")
    endif()
  endforeach()
endif()
vtr_test(NAME x509_crypto_calls_test SOURCES tests/x509_crypto_calls_test.cpp DEPS x509-crypto)
if(TARGET x509_crypto_calls_test)
  target_compile_definitions(x509_crypto_calls_test PRIVATE
    VTR_X509_CERTS="${x509_dir}/tests/certs" VTR_X509_LIMBO="${x509_dir}/tests/limbo"
    VTR_X509_DOCUMENTS="${CMAKE_CURRENT_SOURCE_DIR}/tests/documents")
  target_include_directories(x509_crypto_calls_test PRIVATE ${x509_dir}/tests)
endif()
vtr_test(NAME x509_crypto_server_credentials_test
  SOURCES tests/x509_crypto_server_credentials_test.cpp DEPS x509-crypto random)
if(TARGET x509_crypto_server_credentials_test)
  target_compile_definitions(x509_crypto_server_credentials_test PRIVATE
    VTR_X509_CERTS="${x509_dir}/tests/certs")
  target_include_directories(x509_crypto_server_credentials_test PRIVATE ${x509_dir}/tests)
endif()
vtr_fuzz(NAME x509_crypto_verify_fuzz SOURCES fuzz/verify_fuzz.cpp DEPS x509-crypto
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME x509_crypto_bench SOURCES benchmarks/x509_crypto_bench.cpp DEPS x509-crypto)
if(TARGET x509_crypto_bench)
  target_include_directories(x509_crypto_bench PRIVATE ${x509_dir}/examples)
endif()
vtr_example(NAME x509_crypto_first SOURCES examples/x509_crypto_first.cpp DEPS x509-crypto
  OUTPUT examples/x509_crypto_first.out FOOTPRINT x509-crypto)
vtr_example(NAME x509_crypto_document SOURCES examples/x509_crypto_document.cpp
  DEPS x509-crypto
  OUTPUT examples/x509_crypto_document.out DRIVER examples/x509_crypto_document.py)
# Its test needs a system with a list of authorities (x509-linux's README says where).
vtr_example(NAME x509_crypto_server SOURCES examples/x509_crypto_server.cpp
  DEPS x509-crypto x509-system
  OUTPUT examples/x509_crypto_server.out DRIVER examples/x509_crypto_server.py)
if(TARGET x509_crypto_first)
  target_include_directories(x509_crypto_first PRIVATE ${x509_dir}/examples)
  if(VTR_BUILD_TESTS)
    # Pay-for-use: a verifier for P-256 only links no RSA, Ed25519 or P-384 code.
    add_test(NAME x509_crypto_footprint_p256 COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:x509_crypto_first>
      --forbid "p384_params" --forbid "ed25519" --forbid "rsa_p" --forbid "rsa_public_op"
      --require "p256_params")
    set_tests_properties(x509_crypto_footprint_p256 PROPERTIES
      LABELS "footprint;build-target:x509_crypto_first" TIMEOUT 60)
  endif()
endif()
