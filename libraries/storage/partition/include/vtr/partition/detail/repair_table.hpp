// repair() of ../disk.hpp.
//
// **What permits it to write** (decision 0272): block 0 leads to a GPT; read_table() finds one copy
// sound and the other damaged, which is read and does not hold; the damaged one's place, the header
// and its array, lies outside the usable range and is not the sound copy's; and in each block there
// at most `most_strange` bytes are neither blank nor what the copy has there. Who else leaves such
// a disk: a boot loader that lies in the first array, as some boards want at 8 KiB, and a tool that
// was stopped between the two copies. Their blocks have more strange bytes than that, and are
// refused. A program that is shorter than that in each block would be lost.
//
// The array is written and safe before the header, so a cut leaves a damaged copy, or the sound
// one. The other one is only read.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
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
    return out;
  }
  // The second one: its array ends where its header begins, as every tool has it.
  if (out.header <= sound.last_usable || out.header - sound.last_usable - 1 < out.array_blocks)
    return std::nullopt;
  out.array = out.header - out.array_blocks;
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

// Goes through the blocks of the copy, its header last. Without `writes` it reads what is there and
// throws when that is not to be written over, or when the sound copy is another one than before.
template <io::block_device D>
[[gnu::noinline]] task<void> go_through_copy(D& disk, const copy_plan& plan, bool writes) {
  const io::block_geometry shape = disk.geometry();
  lease wanted_pages = block::take_pages(shape, shape.block_size);
  lease there_pages = block::take_pages(shape, shape.block_size);
  const std::span<std::byte> wanted = wanted_pages.append(shape.block_size);
  const std::span<std::byte> there = there_pages.append(shape.block_size);
  std::uint32_t sum = crc32_init;
  std::uint64_t left = plan.sound.entry_bytes();
  for (std::uint64_t number = 0; number <= plan.array_blocks; ++number) {
    const bool is_header = number == plan.array_blocks;
    co_await block::read(disk, is_header ? plan.sound.my_lba : plan.sound.entries_lba + number,
                         wanted);
    if (is_header) {
      const auto again = parse_gpt_header(wanted, plan.sound.my_lba, shape.block_count);
      if (!again || again->entries_crc != plan.sound.entries_crc ||
          crc32_final(sum) != plan.sound.entries_crc)
        raise<io_failure>();
      turn_header(wanted, plan);
    } else {
      const auto bytes = static_cast<std::size_t>(std::min<std::uint64_t>(left, wanted.size()));
      sum = crc32_update(sum, wanted.first(bytes));
      left -= bytes;
    }
    const std::uint64_t at = is_header ? plan.header : plan.array + number;
    if (!writes) {
      co_await block::read(disk, at, there);
      if (!may_write_over(there, wanted))
        raise<state_conflict>(disk_error::place_in_use);
      continue;
    }
    if (is_header)
      co_await block::flush(disk); // the array first
    co_await block::write(disk, at, wanted);
  }
  if (writes)
    co_await block::flush(disk);
}

// Throws unless one copy is sound and the other damaged, or both are sound and the same.
inline void check_copies(const table<1>& found) {
  if (found.k != kind::gpt)
    raise<state_conflict>(disk_error::no_table);
  if (found.copies_differ || found.backup == copy_state::foreign)
    raise<state_conflict>(disk_error::copies_differ);
  if (found.primary == copy_state::unreadable || found.backup == copy_state::unreadable)
    raise<io_failure>(disk_error::copy_unreadable);
}

} // namespace vtr::partition::detail

namespace vtr::partition {

template <io::block_device D>
task<repaired> repair(D& disk) {
  const table<1> found = co_await read_table<1>(disk);
  detail::check_copies(found);
  if (found.primary == copy_state::sound && found.backup == copy_state::sound)
    co_return repaired::nothing;
  const bool is_first = found.primary != copy_state::sound;
  const io::block_geometry shape = disk.geometry();
  lease page = block::take_pages(shape, shape.block_size);
  const std::span<std::byte> block = page.append(shape.block_size);
  const std::uint64_t sound_at = is_first ? shape.block_count - 1 : 1;
  co_await block::read(disk, sound_at, block);
  const auto sound = parse_gpt_header(block, sound_at, shape.block_count);
  if (!sound)
    raise<io_failure>(); // it was sound a moment ago
  const auto plan = detail::place_of_other(*sound, shape);
  if (!plan)
    raise<state_conflict>(disk_error::place_in_use);
  co_await detail::go_through_copy(disk, *plan, false);
  co_await detail::go_through_copy(disk, *plan, true);
  co_return is_first ? repaired::first_copy : repaired::second_copy;
}

} // namespace vtr::partition
