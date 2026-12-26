// Compiled only in the freestanding profile: every member of a drive with a FAT volume, on the
// preset's pointer width.
#include "storage_slot.hpp"
#include <vtr/fat/drive.hpp>

template class vtr::fat::drive<storage_probe::slot>;
template class vtr::drive::basic_drive<storage_probe::slot, vtr::fat::drive_system<>>;
