// gheap: any order of allocations, frees, reallocations, collections, thread exits and
// provider refusals, each checked against a model of the blocks that are out
// (live_ranges.hpp). The heap parses no input; this is the structure's own fuzzing.
#include "live_ranges.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  (void)gheap_fuzz::run(std::span(data, size));
  return 0;
}
