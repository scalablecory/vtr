// Compiled only in the freestanding profile: every member of a drive with an exFAT volume, on the
// preset's pointer width.
#include <vtr/block/memory_device.hpp>
#include <vtr/exfat/drive.hpp>

template class vtr::exfat::drive<vtr::block::memory_device<8, 64>>;
template class vtr::drive::basic_drive<vtr::block::memory_device<8, 64>, vtr::exfat::drive_system>;
