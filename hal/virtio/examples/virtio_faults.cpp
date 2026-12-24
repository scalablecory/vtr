// The start counter on disks that fail, each in its own way, and what the program does.
#include "../tests/sim_blk_device.hpp"
#include "../tests/sim_device.hpp"
#include "start_counter.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/virtio/blk.hpp>

namespace virtio = vtr::virtio;

namespace {

using hardware = virtio::testing::sim_blk_device;
using driver = virtio::blk_device<hardware, virtio::testing::host_dma>;

// Time on the bench: a wait is over at once, and it is later.
struct bench {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant until) noexcept { time = until; }
};

// guide: why
const char* why(virtio::blk_init_error e) {
  using enum virtio::blk_init_error;
  switch (e) {
  case reset_timeout:
    return "the device does not answer";
  case no_version_1:
    return "a device from before virtio 1.0";
  case bad_geometry:
    return "a disk of no size, or one that takes no whole block at a time";
  case no_memory:
    return "too little memory for the rings, or none that the device can reach";
  case vector_rejected:
    return "the device does not take the interrupt";
  default: // features_rejected, queue_unavailable, config_unstable
    return "the device breaks the virtio rules";
  }
}
// guide: end

// guide: guard
// Beside every program that waits for the disk. Once a second it asks a device whether it has
// given up. After `limit` it switches the disk off, so that nobody waits for it any longer.
template <class Disk>
vtr::task<void> guard(Disk& disk, vtr::exec::executor& loop, vtr::time::duration limit,
                      vtr::io::cancel_token stop) {
  const auto end = loop.now() + limit;
  while (loop.now() < end && !disk.check_device())
    if (!co_await loop.sleep_for(vtr::time::seconds(1), stop))
      co_return; // the program is done
  disk.shutdown();
}
// guide: end

// guide: careful
vtr::task<void> count(driver& disk, vtr::lease buffer, unsigned& starts) {
  starts = co_await count_start(disk, std::move(buffer));
}

vtr::task<void> careful_life(driver& disk, vtr::exec::executor& loop, vtr::lease buffer) {
  unsigned starts = 0;
  vtr::io::cancel_source stop;
  try {
    co_await vtr::exec::when_any(stop, count(disk, std::move(buffer), starts),
                                 guard(disk, loop, vtr::time::seconds(30), stop.token()));
  } catch (const vtr::failure& failed) {
    std::printf("%s, after %d s\n", failed.what(), static_cast<int>(loop.now().ns / 1'000'000'000));
    co_return;
  }
  if (starts != 0)
    std::printf("start number %u\n", starts);
  else
    std::puts("somebody else's disk, left alone");
}
// guide: end

void switch_on(const char* name, hardware& device) {
  std::printf("%-12s ", name);
  virtio::testing::host_dma dma;
  alignas(64) std::array<std::byte, driver::memory_needed(128)> rings{};
  driver disk;
  if (const auto started = disk.init(device, dma, rings, {}); !started) {
    std::printf("no disk: %s\n", why(started.error()));
    return;
  }
  std::array<std::byte, 4096> storage;
  bench time;
  vtr::exec::executor loop{vtr::time::clock_ref(time)};
  vtr::exec::run(loop, careful_life(disk, loop, vtr::lease::borrow(storage)), time, disk);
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
