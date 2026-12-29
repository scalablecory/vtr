cmake_minimum_required(VERSION 3.28)
project(vtr-postgres VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME postgres KIND portable DEPS core members crypto timebase async-io
  SOURCES src/error.cpp src/message.cpp src/row_type.cpp src/sign_in.cpp)
vtr_test(NAME postgres_message_test SOURCES tests/postgres_message_test.cpp DEPS postgres)
vtr_test(NAME postgres_statement_test SOURCES tests/postgres_statement_test.cpp DEPS postgres)
vtr_test(NAME postgres_value_test SOURCES tests/postgres_value_test.cpp DEPS postgres)
vtr_test(NAME postgres_sign_in_test SOURCES tests/postgres_sign_in_test.cpp DEPS postgres)
