cmake_minimum_required(VERSION 3.28)
project(vtr-web VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME web KIND portable DEPS core allocators arena uri http dns throw-trace ntp timebase charconv
  members
  SOURCES src/negotiate.cpp src/respond.cpp src/error_page.cpp src/wall_clock.cpp
  src/time_page.cpp src/page.cpp)
vtr_test(NAME web_test SOURCES tests/web_test.cpp DEPS web)
# The matcher by itself; tests/freestanding/web_match.cpp runs its cases in an image.
vtr_test(NAME web_match_test SOURCES tests/web_match_test.cpp DEPS web random)
# Tables drawn at random against a reference: other tables with another first number.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  set(match_tables ${CMAKE_CURRENT_BINARY_DIR}/match_tables.hpp)
  set(draw ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/match_tables.py 1 40
    ${match_tables})
  add_custom_command(OUTPUT ${match_tables} VERBATIM COMMAND ${draw}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/match_tables.py)
  # clang-tidy reads the test in a tree that is configured and not built.
  if(NOT EXISTS ${match_tables})
    execute_process(COMMAND ${draw} COMMAND_ERROR_IS_FATAL ANY)
  endif()
  vtr_test(NAME web_match_tables_test SOURCES tests/web_match_tables_test.cpp ${match_tables}
    DEPS web random)
  if(TARGET web_match_tables_test)
    target_include_directories(web_match_tables_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
  endif()
endif()
vtr_test(NAME web_large_table_test SOURCES tests/web_large_table_test.cpp DEPS web)
vtr_test(NAME web_table_steps_test SOURCES tests/web_table_steps_test.cpp DEPS web)
vtr_test(NAME web_heads_test SOURCES tests/web_heads_test.cpp DEPS web)
vtr_test(NAME web_created_test SOURCES tests/web_created_test.cpp DEPS web)
# Pages made from pieces: what the compiler reads, what is written, and what a browser finds.
vtr_test(NAME web_page_pieces_test SOURCES tests/web_page_pieces_test.cpp DEPS web)
vtr_test(NAME web_page_test SOURCES tests/web_page_test.cpp tests/web_page_refused.cpp DEPS web)
vtr_example(NAME web_page_browser SOURCES tests/web_page_browser.cpp DEPS web pools random)
if(TARGET web_page_browser AND VTR_BUILD_TESTS AND NOT WIN32)
  add_test(NAME web_page_browser_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_page_browser.py $<TARGET_FILE:web_page_browser>)
  set_tests_properties(web_page_browser_test PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77
    LABELS "build-target:web_page_browser")
endif()
vtr_test(NAME web_event_format_test SOURCES tests/web_event_format_test.cpp DEPS web)
vtr_test(NAME web_wall_clock_test SOURCES tests/web_wall_clock_test.cpp DEPS web)
vtr_test(NAME web_time_page_test SOURCES tests/web_time_page_test.cpp DEPS web)
vtr_test(NAME web_bind_test SOURCES tests/web_bind_test.cpp DEPS web)
vtr_test(NAME web_refusals_test SOURCES tests/web_refusals_test.cpp DEPS web)
vtr_test(NAME web_predicates_test SOURCES tests/web_predicates_test.cpp DEPS web)
vtr_test(NAME web_coro_test SOURCES tests/web_coro_test.cpp tests/web_coro_refused.cpp DEPS web)
# A body route's router pulls the body into the request's arena (scripted pieces).
vtr_test(NAME web_pull_test SOURCES tests/web_pull_test.cpp DEPS web)
# The refused files' case 0 (it compiles) is built here too: a compile command, and -Werror.
vtr_test(NAME web_filter_test SOURCES tests/web_filter_test.cpp tests/web_filter_refused.cpp
  tests/web_filter_nobody_refused.cpp DEPS web)
# Filters behind each version's server, many requests at once.
vtr_test(NAME web_filter_served_test SOURCES tests/web_filter_served_test.cpp
  DEPS web http2 http3 executor simulation random)
# Coroutine handlers over heap-block arenas: under linux-asan, a frame used after its arena
# went back is reported.
vtr_test(NAME web_arena_test SOURCES tests/web_arena_test.cpp DEPS web)
vtr_test(NAME web_serve_test SOURCES tests/web_serve_test.cpp DEPS web executor simulation)
vtr_test(NAME web_events_test SOURCES tests/web_events_test.cpp DEPS web executor simulation)
vtr_test(NAME web_events_linux_test SOURCES tests/web_events_linux_test.cpp
  DEPS web uring executor pools)
# The same kind of table served by http2's server (one table for every version).
# web_version_refused.cpp's case 0 (it compiles) is built here too, so it has a compile
# command with http2's headers (clang-tidy reads it) and is held to -Werror.
vtr_test(NAME web_h2_test SOURCES tests/web_h2_test.cpp tests/web_version_refused.cpp
  DEPS web http2 executor simulation)
# Error handlers through http's boundary: the default page (HTML, text, escaping, the
# trace) and an application's own handler.
vtr_test(NAME web_error_test SOURCES tests/web_error_test.cpp DEPS web executor simulation)
if(TARGET web_error_test)
  target_link_libraries(web_error_test PRIVATE vtr::throw-trace-capture)
endif()
vtr_test(NAME web_fetch_test SOURCES tests/web_fetch_test.cpp
  DEPS web dns netstack executor simulation)
vtr_example(NAME web_first SOURCES examples/web_first.cpp examples/lamps.hpp
  DEPS web uring executor pools OUTPUT examples/web_first.out DRIVER examples/web_first.py)
vtr_example(NAME web_lamps_test SOURCES examples/web_lamps_test.cpp examples/lamps.hpp
  DEPS web web-json OUTPUT examples/web_lamps_test.out)
vtr_example(NAME web_accounts SOURCES examples/web_accounts.cpp DEPS web web-json crypto
  OUTPUT examples/web_accounts.out)
vtr_example(NAME web_guest_book SOURCES examples/web_guest_book.cpp DEPS web web-json
  OUTPUT examples/web_guest_book.out)
vtr_example(NAME web_example SOURCES examples/web_example.cpp DEPS web
  OUTPUT examples/web_example.out FOOTPRINT web)
# Pay-for-use: the example's table has no predicate and no coroutine route, and its state no
# error handler, so none of their code (negotiation, media types, case-blind compares; the
# awaited response, the handler promise; the error page, the boundary's failure_response,
# throw-trace's capture) is in it; nor is the NTP clock, its status page or the 503 writer
# (no route returns web::unavailable), nor an events route's writer, nor http's choice of
# kind and peer watch for one; and none of web's files has a static
# initializer (a sanitizer's runtime has its own, so the name is the file's). A composition
# without web (http's example) holds none of it.
if(TARGET web_example AND VTR_BUILD_TESTS)
  add_test(NAME web_footprint_unused COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:web_example>
    --forbid "match_accept" --forbid "media_type_of" --forbid "equal_without_case"
    --forbid "read_fields" --forbid "read_query" --forbid "awaited_response"
    --forbid "handler_promise" --forbid "finish_route" --forbid "frame_arena"
    --forbid "write_error_page" --forbid "failure_response" --forbid "__wrap___cxa_"
    --forbid "throw_trace" --forbid "vtr::ntp::" --forbid "wall_clock" --forbid "format_status"
    --forbid "time_status_page" --forbid "write_unavailable" --forbid "event_writer"
    --forbid "start_events" --forbid "event_index" --forbid "start_watch" --forbid "web::page"
    --forbid "_GLOBAL__sub_I_(web_example|negotiate|respond|error_page|wall_clock|time_page|page)")
  set_tests_properties(web_footprint_unused PROPERTIES LABELS "footprint;build-target:web_example"
    TIMEOUT 60)
endif()
if(TARGET http_hello AND VTR_BUILD_TESTS)
  add_test(NAME web_footprint_absent COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:http_hello> --forbid "vtr::web::")
  set_tests_properties(web_footprint_absent PROPERTIES LABELS "footprint;build-target:http_hello"
    TIMEOUT 60)
endif()
vtr_benchmark(NAME web_bench SOURCES benchmarks/web_bench.cpp DEPS web)
vtr_benchmark(NAME web_page_bench SOURCES benchmarks/web_page_bench.cpp DEPS web)
vtr_fuzz(NAME web_match_fuzz SOURCES fuzz/match_fuzz.cpp DEPS web CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# Negotiation through the router against fuzz/accept_reference.hpp, which
# web_accept_reference_test checks by hand.
vtr_fuzz(NAME web_accept_fuzz SOURCES fuzz/accept_fuzz.cpp DEPS web
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/accept_corpus)
vtr_test(NAME web_accept_reference_test SOURCES tests/web_accept_reference_test.cpp DEPS web)
# A table that breaks a rule must not compile: each case is compiled and must fail with
# the table's own diagnostic for that rule (case 0, a table every rule allows, must
# compile). routes.hpp needs no http: the compiler and three include directories.
if(VTR_COMPILE_TESTS)
  set(web_refused_expect
    "compiles" # 0: no diagnostic expected (a list item is never empty: tools read it too)
    "match the same requests" "match the same requests" "match the same requests"
    "match the same requests" "match the same requests" "match the same requests"
    "captures of different kinds" "captures of different kinds"
    "each is the more specific" "each is the more specific"
    "an empty segment" "differ in number" "a catch-all" "match the same requests"
    "each is the more specific" "at most one json_limit" "binds no whole body"
    "no matching function for call to" "web::unauthorized: a 401 names its challenge"
    "web::status_of: a 401 names its challenge")
  list(LENGTH web_refused_expect web_refused_cases)
  math(EXPR web_refused_last "${web_refused_cases} - 1")
  foreach(n RANGE ${web_refused_last})
    add_test(NAME web_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${VTR_ROOT}/libraries/core/allocators/include -I${VTR_ROOT}/libraries/core/core/include
      -I${VTR_ROOT}/libraries/core/arena/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_refused.cpp)
    set_property(TEST web_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/web_refused.cpp")
    # The compiler is all it needs; the label keeps check.py from building the tree.
    set_property(TEST web_refused_${n} APPEND PROPERTY LABELS "build-target:web_test")
    if(NOT n EQUAL 0)
      list(GET web_refused_expect ${n} expect)
      set_tests_properties(web_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
  # A handler that names an HTTP version (a type derived from http::request or
  # http::response) does not compile (decision 0108 item 13); case 0 compiles. The router
  # needs these components' headers; http2 brings http2::response.
  set(web_version_includes "")
  foreach(d net/web net/http net/http2 net/uri net/dns core/core core/allocators core/arena core/coro
          core/time core/pools core/buffer core/throw-trace io/async-io core/charconv
          net/field-coding)
    list(APPEND web_version_includes -I${VTR_ROOT}/libraries/${d}/include)
  endforeach()
  foreach(n 0 1 2)
    add_test(NAME web_version_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} ${web_version_includes} ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_version_refused.cpp)
    set_tests_properties(web_version_refused_${n} PROPERTIES LABELS "build-target:web_test"
      TIMEOUT 60)
    if(NOT n EQUAL 0)
      set_tests_properties(web_version_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "a handler names no HTTP version")
    endif()
  endforeach()
  # A page's piece that would let a value do more than be shown, and what the compiler says.
  set(web_page_refused_expect "compiles"
    "the struct has no member `massage`. It has: id, message, read, weight, origin"
    "`.url.` could choose the site" "`.id.` stands in an attribute that is a script"
    "`id` needs a struct with a member of this name" "of it is in the piece"
    "the bool `read` stands where a word is shown" "`message` has to be a bool"
    "how many places of `weight` are shown" "`origin` is neither"
    "values are given as a plain struct" "a piece ends between tags" "`.read.` stands in a tag"
    "`.message.` needs quotes" "deleted" "constant expression|no matching")
  list(LENGTH web_page_refused_expect web_page_refused_cases)
  math(EXPR web_page_refused_last "${web_page_refused_cases} - 1")
  foreach(n RANGE ${web_page_refused_last})
    add_test(NAME web_page_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} ${web_version_includes} -I${VTR_ROOT}/libraries/core/members/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_page_refused.cpp)
    set_tests_properties(web_page_refused_${n} PROPERTIES LABELS "build-target:web_test"
      TIMEOUT 60)
    if(NOT n EQUAL 0)
      list(GET web_page_refused_expect ${n} expect)
      set_tests_properties(web_page_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
  # What a filter passes comes from nowhere else, and no route of its group is without it.
  set(web_filter_could_give "could give a handler the type that this filter passes")
  set(web_filter_not_behind "its route is not behind that filter")
  set(web_filter_refused_expect "compiles"
    "a request's body ${web_filter_could_give}" "a field ${web_filter_could_give}"
    "a field ${web_filter_could_give}" "a field ${web_filter_could_give}"
    "not one that handlers bind already" "not one that handlers bind already"
    "web::query: it reads an integer" "web::required_query: it reads an integer"
    "it stands before the routes of its group" "it stands in a web::group"
    "takes all the captures" "before the body is read" "before the body is read"
    "takes neither the request" "takes neither the request" "an events route is behind this filter"
    "it passes the type of a state object" "two filters of one route pass"
    "${web_filter_not_behind}" "${web_filter_not_behind}" "${web_filter_not_behind}"
    "${web_filter_not_behind}" "${web_filter_not_behind}" "${web_filter_not_behind}"
    "in a form that could change it" "in a form that could change it"
    "in a form that could change it" "in a form that could change it"
    "is also a base of what a web::filter" "${web_filter_not_behind}"
    "an outcome under 400" "an outcome under 400")
  foreach(n RANGE 32)
    add_test(NAME web_filter_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} ${web_version_includes}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_filter_refused.cpp)
    set_tests_properties(web_filter_refused_${n} PROPERTIES LABELS "build-target:web_test"
      TIMEOUT 60)
    if(NOT n EQUAL 0)
      list(GET web_filter_refused_expect ${n} expect)
      set_tests_properties(web_filter_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
  # A filter returns a web::result (or the task of one) whose value is somebody.
  foreach(n RANGE 29)
    add_test(NAME web_filter_nobody_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} ${web_version_includes}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_filter_nobody_refused.cpp)
    set_tests_properties(web_filter_nobody_refused_${n} PROPERTIES LABELS "build-target:web_test"
      TIMEOUT 60)
    if(n GREATER 19)
      set_tests_properties(web_filter_nobody_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "it returns a web::result with what it passes and its refusals")
    elseif(n GREATER 0)
      set_tests_properties(web_filter_nobody_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "what it passes can also mean nobody")
    endif()
  endforeach()
  # A coroutine handler without the arena that holds its frame, or taking a capture or a
  # query by reference, does not compile (decision 0102); case 0 compiles (and is built
  # into web_coro_test too, so -Werror and clang-tidy see it).
  set(web_coro_refused_expect "compiles" "takes web::arena& or const http::request&"
    "takes its captures, queries and body bytes by value"
    "takes its captures, queries and body bytes by value")
  foreach(n 0 1 2 3)
    add_test(NAME web_coro_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} ${web_version_includes} ${CMAKE_CURRENT_SOURCE_DIR}/tests/web_coro_refused.cpp)
    set_tests_properties(web_coro_refused_${n} PROPERTIES LABELS "build-target:web_test"
      TIMEOUT 60)
    if(NOT n EQUAL 0)
      list(GET web_coro_refused_expect ${n} expect)
      set_tests_properties(web_coro_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
