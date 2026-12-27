// Lists the partitions of a disk image or of a real disk. It only reads:
//   partition_file card.img
//   partition_file /dev/sdb
#include "partition_list.hpp"

#include <cstdio>
#include <exception>
#include <vtr/core/output.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/uring/block.hpp>

// An exception must not leave the task that a loop runs, so it is reported here.
vtr::task<int> list(vtr::io::block_device auto& disk, const char* name) {
  try {
    co_await listing::show(disk);
    co_return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "%s: %s\n", name, e.what());
  }
  co_return 1;
}

int main(int argc, char** argv) try {
  if (argc != 2) {
    std::puts("usage: partition_file DISK");
    return 2;
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::puts("no io_uring");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  auto disk = vtr::uring::block_file::open(ring, argv[1], {.read_only = true});
  const int status = vtr::exec::run(loop, list(disk, argv[1]), ring);
  return status != 0 ? status : vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s: %s\n", argv[1], e.what());
  return 1;
}
