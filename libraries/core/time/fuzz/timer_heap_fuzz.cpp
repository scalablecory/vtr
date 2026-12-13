// timer_heap: arbitrary insert/erase/pop sequences, each step checked against a reference
// model (tests/heap_model.hpp). The heap parses no input; this is the structure's own
// fuzzing (decision 0093).
#include <cstddef>
#include <cstdint>
#include <span>

#include "../tests/heap_model.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (!vtr::time::testing::run_heap_ops(std::span(data, size)))
    __builtin_trap();
  return 0;
}
