// A simulated PC with one USB controller, for the tests of xhci::controller and a program's own.
// Not for images. It stands where a platform's pci::host does, and is one of exec::run's sources:
//
//   sim::world world;
//   xhci::testing::sim_pc<pci::testing::sim_pc<sim::world, xhci::testing::host_dma,
//                                              xhci::testing::host_dma_ref>> pc(world);
//   pc.chip.attach(5, &keyboard);                // a usb::testing function, port 5 is of USB 2
//   xhci::controller usb(pc, time);
//   exec::run(time, work(usb, pc.line(0)), world, pc, usb);
//
// `Slots` is that pci::testing::sim_pc. It is an argument because xhci does not depend on pci.
//
// What the controller does and whose interrupt arrives wakes the program. What it does without one
// (none is programmed, or the line is broken) is seen only when the program looks later, a packet
// of each endpoint at a time: so a driver that relies on an interrupt that it does not get shows
// the wait. The answers to commands are there at once either way.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/address.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/time/time.hpp>
#include <vtr/xhci/testing/host_dma.hpp>
#include <vtr/xhci/testing/sim_xhci.hpp>

namespace vtr::xhci::testing {

// The PC's memory as its host hands it to drivers: a host_dma by pointer.
struct host_dma_ref {
  static constexpr bool coherent = true;
  host_dma* to;

  std::expected<dma_addr, machine::dma_error> map(const lease& buffer,
                                                  machine::dma_direction dir) const {
    return to->map(buffer, dir);
  }
  void unmap(const lease& buffer, machine::dma_direction dir) const { to->unmap(buffer, dir); }
  std::expected<dma_addr, machine::dma_error> map_static(std::span<const std::byte> memory) const {
    return to->map_static(memory);
  }
  void unmap_static(std::span<const std::byte> memory) const { to->unmap_static(memory); }
};

// The PC (above).
template <class Slots>
class sim_pc : public Slots {
  // The controller in its slot.
  class seat final : public Slots::card_type {
  public:
    explicit seat(sim_pc& of) noexcept : pc_(&of) {}
    std::uint32_t read32(std::uint32_t offset) override {
      return pc_->chip.bus().template read<std::uint32_t>(offset);
    }
    void write32(std::uint32_t offset, std::uint32_t value) override {
      pc_->chip.bus().template write<std::uint32_t>(offset, value);
    }
    void bus_master(bool on) override { pc_->chip.bus_master = on; }
    void pulled() override { pc_->chip.power_on(); }

  private:
    sim_pc* pc_;
  };

public:
  // `World` is a sim::world. `msix`: it interrupts by MSI-X; else by MSI, or not at all with
  // `silent`.
  template <class World>
  explicit sim_pc(World& world, const sim_options& what = {}, bool msix = true, bool silent = false)
      : Slots(world), chip(this->memory, what), seat_(*this) {
    chip.bus_master = false;
    using kind = decltype(typename Slots::card_facts{}.interrupts);
    this->slots.add(seat_, {.vendor = 0x1b36,
                            .device = 0x000d,
                            .class_code = 0x0c0330,
                            .bytes = sim_xhci::window,
                            .interrupts = silent ? kind::none
                                          : msix ? kind::msix
                                                 : kind::msi,
                            .table_bar = 3});
  }

  // An interrupt line, for controller_options::interrupt.
  [[nodiscard]] machine::msi_message line(unsigned number) const noexcept {
    return {this->slots.line_address(number), this->slots.line_data(number)};
  }

  // The model of the controller: its sockets, its faults and the rules that the driver broke.
  sim_xhci chip;

  // The controller works.
  bool poll() {
    const time::instant now = this->world().now();
    const bool tells = chip.interrupts_on() && this->slots.reaches(0);
    if (!tells && now <= worked_at_)
      return false;
    worked_at_ = now;
    const unsigned before = chip.events_posted;
    const bool any = chip.step();
    if (chip.events_posted != before)
      this->wake(0);
    return any;
  }

private:
  seat seat_;
  time::instant worked_at_{};
};

} // namespace vtr::xhci::testing
