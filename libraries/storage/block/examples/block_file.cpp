// Saves a score in a file or a disk image, on blocks 100 and 101 of it, and shows the one that
// was there:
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
    std::printf("the score was %u\n", before.points);
    co_await scores::save(disk, points);
    status = 0;
  } catch (const std::exception& e) {
    std::printf("not saved: %s\n", e.what());
  }
}

int main(int argc, char** argv) try {
  std::uint32_t points = 0;
  const std::string_view number = argc == 3 ? argv[2] : "";
  const auto parsed = std::from_chars(number.data(), number.data() + number.size(), points);
  if (number.empty() || parsed.ec != std::errc{} || parsed.ptr != number.data() + number.size()) {
    std::puts("usage: block_file FILE POINTS");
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
  vtr::exec::run(loop, keep(part, points, status), ring);
  // guide: end
  return status;
} catch (const std::exception& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
