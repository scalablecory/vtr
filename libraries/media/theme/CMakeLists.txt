cmake_minimum_required(VERSION 3.28)
project(vtr-theme VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME theme KIND portable HEADER_ONLY DEPS color charconv fmath)
vtr_test(NAME theme_pieces_test SOURCES tests/theme_pieces_test.cpp DEPS theme)
vtr_test(NAME theme_derive_test SOURCES tests/theme_derive_test.cpp DEPS theme)
vtr_test(NAME theme_checked_test SOURCES tests/theme_checked_test.cpp DEPS theme)
vtr_test(NAME theme_check_test SOURCES tests/theme_check_test.cpp DEPS theme)
vtr_test(NAME theme_third_test SOURCES tests/theme_third_test.cpp DEPS theme)
vtr_test(NAME theme_css_test SOURCES tests/theme_css_test.cpp DEPS theme)
vtr_test(NAME theme_unrounded_test SOURCES tests/theme_unrounded_test.cpp DEPS theme)
vtr_test(NAME theme_wide_test SOURCES tests/theme_wide_test.cpp DEPS theme)
vtr_test(NAME theme_wide_css_test SOURCES tests/theme_wide_css_test.cpp DEPS theme)
vtr_benchmark(NAME theme_bench SOURCES benchmarks/theme_bench.cpp DEPS theme)

vtr_example(NAME theme_first SOURCES examples/theme_first.cpp DEPS theme
  OUTPUT examples/theme_first.out)
vtr_example(NAME theme_oklch SOURCES examples/theme_oklch.cpp DEPS theme
  OUTPUT examples/theme_oklch.out)
vtr_example(NAME theme_wide SOURCES examples/theme_wide.cpp DEPS theme
  OUTPUT examples/theme_wide.out)
vtr_example(NAME theme_picture SOURCES examples/theme_picture.cpp DEPS theme
  OUTPUT examples/theme_picture.svg)
vtr_example(NAME theme_brand SOURCES examples/theme_brand.cpp DEPS theme
  OUTPUT examples/theme_brand.out)
vtr_example(NAME theme_calendar SOURCES examples/theme_calendar.cpp DEPS theme
  OUTPUT examples/theme_calendar.svg)
vtr_example(NAME theme_lanes SOURCES examples/theme_lanes.cpp DEPS theme
  OUTPUT examples/theme_lanes.svg)
vtr_example(NAME theme_picker SOURCES examples/theme_picker.cpp DEPS theme
  OUTPUT examples/theme_picker.out)
vtr_example(NAME theme_repair SOURCES examples/theme_repair.cpp DEPS theme
  OUTPUT examples/theme_repair.out)
vtr_example(NAME theme_terminal SOURCES examples/theme_terminal.cpp DEPS theme
  OUTPUT examples/theme_terminal.out)
vtr_example(NAME theme_app DEPS theme
  SOURCES examples/theme_app.cpp examples/app_colors.cpp examples/app_colors.hpp
  OUTPUT examples/theme_app.out FOOTPRINT theme)

# A program that reads a checked theme holds the colors it reads and nothing else of the
# library: no function, no recipe, no table.
if(TARGET theme_app AND VTR_BUILD_TESTS)
  add_test(NAME theme_only_constants_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:theme_app>
    --forbid "theme::" --forbid "color::" --forbid "fmath::")
  set_tests_properties(theme_only_constants_footprint PROPERTIES
    LABELS "footprint;build-target:theme_app" TIMEOUT 60)
endif()

# A theme that breaks a requirement does not compile, and the message says what to change.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  set(theme_refused_flags ${CMAKE_CURRENT_BINARY_DIR}/theme_refused_flags.rsp)
  set(theme_includes "$<TARGET_PROPERTY:theme_pieces_test,INCLUDE_DIRECTORIES>")
  file(GENERATE OUTPUT ${theme_refused_flags} CONTENT "-I$<JOIN:${theme_includes},\n-I>\n")
  # '.' stands for the message's ';', which would divide this list.
  set(theme_refused_expect "compiles"
    "text-soft #9a9a9a on ground #f6f5fa: contrast 2[.]59, needs 4[.]5. #707070 has it"
    "lane-2 #f0c040 on track #e6e6e9: contrast 1[.]36, needs 3[.]0. #ad7b00 has it"
    "the_theme_has_no_such_role" "the_theme_has_no_such_role"
    "to accept them, [.]expect.0x7d9e8796"
    "a_color_has_six_digits"
    "dark theme: text #222222 on ground #0e0d14: contrast 1[.]2"
    "the_theme_has_no_such_role"
    "dark theme: text #222222 on ground #0e0d14: contrast 1[.]2"
    "dark theme, a remark: accent #6d28d9 on raised #22202a has contrast 2[.]25, and a mark"
    "no role .*track.* at the place where it is named. add it before that: [.]add.track"
    "compiles"
    "are one color: there is no room for so many. ask for fewer"
    "compiles"
    "text-soft #9a9a9a on ground #f6f5fa: contrast 2[.]59, needs 4[.]5. #707070 has it"
    "a complement is one color, so there is no third to find: [.]third.0x[.][.][.]. gives one"
    "no role .*third-text.*[.]third.. gives"
    "compiles")
  # A tenth less than clang allows in one constant expression, so that a theme does not end
  # just below the limit.
  set(theme_refused_steps)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(theme_refused_steps -fconstexpr-steps=950000)
  endif()
  set(theme_wide_refused_expect "compiles" "compiles" "compiles"
    "dark theme for P3 screens: accent-text oklch.0[.]59863 .*: contrast 4[.]43, needs 4[.]5"
    "brand: no screen has this color, not even one of Rec[.] 2020. the nearest here is #"
    "to accept them, [.]expect.0xc8630d9e"
    "give the whole theme to write_wide_css, or say srgb_alone"
    "write them with write_wide_css_properties, and these with srgb_alone"
    "rec2020_on_hdr is for a theme with colors beyond P3, and this one has none"
    "wide_pixel is for a theme with colors beyond sRGB, and this one has none"
    "compiles" "compiles" "compiles" "compiles" "compiles" "compiles" "compiles")
  # Never built, and not to be removed: it puts the two files in the compile database, where
  # clang-tidy reads their flags, and a gate refuses a changed source that is not in it.
  add_library(theme_refused_flags OBJECT EXCLUDE_FROM_ALL tests/theme_refused.cpp
    tests/theme_wide_refused.cpp)
  target_link_libraries(theme_refused_flags PRIVATE vtr::theme)
  target_compile_definitions(theme_refused_flags PRIVATE VTR_CASE=0)
  foreach(file theme_refused theme_wide_refused)
    set(n 0)
    foreach(expect IN LISTS ${file}_expect)
      add_test(NAME ${file}_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
        -fsyntax-only -DVTR_CASE=${n} @${theme_refused_flags} ${theme_refused_steps}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/${file}.cpp)
      set_tests_properties(${file}_${n} PROPERTIES TIMEOUT 60)
      set_property(TEST ${file}_${n} APPEND PROPERTY LABELS build-nothing
        "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/${file}.cpp")
      if(NOT expect STREQUAL "compiles")
        set_tests_properties(${file}_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
      endif()
      math(EXPR n "${n} + 1")
    endforeach()
  endforeach()
endif()
