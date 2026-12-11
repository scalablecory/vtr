cmake_minimum_required(VERSION 3.28)
project(vtr-tls VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME tls KIND portable DEPS core crypto x509 SOURCES src/record.cpp src/handshake.cpp)

# The RFC 8448 client tests verify the traces' 1024-bit RSA-PSS signatures with OpenSSL's
# libcrypto (decision 0045: OpenSSL in tests only), as x509's tests do: the library only,
# its headers may be absent. Without it those cases are skips.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  find_package(OpenSSL 3 QUIET COMPONENTS Crypto)
  if(OpenSSL_FOUND)
    set(VTR_TLS_LIBCRYPTO OpenSSL::Crypto)
  else()
    find_library(VTR_TLS_LIBCRYPTO NAMES libcrypto.so.3 crypto)
  endif()
endif()
foreach(t key_schedule record handshake connection trace peer)
  # The state machines' tests run handshakes with every combination of suite, group and
  # scheme in a debug build: generous on a loaded machine.
  vtr_test(NAME tls_${t}_test SOURCES tests/${t}_test.cpp DEPS tls random TIMEOUT 600)
  if(TARGET tls_${t}_test)
    target_compile_definitions(tls_${t}_test PRIVATE
      VTR_TLS_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors")
  endif()
endforeach()
vtr_test(NAME tls_fuzz_seed_test SOURCES tests/fuzz_seed_test.cpp DEPS tls random TIMEOUT 600)
if(TARGET tls_fuzz_seed_test)
  target_compile_definitions(tls_fuzz_seed_test PRIVATE
    VTR_TLS_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/fuzz/connection_corpus")
endif()
if(TARGET tls_trace_test AND VTR_TLS_LIBCRYPTO)
  target_link_libraries(tls_trace_test PRIVATE ${VTR_TLS_LIBCRYPTO})
  target_compile_definitions(tls_trace_test PRIVATE VTR_TLS_HAVE_OPENSSL=1)
endif()
vtr_fuzz(NAME tls_record_fuzz SOURCES fuzz/record_fuzz.cpp DEPS tls CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/record_corpus)
vtr_fuzz(NAME tls_handshake_fuzz SOURCES fuzz/handshake_fuzz.cpp DEPS tls CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/handshake_corpus)
vtr_fuzz(NAME tls_connection_fuzz SOURCES fuzz/connection_fuzz.cpp DEPS tls random CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/connection_corpus)
vtr_benchmark(NAME tls_bench SOURCES benchmarks/tls_bench.cpp DEPS tls)
vtr_example(NAME tls_example SOURCES examples/records.cpp DEPS tls RUN FOOTPRINT tls)
