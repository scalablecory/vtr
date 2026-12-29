cmake_minimum_required(VERSION 3.28)
project(vtr-web-json VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# web's JSON binding (decision 0108 items 1 to 7): <vtr/web/json.hpp> makes a JSON-described
# type a handler result and parameter. An adapter of its own, so that a router without it
# links no JSON code (web never depends on json). <vtr/web/time_json.hpp>: web's NTP clock
# and its status as described types (decision 0108 amendment A2).
vtr_library(NAME web-json KIND portable DEPS web json
  SOURCES src/json.cpp src/named.cpp src/checked.cpp src/time_json.cpp)
vtr_test(NAME web_json_test SOURCES tests/web_json_test.cpp DEPS web-json)
vtr_test(NAME web_json_containers_test SOURCES tests/web_json_containers_test.cpp DEPS web-json)
vtr_test(NAME web_json_time_test SOURCES tests/web_json_time_test.cpp DEPS web-json)
vtr_test(NAME web_json_serve_test SOURCES tests/web_json_serve_test.cpp
  DEPS web-json http2 executor simulation)
vtr_fuzz(NAME web_json_fuzz SOURCES fuzz/web_json_fuzz.cpp DEPS web-json
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME web_json_bench SOURCES benchmarks/web_json_bench.cpp DEPS web-json)
vtr_example(NAME web_json_first SOURCES examples/web_json_first.cpp examples/house.hpp
  DEPS web-json uring executor pools
  OUTPUT examples/web_json_first.out DRIVER examples/web_json_first.py)
vtr_example(NAME web_json_check SOURCES examples/web_json_check.cpp examples/house.hpp
  DEPS web-json OUTPUT examples/web_json_check.out FOOTPRINT web-json)
# A body parameter on a GET route, or two on one handler, does not compile; case 0 does.
if(VTR_COMPILE_TESTS)
  set(web_json_refused_includes "")
  foreach(d net/web-json net/web formats/json core/members net/http net/uri net/dns core/core
          core/allocators core/arena core/coro core/time core/pools core/buffer core/throw-trace io/async-io core/charconv)
    list(APPEND web_json_refused_includes -I${VTR_ROOT}/libraries/${d}/include)
  endforeach()
  set(web_json_refused_expect "compiles" "for a POST, PUT or PATCH route"
    "reads the request body into one parameter" "check\\(\\) has to be const"
    "is a coroutine, whose answer" "check\\(\\) has to be const, take nothing"
    "give the body one that asks it" "is a coroutine, whose answer")
  foreach(n RANGE 7)
    add_test(NAME web_json_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} ${web_json_refused_includes}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_json_refused.cpp)
    set_property(TEST web_json_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/web_json_refused.cpp")
    set_property(TEST web_json_refused_${n} APPEND PROPERTY LABELS "build-target:web_json_test")
    set_tests_properties(web_json_refused_${n} PROPERTIES
      TIMEOUT 60)
    if(NOT n EQUAL 0)
      list(GET web_json_refused_expect ${n} expect)
      set_tests_properties(web_json_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
