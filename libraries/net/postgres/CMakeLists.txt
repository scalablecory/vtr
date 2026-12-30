cmake_minimum_required(VERSION 3.28)
project(vtr-postgres VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME postgres KIND portable
  DEPS core members crypto timebase time allocators arena coro executor sync async-io network
  SOURCES src/batch.cpp src/error.cpp src/line.cpp src/message.cpp src/pool.cpp src/row_type.cpp
    src/session.cpp src/sign_in.cpp src/startup.cpp)
vtr_test(NAME postgres_message_test SOURCES tests/postgres_message_test.cpp DEPS postgres)
vtr_test(NAME postgres_statement_test SOURCES tests/postgres_statement_test.cpp DEPS postgres)
vtr_test(NAME postgres_value_test SOURCES tests/postgres_value_test.cpp DEPS postgres)
vtr_test(NAME postgres_sign_in_test SOURCES tests/postgres_sign_in_test.cpp DEPS postgres)
vtr_test(NAME postgres_startup_test SOURCES tests/postgres_startup_test.cpp DEPS postgres)
vtr_test(NAME postgres_session_test SOURCES tests/postgres_session_test.cpp DEPS postgres)
foreach(t postgres_batch_test postgres_care_test postgres_database_test postgres_random_test
    postgres_trouble_test postgres_turn_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS postgres network-testing simulation)
endforeach()
vtr_test(NAME postgres_memory_test SOURCES tests/postgres_memory_test.cpp
  DEPS postgres network-testing REFUSES_NTH)
vtr_benchmark(NAME postgres_bench SOURCES benchmarks/postgres_bench.cpp DEPS postgres net-system)
vtr_example(NAME lamp_shop SOURCES examples/lamp_shop.cpp examples/lamp_shop.hpp
    examples/lamp_server.py
  DEPS postgres net-system OUTPUT examples/lamp_shop.out DRIVER examples/lamp_shop.py
  FOOTPRINT postgres)
vtr_example(NAME lamp_report SOURCES examples/lamp_report.cpp DEPS postgres net-system
  OUTPUT examples/lamp_report.out DRIVER examples/lamp_report.py)
vtr_example(NAME lamp_shop_test SOURCES examples/lamp_shop_test.cpp
  DEPS postgres network-testing OUTPUT examples/lamp_shop_test.out)
vtr_example(NAME postgres_cost SOURCES examples/postgres_cost.cpp
  DEPS postgres network-testing OUTPUT examples/postgres_cost.out)
# Each starts a server of its own (tests/own_server.py), where PostgreSQL is there.
foreach(t lamp_shop_runs lamp_report_runs)
  if(TEST ${t})
    set_tests_properties(${t} PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endforeach()
# Against a real server, one for each: the types, the errors and a late request to cancel; and
# many callers while the server's processes, and the server, go and come back. The limit of time is
# for one that hangs: they take 15 s, and several times that on a busy machine.
if(VTR_BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
  vtr_require(net-linux)
  add_executable(postgres_peer tests/postgres_peer.cpp)
  target_link_libraries(postgres_peer PRIVATE vtr::postgres vtr::net-linux)
  _vtr_link_common(postgres_peer)
  foreach(part peer outage)
    add_test(NAME postgres_${part}_test COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/postgres_peer_test.py $<TARGET_FILE:postgres_peer> ${part})
    set_tests_properties(postgres_${part}_test PROPERTIES
      LABELS "build-target:postgres_peer" TIMEOUT 300 SKIP_RETURN_CODE 77)
  endforeach()
endif()
vtr_fuzz(NAME postgres_fuzz SOURCES fuzz/postgres_fuzz.cpp DEPS postgres
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
