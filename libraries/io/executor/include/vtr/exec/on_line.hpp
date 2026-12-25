// A device together with the interrupt line that it holds until it is served, as every device of
// a Raspberry Pi does (decisions 0237, 0246):
//
//   exec::on_line usb_line(interrupts, 0, usb);
//   exec::run(time, work(usb), idle, interrupts, usb_line); // in the place of `usb`
//
// The machine's handler shuts such a line when it takes the interrupt. This polls the device in
// each round of the loop, and after an interrupt it opens the line again, when the device was
// polled. So nothing is missed: a device that still wants something interrupts again at once.
//
// The line belongs to it: no task waits on it with `interrupts.wait(line)`. Two devices on one
// line are one device to it: give it something that polls both. A device whose message is an edge
// (MSI, MSI-X) needs none of this, nor does one that the program polls.
//
// Under VTR_DEBUG_CHECKS it panics when the line was raised in max_raised_in_a_row rounds one
// after another and the device never had anything to do: somebody else holds the line.
#pragma once

#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>

namespace vtr::exec {

// The device and its line, as one source for the loop (above).
template <interrupt_gate Gate, io::event_source Device>
class on_line {
public:
  static constexpr std::uint32_t max_raised_in_a_row = 100'000;

  // Opens the line. Both outlive it. `interrupts` is the source that the line was bound to, and
  // is in the loop's list too.
  on_line(basic_interrupt_source<Gate>& interrupts, unsigned line, Device& device) noexcept
      : interrupts_(&interrupts), device_(&device), line_(line) {
    Gate::open(line);
  }
  on_line(const on_line&) = delete;
  on_line& operator=(const on_line&) = delete;

  // --- io::event_source ---
  bool poll() noexcept {
    // Asked before the device is, so that an interrupt that comes meanwhile is for the next round.
    const bool raised = interrupts_->wait(line_).await_ready();
    const bool served = device_->poll();
#ifdef VTR_DEBUG_CHECKS
    in_a_row_ = raised && !served ? in_a_row_ + 1 : 0;
    if (in_a_row_ > max_raised_in_a_row)
      panic("exec::on_line: the line is raised again and again, and its device has nothing to do");
#endif
    if (raised)
      Gate::open(line_);
    return raised || served;
  }
  // When the device wants to be polled at the latest, if it says so.
  [[nodiscard]] time::instant next_deadline() noexcept
    requires tells_deadline<Device>
  {
    return device_->next_deadline();
  }

private:
  basic_interrupt_source<Gate>* interrupts_;
  Device* device_;
  unsigned line_;
#ifdef VTR_DEBUG_CHECKS
  std::uint32_t in_a_row_ = 0;
#endif
};

} // namespace vtr::exec
