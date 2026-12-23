// Compiled only in the freestanding profile: every member of a FAT and an exFAT volume, which
// are templates that no compiled library instantiates, on the preset's pointer width.
#include <vtr/block/legacy.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/fat/fat.hpp>

namespace {
using device = vtr::block::legacy::memory_device<8, 64>;
} // namespace

template class vtr::fat::volume<device, 4>;
template class vtr::exfat::volume<device, 16>;
