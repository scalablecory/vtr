// The board's side of xhci_ports.hpp: an xHCI controller on PCI Express, on a 64-bit Arm
// machine without an operating system.
#include "xhci_ports.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pci/topology.hpp>

std::optional<vtr::pci::resource> find_usb(vtr::pci::ecam_access config,
                                           const vtr::pci::resources& free);
bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&));

// guide: find
namespace pci = vtr::pci;

// Gives the PCI devices their addresses and turns the USB controller on. Returns where its
// registers are on the bus. `free` is the memory that the board has for devices.
std::optional<pci::resource> find_usb(pci::ecam_access config, const pci::resources& free) {
  static pci::topology<32> found;
  pci::assign(config, free, found);
  for (const pci::node& node : found) {
    if (node.class_code != 0x0c0330 || !node.complete()) // serial bus, USB, xHCI
      continue;
    pci::device(config, node.addr).set_command(pci::cmd::memory | pci::cmd::bus_master);
    return node.bar[0];
  }
  return std::nullopt;
}
// guide: end

// guide: show
struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `registers` is where the image has mapped them, as device memory.
bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&)) {
  using bus = vtr::regs::mmio_bus<>;
  alignas(64) static std::array<std::byte, 4096> memory; // the controller writes here
  static vtr::aarch64::identity_dma dma;                 // it sees memory as the processor does
  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static vtr::xhci::host<bus, vtr::aarch64::identity_dma> controller;

  if (!controller.init(bus(registers), size, dma, vtr::time::clock_ref(clock)))
    return false;
  vtr::lease scratch = vtr::lease::borrow(memory);
  no_sleep idle;
  vtr::exec::run(executor, show_ports(controller, executor, scratch, show), idle, controller);
  return controller.ready();
}
// guide: end
