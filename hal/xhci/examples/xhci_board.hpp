// What a program does with the USB controller of its machine, on every machine.
#pragma once

#include "xhci_ports.hpp"

#include <array>
#include <cstddef>
#include <vtr/exec/run.hpp>
#include <vtr/xhci/controller.hpp>

// guide: show
// Starts the first USB controller of `pc`, and tells `show` what is plugged in. `sources` are what
// the loop sleeps in and what wakes it. False: the controller has stopped meanwhile. Throws a
// vtr::failure when there is none, or it does not start.
template <class Pc>
bool show_on(Pc& pc, vtr::exec::executor& time, vtr::xhci::controller_options options,
             void (*show)(const plugged_in&), auto&... sources) {
  alignas(64) static std::array<std::byte, 4096> memory; // what the devices say of themselves
  vtr::xhci::controller usb(pc, time);
  usb.start(pc.first(vtr::xhci::is_controller), options);
  vtr::lease scratch = vtr::lease::borrow(memory);
  vtr::exec::run(time, show_ports(usb, time, scratch, show), sources..., usb);
  return usb.ready();
}
// guide: end
