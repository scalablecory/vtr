// What a disk seems to hold, for a program that found no volume that it can use and has to tell
// a person (decision 0245 item 11):
//
//   const auto found = co_await partition::identify(disk, scratch);
//   if (found)
//     std::puts(partition::describe(*found));
//
// It looks at the first 34 blocks (block 0, and a GPT behind it), at the last 33 (the second
// copy of a GPT) and at block 2048, where most first partitions begin. It writes nothing.
//
// It is a hint and no permission. No answer means that a disk may be formatted: most of the disk
// was not read, and `nothing_known` says only that these blocks hold nothing. What it calls FAT,
// exFAT or NTFS has such a boot sector, which may be all that is left of the volume.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/begin_format.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

// The answers of identify() and first_block_says().
enum class contents : std::uint8_t {
  table,             // a partition table in block 0: read_table() reads it, or says what is wrong
  empty_table,       // an MBR with no partition and no program in it, as a tool leaves a new one
  lost_table,        // a copy of a GPT, and nothing in block 0 that leads to it or is a volume
  fat,               // a FAT volume on the whole disk, without a table
  exfat,             // the same with exFAT
  ntfs,              // the same with NTFS
  nothing_known,     // only zeros, or only ones, in all of the blocks that were read
  something_else,    // other bytes
  unfinished_format, // a format has begun to write over it (first_block_says() only)
  not_read,          // for a caller whose reads failed, or who did not look; said by none of these
};

// The same for the person who runs the program.
[[nodiscard]] constexpr const char* describe(contents what) noexcept {
  switch (what) {
  case contents::table:
    return "this disk is divided into partitions";
  case contents::empty_table:
    return "this disk has a partition table without a partition in it";
  case contents::lost_table:
    return "this disk was divided into partitions, and a part of the list of them is gone: a "
           "tool that repairs partition tables may bring it back";
  case contents::fat:
    return "this disk holds a FAT volume";
  case contents::exfat:
    return "this disk holds an exFAT volume";
  case contents::ntfs:
    return "this disk holds an NTFS volume, as Windows makes them";
  case contents::nothing_known:
    return "nothing known is on this disk";
  case contents::something_else:
    return "this disk holds something that this program does not know";
  case contents::unfinished_format:
    return "a format of this disk was begun and not finished";
  case contents::not_read:
    return "what this disk holds cannot be read";
  }
  return "unknown contents";
}

// Whether it is a volume without a table around it.
constexpr bool is_volume(contents what) noexcept {
  return what == contents::fat || what == contents::exfat || what == contents::ntfs;
}

// The volume that seems to begin with this block, by its boot sector: fat, exfat or ntfs. Nothing
// for any other block, which can also be the damaged first block of one.
constexpr std::optional<contents> volume_in(std::span<const std::byte> block) noexcept {
  if (!is_volume_boot_record(block))
    return std::nullopt;
  // is_volume_boot_record() has compared the whole of these names.
  if (block[3] == std::byte{'E'} && block[4] == std::byte{'X'} && block[5] == std::byte{'F'})
    return contents::exfat;
  return block[3] == std::byte{'N'} && block[4] == std::byte{'T'} && block[5] == std::byte{'F'}
             ? contents::ntfs
             : contents::fat;
}

namespace detail {

// What block 0 says, or nothing when it leaves the question to the other blocks. The order is
// read_table()'s: entries that are sound make a table, also of a boot sector, and one entry of
// the kind that stands before a GPT does it without a length.
constexpr std::expected<contents, error> contents_of_block_0(std::span<const std::byte> s,
                                                             std::uint64_t disk_blocks) noexcept {
  const std::expected<mbr, error> found = parse_mbr(s, disk_blocks);
  if (found && (found->protective() || !found->empty()))
    return contents::table;
  if (const auto volume = volume_in(s))
    return *volume;
  if (!found && found.error() != error::no_signature)
    return contents::table; // damaged, as read_table() says
  return std::unexpected(error::no_signature);
}

// Whether block 0 is an MBR of which only the disk's number and the mark at its end are written.
constexpr bool is_empty_mbr(std::span<const std::byte> s) noexcept {
  const auto zero = [](std::byte b) { return b == std::byte{0}; };
  return s[510] == std::byte{0x55} && s[511] == std::byte{0xaa} &&
         std::ranges::all_of(s.first(440), zero) && std::ranges::all_of(s.subspan(444, 66), zero);
}

// Whether one of the four places has a type and one of the two values that an entry begins with:
// the messages of a FAT volume's start program, which lie there too, are text. With `disk_bytes` it
// also has to begin on a disk of that size, in the smallest blocks that there are.
constexpr bool has_entry(std::span<const std::byte> s,
                         std::uint64_t disk_bytes = ~std::uint64_t{0}) noexcept {
  for (std::size_t at = mbr_entry_offset; at < 510; at += 16)
    if (const mbr_entry one = entry_at(s, at);
        one.used() && (one.status == 0 || one.status == 0x80) && one.first < disk_bytes / 512)
      return true;
  return false;
}

} // namespace detail

// What the first block of a disk says to a program that is about to write over the whole disk.
// **It is no permission:** a volume that it names may be long gone (whole_volume.hpp), and other
// systems leave this block as it was (foreign_marks.hpp).
//
// Unlike identify(), it also says what a block was that has lost only the 55AAh at its end, which
// makes read_table() call the disk one without a table: `lost_table` when its four entries are
// sound, and the volume (volume_in()) that begins there. A format that was cut short leaves such a
// volume. `unfinished_format`: all of the mark of begin_format.hpp is in it, and so no entry of a
// table. `nothing_known`: only zeros, or only ones, but for a part of that mark; `empty_table`: the
// 55AAh, and no entry, though a program may stand there; `table`: the 55AAh and an entry, sound or
// not; `something_else`: all else. A block that begins like a FAT volume and has a table's entry is
// a table: a PC's start program leaves the fields of the volume that was there before. One that has
// exFAT's or NTFS's name is that volume here, and is_whole_volume() looks at the entry. `block` has
// at least 512 bytes, and gets the 55AAh if it has none.
constexpr contents first_block_says(std::span<std::byte> block,
                                    std::uint64_t disk_blocks) noexcept {
  if (has_format_mark(block))
    return contents::unfinished_format;
  if (is_blank_but_for_mark(block))
    return contents::nothing_known;
  const bool marked = block[510] == std::byte{0x55} && block[511] == std::byte{0xaa};
  block[510] = std::byte{0x55};
  block[511] = std::byte{0xaa};
  const std::expected<mbr, error> found = parse_mbr(block, disk_blocks);
  if (found && (!found->empty() || found->protective()))
    return marked ? contents::table : contents::lost_table;
  if (const auto volume = volume_in(block);
      volume && (*volume != contents::fat || !detail::has_entry(block)))
    return *volume;
  if (!marked)
    return contents::something_else;
  return found ? contents::empty_table : contents::table;
}

// See the top of this file. `scratch`: a lease whose capacity holds at least one block; more is
// read at once when it holds more. It comes back through the reference, emptied. An error::io
// when the disk failed a read, or has no blocks (it may not be open); error::too_short when
// `scratch` holds no block. A disk whose failed reads throw throws here too.
template <io::block_device D>
task<std::expected<contents, error>> identify(D& disk, vtr::lease& scratch) {
  const io::block_geometry shape = disk.geometry();
  if (shape.block_count == 0)
    co_return std::unexpected(error::io);
  const std::uint32_t size = shape.block_size;
  const std::uint32_t at_once = std::min(scratch.capacity() / size, shape.max_transfer_blocks);
  if (at_once == 0)
    co_return std::unexpected(error::too_short);

  const std::uint64_t last = shape.block_count - 1;
  struct range {
    std::uint64_t first, end;
  };
  const std::uint64_t tail = last - std::min<std::uint64_t>(last, 32);
  // On a small disk they meet: `next` and the second one's end keep a block from being read twice.
  const range ranges[] = {{0, 34}, {2048, std::min<std::uint64_t>(2049, tail)}, {tail, last + 1}};
  std::uint64_t next = 0; // blocks before it were read, or need not be
  bool other = false;     // bytes that differ from the first one, or are neither 0 nor 0xff
  bool empty_mbr = false;
  std::byte fill{};
  for (const range& r : ranges) {
    // Once there are other bytes, only a copy of a GPT matters, and that is in the last block.
    std::uint64_t at = std::max(next, other && r.first != 0 ? last : r.first);
    const std::uint64_t end = std::min(r.end, shape.block_count);
    while (at < end) {
      const auto count = static_cast<std::uint32_t>(std::min<std::uint64_t>(at_once, end - at));
      scratch.clear();
      auto got = co_await disk.read_blocks(at, count, std::move(scratch));
      scratch = std::move(got.buffer);
      if (!got.status)
        co_return std::unexpected(error::io);
      const std::span<const std::byte> bytes = scratch.bytes();
      if (at == 0) {
        fill = bytes[0];
        other = fill != std::byte{0} && fill != std::byte{0xff};
        empty_mbr = detail::is_empty_mbr(bytes);
        const auto known = detail::contents_of_block_0(bytes.first(size), shape.block_count);
        if (known) {
          scratch.clear();
          co_return *known;
        }
      }
      for (const std::uint64_t header : {std::uint64_t{1}, last})
        if (header >= at && header - at < count &&
            parse_gpt_header(bytes.subspan(static_cast<std::size_t>(header - at) * size, size),
                             header, shape.block_count)) {
          scratch.clear();
          co_return contents::lost_table;
        }
      other = other || std::ranges::any_of(bytes, [&](std::byte b) { return b != fill; });
      at += count;
      next = at;
    }
  }
  scratch.clear();
  if (empty_mbr)
    co_return contents::empty_table;
  co_return other ? contents::something_else : contents::nothing_known;
}

} // namespace vtr::partition
