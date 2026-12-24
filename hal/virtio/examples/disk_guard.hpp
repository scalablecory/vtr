// A time limit for a disk, which its driver does not have, and the start counter with it.
#pragma once

#include "start_counter.hpp"

#include <cstddef>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/cancel.hpp>

// guide: guard
// Beside a program that waits for the disk. Once a second it asks the device whether it has given
// up. A disk that has work and finishes none of it for `limit` is switched off, so that nobody
// waits for it any longer.
template <class Disk>
vtr::task<void> guard(Disk& disk, vtr::exec::executor& loop, vtr::time::duration limit,
                      vtr::io::cancel_token stop) {
  auto well = loop.now(); // when the disk last finished something, or had nothing to do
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
// guide: end

// guide: careful
template <class Disk>
vtr::task<void> count(Disk& disk, vtr::lease buffer, unsigned& starts) {
  starts = co_await count_start(disk, std::move(buffer));
}

// As count_start, but throws after 30 seconds without a word from the disk.
template <class Disk>
vtr::task<void> careful_count(Disk& disk, vtr::exec::executor& loop, vtr::lease buffer,
                              unsigned& starts) {
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, count(disk, std::move(buffer), starts),
                               guard(disk, loop, vtr::time::seconds(30), stop.token()));
}
// guide: end
