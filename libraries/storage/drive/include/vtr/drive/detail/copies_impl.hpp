// What a drive asks of a disk whose first block cannot be read, when only the copy of that block
// names a volume: the copy can be of one that is long gone. The declarations are in `../drive.hpp`,
// which includes this file at its end.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/buffer/lease.hpp>
#include <vtr/drive/drive.hpp>
#include <vtr/partition/foreign_marks.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/look.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::drive {

namespace detail {

constexpr bool has_text(std::span<const std::byte> block, std::size_t at,
                        std::string_view text) noexcept {
  return std::ranges::equal(block.subspan(at, text.size()), text, {}, {},
                            [](char c) { return static_cast<std::byte>(c); });
}

// Whether block 1 is a GPT's header, damaged or not.
constexpr bool begins_gpt(std::span<const std::byte> block) noexcept {
  return has_text(block, 0, "EFI PART");
}

// Whether a partition of another system, or any volume, begins with this block. The systems that
// leave their first block alone are partition/foreign_marks.hpp's.
constexpr bool begins_another(std::span<const std::byte> block) noexcept {
  return partition::volume_in(block) || has_text(block, 0, "XFSB") ||       // xfs
         has_text(block, 0, "LUKS\xba\xbe") || has_text(block, 32, "NXSB"); // and Apple's APFS
}

// Where the first partition of a disk begins, in blocks of 512 bytes: on old PCs, on boards whose
// loader lies before it, on all disks since, and on cards from the factory. And the disk itself.
inline constexpr std::uint32_t usual_starts[] = {0, 63, 1056, 2048, 8192, 32768, 65536, 131072};

// Small cards from the factory and old programs have a partition begin at many other places, so
// before these ends (bytes) each block is asked whether a volume begins with it. It begins behind
// what a volume has for itself, where an exFAT volume's copies stay when the card gets FAT.
inline constexpr std::uint32_t asked_from = 24 * 512, asked_to = 16u << 20;
inline constexpr std::size_t asked_at_once = std::size_t{64} << 10;

} // namespace detail

// Whether the copy of a first block that cannot be read says that a volume of `Of`, a `System`,
// begins at `first`. mount() looks at that copy once more, and closer.
template <io::block_device D, class System, class Clock>
template <class Of>
auto basic_drive<D, System, Clock>::copy_says(std::uint64_t first, std::uint64_t count)
    -> task<bool> {
  if (count <= Of::first_block_copy)
    co_return false;
  const cause failed = co_await read_first_block(first + Of::first_block_copy);
  co_return !failed && partition::volume_in(first_block()) == Of::on_disk &&
      Of::begins_volume(first_block(), window_.geometry().block_size, count);
}

// Counts what a copy says for look(), and whether one does. Of two copies the one nearer to the
// beginning is the newer volume's: its first blocks lie over the other's, and end before its copy.
template <io::block_device D, class System, class Clock>
template <class Other>
auto basic_drive<D, System, Clock>::count_copies(volumes_there& out_there, std::uint64_t first,
                                                 std::uint64_t count) -> task<bool> {
  const bool own = co_await copy_says<System>(first, count);
  const bool other = co_await copy_says<Other>(first, count);
  const bool own_is_nearer = System::first_block_copy < Other::first_block_copy;
  out_there.own += own && (own_is_nearer || !other);
  out_there.other += other && (!own_is_nearer || !own);
  co_return own || other;
}

// Whether another volume seems to begin in the first 16 MiB of the disk, or nobody can say: none
// of 64 KiB can be read.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::another_begins(window_type& on) -> task<bool> {
  const std::uint32_t size = on.geometry().block_size;
  const std::uint64_t end =
      std::min<std::uint64_t>(on.geometry().block_count, detail::asked_to / size);
  detail::page_memory large(detail::asked_at_once);
  const std::span<std::byte> memory = large.bytes().empty() ? work() : large.bytes();
  bool found = false;
  for (std::uint64_t at = detail::asked_from / size; at < end && !found;) {
    const auto count =
        static_cast<std::uint32_t>(std::min<std::uint64_t>(memory.size() / size, end - at));
    const auto read_some = [&](std::uint32_t from, std::uint32_t blocks) {
      return on.read_blocks(
          at + from, blocks,
          vtr::lease::borrow(memory.subspan(std::size_t{from} * size, std::size_t{blocks} * size)));
    };
    const auto all = co_await read_some(0, count);
    bool any = all.status.has_value();
    for (std::uint32_t i = 0; i < count; ++i) {
      const std::span<std::byte> block = memory.subspan(std::size_t{i} * size, size);
      if (!all.status) {
        const auto one = co_await read_some(i, 1);
        any = any || one.status;
        if (!one.status)
          continue;
      }
      found = found || detail::begins_another(block);
    }
    found = found || !any;
    at += count;
  }
  if (on.may_hold_memory())
    large.leak();
  co_return found;
}

// Whether the blocks that find_volume() chose show another owner than the volume that was mounted
// by a copy. For a repair that a person asked for: no answer is a proof that there is none. It
// writes nothing, and what fails here is no failure of the volume. It reads some 220 blocks of a
// whole disk and all of its first 16 MiB, and 30 blocks of a partition.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_other_owner() -> task<bool> {
  window_type looking(window_.device());
  looking.take_all();
  const std::uint32_t size = window_.geometry().block_size;
  const std::uint64_t first = window_.first(), count = window_.geometry().block_count;
  const std::span<std::byte> block = work().first(size);
  if (window_.has_all()) {
    const auto got = co_await looking.read_blocks(1, 1, vtr::lease::borrow(block));
    if (got.status && detail::begins_gpt(block))
      co_return true;
    const bool is_there = co_await another_begins(looking);
    if (is_there)
      co_return true;
  }
  for (const std::uint32_t start : detail::usual_starts) {
    const std::uint64_t at = std::uint64_t{start} * 512 / size;
    if (start != 0 && (!window_.has_all() || at >= count))
      break;
    looking.take(first + at, count - at);
    partition::search_for_mark marks(looking.geometry());
    for (auto wanted = marks.next({}); wanted.count != 0; wanted = marks.next(block)) {
      const auto got = co_await looking.read_blocks(wanted.first, 1, vtr::lease::borrow(block));
      if (!got.status)
        std::ranges::fill(block, std::byte{0}); // which is nobody's mark
      else if (wanted.first == 0 && start != 0 && detail::begins_another(block))
        co_return true;
    }
    if (marks.found())
      co_return true;
  }
  co_return false;
}

} // namespace vtr::drive
