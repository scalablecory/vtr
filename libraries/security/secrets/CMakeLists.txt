cmake_minimum_required(VERSION 3.28)
project(vtr-secrets VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only in the registry, as `network-testing` is: it keeps files, in std::string and
# std::vector.
vtr_library(NAME secrets KIND portable HEADER_ONLY DEPS core random)
vtr_test(NAME secrets_test SOURCES tests/secrets_test.cpp DEPS secrets)
vtr_test(NAME secrets_console_test SOURCES tests/secrets_console_test.cpp DEPS secrets)
# It replaces operator new, which ThreadSanitizer's runtime defines.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME secrets_erase_test SOURCES tests/secrets_erase_test.cpp DEPS secrets)
endif()
vtr_fuzz(NAME secrets_fuzz SOURCES fuzz/secrets_fuzz.cpp DEPS secrets
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME secrets_bench SOURCES benchmarks/secrets_bench.cpp DEPS secrets-system)
vtr_example(NAME secrets_key SOURCES examples/secrets_key.cpp
  DEPS secrets-system random-system crypto
  OUTPUT examples/secrets_key.out DRIVER examples/secrets_key.py)
vtr_example(NAME secrets_first SOURCES examples/secrets_first.cpp DEPS secrets-system random-system
  OUTPUT examples/secrets_first.out DRIVER examples/secrets_first.py FOOTPRINT secrets)
vtr_example(NAME secrets_token SOURCES examples/secrets_token.cpp DEPS secrets-system
  OUTPUT examples/secrets_token.out DRIVER examples/secrets_token.py)
