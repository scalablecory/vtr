cmake_minimum_required(VERSION 3.28)
project(vtr-network-testing VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only, as `simulation` is, and a component of its own so that no program links that.
vtr_library(NAME network-testing KIND portable
  DEPS core coro time buffer pools random async-io executor sync dns mdns http network ntp simulation
       timebase crypto x509 tls tls-stream tls-connect
  SOURCES src/made_up_network.cpp src/made_up_ports.cpp src/made_up_links.cpp
          src/made_up_neighbor.cpp src/made_up_shared_socket.cpp src/datagram_server.cpp src/private_server.cpp src/server.cpp
          src/test_authority.cpp src/web_server.cpp)
foreach(t network_testing_test network_testing_server_test network_testing_links_test
          network_testing_cores_test network_testing_cores_ends_test
          network_testing_cores_together_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS network-testing)
endforeach()
# What a program on every core may not be given (tests/network_testing_cores_refused.cpp), with the
# words that each refusal has; case 0 compiles.
if(TARGET network_testing_cores_test AND VTR_COMPILE_TESTS)
  set(cores_flags ${CMAKE_CURRENT_BINARY_DIR}/cores_refused_flags.rsp)
  set(cores_definitions "$<TARGET_PROPERTY:network_testing_cores_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${cores_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:network_testing_cores_test,INCLUDE_DIRECTORIES>,\n-I>\n$<$<BOOL:${cores_definitions}>:-D$<JOIN:${cores_definitions},\n-D>>\n")
  set(cores_expect ""
    "every core would change this object"
    "the program captures nothing"
    "a pointer, a view or a std::function"
    "a pointer, a view or a std::function"
    "belongs to one core"
    "every core would change this object"
    "net::one_each: no constructor takes"
    "a pointer, a view or a std::function"
    "a pointer, a view or a std::function"
    "a pointer, a view or a std::function"
    "a pointer, a view or a std::function"
    "a pointer, a view or a std::function"
    "a pointer, a view or a std::function"
    "net::one_each: it keeps what is made in the call"
    "what this sync::guarded holds has a part of one core"
    "what this sync::guarded holds has a part of one core"
    "what this sync::guarded holds has a part of one core"
    "another part of a network belongs to one core")
  foreach(n RANGE 18)
    add_test(NAME network_testing_cores_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${cores_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/network_testing_cores_refused.cpp)
    set_tests_properties(network_testing_cores_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/network_testing_cores_refused.cpp")
    if(NOT n EQUAL 0)
      list(GET cores_expect ${n} expect)
      set_tests_properties(network_testing_cores_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION
        "${expect}")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME network_testing_bench SOURCES benchmarks/network_testing_bench.cpp
  DEPS network-testing)
vtr_example(NAME many_seeds SOURCES examples/many_seeds.cpp DEPS network-testing
  OUTPUT examples/many_seeds.out FOOTPRINT network-testing)
