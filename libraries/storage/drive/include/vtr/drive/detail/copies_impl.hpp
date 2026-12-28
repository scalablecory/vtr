// What a drive believes of a volume whose first block cannot be read, and which only the copy of
// that block names: the copy can be of a volume that is long gone. The declarations are in
// `../drive.hpp`, which includes this file at its end.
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
inline constexpr std::uint32_t usual_starts[] = {0, 63, 1056, 2048, 8192, 32768};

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

// Whose the blocks may be that find_volume() chose, beside the volume that was mounted by a copy.
// It writes nothing, and what fails here is no failure of the volume. It reads some 170 blocks of
// a whole disk, and 30 of a partition.
template <io::block_device D, class System, class Clock>
auto basic_drive<D, System, Clock>::find_other_owner() -> task<other_owner> {
  window_type looking(window_.device());
  looking.take_all();
  const std::uint32_t size = window_.geometry().block_size;
  const std::uint64_t first = window_.first(), count = window_.geometry().block_count;
  const std::span<std::byte> block = work().first(size);
  other_owner answer = other_owner::none;
  if (window_.has_all())
    for (const std::uint64_t header : {std::uint64_t{1}, count - 1}) {
      const auto got = co_await looking.read_blocks(header, 1, vtr::lease::borrow(block));
      if (!got.status)
        answer = other_owner::unsure;
      else if (!detail::begins_gpt(block))
        continue;
      else if (header == 1)
        co_return other_owner::found;
      else // a format of the whole disk since can have left it
        answer = other_owner::unsure;
    }
  for (const std::uint32_t start : detail::usual_starts) {
    const std::uint64_t at = std::uint64_t{start} * 512 / size;
    if (start != 0 && (!window_.has_all() || at >= count))
      break;
    looking.take(first + at, count - at);
    // Whether the volume's first block can be read and has its name, but the volume is damaged
    // behind it. Then a block that is lost there is the volume's.
    bool is_named = false;
    partition::search_for_mark marks(looking.geometry());
    for (auto wanted = marks.next({}); wanted.count != 0; wanted = marks.next(block)) {
      const auto got = co_await looking.read_blocks(wanted.first, 1, vtr::lease::borrow(block));
      const bool is_read = got.status.has_value();
      const bool is_first = wanted.first == 0;
      if (is_first && start == 0)
        is_named = is_read && partition::volume_in(block) == System::on_disk;
      else if (!is_read && !is_named)
        answer = other_owner::unsure;
      if (is_first && start != 0 && is_read && detail::begins_another(block))
        co_return other_owner::found;
      if (!is_read)
        std::ranges::fill(block, std::byte{0}); // which is nobody's mark
    }
    if (marks.found())
      co_return other_owner::found;
  }
  co_return answer;
}

} // namespace vtr::drive
