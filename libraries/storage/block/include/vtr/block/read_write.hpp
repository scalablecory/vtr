// Blocks written, read and made safe in one line, for a program that has bytes and a disk and wants
// to know of nothing else:
//
//   co_await block::write(disk, 1, bytes); // from block 1 on, as many blocks as they fill
//   co_await block::flush(disk);           // now a power cut cannot take them away
//   co_await block::read(disk, 1, bytes);
//
// The disk is any io::block_device: a file, a card, a drive, a slice of one, the simulated one.
// They take any number of whole blocks, wherever the bytes lie: a request is as long as the disk
// allows, and what it wants of its buffers is seen to here.
//
// **The disk never gets the caller's memory.** The bytes go through pages of alloc::pages, which
// belong to the request until the disk is done with it. So a task that is destroyed while it waits
// leaves nothing behind that the disk still uses. The bytes have to stay until the call returns or
// is destroyed, and no longer.
//
// It costs a copy, and one buffer for the call: as much as the bytes take, at most 64 KiB. When
// there is no memory for that it goes on with half as much, down to one block. One request runs at
// a time. A file system or a driver, which has its own buffers and its own order, calls the disk's
// read_blocks() and write_blocks() with a lease (io/concepts.hpp).
//
// A write that threw, or whose task was destroyed, may have written any of its blocks, and one or
// more in part. Written is not safe: until a flush() has returned a power cut can take it away.
//
// Throws, all of them: what the disk throws, and io::raise_block_failure's kinds for a code that it
// returns, `out_of_space` (no_buffer_space) for a full queue among them; `invalid_argument` for
// bytes that are no whole number of blocks, and for blocks that the disk does not have, with
// nothing written; `io_failure` (not_connected) for a disk without a block, as a card slot is
// before somebody looked for a card; `out_of_space` (no_buffer_space) without memory for one block;
// and `state_conflict` (unsupported) for a disk that wants its buffers at multiples of more than a
// page.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::block {

// The most that write() and read() move with one request.
inline constexpr std::size_t largest_piece = 64 * 1024;

// Whole pages for the buffer of a request to `disk`, which go back when the lease ends, whoever has
// it then: `wanted` bytes, at most largest_piece and what the disk takes at once, or half as much
// and half of that when there is no memory, down to one block.
// Throws: `out_of_space` (no_buffer_space) without memory for a block; `state_conflict`
// (unsupported) when the disk wants buffers at multiples of more than a page.
[[nodiscard]] inline lease take_pages(const io::block_geometry& disk, std::uint64_t wanted) {
  if (disk.buffer_alignment > alloc::page_bytes)
    raise<state_conflict>(errc::unsupported);
  const std::uint64_t at_once = std::max<std::uint64_t>(
      std::min({wanted, std::uint64_t{largest_piece},
                std::uint64_t{disk.max_transfer_blocks} * disk.block_size}) /
          disk.block_size,
      1);
  for (std::uint64_t blocks = at_once; blocks != 0; blocks /= 2) {
    const auto bytes = static_cast<std::size_t>(blocks * disk.block_size);
    if (void* memory = alloc::pages::allocate(bytes); memory != nullptr)
      return lease(
          static_cast<std::byte*>(memory), static_cast<std::uint32_t>(bytes),
          [](void* size, std::byte* storage) noexcept {
            alloc::pages::deallocate(storage, reinterpret_cast<std::uintptr_t>(size));
          },
          reinterpret_cast<void*>(bytes));
  }
  raise<out_of_space>(errc::no_buffer_space);
}

namespace detail {

// Throws `invalid_argument` for bytes that do not fill whole blocks which the disk has, and
// `io_failure` when it has none.
inline void check_blocks(const io::block_geometry& disk, std::uint64_t first, std::size_t bytes) {
  if (disk.block_size != 0 && bytes % disk.block_size == 0 && first <= disk.block_count &&
      bytes / disk.block_size <= disk.block_count - first)
    return;
  if (disk.block_count == 0)
    raise<io_failure>(errc::not_connected);
  raise<invalid_argument>();
}

} // namespace detail

// Writes `bytes` over the blocks from `first` on. See the top of this file.
template <io::block_device D>
task<void> write(D& disk, std::uint64_t first, std::span<const std::byte> bytes) {
  const io::block_geometry shape = disk.geometry();
  detail::check_blocks(shape, first, bytes.size());
  lease buffer;
  while (!bytes.empty()) {
    if (buffer.capacity() == 0)
      buffer = take_pages(shape, bytes.size());
    const auto piece = bytes.first(std::min<std::size_t>(bytes.size(), buffer.capacity()));
    buffer.clear();
    buffer.append(piece);
    auto done = co_await disk.write_blocks(first, std::move(buffer));
    if (!done.status)
      io::raise_block_failure(done.status.error());
    buffer = std::move(done.buffer);
    bytes = bytes.subspan(piece.size());
    first += piece.size() / shape.block_size;
  }
}

// Reads the blocks from `first` on into `out`, as many as fill it. When it throws, a part of `out`
// may have been filled.
template <io::block_device D>
task<void> read(D& disk, std::uint64_t first, std::span<std::byte> out) {
  const io::block_geometry shape = disk.geometry();
  detail::check_blocks(shape, first, out.size());
  lease buffer;
  while (!out.empty()) {
    if (buffer.capacity() == 0)
      buffer = take_pages(shape, out.size());
    const std::size_t size = std::min<std::size_t>(out.size(), buffer.capacity());
    const auto count = static_cast<std::uint32_t>(size / shape.block_size);
    buffer.clear();
    auto done = co_await disk.read_blocks(first, count, std::move(buffer));
    if (!done.status)
      io::raise_block_failure(done.status.error());
    if (done.buffer.size() != size)
      raise<io_failure>();
    std::memcpy(out.data(), done.buffer.bytes().data(), size);
    buffer = std::move(done.buffer);
    out = out.subspan(size);
    first += count;
  }
}

// When it returns, every write to `disk` that had ended before is safe from a power cut. When it
// throws, any write since the last good flush() may be lost, whatever a read shows: write it again.
template <io::block_device D>
task<void> flush(D& disk) {
  const auto done = co_await disk.flush();
  if (!done)
    io::raise_block_failure(done.error());
}

} // namespace vtr::block
