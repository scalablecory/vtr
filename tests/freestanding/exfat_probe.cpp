// Compiled only in the freestanding profile: every member of an exFAT volume, of its check and its
// repair, on the preset's pointer width.
#include <vtr/block/legacy.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>

namespace {
using device = vtr::block::legacy::memory_device<8, 64>;
} // namespace

template class vtr::exfat::volume<device, 16>;

template struct vtr::exfat::checker<vtr::exfat::volume<device, 16>, false>;
template struct vtr::exfat::checker<vtr::exfat::volume<device, 16>, true>;
