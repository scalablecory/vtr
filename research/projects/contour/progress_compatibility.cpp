// Retained source-compatibility regression for the default progress aggregate.
// tools/probe.py research/projects/contour/progress_compatibility.cpp
#include <type_traits>
#include <vtr/audio_process/cascade.hpp>
using namespace vtr::audio_process;
static_assert(std::is_aggregate_v<progress>);
constexpr progress positional{1, 1, reason::need_input, {error::unbound, 2, 3}};
constexpr progress designated{
    .consumed = 1, .produced = 1, .why = reason::need_input, .detail = {error::unbound, 2, 3}};
static_assert(positional.consumed == designated.consumed &&
              positional.produced == designated.produced);
static_assert(positional.detail.channel == 2 && designated.detail.section == 3);
int main() { return 0; }
