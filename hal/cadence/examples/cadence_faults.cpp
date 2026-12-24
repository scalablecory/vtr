// A network controller's bad days: a cable that comes and goes, a program that is too slow, frames
// that cannot be sent, and a controller that does not start.
#include "board_bench.hpp"
#include "who_is_here.hpp"
#include "why.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>

namespace {

// guide: watch
// Once a second: is the cable in? With another speed the controller has to change, too.
template <class Card, class Phy>
vtr::task<void> watch_cable(Card& card, Phy& phy, vtr::exec::executor& loop,
                            vtr::io::cancel_token stop) {
  while (co_await loop.sleep_for(vtr::time::seconds(1), stop)) {
    const auto news = phy.link_changed();
    if (!news || !*news)
      continue; // all is as before, or the chip does not answer
    const vtr::phy::link_status link = **news;
    card.set_link(link);
    const int now = static_cast<int>(loop.now().ns / 1'000'000'000);
    if (link.up)
      std::printf("%2d s: the cable is in, %u Mbit/s\n", now, link.mbps);
    else
      std::printf("%2d s: the cable is out\n", now);
  }
}
// guide: end

// What a person does to the board, second by second.
vtr::task<void> hands(bench& on) {
  (void)co_await on.loop.sleep_for(vtr::time::milliseconds(3500));
  on.chip.set_cable(false);
  (void)co_await on.loop.sleep_for(vtr::time::seconds(4));
  on.chip.set_cable(true);
  (void)co_await on.loop.sleep_for(vtr::time::seconds(3));
}

vtr::task<void> bad_day(bench& on) {
  const char* wrong = co_await connect(on.card, on.loop);
  if (wrong != nullptr)
    co_return;
  auto wires = on.card.mdio();
  vtr::phy::c22_phy phy(wires, vtr::cadence::testing::sim_gem::phy_address);
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, hands(on), watch_cable(on.card, phy, on.loop, stop.token()));
}

// 300 frames arrive while the program does something else.
void burst(vtr::cadence::testing::sim_gem& chip) {
  std::array<std::byte, 60> frame{};
  std::fill_n(frame.begin(), 6, std::byte{0xff}); // to everybody
  int lost = 0;
  for (int i = 0; i < 300; ++i)
    lost += chip.deliver(frame) ? 0 : 1;
  std::printf("300 frames while nobody looks: %d are lost\n", lost);
}

// The wire fails while a frame goes out.
vtr::task<void> send_one(bench& on) {
  vtr::lease frame = on.buffers.try_acquire();
  std::ranges::fill(frame.append(60), std::byte{0xff});
  on.chip.opts().tx_fail_bits = vtr::cadence::gem_bits::txstatus_errors;
  (void)on.card.try_transmit(std::move(frame));
  (void)co_await on.loop.sleep_for(vtr::time::milliseconds(1));
  std::printf("frames that did not go out: %d\n", static_cast<int>(on.card.stats().tx_dropped));
}

} // namespace

int main() {
  vtr::cadence::testing::host_dma dma;
  vtr::cadence::testing::sim_gem chip(dma);
  static bench on{.chip = chip, .dma = dma};
  if (!on.start())
    return 1;
  on.run(bad_day(on));
  on.run(send_one(on));
  burst(chip);
  on.card.shutdown();

  vtr::cadence::testing::sim_gem other(dma, {.modid = 0x0001'0000}); // an older one
  static bench wrong{.chip = other, .dma = dma};
  if (const auto started = wrong.start(); !started)
    std::printf("does not start: %s\n", why(started.error()));
}
