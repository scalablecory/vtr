# The shop of benchmarks/suite/contract.md on vtr's web framework, and its twin.
cmake_minimum_required(VERSION 3.28)
project(vtr-shop VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/vtr.cmake)

set(shop_deps web-server web-json json postgres memcached passwords crypto timebase random network
  executor coro sync async-io arena time)
vtr_example(NAME shop SOURCES main.cpp DEPS ${shop_deps} net-system)
vtr_test(NAME shop_test SOURCES tests/shop_test.cpp
  DEPS ${shop_deps} web-client network-testing)
