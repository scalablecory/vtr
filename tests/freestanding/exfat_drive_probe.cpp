// Compiled only in the freestanding profile: every member of a drive with an exFAT volume, on the
// preset's pointer width.
#include "storage_slot.hpp"
#include <vtr/exfat/drive.hpp>

template class vtr::exfat::drive<storage_probe::slot>;
template class vtr::drive::basic_drive<storage_probe::slot, vtr::exfat::drive_system>;
