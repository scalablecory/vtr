// The start counter on disks that fail, each in its own way, and what the program does.
#include "../tests/sim_blk_device.hpp"
#include "../tests/sim_device.hpp"
#include "start_counter.hpp"

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/virtio/timed_disk.hpp>

namespace virtio = vtr::virtio;

namespace {

using hardware = virtio::testing::sim_blk_device;
// guide: timed
using driver = virtio::timed_disk<hardware, virtio::testing::host_dma, vtr::exec::executor>;
// guide: end

// guide: bench
// Time on the bench. The loop calls `wait` when there is nothing to do until the next timer,
// and it is that late at once.
struct bench {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant until) noexcept { time = until; }
};
// guide: end

// guide: life
vtr::task<void> life(driver& disk, vtr::exec::executor& loop, vtr::lease buffer) {
  try {
    const unsigned starts = co_await count_start(disk, std::move(buffer));
    if (starts != 0)
      std::printf("start number %u\n", starts);
    else
      std::puts("somebody else's disk, left alone");
  } catch (const vtr::failure& failed) {
    std::printf("%s, after %d s\n", failed.what(), static_cast<int>(loop.now().ns / 1'000'000'000));
  }
}
// guide: end

void switch_on(const char* name, hardware& device) {
  std::printf("%-12s ", name);
  virtio::testing::host_dma dma;
  alignas(64) std::array<std::byte, driver::memory_needed(128)> rings{};
  std::array<std::byte, 4096> storage;
  bench time;
  vtr::exec::executor loop{vtr::time::clock_ref(time)};
  driver disk(loop);
  // guide: why
  if (const auto started = disk.init(device, dma, rings, {.vector = 0}); !started) {
    std::printf("no disk: %s\n", describe(started.error()));
    return;
  }
  // guide: end
  vtr::exec::run(loop, life(disk, loop, vtr::lease::borrow(storage)), time, disk);
}

hardware marked(hardware::options kind = {}) {
  hardware device(kind);
  std::memcpy(device.disk.data(), "starts: ", 8);
  return device;
}

} // namespace

int main() {
  // guide: disks
  hardware good = marked();
  switch_on("good:", good);

  hardware other; // no "starts: " on it
  switch_on("another's:", other);

  hardware worn = marked();
  worn.force_status = virtio::blk_req::ioerr; // it cannot read this block
  switch_on("worn:", worn);

  hardware locked = marked({.features = virtio::feature::version_1 | virtio::blk_feature::ro});
  switch_on("read-only:", locked);

  hardware silent = marked();
  silent.hold = true; // it takes requests and never answers
  switch_on("silent:", silent);

  hardware dead = marked({.never_resets = true});
  switch_on("dead:", dead);
  // guide: end
}
