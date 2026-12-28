// repair() of ../disk.hpp.
//
// **What permits it to write** (decision 0272). All of these:
//
//   - Block 0 leads to a GPT, and one of its copies is sound: header, array and each partition.
//   - The other one is damaged, or has blocks that cannot be read, twice. When its header can be
//     read and is sound, it says the same as the sound copy's, but for its own places.
//   - The place of the other one, the header and its array, lies outside the usable range, and
//     shares no block with the sound copy.
//   - In each block there that can be read, at most `most_strange` bytes are neither blank nor
//     what the copy has there.
//
// Who else leaves such a disk: a boot loader that lies in the first array, as some boards want at
// 8 KiB, and a tool that was stopped between the two copies. Their blocks have more strange bytes
// than that, and are refused. A program that is shorter than that in each block, or that lies in
// blocks that cannot be read, would be lost.
//
// All that is written is read and checked first, and kept in memory. The array is written and safe
// before the header, so a cut leaves a damaged copy, or the sound one; or blocks that cannot be
// read until they are written again, which the next call does. The other copy is only read.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/partition/build.hpp>
#include <vtr/partition/detail/disk_access.hpp>

namespace vtr::partition::detail {

inline constexpr std::size_t most_strange = 8;

// Whether what is in the block can be a damaged copy of `wanted`, or nothing.
constexpr bool may_write_over(std::span<const std::byte> there,
                              std::span<const std::byte> wanted) noexcept {
  std::size_t strange = 0;
  for (std::size_t at = 0; at < there.size(); ++at)
    if (there[at] != wanted[at] && there[at] != std::byte{0} && there[at] != std::byte{0xff})
      ++strange;
  return strange <= most_strange;
}

// The copy that is to be written: `sound` read it, and its own header lies at `header`, its array
// from `array` on.
struct copy_plan {
  gpt_header sound;
  std::uint64_t header = 0, array = 0, array_blocks = 0;
};

// Where the other copy of `sound` lies, or nothing when that is no place for one.
constexpr std::optional<copy_plan> place_of_other(const gpt_header& sound,
                                                  const io::block_geometry& shape) noexcept {
  copy_plan out{.sound = sound, .header = sound.alternate_lba};
  out.array_blocks = (sound.entry_bytes() + shape.block_size - 1) / shape.block_size;
  if (out.header == 1) {
    out.array = 2;
    if (out.array + out.array_blocks > sound.first_usable)
      return std::nullopt;
  } else {
    // The second one: its array ends where its header begins, as every tool has it.
    if (out.header <= sound.last_usable || out.header - sound.last_usable - 1 < out.array_blocks)
      return std::nullopt;
    out.array = out.header - out.array_blocks;
  }
  // A sound copy may have its array anywhere outside the usable range, also there.
  for (const auto& [first, count] :
       {std::pair{out.header, std::uint64_t{1}}, std::pair{out.array, out.array_blocks}})
    if (overlap(first, count, sound.my_lba, 1) ||
        overlap(first, count, sound.entries_lba, out.array_blocks))
      return std::nullopt;
  return out;
}

// Makes the other copy's header from the sound one's.
inline void turn_header(std::span<std::byte> block, const copy_plan& plan) noexcept {
  store_le64(block.data() + 24, plan.header);
  store_le64(block.data() + 32, plan.sound.my_lba);
  store_le64(block.data() + 72, plan.array);
  store_le32(block.data() + 16, 0);
  store_le32(block.data() + 16, crc32(block.first(plan.sound.header_size)));
}

// Pages for `bytes` in one piece, however little the disk takes at once.
// Throws: `out_of_space` without them.
inline lease take_whole(io::block_geometry shape, std::size_t bytes) {
  shape.max_transfer_blocks = UINT32_MAX;
  lease out = block::take_pages(shape, bytes);
  if (out.capacity() < bytes)
    raise<out_of_space>(errc::no_buffer_space);
  return out;
}

// Reads a sound copy, whose header lies at `sound_at`, into memory, checks it as a whole, and
// writes the other one from it, when what is there permits it. `disk` lends its failures.
// Throws: `state_conflict` (place_in_use, copies_differ, too_many) with nothing written, and as
// disk.hpp says.
template <io::block_device D>
[[gnu::noinline]] task<void> write_other_copy(D& device, std::uint64_t sound_at) {
  const io::block_geometry shape = device.geometry();
  const std::uint32_t size = shape.block_size;
  lease header_page = block::take_pages(shape, size);
  const std::span<std::byte> header = header_page.append(size);
  co_await block::read(device, sound_at, header);
  const auto sound = parse_gpt_header(header, sound_at, shape.block_count);
  if (!sound)
    raise<io_failure>(); // it was sound a moment ago
  const auto plan = place_of_other(*sound, shape);
  if (!plan)
    raise<state_conflict>(disk_error::place_in_use);
  const std::uint64_t array_bytes = plan->array_blocks * size;
  if (array_bytes > block::largest_piece)
    raise<state_conflict>(disk_error::too_many);
  lease array_pages = take_whole(shape, static_cast<std::size_t>(array_bytes));
  const std::span<std::byte> array = array_pages.append(static_cast<std::size_t>(array_bytes));
  co_await block::read(device, sound->entries_lba, array);
  if (crc32(array.first(static_cast<std::size_t>(sound->entry_bytes()))) != sound->entries_crc)
    raise<io_failure>();
  turn_header(header, *plan);

  copied_disk<D> disk(device);
  lease page = block::take_pages(shape, size);
  bool all_read = true;
  // Its header last, which is block number array_blocks.
  for (std::uint64_t number = 0; number <= plan->array_blocks; ++number) {
    const bool is_header = number == plan->array_blocks;
    const auto wanted =
        is_header ? header : array.subspan(static_cast<std::size_t>(number * size), size);
    for (int left = 2; left != 0; --left) {
      page.clear();
      auto there = co_await disk.read_blocks(is_header ? plan->header : plan->array + number, 1,
                                             std::move(page));
      page = std::move(there.buffer);
      if (!there.status) {
        if (!disk.failed_at_a_block())
          disk.raise_failure();
        all_read = false;
        continue;
      }
      const auto own = parse_gpt_header(page.bytes(), plan->header, shape.block_count);
      if (is_header && own && own->entries_crc != sound->entries_crc)
        raise<state_conflict>(disk_error::copies_differ);
      if (!may_write_over(page.bytes(), wanted))
        raise<state_conflict>(disk_error::place_in_use);
      break;
    }
  }
  // A disk that reads nothing any more has no bad blocks: it is gone.
  if (!all_read) {
    page.clear();
    co_await block::read(device, sound_at, page.append(size));
  }
  co_await block::write(device, plan->array, array);
  co_await block::flush(device); // the array first
  co_await block::write(device, plan->header, header);
  co_await block::flush(device);
}

} // namespace vtr::partition::detail

namespace vtr::partition {

template <io::block_device D>
task<repaired> repair(D& disk) {
  const table<most_partitions> found = co_await read_table(disk);
  if (found.k != kind::gpt)
    raise<state_conflict>(disk_error::no_table);
  if (found.copies_differ || found.backup == copy_state::foreign)
    raise<state_conflict>(disk_error::copies_differ);
  if (found.primary == copy_state::sound && found.backup == copy_state::sound)
    co_return repaired::nothing;
  const bool is_first = found.primary != copy_state::sound;
  co_await detail::write_other_copy(disk, is_first ? disk.geometry().block_count - 1 : 1);
  co_return is_first ? repaired::first_copy : repaired::second_copy;
}

} // namespace vtr::partition
