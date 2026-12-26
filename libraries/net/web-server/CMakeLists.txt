cmake_minimum_required(VERSION 3.28)
project(vtr-web-server VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME web-server KIND portable
  DEPS core allocators arena charconv coro time async-io buffer pools random executor http network
    web crypto tls tls-stream x509 x509-crypto
  SOURCES src/serving.cpp src/own_identity.cpp)
foreach(t web_server_test web_server_end_test web_server_clients_test web_server_caller_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS web-server network-testing random charconv)
endforeach()
vtr_test(NAME web_server_https_test SOURCES tests/web_server_https_test.cpp
  DEPS web-server web-client tls-connect network-testing random)
# Its page source is one that the test empties, so it is a program of its own.
vtr_test(NAME web_server_memory_test SOURCES tests/web_server_memory_test.cpp
  DEPS web-server network-testing tls-connect REFUSES_NTH)
if(TARGET web_server_memory_test)
  set_target_properties(web_server_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(web_server_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
  # throw-trace stays an archive: compiled in, its src/uncaught.cpp takes the place of
  # coro's weak escaped_detached and needs the capture, which this program does not have. So
  # does web's error page, whose object Windows' linker looks through though nobody calls it.
  get_target_property(sources web_server_memory_test SOURCES)
  list(FILTER sources EXCLUDE REGEX "/throw-trace/|/web/src/error_page[.]cpp$")
  set_target_properties(web_server_memory_test PROPERTIES SOURCES "${sources}")
endif()
# Its client makes the system's resolver, and asks it nothing: the server has an address.
vtr_test(NAME web_server_system_test SOURCES tests/web_server_system_test.cpp
  DEPS web-server web-client net-system ASKS_NAMES)
vtr_fuzz(NAME web_server_kept_file_fuzz SOURCES fuzz/kept_file_fuzz.cpp
  DEPS web-server crypto random x509 CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME web_server_bench SOURCES benchmarks/web_server_bench.cpp
  DEPS web-server net-linux uring)
# The drivers share session.py.
vtr_example(NAME porch_lamp SOURCES examples/porch_lamp.cpp examples/porch.hpp examples/session.py
  DEPS web-server net-linux uring
  OUTPUT examples/porch_lamp.out DRIVER examples/porch_lamp.py FOOTPRINT web-server)
vtr_example(NAME porch_lamp_https SOURCES examples/porch_lamp_https.cpp examples/porch.hpp
  DEPS web-server net-linux uring
  OUTPUT examples/porch_lamp_https.out DRIVER examples/porch_lamp_https.py)
vtr_example(NAME kettle SOURCES examples/kettle.cpp DEPS web-server web-json net-linux uring
  OUTPUT examples/kettle.out DRIVER examples/kettle.py)
vtr_example(NAME porch_lamp_test SOURCES examples/porch_lamp_test.cpp examples/porch.hpp
  DEPS web-server network-testing OUTPUT examples/porch_lamp_test.out)
# A program that does not name web::https links nothing of TLS, of certificates or of the key's
# file; the one that does shows that these names would be found.
if(TARGET porch_lamp AND VTR_BUILD_TESTS)
  set(of_https "vtr::tls::" "vtr::x509::" "vtr::crypto::" "own_identity" "write_secret")
  list(TRANSFORM of_https PREPEND "--forbid;" OUTPUT_VARIABLE without)
  list(TRANSFORM of_https PREPEND "--require;" OUTPUT_VARIABLE with)
  add_test(NAME web_server_plain_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp> ${without})
  add_test(NAME web_server_https_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp_https> ${with})
  set_tests_properties(web_server_plain_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp" TIMEOUT 60)
  set_tests_properties(web_server_https_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp_https" TIMEOUT 60)
endif()
