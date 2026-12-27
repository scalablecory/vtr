cmake_minimum_required(VERSION 3.28)
project(vtr-web-client VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME web-client KIND portable
  DEPS core allocators arena coro time async-io buffer pools executor dns uri http tls x509
    network tls-connect
  SOURCES src/answer.cpp src/kept_text.cpp src/place.cpp)
# On the network of the system that is built for, and some of its sockets without vtr.
set(plain_sockets tests/web_client_plain_sockets_linux.cpp)
if(WIN32)
  set(plain_sockets tests/web_client_plain_sockets_windows.cpp)
endif()
vtr_test(NAME web_client_test SOURCES tests/web_client_test.cpp ${plain_sockets}
  DEPS web-client net-system)
foreach(t web_client_redirect_test web_client_unasked_test web_client_file_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS web-client net-system)
endforeach()
vtr_test(NAME web_client_made_up_test SOURCES tests/web_client_made_up_test.cpp
  DEPS web-client network-testing)
foreach(t web_client_kept_test web_client_body_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS web-client net-system network-testing)
endforeach()
# These two also take the network's own resolver, for addresses that it answers by itself.
vtr_test(NAME web_client_https_test SOURCES tests/web_client_https_test.cpp
  DEPS web-client net-system ASKS_NAMES)
vtr_test(NAME web_client_memory_test SOURCES tests/web_client_memory_test.cpp ${plain_sockets}
  DEPS web-client net-system ASKS_NAMES)
if(TARGET web_client_memory_test)
  set_target_properties(web_client_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(web_client_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_benchmark(NAME web_client_bench SOURCES benchmarks/web_client_bench.cpp
  DEPS web-client net-system)
vtr_example(NAME report SOURCES examples/report.cpp DEPS web-client net-linux uring x509
  OUTPUT examples/report.out DRIVER examples/report.py)
vtr_example(NAME web_client_app_test SOURCES examples/web_client_app_test.cpp
  DEPS web-client network-testing OUTPUT examples/web_client_app_test.out)
# Their servers: on Linux small_web.py's, on Windows in the program, as small_web.py says.
set(small_web examples/small_web.py)
if(WIN32)
  list(APPEND small_web tests/web_client_small_web_windows.cpp)
endif()
vtr_example(NAME trains SOURCES examples/trains.cpp examples/trains.hpp ${small_web}
  DEPS web-client net-system json ASKS_NAMES
  OUTPUT examples/trains.out DRIVER examples/trains.py FOOTPRINT web-client)
vtr_example(NAME trains_test SOURCES examples/trains_test.cpp
  DEPS web-client json network-testing OUTPUT examples/trains_test.out)
foreach(x fetch upload)
  vtr_example(NAME ${x} SOURCES examples/${x}.cpp ${small_web} DEPS web-client net-system
    ASKS_NAMES OUTPUT examples/${x}.out DRIVER examples/${x}.py)
endforeach()
# What it prints is the compiler's: how many frames a request has is Clang's or GCC's choice.
# GCC makes one for each read, so there the last digit depends on how the bytes arrive.
set(web_cost_output "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING OR CMAKE_CXX_FLAGS)
  # no output to compare with
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(web_cost_output OUTPUT examples/web_client_cost.gcc.out DRIVER examples/web_client_cost.py)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(web_cost_output OUTPUT examples/web_client_cost.clang.out DRIVER examples/web_client_cost.py)
endif()
vtr_example(NAME web_client_cost SOURCES examples/web_client_cost.cpp
  DEPS web-client net-linux uring network-testing ${web_cost_output})
