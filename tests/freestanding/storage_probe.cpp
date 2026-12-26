// Compiled only in the freestanding profile: every member of a FAT and an exFAT volume, of their
// check and repair, of a drive with either, and of a kept value on blocks and in flash, which are
// templates that no compiled library instantiates, on the preset's pointer width.
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/legacy.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/executor.hpp>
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

namespace storage_probe {
// A slot that tells of its cards: changed() compiles over no other. It has a name outside this
// file, or GCC calls each member of a drive over it unused.
struct slot : vtr::block::memory_device<8, 64> {
  using memory_device::memory_device;
  std::optional<std::uint32_t> medium_sign() const noexcept { return sign; }
  vtr::exec::executor& timers() const noexcept { return *loop; }
  vtr::exec::executor* loop = nullptr;
  std::uint32_t sign = 0;
};
} // namespace storage_probe
using storage_probe::slot;

template class vtr::kept::kept_value<settings, blocks>;
template class vtr::kept::kept_value<settings, flash>;

template class vtr::fat::drive<slot>;
template class vtr::drive::basic_drive<slot, vtr::fat::drive_system<>>;
template class vtr::exfat::drive<slot>;
template class vtr::drive::basic_drive<slot, vtr::exfat::drive_system>;
template class vtr::any_drive<slot>;

template class vtr::fat::volume<device, 4>;
template class vtr::exfat::volume<device, 16>;

template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::check>;
template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::repair>;
template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::settle>;
template struct vtr::exfat::checker<vtr::exfat::volume<device, 16>, false>;
template struct vtr::exfat::checker<vtr::exfat::volume<device, 16>, true>;
