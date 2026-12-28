// Writes the image of a system to a disk, and compares it afterwards. Nothing here knows what kind
// of disk it is.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>
#include <vtr/block/read_write.hpp>

enum class flushes { yes, no };

// A computer starts from a disk whose first block says so, and must not find half of a system
// behind it. So that block is emptied before the others change, and written when they are safe.
// When this returns, the power may go.
vtr::task<void> write_image(vtr::io::block_device auto& disk, std::span<const std::byte> image,
                            flushes how = flushes::yes) {
  namespace block = vtr::block;
  const vtr::io::block_geometry shape = disk.geometry();
  const std::size_t size = shape.block_size;
  if (image.empty() || image.size() % size != 0 || image.size() / size > shape.block_count)
    throw std::length_error("the image has no whole number of blocks, or more than the disk");
  const std::vector<std::byte> nothing(size);

  co_await block::write(disk, 0, nothing);
  if (how == flushes::yes)
    co_await block::flush(disk); // what was written before is safe when this returns
  co_await block::write(disk, 1, image.subspan(size));
  if (how == flushes::yes)
    co_await block::flush(disk);
  co_await block::write(disk, 0, image.first(size));
  if (how == flushes::yes)
    co_await block::flush(disk);
}

// How many blocks of the disk are as in `bytes`, from the first one until one that is not.
vtr::task<std::uint64_t> same_blocks(vtr::io::block_device auto& disk,
                                     std::span<const std::byte> bytes) {
  const std::size_t size = disk.geometry().block_size;
  std::vector<std::byte> now(bytes.size());
  co_await vtr::block::read(disk, 0, now);
  const auto differs = std::ranges::mismatch(now, bytes).in1 - now.begin();
  co_return static_cast<std::uint64_t>(differs) / size;
}
