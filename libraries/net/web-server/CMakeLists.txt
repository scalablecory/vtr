cmake_minimum_required(VERSION 3.28)
project(vtr-web-server VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME web-server KIND portable
  DEPS core allocators arena charconv coro time async-io buffer pools random executor http http2
    http3 quic network web uri crypto tls tls-stream x509 x509-crypto mdns neighbors sync
  SOURCES src/serving.cpp src/called.cpp src/own_text.cpp src/kept_file.cpp src/own_identity.cpp
    src/given_identity.cpp src/own_password.cpp src/sign_in.cpp src/guarded.cpp src/found_as.cpp
    src/many_cores.cpp src/over_quic.cpp src/quic_places.cpp)
foreach(t web_server_test web_server_at_test web_server_front_page_test web_server_end_test
    web_server_clients_test web_server_caller_test web_server_password_test
    web_server_sign_in_test web_server_together_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS web-server network-testing random charconv)
endforeach()
vtr_test(NAME web_server_refusals_test SOURCES tests/web_server_refusals_test.cpp
  DEPS web-server web-json network-testing random)
vtr_test(NAME web_server_https_test SOURCES tests/web_server_https_test.cpp
  DEPS web-server web-client tls-connect network-testing random)
vtr_test(NAME web_server_h2_test SOURCES tests/web_server_h2_test.cpp
  DEPS web-server tls-connect network-testing random)
vtr_test(NAME web_server_h3_test SOURCES tests/web_server_h3_test.cpp
  DEPS web-server tls-connect network-testing random)
vtr_test(NAME web_server_h3_cores_test SOURCES tests/web_server_h3_cores_test.cpp
  DEPS web-server tls-connect network-testing random sync)
vtr_test(NAME web_server_h3_many_test SOURCES tests/web_server_h3_many_test.cpp
  DEPS web-server tls-connect network-testing random)
vtr_test(NAME web_server_h3_gone_test SOURCES tests/web_server_h3_gone_test.cpp
  DEPS web-server tls-connect network-testing random)
vtr_test(NAME web_server_h2c_test SOURCES tests/web_server_h2c_test.cpp
  DEPS web-server tls-connect network-testing random)
vtr_test(NAME web_server_h2_bounds_test SOURCES tests/web_server_h2_bounds_test.cpp
  DEPS web-server network-testing random)
vtr_test(NAME web_server_given_test SOURCES tests/web_server_given_test.cpp
  DEPS web-server web-client network-testing random x509)
vtr_test(NAME web_server_cores_test SOURCES tests/web_server_cores_test.cpp
  DEPS web-server web-client tls-connect network-testing random sync)
vtr_test(NAME web_server_quiet_test SOURCES tests/web_server_quiet_test.cpp
  DEPS web-server tls-connect network-testing random sync)
vtr_test(NAME web_server_name_test SOURCES tests/web_server_name_test.cpp
  DEPS web-server tls-connect network-testing random)
vtr_test(NAME web_server_machine_test SOURCES tests/web_server_machine_test.cpp
  DEPS web-server net-config net-config-testing simulation)
vtr_test(NAME web_server_machine_cores_test SOURCES tests/web_server_machine_cores_test.cpp
  DEPS web-server net-config net-config-testing simulation sync)
vtr_test(NAME web_server_machine_h3_test SOURCES tests/web_server_machine_h3_test.cpp
  DEPS web-server net-config net-config-testing simulation sync tls-connect network-testing random)
vtr_test(NAME web_server_flush_test SOURCES tests/web_server_flush_test.cpp
  DEPS web-server net-config net-config-testing simulation)
vtr_test(NAME web_server_last_word_test SOURCES tests/web_server_last_word_test.cpp
  DEPS web-server net-config net-config-testing simulation tls-connect)
vtr_test(NAME web_server_units_test SOURCES tests/web_server_units_test.cpp
  DEPS web-server net-config net-config-testing simulation tls-connect network-testing random)
vtr_test(NAME web_server_dead_neighbor_test SOURCES tests/web_server_dead_neighbor_test.cpp
  DEPS web-server net-config net-config-testing simulation tls-connect network-testing random
  ethernet ip)
# Calls that must not compile, and say why (tests/web_server_refused.cpp): case 0 compiles. The
# flags are web_server_https_test's, in a response file.
if(TARGET web_server_https_test AND VTR_COMPILE_TESTS)
  set(refused_flags ${CMAKE_CURRENT_BINARY_DIR}/web_server_refused_flags.rsp)
  set(includes "$<TARGET_PROPERTY:web_server_https_test,INCLUDE_DIRECTORIES>")
  set(definitions "$<TARGET_PROPERTY:web_server_https_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${refused_flags} CONTENT
    "-I$<JOIN:${includes},\n-I>\n$<$<BOOL:${definitions}>:-D$<JOIN:${definitions},\n-D>>\n")
  set(refused_source ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_server_refused.cpp)
  set(refused_texts "compiles" "no handler takes this object" "no handler takes this object"
    "an option is there twice" "an option is there twice" "an option is there twice"
    "an option is there twice" "a name for a server that refuses them"
    "an option is there twice" "over http others on the network can read the password"
    "an option is there twice" "net::run_on_every_core was not given this object"
    "this handler can change an object that was given as const"
    "this handler can change an object that was given as const"
    "what this sync::guarded holds has a part of one core"
    "or all change a global one at the same time"
    "what this sync::guarded holds has a part of one core"
    "answer_refusal is called on no request in this form"
    "answer_refusal is called on no request in this form"
    "two state objects have answer_refusal" "web::at has the port already"
    "web::at names one address" "web_at_takes_an_address_and_a_port"
    "leads others to every address of this machine"
    "over http others on the network can read the password"
    "HTTP/3 is always encrypted" "an option is there twice"
    "this network has no hold_datagrams"
    "several cores needs the network's bind_beside")
  foreach(n RANGE 28)
    add_test(NAME web_server_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${refused_flags} ${refused_source})
    set_tests_properties(web_server_refused_${n} PROPERTIES TIMEOUT 60
      LABELS "build-nothing;compiler-contract:${refused_source}")
    if(NOT n EQUAL 0)
      list(GET refused_texts ${n} text)
      set_tests_properties(web_server_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${text}")
    endif()
  endforeach()
endif()
# Its page source is one that the test empties, so it is a program of its own.
vtr_test(NAME web_server_memory_test SOURCES tests/web_server_memory_test.cpp
  DEPS web-server network-testing tls-connect REFUSES_NTH)
if(TARGET web_server_memory_test)
  set_target_properties(web_server_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(web_server_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_test(NAME web_server_h2_memory_test SOURCES tests/web_server_h2_memory_test.cpp
  DEPS web-server network-testing REFUSES_NTH)
vtr_test(NAME web_server_h3_memory_test SOURCES tests/web_server_h3_memory_test.cpp
  DEPS web-server tls-connect network-testing random REFUSES_NTH)
vtr_test(NAME web_server_h3_places_test SOURCES tests/web_server_h3_places_test.cpp
  DEPS web-server tls-connect network-testing random REFUSES_NTH)
foreach(test web_server_memory_test web_server_h2_memory_test web_server_h3_memory_test
    web_server_h3_places_test)
  if(TARGET ${test})
    # throw-trace stays an archive: compiled in, its src/uncaught.cpp takes the place of
    # coro's weak escaped_detached and needs the capture, which this program does not have. So
    # does web's error page, whose object Windows' linker looks through though nobody calls it.
    get_target_property(sources ${test} SOURCES)
    list(FILTER sources EXCLUDE REGEX "/throw-trace/|/web/src/error_page[.]cpp$")
    set_target_properties(${test} PROPERTIES SOURCES "${sources}")
  endif()
endforeach()
# Its client makes the system's resolver, and asks it nothing: the server has an address.
vtr_test(NAME web_server_system_test SOURCES tests/web_server_system_test.cpp
  DEPS web-server web-client net-system ASKS_NAMES)
vtr_test(NAME web_server_h3_system_test SOURCES tests/web_server_h3_system_test.cpp
  DEPS web-server net-system random)
# Linux's descriptors, which Windows has no limit of.
vtr_test(NAME web_server_descriptors_test SOURCES tests/web_server_descriptors_test.cpp
  DEPS web-server net-linux uring)
# Its clients make the system's resolver, and ask it nothing.
vtr_test(NAME web_server_threads_test SOURCES tests/web_server_threads_test.cpp
  DEPS web-server web-client net-system sync ASKS_NAMES)
vtr_fuzz(NAME web_server_kept_file_fuzz SOURCES fuzz/kept_file_fuzz.cpp
  DEPS web-server crypto random x509 CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME web_server_sign_in_fuzz SOURCES fuzz/sign_in_fuzz.cpp
  DEPS web-server CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/sign_in_corpus)
vtr_benchmark(NAME web_server_bench SOURCES benchmarks/web_server_bench.cpp
  DEPS web-server net-linux uring)
# The drivers share session.py.
vtr_example(NAME porch_lamp SOURCES examples/porch_lamp.cpp examples/porch.hpp examples/session.py
  DEPS web-server net-linux uring
  OUTPUT examples/porch_lamp.out DRIVER examples/porch_lamp.py FOOTPRINT web-server)
vtr_example(NAME porch_lamp_https SOURCES examples/porch_lamp_https.cpp examples/porch.hpp
  DEPS web-server net-linux uring
  OUTPUT examples/porch_lamp_https.out DRIVER examples/porch_lamp_https.py)
# Its driver gets the lamp's files by the script.
vtr_example(NAME porch_lamp_signed SOURCES examples/porch_lamp_signed.cpp examples/porch.hpp
  examples/copy_certificate.sh
  DEPS web-server net-linux uring
  OUTPUT examples/porch_lamp_signed.out DRIVER examples/porch_lamp_signed.py)
if(WIN32) # built and not run: it lets others in, which no test may do there
  vtr_example(NAME porch_lamp_name SOURCES examples/porch_lamp_name.cpp examples/porch.hpp
    DEPS web-server net-system)
  vtr_example(NAME porch_lamp_home SOURCES examples/porch_lamp_home.cpp examples/porch.hpp
    DEPS web-server net-system)
else()
  vtr_example(NAME porch_lamp_name SOURCES examples/porch_lamp_name.cpp examples/porch.hpp
    DEPS web-server net-linux uring
    OUTPUT examples/porch_lamp_name.out DRIVER examples/porch_lamp_name.py)
  vtr_example(NAME porch_lamp_home SOURCES examples/porch_lamp_home.cpp examples/porch.hpp
    DEPS web-server net-linux uring
    OUTPUT examples/porch_lamp_home.out DRIVER examples/porch_lamp_home.py)
endif()
vtr_example(NAME bills SOURCES examples/bills.cpp DEPS web-server crypto net-linux uring
  OUTPUT examples/bills.out DRIVER examples/bills.py)
vtr_example(NAME kettle SOURCES examples/kettle.cpp DEPS web-server web-json net-linux uring
  OUTPUT examples/kettle.out DRIVER examples/kettle.py)
vtr_example(NAME box_office SOURCES examples/box_office.cpp
  DEPS web-server web-json net-linux uring
  OUTPUT examples/box_office.out DRIVER examples/box_office.py)
vtr_example(NAME greenhouse SOURCES examples/greenhouse.cpp
  DEPS web-server web-json net-linux uring
  OUTPUT examples/greenhouse.out DRIVER examples/greenhouse.py)
vtr_example(NAME next_bus SOURCES examples/next_bus.cpp
  DEPS web-server web-json net-linux uring
  OUTPUT examples/next_bus.out DRIVER examples/next_bus.py)
if(TEST next_bus_runs) # its driver skips without a curl that has HTTP/3
  set_tests_properties(next_bus_runs PROPERTIES SKIP_RETURN_CODE 77)
endif()
vtr_example(NAME ferry SOURCES examples/ferry.cpp
  DEPS web-server web-json net-linux uring sync
  OUTPUT examples/ferry.out DRIVER examples/ferry.py)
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
  # A server that makes its own certificate links nothing that reads a given one, and the reverse.
  add_test(NAME web_server_own_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp_https>
    --forbid given_identity --forbid pem --require own_identity)
  add_test(NAME web_server_given_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp_signed>
    --forbid own_identity --forbid "x509::issue" --require given_identity --require pem)
  set_tests_properties(web_server_own_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp_https" TIMEOUT 60)
  set_tests_properties(web_server_given_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp_signed" TIMEOUT 60)
  set_tests_properties(web_server_plain_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp" TIMEOUT 60)
  set_tests_properties(web_server_https_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp_https" TIMEOUT 60)
  # The same of web::found_as and multicast DNS.
  set(of_name "vtr::mdns::" "neighborhood" "server_name")
  list(TRANSFORM of_name PREPEND "--forbid;" OUTPUT_VARIABLE without)
  list(TRANSFORM of_name PREPEND "--require;" OUTPUT_VARIABLE with)
  add_test(NAME web_server_nameless_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp> ${without})
  add_test(NAME web_server_name_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp_name> ${with})
  set_tests_properties(web_server_nameless_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp" TIMEOUT 60)
  set_tests_properties(web_server_name_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp_name" TIMEOUT 60)
  # The same of web::password, over https too; and with it alone nothing of TLS.
  set(of_password "sign_in" "own_password" "password_guard")
  list(TRANSFORM of_password PREPEND "--forbid;" OUTPUT_VARIABLE without)
  list(TRANSFORM of_password PREPEND "--require;" OUTPUT_VARIABLE with)
  add_test(NAME web_server_open_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp_https> ${without})
  add_test(NAME web_server_home_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:porch_lamp_home> ${with})
  # The made-up network's clock counts days with x509's constexpr function, which an unoptimized
  # build links.
  add_test(NAME web_server_password_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_server_password_test>
    --forbid vtr::tls:: --forbid "vtr::x509::(?!der::days_from_civil)" --forbid own_identity ${with})
  set_tests_properties(web_server_open_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp_https" TIMEOUT 60)
  set_tests_properties(web_server_home_footprint PROPERTIES
    LABELS "footprint;build-target:porch_lamp_home" TIMEOUT 60)
  set_tests_properties(web_server_password_footprint PROPERTIES
    LABELS "footprint;build-target:web_server_password_test" TIMEOUT 60)
endif()
