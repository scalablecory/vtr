// A USB stick in the old form, for a caller not yet converted to decision 0096 (a FAT or exFAT
// volume on the stick): every failure a code in the completion again (io::legacy_block_device,
// vtr/io/legacy.hpp). Built and started as msc::disk is; converted() gives that disk.
#pragma once

#include <vtr/io/legacy.hpp>
#include <vtr/usb/mass_storage.hpp>

namespace vtr::usb::msc::legacy {

template <host_controller H, io::timer_service T>
using disk = io::legacy_block_device<msc::disk<H, T>>;

} // namespace vtr::usb::msc::legacy
