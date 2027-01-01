# The load tool of the benchmark suite (decision 0285): it makes requests of a web server and says
# how many a second it answers and how long they take.
cmake_minimum_required(VERSION 3.28)
project(vtr-load VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

set(load_deps network http http2 http3 qpack quic dns random arena executor sync async-io buffer coro
  time crypto tls tls-connect x509 net-system json)
set(load_scenarios scenario.cpp shop.cpp web_tests.cpp)
if(WIN32)
  set(load_system built_windows.cpp cold_windows.cpp computer_windows.cpp python_windows.cpp
    machine_windows.cpp server_process_windows.cpp system_windows.cpp windows_calls.cpp)
else()
  set(load_system built_linux.cpp cold_linux.cpp computer_linux.cpp python_linux.cpp
    server_process_linux.cpp system_linux.cpp)
endif()
vtr_example(NAME load SOURCES main.cpp runs.cpp shares.cpp run_watch.cpp options.cpp report.cpp
  course.cpp trend.cpp secure.cpp server_process.cpp machine_times.cpp result.cpp kept_work.cpp ${load_scenarios}
  ${load_system}
  DEPS ${load_deps} uri json ASKS_NAMES)
# On Windows too these are the paths of WSL, where the build is made and the scripts run.
set_source_files_properties(built_linux.cpp built_windows.cpp PROPERTIES COMPILE_DEFINITIONS
  VTR_SUITE_BUILT="${CMAKE_CURRENT_SOURCE_DIR}/../built.py")
set_source_files_properties(kept_work.cpp PROPERTIES COMPILE_DEFINITIONS
  VTR_SUITE_DATABASE="${CMAKE_CURRENT_SOURCE_DIR}/../database.py")
set_source_files_properties(server_process_windows.cpp PROPERTIES COMPILE_DEFINITIONS
  VTR_SUITE_LOOKS="${CMAKE_CURRENT_SOURCE_DIR}/../looks.py")
if(TARGET load) # what a result says of the program that measured
  string(TOUPPER "${CMAKE_BUILD_TYPE}" load_build)
  add_custom_command(TARGET load POST_BUILD
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../built.py --note
      $<TARGET_FILE:load>
      "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} ${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${load_build}}"
    VERBATIM)
  if(WIN32)
    target_link_libraries(load PRIVATE iphlpapi ntdll shell32 ws2_32 advapi32)
  endif()
endif()
if(WIN32)
  vtr_test(NAME load_machine_test SOURCES tests/load_machine_test.cpp machine_windows.cpp
    DEPS net-system network buffer coro async-io)
  vtr_test(NAME load_look_windows_test SOURCES tests/load_look_windows_test.cpp server_process.cpp
    server_process_windows.cpp system_windows.cpp windows_calls.cpp DEPS async-io json time)
  if(TARGET load_look_windows_test)
    target_link_libraries(load_look_windows_test PRIVATE iphlpapi ntdll shell32 ws2_32
      advapi32)
  endif()
endif()
if(NOT WIN32)
  vtr_test(NAME load_kept_work_test SOURCES tests/load_kept_work_test.cpp kept_work.cpp
    python_linux.cpp cold_linux.cpp report.cpp course.cpp trend.cpp options.cpp result.cpp
    ${load_scenarios}
    DEPS ${load_deps} uri json)
  vtr_example(NAME load_plain_server SOURCES tests/plain_server.cpp)
  vtr_test(NAME load_share_test SOURCES tests/load_share_test.cpp server_process.cpp
    server_process_linux.cpp DEPS async-io json time random)
  vtr_test(NAME load_course_test SOURCES tests/load_course_test.cpp server_process.cpp
    server_process_linux.cpp options.cpp report.cpp course.cpp trend.cpp secure.cpp
    ${load_scenarios}
    DEPS ${load_deps} uri)
  vtr_test(NAME load_system_test SOURCES tests/load_system_test.cpp system_linux.cpp DEPS time)
endif()
if(TARGET load AND VTR_BUILD_TESTS AND VTR_URING_RUNS AND NOT CMAKE_CROSSCOMPILING)
  foreach(name load_program_test load_warm_up_test load_https_test load_server_cpu_test
      load_no_share_test load_machine_share_test load_long_run_test load_built_test
      load_scenario_program_test)
    add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/${name}.py
      $<TARGET_FILE:load> $<TARGET_FILE:load_plain_server>)
    set_tests_properties(${name} PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE
      LABELS "build-target:load;build-target:load_plain_server")
  endforeach()
  vtr_example(NAME load_played_page SOURCES tests/played_page.cpp result.cpp options.cpp report.cpp
    course.cpp trend.cpp secure.cpp ${load_scenarios} DEPS ${load_deps} uri json)
  add_test(NAME load_result_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/load_result_test.py
    $<TARGET_FILE:load> $<TARGET_FILE:load_plain_server> $<TARGET_FILE:load_played_page>)
  set_tests_properties(load_result_test PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE
    LABELS "build-target:load;build-target:load_plain_server;build-target:load_played_page")
  foreach(name again_test beside_test compare_test compare_odds_test conformance_output_test connections_test
      count_runs_test databases_test evenly_test looks_test running_test share_cell_test suite_test suite_long_test
      suite_all_test suite_check_test suite_contract_test suite_ends_test on_hyperv_test trips_test warming_test)
    add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/${name}.py)
    set_tests_properties(${name} PROPERTIES TIMEOUT 120 LABELS "build-nothing")
  endforeach()
  foreach(name machine_test there_test place_test)
    add_test(NAME databases_${name} COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/../machine/tests/${name}.py)
    set_tests_properties(databases_${name} PROPERTIES TIMEOUT 60 LABELS "build-nothing")
  endforeach()
  vtr_example(NAME load_http3_server SOURCES tests/http3_server.cpp
    DEPS ${load_deps} pools network-testing)
  add_test(NAME load_http3_program_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/load_http3_program_test.py
    $<TARGET_FILE:load> $<TARGET_FILE:load_http3_server>)
  set_tests_properties(load_http3_program_test PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE
    LABELS "build-target:load;build-target:load_http3_server")
endif()
vtr_fuzz(NAME load_answers_fuzz SOURCES fuzz/answers_fuzz.cpp DEPS http arena
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME load_http2_fuzz SOURCES fuzz/http2_fuzz.cpp DEPS http http2 arena
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/http2_corpus)
vtr_fuzz(NAME load_http3_fuzz SOURCES fuzz/http3_fuzz.cpp DEPS http http3 qpack quic arena
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/http3_corpus)
vtr_fuzz(NAME load_http3_wire_fuzz SOURCES fuzz/http3_wire_fuzz.cpp secure.cpp
  DEPS ${load_deps} network-testing
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/http3_wire_corpus)
if(WIN32) # its sockets there
  set(load_sockets machine_windows.cpp server_process_windows.cpp system_windows.cpp
    windows_calls.cpp)
else()
  set(load_sockets server_process_linux.cpp)
endif()
vtr_test(NAME load_machine_times_test SOURCES tests/load_machine_times_test.cpp machine_times.cpp
  server_process.cpp secure.cpp options.cpp ${load_scenarios} ${load_sockets} DEPS ${load_deps} uri json)
if(WIN32 AND TARGET load_machine_times_test)
  target_link_libraries(load_machine_times_test PRIVATE iphlpapi ntdll shell32 ws2_32 advapi32)
endif()
vtr_test(NAME load_histogram_test SOURCES tests/load_histogram_test.cpp
  DEPS http arena time random)
vtr_test(NAME load_trend_test SOURCES tests/load_trend_test.cpp options.cpp report.cpp course.cpp
  trend.cpp secure.cpp ${load_scenarios} DEPS ${load_deps} uri)
vtr_test(NAME load_scenario_test SOURCES tests/load_scenario_test.cpp ${load_scenarios}
  DEPS crypto)
set(load_words options.cpp report.cpp course.cpp trend.cpp secure.cpp ${load_scenarios})
vtr_test(NAME load_words_test SOURCES tests/load_words_test.cpp ${load_words}
  DEPS ${load_deps} uri network-testing)
vtr_test(NAME load_full_looks_test SOURCES tests/load_full_looks_test.cpp ${load_words}
  DEPS ${load_deps} uri json network-testing)
if(NOT WIN32)
  vtr_test(NAME load_shares_test SOURCES tests/load_shares_test.cpp shares.cpp server_process.cpp
    server_process_linux.cpp ${load_words}
    DEPS ${load_deps} uri json network-testing)
endif()
vtr_test(NAME load_mix_test SOURCES tests/load_mix_test.cpp ${load_words}
  DEPS ${load_deps} uri network-testing pools)
vtr_test(NAME load_worker_test SOURCES tests/load_worker_test.cpp
  DEPS ${load_deps} network-testing TIMEOUT 60)
vtr_test(NAME load_http2_test SOURCES tests/load_http2_test.cpp ${load_words}
  DEPS ${load_deps} uri network-testing)
vtr_test(NAME load_http3_test SOURCES tests/load_http3_test.cpp ${load_words}
  DEPS ${load_deps} uri network-testing pools TIMEOUT 60)
vtr_test(NAME load_http3_faults_test SOURCES tests/load_http3_faults_test.cpp ${load_words}
  DEPS ${load_deps} uri network-testing pools TIMEOUT 60)
vtr_test(NAME load_secure_test SOURCES tests/load_secure_test.cpp ${load_words}
  DEPS ${load_deps} uri network-testing pools)
