// Target program (decision 0245, proposed): it is not built, and `vtr::kept` does not exist yet.
//
// Keeps a game's best score in a file or a disk image, on its blocks 100 and 101:
//   block_target game.img --new     makes the two blocks the game's, whatever is on them
//   block_target game.img 700       saves a score, and shows the one before
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/uring/block.hpp>

struct score {
  std::uint32_t points = 0;
};

// The same for each vtr::io::block_device: a file, a card, a drive.
vtr::task<int> play(vtr::io::block_device auto& disk, std::string_view what) {
  auto best = vtr::kept::value<score>(disk, {.at = 100, .name = "game score"});
  try {
    if (what == "--new") {
      co_await best.claim();
      std::puts("ready for a score");
      co_return 0;
    }
    score now;
    const auto read = std::from_chars(what.data(), what.data() + what.size(), now.points);
    if (what.empty() || read.ec != std::errc{} || read.ptr != what.data() + what.size()) {
      std::puts("usage: block_target FILE POINTS\n       block_target FILE --new");
      co_return 2;
    }
    const score before = (co_await best.load()).value_or(score{});
    co_await best.save(now);
    std::printf("the score was %u\n", before.points);
    co_return 0;
  } catch (const vtr::failure& e) {
    std::printf("not saved: %s\n", e.what());
  }
  co_return 1;
}

int main(int argc, char** argv) try {
  vtr::uring::ring ring;
  if (argc != 3 || !ring.init()) {
    std::puts("usage: block_target FILE POINTS, on a Linux with io_uring");
    return 2;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  auto file = vtr::uring::block_file::open(ring, argv[1]);
  return vtr::exec::run(loop, play(file, argv[2]), ring);
} catch (const vtr::failure& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
// $ block_target photo.raw 700
// not saved: something else is kept in this place: nothing was changed
// $ block_target small.img 5
// not saved: this place does not fit on the disk
