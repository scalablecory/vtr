// net::testing::office_cores: a computer in the office (office.hpp) with several cores, so that a
// program for net::run_on_every_core (vtr/net_config/every_core.hpp) is tested as it is:
//
//   net::testing::office office;
//   net::testing::office_cores board(office, 4);
//   net::run_on_every_core(board, {.hostname = "shop"},
//                          [](auto& net) { return serve(net); });   // takes no time
//
// The cores take turns, in an order that the seed draws (with_cores.hpp).
//
// Not for images.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/net_config/testing/with_cores.hpp>

namespace vtr::net::testing {

// See the top of this file. `at` outlives it. Its calls are those of net::many_core_board.
class office_cores : public with_cores<office_board> {
public:
  // `there` cores, of which start_cores finds `answering` (all, without): a real one may not.
  explicit office_cores(office& at, std::size_t there, std::uint64_t seed = 1,
                        std::optional<std::size_t> answering = std::nullopt)
      : with_cores({.count = there, .seed = seed, .answering = answering}, at) {}
};
static_assert(many_core_board<office_cores>);

} // namespace vtr::net::testing
