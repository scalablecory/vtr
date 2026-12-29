// The mark by which the owner of a disk or a partition says that a demo or a test may
// overwrite it: its first 64 KiB are `overwrite_mark` and then zeros. A program that writes
// to a medium it did not make itself looks for the mark first and leaves every other alone.
//
// An empty medium has no mark. Emptiness says nothing: ext4, LVM and btrfs leave the first
// block zero. Nor does the text alone: mdadm's superblock (format 1.2) starts at 4 KiB and
// ZFS's labels at 8 KiB, so a disk put to use after it was marked may have kept the text.
//
// On Linux: printf 'vtr: overwrite this disk' | sudo dd of=/dev/sdX bs=64K conv=sync,fsync
// (what is on the disk is lost).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::block::testing {

// Named also in the check sheet of plan/done/phase-13k-hardware-ready.md, in
// platforms/aarch64-kernel/CMakeLists.txt and in examples/storage-demo/tests/storage_test.py:
// change all of them.
inline constexpr std::string_view overwrite_mark = "vtr: overwrite this disk";
inline constexpr std::uint32_t overwrite_mark_bytes = 65536;

namespace detail {

// The blocks of one request inside the mark, from byte `at`, with `room` bytes of buffer.
constexpr std::uint32_t mark_blocks(const io::block_geometry& g, std::uint32_t at,
                                    std::uint32_t room) noexcept {
  const std::uint32_t left = overwrite_mark_bytes - at;
  const std::uint32_t count = (room < left ? room : left) / g.block_size;
  return count < g.max_transfer_blocks ? count : g.max_transfer_blocks;
}

constexpr std::byte mark_byte(std::uint32_t at) noexcept {
  return at < overwrite_mark.size() ? static_cast<std::byte>(overwrite_mark[at]) : std::byte{0};
}

} // namespace detail

// Whether the medium carries the mark, all of it read without a failure. `buffer` is
// released; it holds at least a block and meets the device's alignment (else false, as for a
// device smaller than the mark). Throws: what the device's reads throw; a device in the old
// form (decision 0096) returns its failures, and the answer is false.
template <io::block_device D>
task<bool> has_overwrite_mark(D& dev, vtr::lease buffer) {
  const io::block_geometry g = dev.geometry();
  if (g.block_count < overwrite_mark_bytes / g.block_size)
    co_return false;
  for (std::uint32_t at = 0; at < overwrite_mark_bytes;) {
    buffer.clear();
    const std::uint32_t count = detail::mark_blocks(g, at, buffer.tailroom());
    if (count == 0)
      co_return false;
    auto c = co_await dev.read_blocks(at / g.block_size, count, std::move(buffer));
    if (!c.status || *c.status != std::size_t{count} * g.block_size)
      co_return false;
    for (const std::byte b : c.buffer.bytes())
      if (b != detail::mark_byte(at++))
        co_return false;
    buffer = std::move(c.buffer);
  }
  co_return true;
}

// Puts the mark on the medium, flushes, and returns whether it is there. **What the first
// 64 KiB held is lost.** `buffer` and failures as above.
template <io::block_device D>
task<bool> put_overwrite_mark(D& dev, vtr::lease buffer) {
  const io::block_geometry g = dev.geometry();
  if (g.block_count < overwrite_mark_bytes / g.block_size)
    co_return false;
  for (std::uint32_t at = 0; at < overwrite_mark_bytes;) {
    buffer.clear();
    const std::uint32_t count = detail::mark_blocks(g, at, buffer.tailroom());
    if (count == 0)
      co_return false;
    for (std::byte& b : buffer.append(count * g.block_size))
      b = detail::mark_byte(at++);
    auto c = co_await dev.write_blocks((at / g.block_size) - count, std::move(buffer));
    if (!c.status)
      co_return false;
    buffer = std::move(c.buffer);
  }
  const auto flushed = co_await dev.flush();
  if (!flushed)
    co_return false;
  co_return co_await has_overwrite_mark(dev, std::move(buffer));
}

} // namespace vtr::block::testing
