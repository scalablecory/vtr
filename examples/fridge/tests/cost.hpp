// What a report takes in memory, for the two images that are compared: cost_machine.cpp, on
// net::machine, and cost_by_hand.cpp, on the same parts put together without it. The numbers are
// the pages of 4 KiB in use, looked at after every event.
#pragma once

#include "../fridge.hpp"
#include "../pc_board.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/e1000/card.hpp>
#include <vtr/platform/platform.hpp>

inline unsigned pages_now() noexcept {
  return static_cast<unsigned>(vtr::alloc::system_pages_gauge().held);
}

// The image's board, which looks at the pages in use after every event.
class measured_board : public pc_board<vtr::e1000::e1000e_chip> {
public:
  bool poll() noexcept {
    most_ = std::max(most_, pages_now());
    return pc_board::poll();
  }
  // The most since the last call.
  unsigned take_most() noexcept { return std::exchange(most_, 0); }

private:
  unsigned most_ = 0;
};

// Two reports by name, once `ready()` says that the network has its addresses; the second finds
// what the first one has left.
template <vtr::net::network Network>
vtr::task<void> weigh(Network& net, measured_board& board, unsigned before, auto ready) {
  using namespace vtr::literals;
  const vtr::time::instant start = net.loop().now();
  while (!ready())
    (void)co_await net.loop().sleep_for(100_ms);
  const auto waited = static_cast<unsigned>((net.loop().now() - start).count_ms() / 1000);
  (void)co_await net.loop().sleep_for(3_s);
  vtr::platform::print("cost: %u pages before the network, %u at rest, ready in %u s\n", before,
                       pages_now(), waited);
  vtr::web::client web(net);
  for (int i = 0; i < 2; ++i) {
    (void)board.take_most();
    bool taken = false;
    try {
      const auto answer =
          co_await web.post("http://lab.example/fridges/3", "4.0", {.within = 15_s});
      taken = answer.ok();
    } catch (const vtr::failure& e) {
      vtr::platform::print("cost: %s\n", e.what());
    }
    const unsigned most = board.take_most();
    (void)co_await net.loop().sleep_for(3_s);
    vtr::platform::print("cost: report %s, %u pages at most, %u after it\n",
                         taken ? "taken" : "lost", most, pages_now());
  }
}
