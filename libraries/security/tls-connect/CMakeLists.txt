cmake_minimum_required(VERSION 3.28)
project(vtr-tls-connect VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME tls-connect KIND portable HEADER_ONLY
  DEPS core allocators coro time random async-io buffer executor crypto x509 tls tls-stream network)
# On the network of the system that is built for. Each names uring, the sockets of the one
# there is so far: none is registered where there is no io_uring.
vtr_test(NAME tls_connect_test SOURCES tests/tls_connect_test.cpp
  DEPS tls-connect net-linux uring x509-crypto)
# Its page source is one that the test empties, so it is a program of its own.
vtr_test(NAME tls_connect_memory_test SOURCES tests/tls_connect_memory_test.cpp
  DEPS tls-connect net-linux uring)
if(TARGET tls_connect_memory_test)
  set_target_properties(tls_connect_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(tls_connect_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
