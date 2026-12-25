// Saves a score in a file or a disk image, on blocks 100 and 101 of it, and shows the one that
// was there. The first line makes the two blocks the game's, whatever is on them:
//   block_file game.img --new
//   block_file game.img 700
#include "scores.hpp"

#include <charconv>
#include <cstdio>
#include <exception>
#include <string_view>
#include <vtr/block/slice.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/uring/block.hpp>

// An exception must not leave the task that a loop runs, so it is reported here.
vtr::task<void> keep(vtr::io::block_device auto& disk, std::uint32_t points, int& status) {
  try {
    const scores::score before = co_await scores::load(disk);
    co_await scores::save(disk, points);
    std::printf("the score was %u\n", before.points);
    status = 0;
  } catch (const std::exception& e) {
    std::printf("not saved: %s\n", e.what());
  }
}

vtr::task<void> begin(vtr::io::block_device auto& disk, int& status) {
  try {
    co_await scores::prepare(disk);
    std::puts("ready for a score");
    status = 0;
  } catch (const std::exception& e) {
    std::printf("not ready: %s\n", e.what());
  }
}

int main(int argc, char** argv) try {
  std::uint32_t points = 0;
  const std::string_view what = argc == 3 ? argv[2] : "";
  const bool is_new = what == "--new";
  const auto parsed = std::from_chars(what.data(), what.data() + what.size(), points);
  if (what.empty() ||
      (!is_new && (parsed.ec != std::errc{} || parsed.ptr != what.data() + what.size()))) {
    std::puts("usage: block_file FILE POINTS\n"
              "       block_file FILE --new     writes over blocks 100 and 101 of FILE");
    return 2;
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::puts("no io_uring");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  int status = 1;
  // guide: part
  auto file = vtr::uring::block_file::open(ring, argv[1]);
  if (file.is_device() || file.geometry().block_count < 102) {
    std::puts("this needs a file of 52,224 bytes or more, and no real disk");
    return 1;
  }
  vtr::block::slice part(file, /*first=*/100, /*count=*/2); // its block 0 is the file's 100
  vtr::exec::run(loop, is_new ? begin(part, status) : keep(part, points, status), ring);
  // guide: end
  return status;
} catch (const std::exception& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
