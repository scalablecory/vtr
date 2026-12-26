# What only Windows builds beyond the components: an application, and the layers above the
# sockets over Windows' completion port. A gate looks for a component's tests in vtr/<name>.
add_subdirectory(${VTR_ROOT}/examples/contour-windows ${CMAKE_BINARY_DIR}/vtr/contour-windows)

#
# Programs written for io_uring, compiled from their own files without a change:
# include/ gives `vtr::uring`'s names to `vtr::iocp`, and `getrandom_source` to
# random-windows. Their --self-test serves and fetches
# on loopback in one process: HTTP/1.1, HTTP over TLS, HTTP/2 over TLS, and HTTP/0.9 over
# QUIC. The CPU's AES instructions are found as the web hosts find them, by headers alone:
# the x86_64 component, with its machine code, is not built for Windows.
set(iocp_tests ${VTR_ROOT}/hal/windows/iocp/tests)
function(over_iocp target)
  if(TARGET ${target})
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include
      ${VTR_ROOT}/hal/linux/uring/include ${VTR_ROOT}/platforms/web-host/common/include
      ${VTR_ROOT}/hal/x86_64/include)
  endif()
endfunction()
function(program_over_iocp name source)
  vtr_example(NAME ${name} SOURCES ${VTR_ROOT}/${source}
    ${iocp_tests}/iocp_loopback_only.cpp DEPS iocp executor pools random-windows ${ARGN}
    RUN ARGS --self-test)
  over_iocp(${name})
endfunction()
program_over_iocp(iocp_http_client examples/hosted-http-client/client.cpp http)
program_over_iocp(iocp_https examples/https/https.cpp http tls tls-stream)
program_over_iocp(iocp_https_h2 examples/https/https.cpp http http2 tls tls-stream)
if(TARGET iocp_https_h2)
  target_compile_definitions(iocp_https_h2 PRIVATE HTTPS_H2=1)
endif()
program_over_iocp(iocp_quic_hq libraries/net/quic/examples/hq.cpp quic tls)

vtr_test(NAME iocp_http_failure_test SOURCES
  ${VTR_ROOT}/tests/integration/http_failure_test.cpp ${iocp_tests}/iocp_loopback_only.cpp
  DEPS http netstack executor simulation iocp)
over_iocp(iocp_http_failure_test)

vtr_test(NAME windows_error_page_test SOURCES error_page_test.cpp DEPS web executor simulation)
if(TARGET windows_error_page_test)
  target_link_libraries(windows_error_page_test PRIVATE vtr::throw-trace-capture)
endif()
vtr_test(NAME iocp_layers_test SOURCES layers_test.cpp ${iocp_tests}/iocp_loopback_only.cpp
  DEPS dns ntp dhcp executor pools iocp)
vtr_benchmark(NAME windows_loop_bench SOURCES loop_bench.cpp ${iocp_tests}/iocp_loopback_only.cpp
  DEPS executor pools iocp)
vtr_test(NAME iocp_quic_test SOURCES quic_test.cpp ${iocp_tests}/iocp_loopback_only.cpp
  DEPS quic tls executor pools iocp)
if(TARGET iocp_quic_test)
  target_include_directories(iocp_quic_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
endif()
