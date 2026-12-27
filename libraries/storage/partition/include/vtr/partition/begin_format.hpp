// How a format takes over whatever a disk or a partition holds (decision 0267): the first writes of
// one, which end the old volume and say that a new one is begun. A power cut in any of them, also
// one that leaves a block with some old and some new bytes, leaves what was there before, or a
// block 0 that first_block_says() (identify.hpp) calls an unfinished format or the new volume.
//
// Each of these is one write of one block, and a flush:
//
//   1. A volume in block 0 loses the 55AAh at its end, and nothing else, so nothing mounts it half
//      written over. A partition table keeps it.
//   2. The mark goes into bytes 120 to 439 of block 0. In front of them are the fields of every
//      volume that is known here (FAT32's go up to 89, NTFS's to 83, exFAT's to 119), and behind
//      them a disk's number, the four entries of a table, and 55AAh: all of that stays. A disk with
//      a table is still the disk that it was; only its program for starting a PC is gone.
//   3. Block 12 loses its 55AAh when it is an exFAT volume's second first block, by which alone
//      that can be mounted.
//   4. The new volume's first 120 bytes, text over the entries of a table, no 55AAh, and the mark
//      as it was, whatever of the rest arrives.
//   5. The new volume's block 0 without the mark, and without 55AAh, which the format writes when
//      all else is safe.
//
// The mark lies in block 0 alone, so nothing of it is left where a later owner of the disk would
// keep it. With blocks of more than 512 bytes the first 512 are meant, and the others stay until
// the fourth write.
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
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

namespace detail {

// The mark is text in cells of eight bytes, each with its place: one that arrived is enough.
inline constexpr std::size_t mark_begin = 120, mark_end = 440;
constexpr std::byte mark_at(std::size_t at) noexcept {
  constexpr char text[] = "vtr-fmt";
  return at % 8 < 7 ? static_cast<std::byte>(text[at % 8])
                    : static_cast<std::byte>(0x80 | (at / 8));
}
constexpr void put_mark(std::span<std::byte> block, std::size_t end) noexcept {
  for (std::size_t at = mark_begin; at < end; ++at)
    block[at] = mark_at(at);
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

// Whether begin_format() has written to `block`, which is block 0, and was cut off before its last
// write arrived: a cell of the mark is in it, or a part of one in a block that is blank but for it.
constexpr bool has_format_mark(std::span<const std::byte> block) noexcept {
  for (std::size_t cell = detail::mark_begin; cell < detail::mark_end; cell += 8) {
    bool whole = true;
    for (std::size_t at = cell; whole && at < cell + 8; ++at)
      whole = block[at] == detail::mark_at(at);
    if (whole)
      return true;
  }
  const std::byte fill = block[0];
  if (fill != std::byte{0} && fill != std::byte{0xff})
    return false;
  bool part = false;
  for (std::size_t at = 0; at < block.size(); ++at) {
    if (block[at] == fill)
      continue;
    if (at < detail::mark_begin || at >= detail::mark_end || block[at] != detail::mark_at(at))
      return false;
    part = true;
  }
  return part;
}

// The beginning of a new volume's block 0 as it is while the format runs: with the fields by which
// volume_in() (identify.hpp) knows the volume, and perhaps without its size, so that nothing
// mounts it. Behind them that block has zeros until the format ends.
using format_head = std::array<std::byte, detail::mark_begin>;

namespace detail {

// The writes of begin_format(), in their order.
enum class format_step : std::uint8_t { end_old, mark, end_second, new_head, new_block, done };
constexpr format_step after(format_step now) noexcept {
  return static_cast<format_step>(static_cast<std::uint8_t>(now) + 1);
}

// Makes what one step writes of `block`, which holds what was read last. False: there is nothing
// to write. `was_read`: whether that read succeeded.
constexpr bool make_block(format_step now, std::span<std::byte> block, const format_head& head,
                          bool was_read, std::uint64_t disk_blocks) noexcept {
  switch (now) {
  case format_step::end_old:
  case format_step::end_second:
    if (!was_read || !(now == format_step::end_old ? may_be_volume(block, disk_blocks)
                                                   : is_volume_boot_record(block)))
      return false;
    block[510] = block[511] = std::byte{0};
    return true;
  case format_step::mark:
    if (was_read)
      put_mark(block, mark_end);
    return was_read;
  case format_step::new_head:
  case format_step::new_block:
    std::ranges::fill(block, std::byte{0});
    std::ranges::copy(head, block.begin());
    if (now == format_step::new_head)
      put_mark(block, 510);
    return true;
  case format_step::done:
    break;
  }
  return false;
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
// error::io when a write or a flush failed. A block that cannot be read is taken for one with
// nothing to lose, since it may be read once it is written.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<void, error>> begin_format(D& disk, std::span<std::byte> block,
                                                                format_head head) {
  using detail::format_step;
  const std::uint64_t blocks = disk.geometry().block_count;
  bool was_read = false, fails = false;
  // One loop, so that the frame holds each await once.
  for (format_step now = format_step::end_old; now != format_step::done && !fails;
       now = detail::after(now)) {
    const std::uint64_t at = now == format_step::end_second ? 12 : 0;
    if (now == format_step::end_old || now == format_step::end_second) {
      auto old = co_await disk.read_blocks(at, 1, vtr::lease::borrow(block));
      was_read = old.status.has_value();
    }
    if (detail::make_block(now, block, head, was_read, blocks)) {
      auto written = co_await detail::write_flushed(disk, at, block);
      fails = !written;
    }
  }
  if (fails)
    co_return std::unexpected(error::io);
  co_return std::expected<void, error>{};
}

} // namespace vtr::partition
