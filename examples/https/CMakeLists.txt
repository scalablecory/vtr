# HTTPS (phase 10): the HTTP server and client over tls::stream. The run test is hermetic:
# --self-test serves on loopback in the same process and fetches from it. The CPU's AES
# instructions are found as the web hosts find them.
include(${VTR_ROOT}/cmake/vtr-app.cmake)
vtr_example(NAME https SOURCES https.cpp DEPS http tls tls-stream uring executor random-linux
  ${vtr_web_host_cpu_deps} RUN ARGS --self-test)
if(TARGET https)
  target_include_directories(https PRIVATE ${VTR_ROOT}/libraries/security/tls/examples
    ${VTR_ROOT}/platforms/web-host/common/include)
endif()
# HTTP/2 over TLS (RFC 9113 3.2): the same program, offering "h2" by ALPN first and serving
# those connections with the http2 library; the HTTP/1.1 build above links none of it.
vtr_example(NAME https_h2 SOURCES https.cpp DEPS http http2 tls tls-stream uring executor
  random-linux ${vtr_web_host_cpu_deps} RUN ARGS --self-test)
if(TARGET https_h2)
  target_compile_definitions(https_h2 PRIVATE HTTPS_H2=1)
  target_include_directories(https_h2 PRIVATE ${VTR_ROOT}/libraries/security/tls/examples
    ${VTR_ROOT}/platforms/web-host/common/include)
endif()
# The simulated twin: the same composition (https_app.hpp) over the native stack on two
# simulated hosts, fixed seeds, loss, duplication and reordering.
vtr_test(NAME https_sim SOURCES sim.cpp LABELS "sim" TIMEOUT 900
  DEPS http tls tls-stream netstack simulation executor pools random)
if(TARGET https_sim)
  target_include_directories(https_sim PRIVATE ${VTR_ROOT}/libraries/security/tls/examples)
endif()
# The HTTP/2 build's twin: ALPN "h2", both requests as streams of one connection.
vtr_test(NAME https_h2_sim SOURCES sim.cpp LABELS "sim" TIMEOUT 900
  DEPS http http2 tls tls-stream netstack simulation executor pools random)
if(TARGET https_h2_sim)
  target_compile_definitions(https_h2_sim PRIVATE HTTPS_H2=1)
  target_include_directories(https_h2_sim PRIVATE ${VTR_ROOT}/libraries/security/tls/examples)
endif()
if(VTR_BUILD_TESTS AND TARGET https)
  # curl against the HTTPS server, the HTTPS client against openssl s_server -www (exit
  # 77, a skip, without curl or openssl). Not under qemu-user, which has no io_uring
  # (VTR_URING_RUNS).
  if(VTR_URING_RUNS)
    add_test(NAME https_interop COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/interop_test.py $<TARGET_FILE:https>)
    set_tests_properties(https_interop PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
      LABELS "build-target:https")
    # tlsfuzzer (decision 0089) against `https serve` and, for other keys and its echo
    # scripts, tls_interop_peer (exit 77, a skip, without tlsfuzzer or openssl).
    if(TARGET tls_interop_peer)
      # The peer's path goes in the environment: a test whose command names a binary of
      # tls would count as one of tls' tests (`check.py gate tls`).
      # Three parts, so that each runs under a minute.
      foreach(part 1 2 3)
        add_test(NAME https_tlsfuzzer_${part} COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tlsfuzzer_test.py $<TARGET_FILE:https> ${part}/3)
        set_tests_properties(https_tlsfuzzer_${part} PROPERTIES TIMEOUT 300
          SKIP_RETURN_CODE 77 LABELS "build-target:https;build-target:tls_interop_peer"
          ENVIRONMENT "VTR_TLS_INTEROP_PEER=$<TARGET_FILE:tls_interop_peer>")
      endforeach()
      foreach(part 1 2 3)
        add_test(NAME https_tlsfuzzer_${part}_m5 COMMAND ${Python3_EXECUTABLE}
          ${CMAKE_CURRENT_SOURCE_DIR}/tlsfuzzer_test.py $<TARGET_FILE:https>
          ${part}/3 --scope m5)
        set_tests_properties(https_tlsfuzzer_${part}_m5 PROPERTIES TIMEOUT 300
          SKIP_RETURN_CODE 77 LABELS "build-target:https;build-target:tls_interop_peer"
          ENVIRONMENT "VTR_TLS_INTEROP_PEER=$<TARGET_FILE:tls_interop_peer>")
      endforeach()
    endif()
    # testssl.sh (decision 0089) against `https serve` (exit 77 without it or openssl).
    # Two parts, so that each runs under a minute.
    foreach(part 1 2)
      add_test(NAME https_testssl_${part} COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/testssl_test.py $<TARGET_FILE:https> ${part})
      set_tests_properties(https_testssl_${part} PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
        LABELS "build-target:https")
    endforeach()
    add_test(NAME https_testssl_2_m5 COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/testssl_test.py $<TARGET_FILE:https> 2 --scope m5)
    set_tests_properties(https_testssl_2_m5 PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
      LABELS "build-target:https")
  endif()
  if(TARGET https_h2)
    if(VTR_URING_RUNS)
      # curl (nghttp2) over TLS with ALPN, and h2spec 2.6.0 over TLS (-t), against https_h2.
      add_test(NAME https_h2_interop COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/h2_interop_test.py $<TARGET_FILE:https_h2>)
      set_tests_properties(https_h2_interop PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77
        LABELS "build-target:https_h2")
    endif()
    # The HTTP/1.1 build carries no HTTP/2.
    add_test(NAME https_footprint_no_h2 COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:https>
      --forbid "vtr::http2::" --forbid "hpack" --require "vtr::tls::server<")
    set_tests_properties(https_footprint_no_h2 PROPERTIES
      LABELS "footprint;build-target:https" TIMEOUT 60)
  endif()
  # Pay-for-use: the plaintext HTTP client and server (hosted-http-client, the same HTTP
  # library on the same transport) link no TLS: no state machine, record layer, stream
  # adapter or their state.
  if(TARGET hosted_http_client)
    set(fp ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check)
    add_test(NAME https_footprint_plaintext COMMAND ${fp} $<TARGET_FILE:hosted_http_client>
      --forbid "vtr::tls::" --forbid "vtr::x509::" --forbid "hmac_drbg"
      --require "vtr::http::")
    add_test(NAME https_footprint_tls COMMAND ${fp} $<TARGET_FILE:https>
      --require "vtr::tls::stream_state<" --require "vtr::tls::server<"
      --require "vtr::tls::client<")
    set_tests_properties(https_footprint_plaintext PROPERTIES
      LABELS "footprint;build-target:hosted_http_client" TIMEOUT 60)
    set_tests_properties(https_footprint_tls PROPERTIES
      LABELS "footprint;build-target:https" TIMEOUT 60)
  endif()
endif()
