cmake_minimum_required(VERSION 3.28)
project(vtr-dns-over-tls VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dns-over-tls KIND portable HEADER_ONLY
  DEPS core coro time random allocators async-io buffer executor dns network x509 tls-connect)
foreach(t dns_over_tls_connections_test dns_over_tls_memory_test dns_over_tls_secure_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS dns-over-tls network-testing)
endforeach()
# Through the finished calls of other libraries, which take a network and know nothing of this one.
vtr_test(NAME dns_over_tls_test SOURCES tests/dns_over_tls_test.cpp
  DEPS dns-over-tls network-testing web-client web-server ntp-keeper sync)
vtr_test(NAME dns_over_tls_office_test SOURCES tests/dns_over_tls_office_test.cpp
  DEPS dns-over-tls web-client ntp net-config net-config-testing network-testing)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # its servers are a script's, in a network namespace
  vtr_example(NAME clinic SOURCES examples/clinic.cpp examples/clinic.hpp
    DEPS dns-over-tls web-client net-system OUTPUT examples/clinic.out DRIVER examples/clinic.py)
endif()
vtr_benchmark(NAME dns_over_tls_bench SOURCES benchmarks/dns_over_tls_bench.cpp
  DEPS dns-over-tls network-testing)
vtr_example(NAME clinic_test SOURCES examples/clinic_test.cpp
  DEPS dns-over-tls web-client network-testing OUTPUT examples/clinic_test.out)
vtr_example(NAME check_names SOURCES examples/check_names.cpp
  DEPS dns-over-tls network-testing OUTPUT examples/check_names.out FOOTPRINT dns-over-tls)
vtr_example(NAME pill_box SOURCES examples/pill_box.cpp examples/private_office.hpp
  DEPS dns-over-tls web-client ntp ntp-keeper net-config net-config-testing network-testing
  OUTPUT examples/pill_box.out)
if(TARGET dns_over_tls_memory_test) # its pages come from the test (refusing_pages.hpp)
  set_target_properties(dns_over_tls_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(dns_over_tls_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
