// Power cuts during fat::format, on a card in memory that holds old bytes. It flushes everything
// before it writes the boot sector's signature, so what mounts afterwards is whole.
//
//   python3 tools/probe.py research/fat-torn-sector/cut_format.cpp --link coro
//       --flags=hal/linux/allocators-hosted/src/system_chunks.cpp
//
// 500 draws (seed = draw * 1000 + write) for each of its writes, 2026-12-24:
//   old bytes 0x00   5000 cuts   233 mount afterwards   0 of them not clean
//   old bytes 0x55   5500 cuts   248 mount afterwards   0 of them not clean
// With one flush at the end, as it was before: 4500 cuts each, 163 mount, 75 and 155 not clean.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

namespace fat = vtr::fat;
using card_type = vtr::block::legacy::memory_device<>;

vtr::task<void> format(card_type& card) {
  std::vector<std::byte> sectors(8 * 512);
  (void)co_await fat::format(card, sectors);
}

vtr::task<void> look(card_type& card, int& mounted, int& not_clean) {
  std::vector<std::byte> sectors(8 * 512);
  fat::volume<card_type> volume;
  if (!co_await volume.mount(card, sectors))
    co_return;
  ++mounted;
  std::vector<std::uint64_t> bitmap(fat::check_bitmap_words(volume.geometry()));
  const auto report = co_await fat::check(volume, bitmap);
  if (!report || !report->clean())
    ++not_clean;
}

void run(card_type& card, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (card.poll()) {
  }
}

int main() {
  for (const int old : {0x00, 0x55}) {
    int cuts = 0, mounted = 0, not_clean = 0;
    bool more = true;
    for (unsigned write = 1; more; ++write)
      for (unsigned draw = 0; more && draw < 500; ++draw) {
        std::vector<std::byte> memory(1 << 20, static_cast<std::byte>(old));
        std::vector<std::byte> cache(memory), log(65536);
        card_type card({}, memory, cache, log);
        card.cut_power_after_writes(write, {.seed = draw * 1000 + write});
        run(card, format(card));
        more = !card.powered(); // else format has fewer writes than that
        if (!more)
          break;
        ++cuts;
        card.power_on();
        run(card, look(card, mounted, not_clean));
      }
    std::printf("old bytes 0x%02x: %d cuts, %d mount afterwards, %d of them not clean\n",
                static_cast<unsigned>(old), cuts, mounted, not_clean);
  }
}
