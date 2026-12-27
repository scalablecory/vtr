// make_table() and erase_whole_disk() of ../disk.hpp.
//
// **What permits make_table() to write**, and who else leaves such a disk (decision 0272). Each is
// a line in judge(), and what is in none of them is refused.
//
//   1. Block 0 is blank, or was until a mark was written into it (is_blank_but_for_mark()), or it
//      is a table of the old kind with no entry and no program (is_empty_table()), also with a part
//      of the mark in it; and find_data() finds nothing behind it. A new disk, one that was wiped,
//      and one whose data lies only where find_data() does not look.
//   2. Block 0 has the whole mark of a format (has_format_mark()), and no other system has left its
//      mark since (find_foreign_mark()). Every format of this project that was cut off leaves it, a
//      drive's too: somebody has said then that all of the disk may go, and its table and the
//      beginning of its first volume are gone. A system that is not in foreign_marks.hpp and leaves
//      block 0 as it is would be written over, as by a drive (decision 0267).
//   3. Block 0 is one that write_block_0() leaves when it is cut off (is_begun_table()), and again
//      without a foreign mark. Nobody else writes the mark's first part with the entry of a GPT
//      behind it. A tool that takes the 55AAh and the names of both headers away from a finished
//      table (wipefs) would leave it, if the last of the three writes had never come: whoever ran
//      it meant the disk to be blank.
//
// **The order**, each step safe before the next one begins:
//
//   begin_format()   the mark in block 0, which ends the old table or volume; the old marks go
//   zeros            the first MiB of each partition, where an old volume could begin
//   both copies      with the mark still in block 0, so nobody looks at them
//   block 0, A       the entry of a GPT and no 55AAh. The mark's first part stays
//   block 0, B       the 55AAh: from here on it is the table
//   block 0, C       the mark's first part goes
//
// A cut within A leaves 2 or 3, within B leaves 3 or the table, within C the table; then the next
// call does C again.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/partition/begin_format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/detail/disk_access.hpp>
#include <vtr/partition/find_data.hpp>
#include <vtr/partition/foreign_marks.hpp>

namespace vtr::partition::detail {

inline constexpr std::uint32_t new_entry_count = 128, new_entry_bytes = 128;

// Where the partitions of a new table lie, and their own numbers.
struct table_plan {
  std::span<const new_partition> parts;
  gpt_layout layout{};
  std::array<block_range, most_partitions> places{};
  std::array<guid, most_partitions> numbers{};
  guid disk_number{};
};

// Whether all of the names are ones, and no two the same.
constexpr bool good_names(std::span<const new_partition> parts) noexcept {
  std::array<char16_t, 36> name{}, other{};
  for (std::size_t at = 0; at < parts.size(); ++at) {
    if (!to_table_name(parts[at].name, name))
      return false;
    for (const new_partition& before : parts.first(at))
      if (to_table_name(before.name, other) && same_name(name, other))
        return false;
  }
  return true;
}

// Plans the places. The end of the last one is at a whole MiB too.
// Throws: `invalid_argument` (bad_name, bad_size), `out_of_space` (too_small).
inline void plan_table(const io::block_geometry& shape, std::span<const new_partition> parts,
                       table_plan& out) {
  const auto has_a_type = [](const new_partition& part) { return !part.type.is_zero(); };
  const auto has_no_size = [](const new_partition& part) { return part.bytes == 0; };
  if (parts.empty() || parts.size() > most_partitions || !std::ranges::all_of(parts, has_a_type) ||
      std::ranges::any_of(parts.first(parts.size() - 1), has_no_size))
    raise<invalid_argument>(disk_error::bad_size);
  if (!good_names(parts))
    raise<invalid_argument>(disk_error::bad_name);
  out.parts = parts;
  const std::uint64_t mib = std::max<std::uint64_t>((1u << 20) / shape.block_size, 1);
  const std::uint64_t array_blocks = layout_for(shape.block_count, shape.block_size).array_blocks;
  if (shape.block_count < 2 * array_blocks + 4)
    raise<out_of_space>(disk_error::too_small);
  out.layout = layout_for(shape.block_count, shape.block_size);
  const std::uint64_t end = (out.layout.last_usable + 1) / mib * mib;
  std::uint64_t at = (out.layout.first_usable + mib - 1) / mib * mib;
  for (std::size_t number = 0; number < parts.size(); ++number) {
    const std::uint64_t bytes = parts[number].bytes;
    const std::uint64_t left = at < end ? end - at : 0;
    const std::uint64_t count =
        bytes == 0 ? left : bytes / shape.block_size + (bytes % shape.block_size != 0 ? 1 : 0);
    if (count == 0 || count > left)
      raise<out_of_space>(disk_error::too_small);
    out.places[number] = {at, at + count};
    at = (at + count + mib - 1) / mib * mib;
  }
}

// How the table on the disk differs from the wanted one, or nothing.
constexpr std::optional<disk_error> difference(const table<most_partitions>& there,
                                               const table_plan& wanted) noexcept {
  if (there.dropped != 0 || there.count != wanted.parts.size())
    return disk_error::other_table;
  std::array<char16_t, 36> name{};
  for (std::size_t at = 0; at < there.count; ++at)
    if (!to_table_name(wanted.parts[at].name, name) || !same_name(name, there.parts[at].name))
      return disk_error::other_table;
  for (std::size_t at = 0; at < there.count; ++at)
    if (there.parts[at].first != wanted.places[at].first ||
        there.parts[at].count != wanted.places[at].end - wanted.places[at].first)
      return disk_error::other_sizes;
  for (std::size_t at = 0; at < there.count; ++at)
    if (there.parts[at].type != wanted.parts[at].type)
      return disk_error::other_types;
  return std::nullopt;
}

// The bytes of the entry array from `offset` on, both multiples of an entry. Behind the last
// partition, and behind the array to the end of its last block, they are zeros.
inline void put_entries(const table_plan& plan, std::size_t offset,
                        std::span<std::byte> out) noexcept {
  std::ranges::fill(out, std::byte{0});
  for (std::size_t number = offset / new_entry_bytes; number < plan.parts.size(); ++number) {
    const std::size_t at = number * new_entry_bytes - offset;
    if (at >= out.size())
      break;
    std::byte* const entry = out.data() + at;
    put_guid(entry, plan.parts[number].type);
    put_guid(entry + 16, plan.numbers[number]);
    store_le64(entry + 32, plan.places[number].first);
    store_le64(entry + 40, plan.places[number].end - 1);
    std::array<char16_t, 36> name{};
    (void)to_table_name(plan.parts[number].name, name); // plan_table() has looked at it
    for (std::size_t unit = 0; unit < name.size(); ++unit)
      store_le16(entry + 56 + 2 * unit, static_cast<std::uint16_t>(name[unit]));
  }
}

// The entry of block 0 that leads to a GPT, for a disk of so many blocks (UEFI 2.10, 5.2.3).
constexpr std::array<std::byte, 16> protective_entry(std::uint64_t disk_blocks) noexcept {
  std::array<std::byte, 16> out{};
  out[2] = std::byte{0x02};
  out[4] = std::byte{0xee};
  out[5] = out[6] = out[7] = std::byte{0xff};
  store_le32(out.data() + 8, 1);
  store_le32(out.data() + 12,
             static_cast<std::uint32_t>(std::min<std::uint64_t>(disk_blocks - 1, 0xffffffffu)));
  return out;
}

// Block 0 of a GPT whose table is not whole yet: no 55AAh, and the first part of the mark.
constexpr void put_begun_table(std::span<std::byte> block, std::uint64_t disk_blocks) noexcept {
  std::ranges::fill(block, std::byte{0});
  for (std::size_t at = mark_begin; at < mbr_entry_offset; ++at)
    block[at] = mark_at(at);
  std::ranges::copy(protective_entry(disk_blocks), block.begin() + mbr_entry_offset);
}

// Whether `block` is that one, or a part of it over the whole mark, or with half of the 55AAh.
constexpr bool is_begun_table(std::span<const std::byte> block,
                              std::uint64_t disk_blocks) noexcept {
  const std::array<std::byte, 16> entry = protective_entry(disk_blocks);
  if (block[510] == std::byte{0x55} && block[511] == std::byte{0xaa})
    return false; // a table, whoever made it
  for (std::size_t at = 0; at < block.size(); ++at) {
    std::byte one{}, other{};
    if (at >= mark_begin && at < mark_end)
      one = other = mark_at(at);
    if (at >= mbr_entry_offset && at < mark_end)
      other = at < mbr_entry_offset + entry.size() ? entry[at - mbr_entry_offset] : std::byte{0};
    if (at == 510)
      other = std::byte{0x55};
    if (at == 511)
      other = std::byte{0xaa};
    if (block[at] != one && block[at] != other)
      return false;
  }
  return true;
}

// Whether `block` is a table of the old kind with no entry and no program in it, but for bytes of
// the mark. Its number, the four bytes before the last two in front of the entries, may be any.
constexpr bool is_empty_table(std::span<const std::byte> block) noexcept {
  if (block[510] != std::byte{0x55} || block[511] != std::byte{0xaa})
    return false;
  for (std::size_t at = 0; at < block.size(); ++at) {
    const bool may_be_any = (at >= 440 && at < 444) || at == 510 || at == 511;
    if (!may_be_any && block[at] != std::byte{0} &&
        (at < mark_begin || at >= mark_end || block[at] != mark_at(at)))
      return false;
  }
  return true;
}

// Whether a finished table's block 0 still has bytes of the mark in front of its entries, and
// nothing else there. They are taken away.
constexpr bool take_mark_away(std::span<std::byte> block) noexcept {
  bool has_some = false;
  for (std::size_t at = 0; at < mbr_entry_offset; ++at) {
    if (block[at] == std::byte{0})
      continue;
    if (at < mark_begin || block[at] != mark_at(at))
      return false;
    has_some = true;
  }
  if (has_some)
    std::ranges::fill(block.first(mbr_entry_offset), std::byte{0});
  return has_some;
}

// What make_table() may do with a disk that it does not refuse.
enum class finding : std::uint8_t { there, blank, begun };

// The three lines at the top of this file, and the table that is there already. `block`: memory of
// one block, which then holds block 0.
template <io::block_device D>
[[gnu::noinline]] task<finding> judge(copied_disk<D>& disk, lease& scratch,
                                      std::span<std::byte> block, const table_plan& wanted) {
  const auto found = co_await read_table<most_partitions>(disk, scratch);
  if (!found)
    disk.raise_error(found.error());
  if (found->k == kind::mbr)
    raise<state_conflict>(disk_error::other_table);
  if (found->k == kind::gpt)
    if (const auto other = difference(*found, wanted))
      raise<state_conflict>(*other);
  const auto first = co_await disk.read_blocks(0, 1, lease::borrow(block));
  if (!first.status)
    disk.raise_failure();
  if (found->k == kind::gpt)
    co_return finding::there;
  if (has_format_mark(block) || is_begun_table(block, disk.geometry().block_count)) {
    const auto mark = co_await find_foreign_mark(disk, scratch);
    if (!mark)
      disk.raise_error(mark.error());
    if (*mark)
      raise<state_conflict>(disk_error::has_data);
    co_return finding::begun;
  }
  if (!is_blank_but_for_mark(block) && !is_empty_table(block))
    raise<state_conflict>(disk_error::has_data);
  const auto data = co_await find_data(disk, scratch, 1);
  if (!data)
    disk.raise_error(data.error());
  if (data->what != data_search::blank)
    raise<state_conflict>(disk_error::has_data);
  co_return finding::blank;
}

// Writes zeros over the first MiB of each partition.
template <io::block_device D>
[[gnu::noinline]] task<void> empty_partitions(D& disk, std::span<std::byte> zeros,
                                              const table_plan& plan) {
  const std::uint32_t size = disk.geometry().block_size;
  std::ranges::fill(zeros, std::byte{0});
  for (std::size_t number = 0; number < plan.parts.size(); ++number) {
    const block_range place = plan.places[number];
    std::uint64_t left = std::min<std::uint64_t>((place.end - place.first) * size,
                                                 std::max<std::uint64_t>(1u << 20, size));
    for (std::uint64_t at = place.first; left != 0;) {
      const std::size_t piece =
          static_cast<std::size_t>(std::min<std::uint64_t>(left, zeros.size()));
      co_await block::write(disk, at, zeros.first(piece));
      at += piece / size;
      left -= piece;
    }
  }
}

// Writes the arrays and then the headers of both copies, and flushes. `memory`: whole blocks.
template <io::block_device D>
[[gnu::noinline]] task<void> write_copies(D& disk, std::span<std::byte> memory,
                                          const table_plan& plan) {
  const io::block_geometry shape = disk.geometry();
  const std::uint32_t size = shape.block_size;
  const std::uint64_t last = shape.block_count - 1;
  const std::uint64_t second_array = last - plan.layout.array_blocks;
  const std::size_t all = static_cast<std::size_t>(plan.layout.array_blocks) * size;
  std::uint32_t sum = crc32_init;
  for (std::size_t offset = 0; offset < all;) {
    const auto piece = memory.first(std::min(memory.size(), all - offset));
    put_entries(plan, offset, piece);
    constexpr std::size_t in_sum = std::size_t{new_entry_count} * new_entry_bytes;
    sum = crc32_update(sum, piece.first(std::min(piece.size(), in_sum - offset)));
    for (const std::uint64_t array : {second_array, std::uint64_t{2}})
      co_await block::write(disk, array + offset / size, piece);
    offset += piece.size();
  }
  sum = crc32_final(sum);
  for (const std::uint64_t at : {last, std::uint64_t{1}}) {
    const auto header = memory.first(size);
    std::ranges::fill(header, std::byte{0});
    put_header(header.data(), at, at == 1 ? last : 1, plan.layout, plan.disk_number,
               at == 1 ? 2 : second_array, new_entry_count, sum);
    co_await block::write(disk, at, header);
  }
  co_await block::flush(disk);
}

// The steps A, B and C of the order above.
template <io::block_device D>
[[gnu::noinline]] task<void> write_block_0(D& disk, std::span<std::byte> block) {
  put_begun_table(block, disk.geometry().block_count);
  for (int step = 0; step < 3; ++step) {
    if (step == 1) {
      block[510] = std::byte{0x55};
      block[511] = std::byte{0xaa};
    }
    if (step == 2)
      (void)take_mark_away(block);
    co_await block::write(disk, 0, block);
    co_await block::flush(disk);
  }
}

// A number as a GUID has it when it was drawn (RFC 9562, 5.4), in a table's order of bytes.
// Throws: `io_failure` when `chance` has none.
inline guid draw_guid(random::entropy_ref chance) {
  std::array<std::byte, 16> drawn{};
  if (!chance.fill(drawn))
    raise<io_failure>();
  guid out;
  for (std::size_t at = 0; at < drawn.size(); ++at)
    out.bytes[at] = std::to_integer<std::uint8_t>(drawn[at]);
  out.bytes[7] = static_cast<std::uint8_t>((out.bytes[7] & 0x0f) | 0x40);
  out.bytes[8] = static_cast<std::uint8_t>((out.bytes[8] & 0x3f) | 0x80);
  return out;
}

// `may_erase`: a person has said that all of the disk may go, and nothing is looked at.
template <io::block_device D>
[[gnu::noinline]] task<void> new_table(D& device, std::span<const new_partition> parts,
                                       random::entropy_ref chance, bool may_erase) {
  co_await have_medium(device);
  const io::block_geometry shape = device.geometry();
  table_plan plan;
  plan_table(shape, parts, plan);
  copied_disk<D> disk(device);
  lease large = block::take_pages(shape, block::largest_piece);
  lease small = block::take_pages(shape, shape.block_size);
  const std::span<std::byte> block = small.append(shape.block_size);

  finding found = finding::begun;
  if (!may_erase)
    found = co_await judge(disk, large, block, plan);
  if (found == finding::there) {
    if (!shape.read_only && take_mark_away(block)) {
      co_await block::write(device, 0, block);
      co_await block::flush(device);
    }
    co_return;
  }
  if (shape.read_only)
    raise<state_conflict>(errc::read_only);
  plan.disk_number = draw_guid(chance);
  for (std::size_t number = 0; number < parts.size(); ++number)
    plan.numbers[number] = draw_guid(chance);

  const auto begun = co_await begin_format(disk, block, format_head{});
  if (!begun)
    disk.raise_error(begun.error());
  large.clear();
  const std::span<std::byte> memory = large.append(large.capacity());
  if (found != finding::blank)
    co_await empty_partitions(device, memory, plan);
  co_await write_copies(device, memory, plan);
  co_await write_block_0(device, block);
}

} // namespace vtr::partition::detail

namespace vtr::partition {

template <io::block_device D, random::entropy_source E>
task<void> make_table(D& disk, std::span<const new_partition> parts, E&& chance) {
  return detail::new_table(disk, parts, random::entropy_ref(chance), false);
}

template <io::block_device D, random::entropy_source E>
task<void> erase_whole_disk(D& disk, std::span<const new_partition> parts, E&& chance) {
  return detail::new_table(disk, parts, random::entropy_ref(chance), true);
}

} // namespace vtr::partition
