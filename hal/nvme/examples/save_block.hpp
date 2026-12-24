// Writes to a disk so that it stays through a power cut.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/error.hpp>

// guide: save
// Writes whole blocks of yours to the disk, from block `at` on: what was there is gone. When this
// returns, they outlive a power cut. `bytes` starts at a multiple of 4. Throws a vtr::failure when
// it did not work.
template <class Disk>
vtr::task<void> save(Disk& disk, std::uint64_t at, std::span<std::byte> bytes) {
  vtr::lease blocks = vtr::lease::borrow(bytes); // room for bytes, none in it yet
  blocks.commit(blocks.tailroom());              // now all of them: this is to be written
  const auto done =
      co_await disk.write_blocks(at, std::move(blocks), {}, vtr::io::block_write::fua);
  if (!done.status)
    vtr::io::raise_failure(done.status.error());
}
// guide: end
