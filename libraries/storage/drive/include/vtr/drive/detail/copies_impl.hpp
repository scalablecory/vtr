// What a drive asks of a disk whose first block cannot be read, when only the copy of that block
// names a volume: the copy can be of one that is long gone. The declarations are in `../drive.hpp`,
// which includes this file at its end.
#pragma once

#include <cstdint>
#include <vtr/drive/drive.hpp>
#include <vtr/partition/identify.hpp>

namespace vtr::drive {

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

} // namespace vtr::drive
