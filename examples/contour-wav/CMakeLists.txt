# Contour on a WAV file (README.md): the command contour_wav, and on the preset `wasm` the same
# application as a module for a web page (page/), whose page is examples/website's.
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  vtr_wasm_module(NAME contour_page SOURCES page/module.cpp DEPS wasm wav contour charconv)
  vtr_wasm_module(NAME contour_live SOURCES page/live_module.cpp DEPS wasm contour audio)
  # The files that a page needs, in one folder.
  set(site ${CMAKE_CURRENT_BINARY_DIR}/site)
  set(page ${CMAKE_CURRENT_SOURCE_DIR}/page)
  add_custom_target(contour_page_site ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${site}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${page}/worker.js ${page}/level.js ${page}/player.js
      ${VTR_ROOT}/hal/wasm/page/module.js $<TARGET_FILE:contour_page> $<TARGET_FILE:contour_live>
      ${site}
    DEPENDS contour_page contour_live)
  vtr_browser_test(NAME contour_page_test PAGE page/tests/page_test.html MODULES contour_page
    FILES page/worker.js page/level.js EXPECT page/tests/page_test.txt)
  vtr_browser_test(NAME contour_live_page_test PAGE page/tests/live_test.html MODULES contour_live
    FILES page/player.js EXPECT page/tests/live_test.txt)
  return()
endif()

vtr_example(NAME contour_wav SOURCES main.cpp DEPS wav contour audio-meter)
vtr_test(NAME contour_wav_sim SOURCES sim.cpp DEPS wav contour LABELS "sim")
vtr_test(NAME contour_wav_observer_test SOURCES observer_test.cpp DEPS wav contour audio-meter LABELS "sim")
vtr_test(NAME contour_page_visitor_test SOURCES page/tests/visitor_test.cpp DEPS wav contour charconv LABELS "sim")
vtr_test(NAME contour_page_live_test SOURCES page/tests/live_test.cpp DEPS wav contour audio charconv LABELS "sim")
vtr_fuzz(NAME contour_page_fuzz SOURCES page/tests/visitor_fuzz.cpp DEPS wav contour charconv CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/page_corpus)
vtr_fuzz(NAME contour_config_fuzz SOURCES config_fuzz.cpp DEPS wav contour CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
if(TARGET contour_wav AND VTR_BUILD_TESTS)
  add_test(NAME contour_wav_cli COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/cli_test.py ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:contour_wav>)
  # The page's results, as contour_page_test reports them, against the command's.
  add_test(NAME contour_wav_same_as_page COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/page/tests/same_as_page_test.py
    ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:contour_wav>)
  set_tests_properties(contour_wav_cli contour_wav_same_as_page PROPERTIES TIMEOUT 120
    LABELS "build-target:contour_wav")
endif()

# The kit that measures a device which this application is compared with. Its own file says why it
# is added here.
if(NOT WIN32)
  add_subdirectory(${VTR_ROOT}/research/projects/smartvektor/measuring_kit
    ${CMAKE_BINARY_DIR}/vtr/measuring-kit)
endif()
