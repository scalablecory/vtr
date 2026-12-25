// A card's bad days: a cable that comes and goes, a program that is too slow, a card that is taken
// out of the machine, and one that does not start.
#include "card_bench.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/when_any.hpp>

namespace {

// guide: cable
// Once a second: is the cable in, and the card still there?
template <class Card>
vtr::task<void> watch_cable(Card& card, vtr::exec::executor& loop, vtr::io::cancel_token stop) {
  while (co_await loop.sleep_for(vtr::time::seconds(1), stop)) {
    const auto news = card.link_changed(); // nothing when all is as before
    const int now = static_cast<int>(loop.now().ns / 1'000'000'000);
    if (!card.ready()) {
      std::printf("%2d s: the card is gone\n", now);
      (void)co_await loop.sleep_for(vtr::time::seconds(1), stop); // the others notice it too
      co_return;
    }
    if (news)
      std::printf("%2d s: the cable is %s\n", now, *news ? "in" : "out");
  }
}
// guide: end

vtr::task<void> count_frames(bench& on, vtr::io::cancel_token stop, int& frames) {
  vtr::lease buffer = on.buffers.try_acquire();
  while (true) {
    auto got = co_await on.card.receive(std::move(buffer), stop);
    if (!got.status)
      co_return;
    ++frames;
    buffer = std::move(got.buffer);
  }
}

// What a person does to the machine, second by second.
vtr::task<void> hands(bench& on) {
  (void)co_await on.loop.sleep_for(vtr::time::seconds(3));
  on.chip.set_link(false);
  (void)co_await on.loop.sleep_for(vtr::time::seconds(4));
  on.chip.set_link(true);
  (void)co_await on.loop.sleep_for(vtr::time::seconds(5));
  on.chip.opts().removed = true;
  (void)co_await on.loop.sleep_for(vtr::time::seconds(5));
}

vtr::task<void> bad_day(bench& on) {
  int frames = 0;
  vtr::io::cancel_source stop;
  try {
    co_await vtr::exec::when_any(stop, hands(on), watch_cable(on.card, on.loop, stop.token()),
                                 count_frames(on, stop.token(), frames));
  } catch (const vtr::failure& failed) {
    std::printf("the card fails after %d frames: %s\n", frames, failed.what());
  }
}

// 300 frames arrive while the program does something else.
void burst(nic& chip) {
  std::array<std::byte, 60> frame{};
  std::fill_n(frame.begin(), 6, std::byte{0xff}); // to everybody
  int lost = 0;
  for (int i = 0; i < 300; ++i)
    lost += chip.deliver(frame) ? 0 : 1;
  std::printf("300 frames while nobody looks: %d are lost\n", lost);
}

} // namespace

int main() {
  e1000::testing::host_dma dma;
  nic chip(dma);
  static bench on{.chip = chip, .dma = dma};
  if (!on.start())
    return 1;
  burst(chip);
  on.run(bad_day(on));
  on.card.shutdown();

  nic broken(dma, {.reset_sticks = true});
  static bench dead{.chip = broken, .dma = dma};
  // guide: why
  if (const auto started = dead.start(); !started)
    std::printf("does not start: %s\n", describe(started.error()));
  // guide: end
  return 0;
}
