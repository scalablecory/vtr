// The bench of the examples: the register model of an NVMe drive, and a clock that is only a
// number.
#pragma once

#include <array>
#include <cstddef>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/nvme/legacy.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/nvme/testing/sim_controller.hpp> // the model: only a bench needs it

namespace nvme = vtr::nvme;
using drive = nvme::testing::sim_controller;

// Time on the bench. The loop calls `wait` when there is nothing to do until the next timer,
// and it is that late at once. Without a timer, `until` is instant::max().
struct bench_clock {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant until) noexcept {
    if (until != vtr::time::instant::max())
      time = until;
  }
};

// A program's side of the drive. `Driver` is nvme::device, or nvme::legacy::device for FAT.
template <class Driver = nvme::device<drive, nvme::testing::host_dma>>
struct bench {
  drive& chip;
  nvme::testing::host_dma dma{};
  alignas(4096) std::array<std::byte, Driver::memory_needed> memory{};
  bench_clock clock{};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  Driver disk{}; // the last member, so that it stops the drive before the others go

  auto start() { return disk.init(chip, dma, memory); }
  void run(vtr::task<void> work) { vtr::exec::run(loop, std::move(work), clock, disk); }
};
