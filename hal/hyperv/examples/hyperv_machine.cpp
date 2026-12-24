// The start-up code's part: what the diary of boot_diary.hpp works with, on the real hypervisor.
#include "boot_diary.hpp"

#include <array>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/x86_64/x86_64.hpp>

// guide: machine
// Pages that the hypervisor reads and writes for as long as the machine runs.
hv::page call_page, clock_page, message_page, event_page;
// What the host told of the time. Its clock runs on from one hyperv_machine to the next.
std::optional<hv::host_time> told;

// One processor's side of Hyper-V, from the bottom up. Throws a vtr::failure that names what is
// missing, on another hypervisor for example.
struct hyperv_machine {
  hv::features offered = hv::require_hyperv();
  hv::hypercall_page calls{offered, call_page};
  hv::reference_clock clock{offered, clock_page};
  std::uint32_t vp = hv::vp_index(offered);
  hv::synic interrupts{offered, message_page, event_page};
  hv::idle_source idle{offered, clock, interrupts}; // sleeps until an interrupt or a deadline
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  hv::vmbus_interrupts channels{interrupts};
  std::array<hv::offer_slot, 32> offers; // room for what the host offers,
  std::array<hv::gpadl_slot, 8> shares;  // and for the pieces of memory that we lend it
  hv::vmbus bus{loop, calls, interrupts, offers, shares};
  hv::storvsc controller{loop, bus, channels};
  vtr::exec::interrupt_source arrivals{loop}; // knows of an interrupt that came before the sleep

  // The bus interrupts on `line`, one of the 64 that hal/x86_64 has for devices.
  explicit hyperv_machine(unsigned line) {
    vtr::x86_64::set_interrupt_sink(&arrivals);
    interrupts.enable_source(hv::vmbus_source,
                             static_cast<std::uint8_t>(vtr::x86_64::msi_vector_base + line));
  }
  ~hyperv_machine() { vtr::x86_64::set_interrupt_sink(nullptr); }

  // All that the loop asks for news: the bus, then the channels, then each driver.
  void run(vtr::task<void> program) {
    vtr::exec::run(loop, std::move(program), idle, arrivals, bus, channels, controller);
  }
};

vtr::task<void> diary_program(vm_devices& vm, hv::scsi_address where, say_times say,
                              const char*& problem) {
  problem = co_await write_diary(vm, where, say);
}

// Keeps the diary on the disk at `where`. Returns what went wrong, or a null pointer.
const char* keep_diary(hv::scsi_address where, say_times say) {
  try {
    hyperv_machine m(0);
    vm_devices vm{m.loop, m.bus, m.channels, m.controller, m.vp, told};
    const char* problem = nullptr;
    m.run(diary_program(vm, where, say, problem));
    return problem;
  } catch (const vtr::failure& failed) {
    return failed.what();
  }
}
// guide: end
