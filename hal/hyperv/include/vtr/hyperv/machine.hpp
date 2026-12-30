// The virtual machine that an image runs in, as one object (decision 0265):
//
//   hv::machine vm;                 // throws on another hypervisor, and says what is missing
//   hv::disk_controller controller(vm);
//   vm.run(keep_diary(vm, controller));
//
// It makes what a program on Hyper-V needs, from the bottom up: hypercalls, the partition's clock,
// this core's interrupt controller and timer, the loop on them, and the bus. A program that wants
// some of these alone, or several cores, makes them itself, as this class does.
//
// For an image only, on x86-64. An image that has a `machine` also starts on a virtual processor
// without the x2APIC or the TSC-deadline timer (timer.hpp).
#pragma once

#include <cstddef>
#include <optional>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/hypercall.hpp>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

namespace detail {
// Pages for the hypervisor to write, from the page heap: a page is aligned to 4 KiB, which an
// object on a stack or in a coroutine's frame cannot be.
class system_pages {
public:
  static constexpr std::size_t count = 4;
  // Throws: `out_of_space` (`guest_error::no_memory`).
  system_pages();
  ~system_pages();
  system_pages(const system_pages&) = delete;
  system_pages& operator=(const system_pages&) = delete;
  page& operator[](std::size_t at) const noexcept { return first_[at]; }

private:
  page* first_;
};
} // namespace detail

// One at a time, on the core that made it. Another may follow it. While it lives it is the core's
// interrupt sink (x86_64::set_interrupt_sink), and its loop goes round for the other lines too;
// then the core has the sink back that it had, which has to be alive.
// It takes four pages from the page heap, and one more at a time for the host's offers.
class machine final : public guest {
public:
  // The bus interrupts on `line`, one of the 64 that hal/x86_64 has for devices.
  // Throws: `invalid_argument` with what the hypervisor lacks (`error::not_hyperv` on another);
  // `io_failure` (`hypercall_page_refused`); `out_of_space` without memory.
  explicit machine(unsigned line = 0);
  ~machine();

  // What the hypervisor offers.
  [[nodiscard]] const features& offers() const noexcept { return offered_; }
  // The core's interrupt lines, for a device of the program's own.
  [[nodiscard]] exec::interrupt_source& lines() noexcept { return arrivals_; }
  // The partition's clock, which has one place for all processors: for the loops of the others.
  [[nodiscard]] const reference_clock& clock() const noexcept { return clock_; }

private:
  bool poll_events() noexcept override { return arrivals_.poll(); }
  void wait_events(time::instant deadline) noexcept override { idle_.wait(deadline); }
  lease take_pages(std::size_t count) noexcept override;

  features offered_ = require_hyperv();
  detail::system_pages pages_;
  hypercall_page calls_{offered_, pages_[0]};
  reference_clock clock_{offered_, pages_[1]};
  synic interrupts_{offered_, pages_[2], pages_[3]};
  idle_source idle_{offered_, clock_, interrupts_};
  exec::executor loop_{time::clock_ref(clock_)};
  vmbus_interrupts channels_{interrupts_};
  vmbus bus_;
  exec::interrupt_source arrivals_{loop_}; // knows of an interrupt that came before the sleep
  exec::interrupt_source* found_;          // the core's sink before this one
};

} // namespace vtr::hyperv
