// refuse_predictable stops a program that would make its keys from a predictable source: its
// CMake test expects the sentence for case 1 (CMakeLists.txt). The others must compile: a
// source that says nothing about itself, one that says it is not predictable, a seeded one
// under the name that says so, and one behind an entropy_ref, which the header says is not
// noticed.
#include <vtr/random/predictable.hpp>

struct quiet {
  bool fill(std::span<std::byte>) { return true; }
};
struct unpredictable : quiet {
  static constexpr bool predictable = false;
};

#if VTR_CASE == 0
template void vtr::random::refuse_predictable<quiet>();
template void vtr::random::refuse_predictable<unpredictable>();
template void vtr::random::refuse_predictable<vtr::random::entropy_ref>();
template void
vtr::random::refuse_predictable<vtr::random::predictable_on_purpose<vtr::random::seeded_source>>();
#else
template void vtr::random::refuse_predictable<vtr::random::seeded_source>();
#endif
