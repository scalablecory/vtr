# The website (README.md): on the preset `wasm` the site, made of its pages, the theme studio and
# Contour's modules, and its tests in a browser; on a host the program that makes its colors, and
# the test of the script that makes the site.
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  # In a folder named as GitHub names a project's pages, so that every link is tried below one.
  set(root ${CMAKE_CURRENT_BINARY_DIR}/site)
  add_custom_target(website ALL VERBATIM
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/make_site.py --out ${root}/vtr
      --studio ${CMAKE_BINARY_DIR}/vtr/theme-studio/site
      --contour ${CMAKE_BINARY_DIR}/vtr/contour-wav/site
    DEPENDS theme_studio_site contour_page_site)
  if(VTR_BUILD_TESTS)
    # A folder's address gives its index.html, as on GitHub Pages. With ?runner the page has the
    # letters of GitHub's runner (tools/browser/page.js).
    foreach(page first_test hello_test keys_test lists_test contour_looks_test contour_test bare_test
        calm_test)
      foreach(more "" runner)
        set(name website_${page})
        set(address ${page}.html)
        if(more)
          string(APPEND name _${more})
          string(APPEND address ?${more})
        endif()
        if(page STREQUAL "calm_test")
          set(address --calm ${address})
        endif()
        add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE}
          ${VTR_ROOT}/tools/browser/run_page.py --mount /vtr ${root}/vtr
          --mount /vtr/ ${root}/vtr/index.html
          --mount /vtr/theme-studio/ ${root}/vtr/theme-studio/index.html
          --mount /_sounds ${VTR_ROOT}/examples/contour-wav/page/tests
          --mount / ${CMAKE_CURRENT_SOURCE_DIR}/tests
          --expect ${CMAKE_CURRENT_SOURCE_DIR}/tests/${page}.txt ${address})
        set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120
          LABELS build-target:website)
      endforeach()
    endforeach()
  endif()
  return()
endif()

vtr_example(NAME website_colors SOURCES colors.cpp DEPS theme OUTPUT colors.css)
if(VTR_BUILD_TESTS)
  # Both read the tree as it is, so they fail when a guide, a board's page or the program changed
  # in a way that the site does not follow.
  add_test(NAME website_make_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/make_site_test.py)
  add_test(NAME website_lists_make_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/lists_make_test.py)
  # The list of the tests before a publication, against the workflow that publishes.
  add_test(NAME website_check_test COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_site_test.py)
  set_tests_properties(website_make_test website_lists_make_test website_check_test
    PROPERTIES TIMEOUT 60 LABELS build-nothing)
  # The compiler's own table of hello-web's routes against its page's. The program includes
  # hello.cpp; hello_web_sim has its dependencies and a host's headers.
  if(TARGET hello_web_sim)
    vtr_example(NAME website_routes_table SOURCES tests/routes_table.cpp DEPS web web-json)
  endif()
  if(TARGET website_routes_table)
    target_link_libraries(website_routes_table PRIVATE hello_web_sim)
    # The headers that hello-web's build makes of its pages, too.
    target_include_directories(website_routes_table PRIVATE
      $<TARGET_PROPERTY:hello_web_sim,INCLUDE_DIRECTORIES>)
    add_test(NAME website_routes_test COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/routes_test.py $<TARGET_FILE:website_routes_table>)
    set_tests_properties(website_routes_test PROPERTIES TIMEOUT 60
      LABELS build-target:website_routes_table)
  endif()
endif()
