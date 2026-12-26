// Compiled only in the freestanding profile: every member of a FAT and an exFAT volume, of their
// check and repair, of a drive with either, and of a kept value on blocks and in flash, which are
// templates that no compiled library instantiates, on the preset's pointer width.
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/legacy.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>

namespace {
using device = vtr::block::legacy::memory_device<8, 64>;
using blocks = vtr::kept::detail::block_medium<vtr::block::memory_device<8, 64>>;
using flash = vtr::kept::detail::flash_medium<vtr::flash::memory_device>;
struct settings {
  std::uint32_t number = 0;
};
} // namespace

template class vtr::kept::kept_value<settings, blocks>;
template class vtr::kept::kept_value<settings, flash>;

template class vtr::fat::drive<vtr::block::memory_device<8, 64>>;
template class vtr::drive::basic_drive<vtr::block::memory_device<8, 64>, vtr::fat::drive_system<>>;
template class vtr::exfat::drive<vtr::block::memory_device<8, 64>>;
template class vtr::drive::basic_drive<vtr::block::memory_device<8, 64>, vtr::exfat::drive_system>;

template class vtr::any_drive<vtr::block::memory_device<8, 64>>;

template class vtr::fat::volume<device, 4>;
template class vtr::exfat::volume<device, 16>;

template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::check>;
template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::repair>;
template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::settle>;
template struct vtr::exfat::checker<vtr::exfat::volume<device, 16>, false>;
template struct vtr::exfat::checker<vtr::exfat::volume<device, 16>, true>;
