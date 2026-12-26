// Writes the image of a system into a disk image, from one of its blocks on, and says how much of
// it is there afterwards:
//   block_file disk.img 100 system.img
#include "write_image.hpp"

#include <charconv>
#include <cstdio>
#include <exception>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vtr/block/slice.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/uring/block.hpp>

// An exception must not leave the task that a loop runs, so it is reported here.
vtr::task<int> install(vtr::io::block_device auto& disk, std::span<std::byte> image) {
  try {
    co_await write_image(disk, image);
    const std::uint64_t same = co_await same_blocks(disk, 0, image);
    std::printf("written, and %llu blocks are right\n", static_cast<unsigned long long>(same));
    co_return same == image.size() / disk.geometry().block_size ? 0 : 1;
  } catch (const std::exception& e) {
    std::printf("not written: %s\n", e.what());
  }
  co_return 1;
}

int main(int argc, char** argv) try {
  std::uint64_t first = 0;
  const std::string_view place = argc == 4 ? argv[2] : "";
  const auto parsed = std::from_chars(place.data(), place.data() + place.size(), first);
  vtr::uring::ring ring;
  if (parsed.ec != std::errc{} || parsed.ptr != place.data() + place.size() || !ring.init()) {
    std::puts("usage: block_file DISK BLOCK IMAGE     writes over DISK from BLOCK on\n"
              "It needs a Linux with io_uring.");
    return 2;
  }
  std::ifstream from(argv[3], std::ios::binary);
  std::ostringstream all;
  if (!from || !(all << from.rdbuf())) {
    std::printf("%s: cannot be read, or is empty\n", argv[3]);
    return 1;
  }
  const std::string text = all.str();
  std::vector<std::byte> image(text.size());
  std::ranges::copy(std::as_bytes(std::span(text)), image.begin());

  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  // guide: part
  auto file = vtr::uring::block_file::open(ring, argv[1]);
  const std::uint64_t blocks = file.geometry().block_count;
  const std::uint64_t count = image.size() / file.geometry().block_size;
  if (file.is_device() || first > blocks || count > blocks - first || count == 0) {
    std::puts("the image does not fit there, or this is a real disk");
    return 1;
  }
  vtr::block::slice part(file, first, count); // its block 0 is the file's `first`
  return vtr::exec::run(loop, install(part, image), ring);
  // guide: end
} catch (const std::exception& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
