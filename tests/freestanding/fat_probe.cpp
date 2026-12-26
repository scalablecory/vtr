// Compiled only in the freestanding profile: every member of a FAT volume, of its check and its
// repair, on the preset's pointer width.
#include <vtr/block/legacy.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>

namespace {
using device = vtr::block::legacy::memory_device<8, 64>;
} // namespace

template class vtr::fat::volume<device, 4>;

template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::check>;
template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::repair>;
template struct vtr::fat::checker<vtr::fat::volume<device, 4>, vtr::fat::check_job::settle>;
