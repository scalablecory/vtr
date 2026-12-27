# The theme studio: a static page that runs vtr::theme (README.md). On the preset `wasm` its
# module, its files in one folder and its tests in a browser; on a host the tests of the same
# code natively, and those that compile the C++ that the page writes.
set(studio_sources studio/color_text.cpp studio/design.cpp studio/field.cpp studio/link.cpp
  studio/notes.cpp studio/paste.cpp studio/screens.cpp studio/snippet.cpp)

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  # `theme_studio` is the whole page; the module alone leaves an old page in the folder.
  vtr_wasm_module(NAME theme_studio_module SOURCES studio/page.cpp studio/page_field.cpp
      studio/outline.cpp ${studio_sources}
    DEPS wasm theme color fmath charconv)
  # The page as a server needs it: these files and no other. Its letters, buttons and header are
  # those of the website's pages, from their own sheet.
  set(site ${CMAKE_CURRENT_BINARY_DIR}/site)
  set(page page/index.html ../website/page/site.css page/studio.css page/studio.js page/preview.js)
  set(files ${page})
  list(TRANSFORM files PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
  add_custom_target(theme_studio ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${site}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${files}
      ${VTR_ROOT}/hal/wasm/page/module.js $<TARGET_FILE:theme_studio_module> ${site}
    DEPENDS theme_studio_module)
  vtr_browser_test(NAME theme_studio_page_test PAGE tests/page_test.html MODULES theme_studio_module
    FILES ${page}
    EXPECT tests/page_test.txt SCREEN srgb RUNNER)
  vtr_browser_test(NAME theme_studio_screen_test PAGE tests/screen_test.html
    MODULES theme_studio_module
    FILES ${page}
    EXPECT tests/screen_test.txt SCREEN p3 RUNNER)
  vtr_browser_test(NAME theme_studio_keys_test PAGE tests/keys_test.html MODULES theme_studio_module
    FILES ${page}
    EXPECT tests/keys_test.txt SCREEN srgb RUNNER)
  vtr_browser_test(NAME theme_studio_steady_test PAGE tests/steady_test.html
    MODULES theme_studio_module
    FILES ${page}
    EXPECT tests/steady_test.txt SCREEN srgb RUNNER)
  return()
endif()

set(studio_deps theme color fmath charconv)
vtr_test(NAME studio_core_test SOURCES tests/studio_core_test.cpp ${studio_sources}
  DEPS ${studio_deps})
vtr_test(NAME studio_field_test SOURCES tests/studio_field_test.cpp studio/field.cpp
    studio/outline.cpp
  DEPS ${studio_deps})
vtr_test(NAME studio_snippet_test SOURCES tests/studio_snippet_test.cpp ${studio_sources}
  DEPS ${studio_deps})
vtr_test(NAME studio_paste_test SOURCES tests/studio_paste_test.cpp ${studio_sources}
  DEPS ${studio_deps})
vtr_fuzz(NAME studio_link_fuzz SOURCES fuzz/link_fuzz.cpp ${studio_sources}
  DEPS ${studio_deps} CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME studio_paste_fuzz SOURCES fuzz/paste_fuzz.cpp ${studio_sources}
  DEPS ${studio_deps} CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/paste_corpus)

# The snippets of tests/snippets.txt through the compiler of this build.
if(VTR_BUILD_TESTS)
  set(snippets ${CMAKE_CURRENT_SOURCE_DIR}/tests/snippets.txt)
  set(shard ${CMAKE_CURRENT_SOURCE_DIR}/tests/snippet_shard.py)
  target_compile_definitions(studio_snippet_test PRIVATE STUDIO_SNIPPETS="${snippets}"
    STUDIO_SNIPPETS_NOW="${CMAKE_CURRENT_BINARY_DIR}/snippets_now.txt")
  foreach(n RANGE 1 6)
    set(written ${CMAKE_CURRENT_BINARY_DIR}/compiled_snippets_${n}.cpp)
    add_custom_command(OUTPUT ${written} DEPENDS ${shard} ${snippets} VERBATIM
      COMMAND ${Python3_EXECUTABLE} ${shard} write ${snippets} ${n}/6 ${written})
    vtr_test(NAME studio_compiled_${n}_test SOURCES ${written} studio/color_text.cpp
        studio/design.cpp studio/link.cpp
      DEPS ${studio_deps})
    target_include_directories(studio_compiled_${n}_test PRIVATE tests)
  endforeach()
endif()
if(VTR_COMPILE_TESTS)
  set(flags ${CMAKE_CURRENT_BINARY_DIR}/refused_flags.rsp)
  set(includes "$<TARGET_PROPERTY:studio_core_test,INCLUDE_DIRECTORIES>")
  file(GENERATE OUTPUT ${flags} CONTENT "-I$<JOIN:${includes},\n-I>\n")
  foreach(n RANGE 1 2)
    add_test(NAME studio_refused_${n} COMMAND ${Python3_EXECUTABLE} ${shard}
      refuse ${snippets} ${n}/2 -- ${CMAKE_CXX_COMPILER} -std=c++23 @${flags})
    set_tests_properties(studio_refused_${n} PROPERTIES TIMEOUT 120 LABELS build-nothing)
  endforeach()
endif()
