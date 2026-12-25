// Writes the image of a system to a disk, block by block, and compares it afterwards. Nothing here
// knows what kind of disk it is.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>

template <vtr::io::block_device Disk>
vtr::task<void> put(Disk& disk, std::uint64_t block, std::span<std::byte> bytes) {
  vtr::lease data = vtr::lease::borrow(bytes);
  data.commit(static_cast<std::uint32_t>(bytes.size()));
  const auto written = co_await disk.write_blocks(block, std::move(data));
  written.status.value();
}

enum class flushes { yes, no };

// What was written before is safe when this returns.
template <vtr::io::block_device Disk>
vtr::task<void> make_safe(Disk& disk, flushes how) {
  if (how == flushes::no)
    co_return;
  const auto safe = co_await disk.flush();
  safe.value();
}

// A computer starts from a disk whose first block says so, and must not find half of a system
// behind it. So that block is emptied before the others change, and written when they are safe.
// When this returns, the power may go.
template <vtr::io::block_device Disk>
vtr::task<void> write_image(Disk& disk, std::span<std::byte> image, flushes how = flushes::yes) {
  const vtr::io::block_geometry shape = disk.geometry();
  const std::uint32_t size = shape.block_size;
  if (image.empty() || image.size() % size != 0 || image.size() / size > shape.block_count)
    throw std::length_error("the image has no whole number of blocks, or more than the disk");
  std::vector<std::byte> nothing(size);
  co_await put(disk, 0, nothing);
  co_await make_safe(disk, how);
  for (std::uint64_t block = 1; block < image.size() / size; ++block)
    co_await put(disk, block, image.subspan(block * size, size));
  co_await make_safe(disk, how);
  co_await put(disk, 0, image.first(size));
  co_await make_safe(disk, how);
}

// How many blocks from `block` on are as in `bytes`, until the first that is not.
template <vtr::io::block_device Disk>
vtr::task<std::uint64_t> same_blocks(Disk& disk, std::uint64_t block,
                                     std::span<const std::byte> bytes) {
  const std::uint32_t size = disk.geometry().block_size;
  std::vector<std::byte> memory(size);
  std::uint64_t same = 0;
  for (; same < bytes.size() / size; ++same) {
    const auto read = co_await disk.read_blocks(block + same, 1, vtr::lease::borrow(memory));
    read.status.value();
    if (!std::ranges::equal(memory, bytes.subspan(same * size, size)))
      break;
  }
  co_return same;
}
