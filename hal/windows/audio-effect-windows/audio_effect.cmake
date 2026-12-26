# vtr_audio_effect(NAME night SOURCES night.cpp [VERSION 1.2] [DEPS contour])
#
# Makes night.dll of a source that has VTR_AUDIO_EFFECT (vtr/audio_effect/effect.hpp): an
# audio processing object for Windows 11, decision 0254 item 14. DEPS are vtr components. The
# DLL needs nothing beside it: Microsoft's C++ library is inside of it. The program that installs
# it (vtr/audio_effect/installation.hpp) makes the files that Windows wants for that.
include_guard(GLOBAL)

function(vtr_audio_effect)
  cmake_parse_arguments(A "" "NAME;VERSION" "SOURCES;DEPS" ${ARGN})
  if(NOT A_NAME OR NOT A_SOURCES)
    message(FATAL_ERROR "vtr_audio_effect: it needs a NAME and SOURCES")
  endif()
  if(NOT A_VERSION)
    set(A_VERSION 1.0)
  endif()
  if(NOT A_VERSION MATCHES "^([0-9]+)\\.([0-9]+)(\\.[0-9]+)?$")
    message(FATAL_ERROR "vtr_audio_effect(${A_NAME}): the VERSION is 1.2 or 1.2.3")
  endif()
  set(major ${CMAKE_MATCH_1})
  set(minor ${CMAKE_MATCH_2})
  add_library(${A_NAME} MODULE ${A_SOURCES})
  target_compile_definitions(${A_NAME} PRIVATE
    VTR_AUDIO_EFFECT_MAJOR=${major} VTR_AUDIO_EFFECT_MINOR=${minor})
  foreach(d IN ITEMS audio-effect-windows LISTS A_DEPS)
    vtr_require(${d})
    vtr_target_name(${d} dt)
    target_link_libraries(${A_NAME} PRIVATE ${dt})
  endforeach()
  target_link_libraries(${A_NAME} PRIVATE vtr_warnings vtr_profile)
  # A DLL with a manifest inside does not load in the audio engine's process, by Microsoft's
  # guide. It stands among the libraries because the last such option counts, and CMake writes
  # its own /MANIFEST:EMBED behind the options. `testing::engine` refuses a DLL that has one.
  target_link_libraries(${A_NAME} PRIVATE -Wl,/MANIFEST:NO)
  # The exports take the object's code out of the library.
  # (LINKER: would take the comma for the end of an option.)
  target_link_options(${A_NAME} PRIVATE
    "SHELL:-Xlinker /EXPORT:DllGetClassObject,PRIVATE"
    "SHELL:-Xlinker /EXPORT:DllCanUnloadNow,PRIVATE")
  set_target_properties(${A_NAME} PROPERTIES PREFIX "")
endfunction()

# vtr_carries_effect(<program> <effect> <source>): the program's source has
# `#embed "<effect>.dll"`. Two things would put an older DLL inside:
# - A compiler cache (ccache 4.9) does not know #embed: nothing of the program comes from there.
# - `add_dependencies` lets the source compile once the DLL's sources are compiled, before the
#   DLL is linked anew: so the source depends on the DLL's file (OBJECT_DEPENDS).
function(vtr_carries_effect program effect source)
  if(TARGET ${program})
    get_target_property(built_in ${effect} BINARY_DIR)
    set_source_files_properties(${source} PROPERTIES
      OBJECT_DEPENDS ${built_in}/${effect}.dll
      COMPILE_OPTIONS "--embed-dir=${built_in}")
    set_target_properties(${program} PROPERTIES CXX_COMPILER_LAUNCHER "")
    add_dependencies(${program} ${effect})
  endif()
endfunction()
