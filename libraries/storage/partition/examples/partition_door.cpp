// The door with its card in a file:
//   partition_door card.img           opens the door, and prepares a blank card first
//   partition_door card.img --erase   makes the card the door's, whatever is on it
//   partition_door card.img --read    shows how often it was opened, and writes nothing
#include "door.hpp"

#include <cstdio>
#include <exception>
#include <string_view>
#include <vtr/core/output.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/random/system.hpp>
#include <vtr/uring/block.hpp>

namespace partition = vtr::partition;

// guide: start
vtr::task<void> start(vtr::io::block_device auto& card, vtr::random::entropy_source auto& chance) {
  try {
    co_await door::make_partitions(card, chance);
  } catch (const vtr::state_conflict& e) {
    // An older door made this card with other sizes: they stay, with what is in them.
    if (!e.is(partition::disk_error::other_sizes))
      throw;
  }
  try {
    const auto done = co_await partition::repair(card);
    if (done != partition::repaired::nothing)
      std::puts(partition::describe(done));
  } catch (const vtr::failure& e) {
    std::printf("not repaired: %s\n", e.what()); // the door may open all the same
  }
  const std::uint32_t opened = co_await door::count_opening(card);
  std::printf("openings so far: %u\n", opened);
}
// guide: end

// guide: erase
// For a person who has said that all on this card may go.
vtr::task<void> erase(vtr::io::block_device auto& card, vtr::random::entropy_source auto& chance) {
  co_await partition::erase_whole_disk(
      card, door::parts, chance,
      [](auto& part, std::string_view name) { return door::prepare(part, name); });
  std::puts("this card is the door's");
}
// guide: end

// guide: read
// The way to the settings when open() throws and repair() does too.
vtr::task<void> read(vtr::io::block_device auto& card) {
  const auto table = co_await partition::read_table(card);
  const auto info = table.find("settings");
  if (!info) {
    std::puts("there are no settings on this card");
    co_return;
  }
  auto part = info->on(card);
  const auto now = co_await door::kept_in(part).load_or(door::settings{});
  std::printf("openings so far: %u\n", now.opened);
}
// guide: end

// An exception must not leave the task that a loop runs, so it is reported here.
vtr::task<int> report(vtr::task<void> work) {
  try {
    co_await std::move(work);
    co_return 0;
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
  }
  co_return 1;
}

int main(int argc, char** argv) try {
  const std::string_view what = argc == 3 ? argv[2] : "";
  vtr::uring::ring ring;
  if (argc < 2 || argc > 3 || (argc == 3 && what != "--erase" && what != "--read") ||
      !ring.init()) {
    std::puts("usage: partition_door CARD.IMG [--erase | --read]\nIt needs a Linux with io_uring.");
    return 2;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  auto card = vtr::uring::block_file::open(ring, argv[1], {.read_only = what == "--read"});
  if (card.is_device()) {
    std::puts("this is a real disk");
    return 1;
  }
  vtr::random::system_source chance;
  auto work = what == "--erase"  ? erase(card, chance)
              : what == "--read" ? read(card)
                                 : start(card, chance);
  const int status = vtr::exec::run(loop, report(std::move(work)), ring);
  return status != 0 ? status : vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const std::exception& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
