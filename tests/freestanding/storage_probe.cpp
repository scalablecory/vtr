// Compiled only in the freestanding profile: block's and partition's calls in one line, and every
// member of a kept value on blocks and in flash, templates that no compiled library instantiates,
// on the preset's pointer width. The volumes and drives have files of their own beside this one
// (fat_probe.cpp, fat_drive_probe.cpp, exFAT's two and any_drive_probe.cpp), a compiler each, since
// a build waits for its longest file.
#include <vtr/block/memory_device.hpp>
#include <vtr/block/read_write.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/partition/disk.hpp>

namespace {
using disk = vtr::block::memory_device<8, 64>;
using blocks = vtr::kept::detail::block_medium<disk>;
using flash = vtr::kept::detail::flash_medium<vtr::flash::memory_device>;
struct settings {
  std::uint32_t number = 0;
};
} // namespace

template vtr::task<void> vtr::block::write(disk&, std::uint64_t, std::span<const std::byte>);
template vtr::task<void> vtr::block::read(disk&, std::uint64_t, std::span<std::byte>);
template vtr::task<void> vtr::block::flush(disk&);
template vtr::block::slice<disk> vtr::block::slice_of(disk&, std::uint64_t, std::uint64_t);

namespace vtr::partition {
using preparer = task<void> (*)(block::slice<disk>&, std::string_view);
template task<void> make_table(disk&, std::span<const new_partition>, random::seeded_source&,
                               leave_empty);
template task<void> make_table(disk&, std::span<const new_partition>, random::seeded_source&,
                               preparer);
template task<void> erase_whole_disk(disk&, std::span<const new_partition>, random::seeded_source&,
                                     leave_empty);
template task<block::slice<disk>> open(disk&, std::string_view);
template task<repaired> repair(disk&);
} // namespace vtr::partition

template class vtr::kept::kept_value<settings, blocks>;
template class vtr::kept::kept_value<settings, flash>;
