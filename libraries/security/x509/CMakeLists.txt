cmake_minimum_required(VERSION 3.28)
project(vtr-x509 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# No crypto dependency: signatures are checked through a caller's verifier (decision 0045).
vtr_library(NAME x509 KIND portable DEPS core SOURCES src/der.cpp src/der_writer.cpp
  src/certificate.cpp src/distrust_list.cpp src/hostname.cpp src/issue.cpp src/path.cpp
  src/pem.cpp src/pem_chain.cpp src/private_key.cpp)

# The tests verify real signatures with the project's verifier (x509-crypto, on
# vtr::crypto; only the tests depend on it) and cross-check each with OpenSSL's libcrypto
# (decision 0045: OpenSSL in tests only). tests/support.hpp declares the few OpenSSL 3
# functions it calls itself, so only the library is needed (the development machine has
# no OpenSSL headers): FindOpenSSL's, else libcrypto.so.3. Without it there is no
# cross-check.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  find_package(OpenSSL 3 QUIET COMPONENTS Crypto)
  if(OpenSSL_FOUND)
    set(VTR_X509_LIBCRYPTO OpenSSL::Crypto)
  else()
    find_library(VTR_X509_LIBCRYPTO NAMES libcrypto.so.3 crypto)
  endif()
endif()
foreach(t der der_writer certificate hostname issue path pem private_key limbo distrust)
  # The newer files carry the component's prefix (check_release's test-files rule); the
  # older ones are held by its ratchet until renamed.
  set(source tests/x509_${t}_test.cpp)
  if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${source})
    set(source tests/${t}_test.cpp)
  endif()
  vtr_test(NAME x509_${t}_test SOURCES ${source} DEPS x509 x509-crypto TIMEOUT 600)
  if(TARGET x509_${t}_test)
    target_compile_definitions(x509_${t}_test PRIVATE
      VTR_X509_CERTS="${CMAKE_CURRENT_SOURCE_DIR}/tests/certs"
      VTR_X509_LIMBO="${CMAKE_CURRENT_SOURCE_DIR}/tests/limbo" VTR_X509_HAVE_CRYPTO=1)
    if(VTR_X509_LIBCRYPTO)
      target_link_libraries(x509_${t}_test PRIVATE ${VTR_X509_LIBCRYPTO})
      target_compile_definitions(x509_${t}_test PRIVATE VTR_X509_HAVE_OPENSSL=1)
    endif()
  endif()
endforeach()
# What must not compile: tests/x509_distrust_refused.cpp.
if(TARGET x509_distrust_test AND VTR_COMPILE_TESTS)
  set(refused_flags ${CMAKE_CURRENT_BINARY_DIR}/x509_distrust_refused.rsp)
  file(GENERATE OUTPUT ${refused_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:x509_distrust_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  foreach(n 0 1 2)
    add_test(NAME x509_distrust_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/x509_distrust_refused.cpp)
    set_tests_properties(x509_distrust_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/x509_distrust_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(x509_distrust_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "whom its system distrusts")
    endif()
  endforeach()
endif()
vtr_fuzz(NAME x509_parse_fuzz SOURCES fuzz/parse_fuzz.cpp DEPS x509
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/parse)
vtr_fuzz(NAME x509_path_fuzz SOURCES fuzz/path_fuzz.cpp DEPS x509
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/path)
vtr_fuzz(NAME x509_write_fuzz SOURCES fuzz/write_fuzz.cpp DEPS x509
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/write)
vtr_fuzz(NAME x509_pem_fuzz SOURCES fuzz/pem_fuzz.cpp DEPS x509
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/pem)
vtr_fuzz(NAME x509_private_key_fuzz SOURCES fuzz/private_key_fuzz.cpp DEPS x509
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/private_key)
vtr_fuzz(NAME x509_distrust_fuzz SOURCES fuzz/distrust_fuzz.cpp DEPS x509
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/distrust)
vtr_benchmark(NAME x509_bench SOURCES benchmarks/x509_bench.cpp DEPS x509)
vtr_example(NAME x509_first SOURCES examples/x509_first.cpp DEPS x509
  OUTPUT examples/x509_first.out DRIVER examples/x509_first.py FOOTPRINT x509)
# These two take the project's verifier and signer, as the tests do.
vtr_example(NAME x509_server SOURCES examples/x509_server.cpp examples/chain.hpp
  DEPS x509 x509-crypto OUTPUT examples/x509_server.out)
vtr_example(NAME x509_device SOURCES examples/x509_device.cpp
  DEPS x509-crypto random-system secrets-system OUTPUT examples/x509_device.out DRIVER examples/x509_device.py)
