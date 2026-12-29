cmake_minimum_required(VERSION 3.28)
project(vtr-postgres VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME postgres KIND portable
  DEPS core members crypto timebase time allocators arena coro executor sync async-io network
  SOURCES src/error.cpp src/line.cpp src/message.cpp src/pool.cpp src/row_type.cpp
    src/session.cpp src/sign_in.cpp src/startup.cpp)
vtr_test(NAME postgres_message_test SOURCES tests/postgres_message_test.cpp DEPS postgres)
vtr_test(NAME postgres_statement_test SOURCES tests/postgres_statement_test.cpp DEPS postgres)
vtr_test(NAME postgres_value_test SOURCES tests/postgres_value_test.cpp DEPS postgres)
vtr_test(NAME postgres_sign_in_test SOURCES tests/postgres_sign_in_test.cpp DEPS postgres)
vtr_test(NAME postgres_startup_test SOURCES tests/postgres_startup_test.cpp DEPS postgres)
vtr_test(NAME postgres_session_test SOURCES tests/postgres_session_test.cpp DEPS postgres)
foreach(t postgres_database_test postgres_trouble_test postgres_random_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS postgres network-testing simulation)
endforeach()
vtr_test(NAME postgres_memory_test SOURCES tests/postgres_memory_test.cpp
  DEPS postgres network-testing REFUSES_NTH)
vtr_fuzz(NAME postgres_fuzz SOURCES fuzz/postgres_fuzz.cpp DEPS postgres
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
