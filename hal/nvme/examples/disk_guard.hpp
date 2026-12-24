// A time limit for a drive, which its driver does not have.
#pragma once

#include <cstddef>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/cancel.hpp>

// guide: guard
// Beside a program that waits for the drive. Once a second it asks whether the drive has given up.
// One that has work and finishes nothing at all for `limit` is switched off, so that nobody waits
// for it any longer.
template <class Disk>
vtr::task<void> guard(Disk& disk, vtr::exec::executor& loop, vtr::time::duration limit,
                      vtr::io::cancel_token stop) {
  auto well = loop.now(); // when the drive last finished something, or had nothing to do
  std::size_t finished = disk.table_stats().completed;
  while (!disk.check_device() && loop.now() - well < limit) {
    if (!co_await loop.sleep_for(vtr::time::seconds(1), stop))
      co_return; // the program is done
    if (disk.in_flight() == 0 || disk.table_stats().completed != finished)
      well = loop.now();
    finished = disk.table_stats().completed;
  }
  disk.shutdown();
}

// Runs `work`, which uses the drive. Throws what `work` throws, and that is `closed` or an I/O
// failure when the drive has been silent for 30 seconds or has given up.
template <class Disk>
vtr::task<void> guarded(Disk& disk, vtr::exec::executor& loop, vtr::task<void> work) {
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, std::move(work),
                               guard(disk, loop, vtr::time::seconds(30), stop.token()));
}
// guide: end
