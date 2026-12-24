// Counts a machine's starts on its disk. The disk's first block says "starts: " and then the
// number, four bytes with the lowest first.
#pragma once

#include <cstring>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/error.hpp>

// Adds one and returns the new number. Returns 0, and writes nothing, for a disk that does not
// say "starts: ": it is somebody else's. Throws a vtr::failure when the disk fails.
template <class Disk>
vtr::task<unsigned> count_start(Disk& disk, vtr::lease buffer) {
  auto read = co_await disk.read_blocks(0, 1, std::move(buffer)); // block 0, one block
  if (!read.status)
    vtr::io::raise_failure(read.status.error());
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "starts: ", 8) != 0)
    co_return 0;

  const unsigned starts = vtr::load_le32(block + 8) + 1;
  vtr::store_le32(block + 8, starts);
  const auto written = co_await disk.write_blocks(0, std::move(read.buffer));
  if (!written.status)
    vtr::io::raise_failure(written.status.error());
  if (const auto safe = co_await disk.flush(); !safe) // now a power cut cannot undo it
    vtr::io::raise_failure(safe.error());
  co_return starts;
}
