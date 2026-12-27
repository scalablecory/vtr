// A door keeps its settings in a partition of its own. A new card gets the table; the next day the
// door finds the same partition by its name.
#include <array>
#include <cstdio>
#include <vtr/block/read_write.hpp>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/partition/disk.hpp>

namespace block = vtr::block;
namespace partition = vtr::partition;

// What a card of the door holds: 1 MiB for the settings, and the rest for a log.
constexpr partition::new_partition parts[] = {{.name = "settings", .bytes = 1 << 20},
                                              {.name = "log"}};

vtr::task<void> start(vtr::io::block_device auto& card, vtr::random::entropy_source auto& chance) {
  co_await partition::make_table(card, parts, chance); // only on a new card
  auto settings = co_await partition::open(card, "settings");

  std::array<std::byte, 512> first{};
  co_await block::read(settings, 0, first);
  std::printf("the door has been opened %d times\n", std::to_integer<int>(first[0]));
  first[0] = static_cast<std::byte>(std::to_integer<int>(first[0]) + 1);
  co_await block::write(settings, 0, first);
  co_await block::flush(settings);
}

int main() {
  block::simulated_disk card({.blocks = 16384}); // 8 MiB
  vtr::random::seeded_source chance(1);          // a real door: random::system_source
  for (int day = 0; day < 3; ++day)
    vtr::exec::run(start(card, chance), card);
}
