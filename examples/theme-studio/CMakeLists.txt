# The theme studio: a static page that runs vtr::theme (README.md). On the preset `wasm` its
# module, its files in one folder and its tests in a browser; on a host the tests of the same
# code natively, and those that compile the C++ that the page writes.
set(studio_sources studio/design.cpp studio/link.cpp studio/notes.cpp studio/snippet.cpp)

if(CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  vtr_wasm_module(NAME theme_studio SOURCES studio/page.cpp ${studio_sources}
    DEPS wasm theme color fmath charconv)
  # The page as a server needs it: these files and no other.
  set(site ${CMAKE_CURRENT_BINARY_DIR}/site)
  set(files page/index.html page/studio.css page/studio.js page/preview.js)
  list(TRANSFORM files PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
  add_custom_target(theme_studio_site ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${site}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${files}
      ${VTR_ROOT}/hal/wasm/page/module.js $<TARGET_FILE:theme_studio> ${site}
    DEPENDS theme_studio)
  return()
endif()
