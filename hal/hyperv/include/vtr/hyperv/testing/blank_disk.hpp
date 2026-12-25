// Whether a disk looks as if nothing were on it, for a demo that writes to a disk its test
// machine has just made. It reads the first MiB and the last 64 KiB, where partition tables
// and their copies, file systems' first structures and RAID labels are.
//
// It is no proof: a disk whose data all lies elsewhere passes for blank. So it is only for a
// disk of a test's own machine (the VM of tools/hyperv), never for a person's disk, and what
// is written goes to the first `blank_front_bytes`, which were read in full.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::hyperv::testing {

inline constexpr std::uint32_t blank_front_bytes = 1u << 20, blank_back_bytes = 64u << 10;

// True if every byte of both parts was read and is zero. Anything else is false: a byte that
// is not, a read that fails or comes short, a disk too small for both parts, and a `scratch`
// or a block size that does not go with the other. `scratch`: as the disk wants its buffers.
template <io::block_device Disk>
task<bool> looks_blank(Disk& disk, lease scratch) {
  const io::block_geometry shape = disk.geometry();
  if (shape.block_size == 0 || shape.block_size > blank_back_bytes)
    co_return false;
  const std::uint64_t front = blank_front_bytes / shape.block_size;
  const std::uint64_t back = blank_back_bytes / shape.block_size;
  const std::uint32_t at_once =
      std::min(scratch.capacity() / shape.block_size, shape.max_transfer_blocks);
  if (at_once == 0 || shape.block_count < front + back)
    co_return false;
  const std::uint64_t back_from = shape.block_count - back;
  for (std::uint64_t block = 0; block < shape.block_count;) {
    const std::uint64_t end = block < front ? front : shape.block_count;
    const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(at_once, end - block));
    const std::size_t bytes = std::size_t{count} * shape.block_size;
    scratch.clear();
    try {
      auto got = co_await disk.read_blocks(block, count, std::move(scratch));
      if (!got.status || *got.status != bytes || got.buffer.size() != bytes)
        co_return false;
      scratch = std::move(got.buffer);
    } catch (const failure&) {
      co_return false;
    }
    if (std::ranges::any_of(scratch.bytes(), [](std::byte each) { return each != std::byte{}; }))
      co_return false;
    block += count;
    if (block == front)
      block = back_from;
  }
  co_return true;
}

} // namespace vtr::hyperv::testing
