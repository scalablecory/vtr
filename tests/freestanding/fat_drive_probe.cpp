// Compiled only in the freestanding profile: every member of a drive with a FAT volume, on the
// preset's pointer width.
#include <vtr/block/memory_device.hpp>
#include <vtr/fat/drive.hpp>

template class vtr::fat::drive<vtr::block::memory_device<8, 64>>;
template class vtr::drive::basic_drive<vtr::block::memory_device<8, 64>, vtr::fat::drive_system>;
