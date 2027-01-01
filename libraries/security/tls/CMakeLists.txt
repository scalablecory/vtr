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
foreach(t key_schedule record handshake connection trace peer ticket quic)
  # The state machines' tests run handshakes with every combination of suite, group and
  # scheme in a debug build: generous on a loaded machine. tls_connection_test: 5.5 s on
  # linux-gcc, 24 s on linux-asan alone (2026-12-12).
  set(timeout 600)
  if(t STREQUAL "connection")
    set(timeout 60)
  endif()
  vtr_test(NAME tls_${t}_test SOURCES tests/${t}_test.cpp DEPS tls random TIMEOUT ${timeout})
  if(TARGET tls_${t}_test)
    target_compile_definitions(tls_${t}_test PRIVATE
      VTR_TLS_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors")
  endif()
endforeach()
# The same two suites with every server over with_quic_option<P> (decision 0217): the
# stream suite on connections never given set_quic(), the QUIC suite on ones that are.
foreach(t connection quic)
  vtr_test(NAME tls_${t}_option_test SOURCES tests/${t}_test.cpp DEPS tls random TIMEOUT 60)
  if(TARGET tls_${t}_option_test)
    target_compile_definitions(tls_${t}_option_test PRIVATE VTR_TLS_QUIC_OPTION=1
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
# Interoperability with OpenSSL's s_client and s_server over loopback TCP (exit 77, a
# skip, without openssl or python's cryptography).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  vtr_target_name(tls tls_target)
  add_executable(tls_interop_peer tests/interop_peer.cpp)
  target_link_libraries(tls_interop_peer PRIVATE ${tls_target})
  _vtr_link_common(tls_interop_peer)
  # The script runs the peer itself: through the emulator in a cross build (linux-aarch64).
  add_test(NAME tls_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py ${CMAKE_CROSSCOMPILING_EMULATOR}
    $<TARGET_FILE:tls_interop_peer>)
  set_tests_properties(tls_interop PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77
    LABELS "build-target:tls_interop_peer")
endif()
vtr_fuzz(NAME tls_record_fuzz SOURCES fuzz/record_fuzz.cpp DEPS tls CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/record_corpus)
vtr_fuzz(NAME tls_handshake_fuzz SOURCES fuzz/handshake_fuzz.cpp DEPS tls CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/handshake_corpus)
vtr_fuzz(NAME tls_connection_fuzz SOURCES fuzz/connection_fuzz.cpp DEPS tls random CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/connection_corpus)
vtr_benchmark(NAME tls_bench SOURCES benchmarks/tls_bench.cpp DEPS tls random testing)
vtr_example(NAME tls_example SOURCES examples/records.cpp DEPS tls
  OUTPUT examples/records.out FOOTPRINT tls)
vtr_example(NAME tls_handshake_example SOURCES examples/handshake.cpp examples/credentials.hpp
  DEPS tls random OUTPUT examples/handshake.out)
vtr_example(NAME tls_server_only_example SOURCES examples/server_only.cpp DEPS tls random
  OUTPUT examples/server_only.out)
vtr_example(NAME tls_client_only_example SOURCES examples/client_only.cpp DEPS tls random
  OUTPUT examples/client_only.out)

# Pay-for-use (decision 0045): a composition links only the side and the algorithms it
# names. The symbols are the state machines' (templates, so a side not named has none),
# the client's chain validation and verification, the server's signing and ticket sealing,
# and the algorithms' (crypto's translation units).
if(VTR_BUILD_TESTS AND TARGET tls_handshake_example)
  set(fp ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check)
  add_test(NAME tls_footprint_no_rsa COMMAND ${fp} $<TARGET_FILE:tls_handshake_example>
    --forbid "rsa" --forbid "p384" --forbid "ed25519" --forbid "chacha20"
    --require "tls::client<" --require "tls::server<" --require "x25519" --require "p256")
  add_test(NAME tls_footprint_server_only COMMAND ${fp} $<TARGET_FILE:tls_server_only_example>
    --forbid "tls::client<" --forbid "x509_authenticator" --forbid "verify_chain"
    --forbid "rsa" --forbid "verifier" --require "tls::server<" --require "ticket_keys")
  add_test(NAME tls_footprint_client_only COMMAND ${fp} $<TARGET_FILE:tls_client_only_example>
    --forbid "tls::server<" --forbid "ticket_keys" --forbid "signer" --forbid "rsa"
    --require "tls::client<" --require "verify_chain")
  foreach(t no_rsa:handshake server_only:server_only client_only:client_only)
    string(REPLACE ":" ";" pair "${t}")
    list(GET pair 0 test)
    list(GET pair 1 example)
    set_tests_properties(tls_footprint_${test} PROPERTIES
      LABELS "footprint;build-target:tls_${example}_example" TIMEOUT 60)
  endforeach()
endif()
