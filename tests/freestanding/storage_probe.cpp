// Compiled only in the freestanding profile: every member of a kept value on blocks and in flash,
// templates that no compiled library instantiates, on the preset's pointer width. The volumes and
// drives have files of their own beside this one (fat_probe.cpp, fat_drive_probe.cpp, exFAT's two
// and any_drive_probe.cpp), a compiler each, since a build waits for its longest file.
#include <vtr/block/memory_device.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>

namespace {
using blocks = vtr::kept::detail::block_medium<vtr::block::memory_device<8, 64>>;
using flash = vtr::kept::detail::flash_medium<vtr::flash::memory_device>;
struct settings {
  std::uint32_t number = 0;
};
} // namespace

template class vtr::kept::kept_value<settings, blocks>;
template class vtr::kept::kept_value<settings, flash>;
