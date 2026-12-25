# The website (README.md): on the preset `wasm` the site, made of the first page and the theme
# studio, and its tests in a browser; on a host the program that makes its colors, and the test
# of the script that makes the site.
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  # The live piece about TCP: two ends of a connection and the wire that a person breaks.
  vtr_wasm_module(NAME website_wire SOURCES wire/wire.cpp DEPS wasm tcp)
  # In a folder named as GitHub names a project's pages, so that every link is tried below one.
  set(root ${CMAKE_CURRENT_BINARY_DIR}/site)
  add_custom_target(website ALL VERBATIM
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/make_site.py --out ${root}/vtr
      --studio ${CMAKE_BINARY_DIR}/vtr/theme-studio/site
      --wire $<TARGET_FILE:website_wire>
    DEPENDS theme_studio_site website_wire)
  if(VTR_BUILD_TESTS)
    # A folder's address gives its index.html, as on GitHub Pages. With ?wide the page has the
    # wide letters of another system (tools/browser/page.js).
    foreach(address page_test.html page_test.html?wide keys_test.html)
      string(REPLACE ".html" "" page ${address})
      string(REPLACE "?" "_" name ${page})
      string(REPLACE "?wide" "" page ${page})
      add_test(NAME website_${name} COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/browser/run_page.py --mount /vtr ${root}/vtr
        --mount /vtr/ ${root}/vtr/index.html
        --mount /vtr/theme-studio/ ${root}/vtr/theme-studio/index.html
        --mount / ${CMAKE_CURRENT_SOURCE_DIR}/tests
        --expect ${CMAKE_CURRENT_SOURCE_DIR}/tests/${page}.txt ${address})
      set_tests_properties(website_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120
        LABELS build-target:website)
    endforeach()
  endif()
  return()
endif()

vtr_example(NAME website_colors SOURCES colors.cpp DEPS theme OUTPUT colors.css)
if(VTR_BUILD_TESTS)
  add_test(NAME website_make_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/make_site_test.py)
  set_tests_properties(website_make_test PROPERTIES TIMEOUT 60 LABELS build-nothing)
endif()
