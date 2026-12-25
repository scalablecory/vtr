# What `theme`, `color`, `fmath` and `charconv` answer, compared with answers.txt: by a program
# on each hosted preset, and by a module in a browser on the preset `wasm`.
if(VTR_FREESTANDING)
  vtr_wasm_module(NAME wasm_answers SOURCES answers.cpp DEPS wasm theme color fmath charconv)
  vtr_browser_test(NAME wasm_answers_test PAGE answers.html MODULES wasm_answers
    EXPECT answers.txt)
else()
  vtr_example(NAME wasm_answers_native SOURCES answers.cpp OUTPUT answers.txt
    DEPS wasm theme color fmath charconv)
endif()
