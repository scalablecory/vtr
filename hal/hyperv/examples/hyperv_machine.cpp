// The diary of boot_diary.hpp in an image, on the real hypervisor.
#include "boot_diary.hpp"

#include <vtr/hyperv/machine.hpp>

// guide: machine
// Keeps the diary on the disk at `where`. Returns what went wrong, or a null pointer.
const char* keep_diary(hv::scsi_address where, say_times say) {
  try {
    hv::machine vm; // throws on another hypervisor, and says what is missing
    hv::storvsc controller(vm);
    if (vm.run(write_diary(vm, controller, where, say), controller))
      return nullptr;
    return "the disk is somebody else's, left alone";
  } catch (const vtr::failure& failed) {
    return failed.what(); // "the disk controller did not answer in time"
  }
}
// guide: end
