// How a format takes over whatever a disk or a partition holds (decision 0267): the first writes of
// one, which end the old volume and say that a new one is begun.
//
// Each of these is a write of one block, and a flush:
//
//   1. The mark goes into bytes 120 to 509 of block 0. In front of it are the fields of every
//      volume that is known here (FAT32's go up to 89, NTFS's to 83, exFAT's to 119), and they
//      stay. It lies on the four entries of a partition table: when all of it is there, no table
//      is. A volume loses the 55AAh behind it too, so that nothing mounts it.
//   2. What another system could still find its data by loses that: an exFAT volume's second first
//      block and an NTFS volume's, and each mark of foreign_marks.hpp.
//   3. The new volume's first 120 bytes. The mark stays behind them, and there is no 55AAh.
//
// Then the format writes its volume, with the mark still there (put_format_mark()), and takes the
// mark away in the last write of all, which adds the 55AAh.
//
// A power cut can leave any bytes of the block that was being written, old or new. Only the whole
// mark says that a format was begun (has_format_mark()). A part of it says nothing, and need not:
// the old volume's fields are untouched then, and a disk that was blank is blank but for that part,
// so both are judged as before (first_block_says(), identify.hpp). A partition table of which a
// part is written over is damaged, and then a person has to say again that it may go.
//
// With blocks of more than 512 bytes the first 512 are meant, and the others stay until step 3.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/foreign_marks.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

namespace detail {

// The mark is text in cells of eight bytes, each with its place. Where a table has the types of its
// partitions it has zeros: so a part of it never makes an entry that is used.
inline constexpr std::size_t mark_begin = 120, mark_end = 510;
constexpr std::byte mark_at(std::size_t at) noexcept {
  constexpr char text[] = "vtr-fmt";
  if (at >= mbr_entry_offset && (at - mbr_entry_offset) % 16 == 4)
    return std::byte{0};
  return at % 8 < 7 ? static_cast<std::byte>(text[at % 8])
                    : static_cast<std::byte>(0x80 | (at / 8));
}

// Whether block 0 may begin a volume, with its 55AAh or half of it. A table does not, though its
// program begins with the same jump: nobody would know a table without its 55AAh.
constexpr bool may_be_volume(std::span<const std::byte> block, std::uint64_t disk_blocks) noexcept {
  if ((block[510] == std::byte{0} && block[511] == std::byte{0}) ||
      (block[0] != std::byte{0xeb} && block[0] != std::byte{0xe9}))
    return false;
  const auto found = parse_mbr(block, disk_blocks);
  return !found || (found->empty() && !found->protective());
}

} // namespace detail

// Writes the mark into `block`, which is block 0 of a volume that is not finished, and takes its
// 55AAh away.
constexpr void put_format_mark(std::span<std::byte> block) noexcept {
  for (std::size_t at = detail::mark_begin; at < detail::mark_end; ++at)
    block[at] = detail::mark_at(at);
  block[510] = block[511] = std::byte{0};
}

// Whether a format has begun to write over `block`, which is block 0, and did not end: all of the
// mark is there.
constexpr bool has_format_mark(std::span<const std::byte> block) noexcept {
  for (std::size_t at = detail::mark_begin; at < detail::mark_end; ++at)
    if (block[at] != detail::mark_at(at))
      return false;
  return true;
}

// Whether `block` is only zeros, or only ones, but for bytes of the mark: blank, or it was until a
// format was cut off.
constexpr bool is_blank_but_for_mark(std::span<const std::byte> block) noexcept {
  const std::byte fill = block[0];
  if (fill != std::byte{0} && fill != std::byte{0xff})
    return false;
  for (std::size_t at = 0; at < block.size(); ++at)
    if (block[at] != fill &&
        (at < detail::mark_begin || at >= detail::mark_end || block[at] != detail::mark_at(at)))
      return false;
  return true;
}

// The beginning of a new volume's block 0 as it is while the format runs: with the fields by which
// volume_in() (identify.hpp) knows the volume, and perhaps without its size, so that nothing
// mounts it.
using format_head = std::array<std::byte, detail::mark_begin>;

namespace detail {

// The steps of begin_format(): block 0, the two second first blocks, each mark, and block 0 again.
inline constexpr std::size_t first_mark_step = 3, head_step = first_mark_step + mark_kinds.size();
inline constexpr std::uint64_t no_block = ~std::uint64_t{0};

// The block that a step is about, or none.
constexpr std::uint64_t block_of_step(std::size_t step, const io::block_geometry& shape) noexcept {
  std::uint64_t at = 0;
  if (step == 1) {
    at = 12; // exFAT's second boot region
  } else if (step == 2) {
    at = shape.block_count - 1; // NTFS's second first block is the partition's last
  } else if (step >= first_mark_step && step < head_step) {
    const auto place = mark_place(step - first_mark_step, shape.block_count * shape.block_size);
    if (!place)
      return no_block;
    at = place->at / shape.block_size;
  }
  return at < shape.block_count ? at : no_block;
}

// Makes what a step before the last writes of `block`, which was read. False: nothing.
constexpr bool end_old(std::size_t step, std::span<std::byte> block,
                       const io::block_geometry& shape) noexcept {
  if (step == 0) {
    const std::array<std::byte, 2> kept = {block[510], block[511]};
    const bool ends = may_be_volume(block, shape.block_count);
    put_format_mark(block);
    if (!ends) // an empty table is still one then, when only a part of the mark arrives
      std::ranges::copy(kept, block.begin() + 510);
    return true;
  }
  if (step < first_mark_step) {
    if (!is_volume_boot_record(block) || block[3] != static_cast<std::byte>(step == 1 ? 'E' : 'N'))
      return false;
    block[510] = block[511] = std::byte{0};
    return true;
  }
  const std::size_t number = step - first_mark_step;
  const auto place = mark_place(number, shape.block_count * shape.block_size);
  const auto offset = static_cast<std::size_t>(place ? place->at % shape.block_size : 0);
  if (!place || !has_mark(number, block, offset))
    return false;
  std::ranges::fill(block.subspan(offset, place->size), std::byte{0});
  return true;
}

template <io::block_device D>
[[gnu::noinline]] task<bool> write_flushed(D& disk, std::uint64_t at, std::span<std::byte> block) {
  vtr::lease bytes = vtr::lease::borrow(block);
  bytes.commit(static_cast<std::uint32_t>(block.size()));
  auto written = co_await disk.write_blocks(at, std::move(bytes));
  if (!written.status)
    co_return false;
  auto flushed = co_await disk.flush();
  co_return flushed.has_value();
}

} // namespace detail

// See the top of this file. `block`: memory of one block, aligned as the disk wants it.
// error::io when a write or a flush failed. A block that cannot be read, twice, is taken for one
// with nothing to lose, since it may be read once it is written.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<void, error>> begin_format(D& disk, std::span<std::byte> block,
                                                                format_head head) {
  const io::block_geometry shape = disk.geometry();
  bool fails = false;
  // One loop, so that the frame holds each await once.
  for (std::size_t step = 0; step <= detail::head_step && !fails; ++step) {
    const std::uint64_t at = detail::block_of_step(step, shape);
    if (at == detail::no_block)
      continue;
    bool writes = step == detail::head_step;
    if (writes) {
      std::ranges::fill(block, std::byte{0});
      std::ranges::copy(head, block.begin());
      put_format_mark(block);
    }
    for (int left = writes ? 0 : 2; left != 0; --left) {
      auto old = co_await disk.read_blocks(at, 1, vtr::lease::borrow(block));
      if (!old.status)
        continue;
      writes = detail::end_old(step, block, shape);
      break;
    }
    if (writes) {
      const bool written = co_await detail::write_flushed(disk, at, block);
      fails = !written;
    }
  }
  if (fails)
    co_return std::unexpected(error::io);
  co_return std::expected<void, error>{};
}

} // namespace vtr::partition
