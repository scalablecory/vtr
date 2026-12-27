// The start counter in a virtual machine without an operating system, on its real disk.
#include "count_on_ours.hpp"
#include "machine.hpp"

#include <vtr/exec/run.hpp>

// guide: disk
// The number of this start, or 0 when no disk of the machine counts them. The processor sleeps
// while a disk works.
unsigned count_start_of(vm_machine& m, vtr::machine::msi_message line,
                        void (*print)(const char*, ...)) {
  virtio::disk disk(m.pc, m.loop);
  return vtr::exec::run(m.loop, count_on_ours(m.pc, disk, line, print), m.idle, m.interrupts, disk);
}
// guide: end
