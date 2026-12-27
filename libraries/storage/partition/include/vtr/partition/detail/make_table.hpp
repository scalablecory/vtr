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
//      block 0 as it is would be written over, as by a drive (decision 0267), and so would one
//      whose mark lies in a block that can never be read.
//   3. Block 0 is one that write_block_0() leaves when it is cut off (is_begun_table()), and again
//      without a foreign mark. Nobody else writes the mark's first part with the entry of a GPT
//      behind it. A tool that takes the 55AAh and the names of both headers away from a finished
//      table (wipefs) would leave it, if the last of the three writes had never come: whoever ran
//      it meant the disk to be blank.
//   4. Block 0 cannot be read, twice, and find_data() finds nothing behind the sector that it is
//      in: 1 with a write that was cut off, on a drive that then cannot read the sector until it
//      is written again. A disk that was in use and whose first sector has gone bad has more on it
//      than that, at the places that are looked at.
//   5. The same, or a block 0 as in 3, and the table's second copy is sound and is just the wanted
//      table: the last steps below were cut off, or the first sector of a finished table has gone
//      bad. **Then no partition is written to**, only the first copy, as repair() does it, and
//      block 0. When block 0 cannot be read, neither can block 1, or it has the first copy's
//      header: each step after which block 0 can be torn leaves it so. A card that once had this
//      table and was given a table or a volume of the old kind since still has the second copy. It
//      is refused as long as block 0 can be read, or block 1 can and has something else in it. It
//      would be given the first table back when both have gone bad, which one bad sector of 4096
//      bytes does, and when block 0 has and a tool that wrote only there left block 1.
//
// What rests on a block that cannot be read is judged a second time, from the beginning, before
// anything is written: a loose contact fails once and not again.
//
// **The order**, each step safe before the next one begins:
//
//   begin_format()   the mark in block 0, which ends the old table or volume; the old marks go.
//                    Not when block 0 has the mark: a cut there could make it unreadable, and it is
//                    all that says that the rest of the disk may go
//   the partitions   zeros over the first copy's place, from the second sector of the disk on, and
//                    over the first MiB of each partition, where an old volume could begin; then
//                    what `prepare` writes into it
//   the second copy  with the mark still in block 0, so nobody looks at it
//   the first copy   likewise. It may share a sector with block 0
//   block 0          the mark and nothing else, when a volume's head was beside it
//   block 0, A       the entry of a GPT and no 55AAh. The mark's first part stays
//   block 0, B       the 55AAh: from here on it is the table
//   block 0, C       the mark's first part goes
//
// A cut within A leaves 2 or 3, within B leaves 3 or the table, within C the table; then the next
// call does C again. Where a torn sector cannot be read, a cut in begin_format() leaves 4 on a disk
// that was blank, one in the first copy or later 5, and one between them 2: behind the mark an
// unreadable block is taken for one with nothing to lose. So 5 may say that the partitions are
// prepared: the second copy is written after them. After erase_whole_disk() of a disk with more on
// it, a cut in begin_format() can leave none of the lines: then the person has to say it again.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/partition/begin_format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/detail/disk_access.hpp>
#include <vtr/partition/detail/repair_table.hpp>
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
  // One without a size has what is left, which is more when the card was copied to a larger one.
  for (std::size_t at = 0; at < there.count; ++at)
    if (there.parts[at].first != wanted.places[at].first ||
        (wanted.parts[at].bytes != 0 &&
         there.parts[at].count != wanted.places[at].end - wanted.places[at].first))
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

// Whether `block` is what begin_format() leaves for a new table: the whole mark and else zeros.
constexpr bool is_ready_for_table(std::span<const std::byte> block) noexcept {
  return has_format_mark(block) && is_blank_but_for_mark(block) && block[0] == std::byte{0};
}

// What make_table() may do with a disk that it does not refuse.
enum class finding : std::uint8_t {
  there,        // nothing: it is the wanted table
  free,         // all: lines 1 to 4 at the top of this file
  all_but_start // write the first copy from the second one, and block 0: line 5
};

// The blocks of the disk's first sector, which a drive may lose together.
constexpr std::uint64_t first_sector(const io::block_geometry& shape) noexcept {
  return std::max<std::uint64_t>(largest_sector / shape.block_size, 1);
}

// Reads one block into `out`, in two tries, and says whether it could.
// Throws: what the disk throws when it is not a block that is bad.
template <io::block_device D>
[[gnu::noinline]] task<bool> can_read(copied_disk<D>& disk, std::uint64_t at,
                                      std::span<std::byte> out) {
  for (int left = 2; left != 0; --left) {
    const auto got = co_await disk.read_blocks(at, 1, lease::borrow(out));
    if (got.status)
      co_return true;
    if (!disk.failed_at_a_block())
      disk.raise_failure();
  }
  disk.forgive();
  co_return false;
}

// Whether the table's second copy is there, whole, and nothing speaks against the first one having
// been there: `block_0_is_bad` when block 0 cannot be read, and then block 1 has to be bad too, or
// that copy's header. `block`: memory of one block. The table has to be the wanted one.
// Throws: `state_conflict` for another table.
template <io::block_device D>
[[gnu::noinline]] task<bool> has_second_copy(copied_disk<D>& disk, lease& scratch,
                                             std::span<std::byte> block, const table_plan& wanted,
                                             bool block_0_is_bad) {
  table<most_partitions> found;
  const std::uint64_t blocks = disk.geometry().block_count;
  const auto header = co_await read_gpt(disk, scratch, blocks - 1, found, true);
  if (!header || header->alternate_lba != 1)
    co_return false;
  if (const auto other = difference(found, wanted))
    raise<state_conflict>(*other);
  if (!block_0_is_bad)
    co_return true;
  const bool readable = co_await can_read(disk, 1, block);
  if (!readable)
    co_return true;
  const auto first = parse_gpt_header(block, 1, blocks);
  co_return first && first->entries_crc == header->entries_crc;
}

// The five lines at the top of this file, and the table that is there already. `block`: memory of
// one block, which then holds block 0, or zeros when that cannot be read.
template <io::block_device D>
[[gnu::noinline]] task<finding> judge(copied_disk<D>& disk, lease& scratch,
                                      std::span<std::byte> block, const table_plan& wanted) {
  const io::block_geometry shape = disk.geometry();
  disk.take_unreadable_for_blank(0);
  const bool readable = co_await can_read(disk, 0, block);
  const bool marked = readable && has_format_mark(block);
  const bool begun = readable && !marked && is_begun_table(block, shape.block_count);
  if (readable && !marked && !begun) {
    const auto found = co_await read_table<most_partitions>(disk, scratch);
    if (!found)
      disk.raise_error(found.error());
    if (found->k == kind::mbr)
      raise<state_conflict>(disk_error::other_table);
    if (found->k == kind::gpt) {
      if (const auto other = difference(*found, wanted))
        raise<state_conflict>(*other);
      co_return finding::there;
    }
    if (!is_blank_but_for_mark(block) && !is_empty_table(block))
      raise<state_conflict>(disk_error::has_data);
  }
  if (!readable || begun) {
    const bool there = co_await has_second_copy(disk, scratch, block, wanted, !readable);
    if (!readable)
      std::ranges::fill(block, std::byte{0});
    if (there)
      co_return finding::all_but_start;
  }
  if (marked || begun) {
    disk.take_unreadable_for_blank(shape.block_count);
    const auto mark = co_await find_foreign_mark(disk, scratch);
    if (!mark)
      disk.raise_error(mark.error());
    if (*mark)
      raise<state_conflict>(disk_error::has_data);
    co_return finding::free;
  }
  if (!readable)
    disk.take_unreadable_for_blank(first_sector(shape));
  const auto data = co_await find_data(disk, scratch, 1);
  if (!data)
    disk.raise_error(data.error());
  if (data->what != data_search::blank) {
    if (!readable)
      raise<io_failure>(disk_error::start_unreadable);
    raise<state_conflict>(disk_error::has_data);
  }
  co_return finding::free;
}

// Calls `prepare` for each partition, one after the other.
template <io::block_device D, class Prepare>
[[gnu::noinline]] task<void> prepare_partitions(D& disk, const table_plan& plan, Prepare& prepare) {
  for (std::size_t number = 0; number < plan.parts.size(); ++number) {
    const block_range place = plan.places[number];
    block::slice<D> part = block::slice_of(disk, place.first, place.end - place.first);
    co_await prepare(part, plan.parts[number].name);
  }
}

// Writes zeros over the first copy's place, but for the disk's first sector, and over the first MiB
// of each partition.
template <io::block_device D>
[[gnu::noinline]] task<void> empty_places(D& disk, std::span<std::byte> zeros,
                                          const table_plan& plan) {
  const io::block_geometry shape = disk.geometry();
  const std::uint32_t size = shape.block_size;
  std::ranges::fill(zeros, std::byte{0});
  for (std::size_t number = 0; number <= plan.parts.size(); ++number) {
    const block_range place =
        number == plan.parts.size()
            ? block_range{first_sector(shape), std::uint64_t{2} + plan.layout.array_blocks}
            : plan.places[number];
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

// Writes the second copy and then the first one, each its array and its header, and flushes after
// each. `memory`: whole blocks.
template <io::block_device D>
[[gnu::noinline]] task<void> write_copies(D& disk, std::span<std::byte> memory,
                                          const table_plan& plan) {
  const io::block_geometry shape = disk.geometry();
  const std::uint32_t size = shape.block_size;
  const std::uint64_t last = shape.block_count - 1;
  const std::uint64_t second_array = last - plan.layout.array_blocks;
  const std::size_t all = static_cast<std::size_t>(plan.layout.array_blocks) * size;
  for (const std::uint64_t at : {last, std::uint64_t{1}}) {
    const std::uint64_t array = at == 1 ? 2 : second_array;
    std::uint32_t sum = crc32_init;
    // The pieces of the array, and behind them the header.
    for (std::size_t offset = 0; offset <= all;) {
      const bool is_header = offset == all;
      const auto piece = memory.first(is_header ? size : std::min(memory.size(), all - offset));
      if (is_header) {
        std::ranges::fill(piece, std::byte{0});
        put_header(piece.data(), at, at == 1 ? last : 1, plan.layout, plan.disk_number, array,
                   new_entry_count, crc32_final(sum));
      } else {
        put_entries(plan, offset, piece);
        constexpr std::size_t in_sum = std::size_t{new_entry_count} * new_entry_bytes;
        sum = crc32_update(sum, piece.first(std::min(piece.size(), in_sum - offset)));
      }
      co_await block::write(disk, is_header ? at : array + offset / size, piece);
      offset += piece.size();
    }
    co_await block::flush(disk);
  }
}

// The steps for block 0 at the end of the order above. `block` holds it, or zeros.
template <io::block_device D>
[[gnu::noinline]] task<void> write_block_0(D& disk, std::span<std::byte> block) {
  // With a head beside the mark, a part of the step A would be nobody's block 0.
  const bool has_head = has_format_mark(block) && !is_ready_for_table(block);
  for (int step = has_head ? -1 : 0; step < 3; ++step) {
    if (step == -1) {
      std::ranges::fill(block, std::byte{0});
      put_format_mark(block);
    }
    if (step == 0)
      put_begun_table(block, disk.geometry().block_count);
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
template <io::block_device D, class Prepare>
[[gnu::noinline]] task<void> new_table(D& device, std::span<const new_partition> parts,
                                       random::entropy_ref chance, bool may_erase,
                                       Prepare prepare) {
  co_await have_medium(device);
  const io::block_geometry shape = device.geometry();
  table_plan plan;
  plan_table(shape, parts, plan);
  copied_disk<D> disk(device);
  lease large = block::take_pages(shape, block::largest_piece);
  lease small = block::take_pages(shape, shape.block_size);
  const std::span<std::byte> block = small.append(shape.block_size);

  finding found = finding::free;
  for (int left = may_erase ? 0 : 2; left != 0; --left) {
    found = co_await judge(disk, large, block, plan);
    if (!disk.has_forgiven())
      break;
  }
  if (found == finding::there) {
    if (!shape.read_only && take_mark_away(block)) {
      co_await block::write(device, 0, block);
      co_await block::flush(device);
    }
    co_return;
  }
  if (shape.read_only)
    raise<state_conflict>(errc::read_only);
  if (found == finding::free) {
    plan.disk_number = draw_guid(chance);
    for (std::size_t number = 0; number < parts.size(); ++number)
      plan.numbers[number] = draw_guid(chance);

    if (may_erase || !has_format_mark(block)) {
      const auto begun = co_await begin_format(disk, block, format_head{});
      if (!begun)
        disk.raise_error(begun.error());
    }
    large.clear();
    const std::span<std::byte> memory = large.append(large.capacity());
    co_await empty_places(device, memory, plan);
    if constexpr (!std::same_as<Prepare, leave_empty>)
      co_await prepare_partitions(device, plan, prepare);
    co_await block::flush(device);
    co_await write_copies(device, memory, plan);
  } else {
    co_await write_other_copy(device, shape.block_count - 1);
  }
  co_await write_block_0(device, block);
}

} // namespace vtr::partition::detail

namespace vtr::partition {

template <io::block_device D, random::entropy_source E, class Prepare>
task<void> make_table(D& disk, std::span<const new_partition> parts, E&& chance, Prepare prepare)
  requires partition_preparer<Prepare, D>
{
  return detail::new_table(disk, parts, random::entropy_ref(chance), false, std::move(prepare));
}

template <io::block_device D, random::entropy_source E, class Prepare>
task<void> erase_whole_disk(D& disk, std::span<const new_partition> parts, E&& chance,
                            Prepare prepare)
  requires partition_preparer<Prepare, D>
{
  return detail::new_table(disk, parts, random::entropy_ref(chance), true, std::move(prepare));
}

} // namespace vtr::partition
