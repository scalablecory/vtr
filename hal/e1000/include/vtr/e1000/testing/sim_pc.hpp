// A simulated PC with Intel network cards, for the tests of e1000::card and a program's own. Not
// for images. It stands where a platform's pci::host does, and is one of exec::run's sources:
//
//   sim::world world;
//   e1000::testing::sim_pc<e1000::igb_chip, sim::world> pc(world);
//   pc.add();
//   e1000::igb_card card(pc, time, buffers);
//   exec::run(time, work(card, pc.line(0)), world, pc, card);
//
// The cards are sim_nics in the slots of pci::testing::sim_slots, and the program plays the wire
// with wire_frame() and what card(n).sent holds.
//
// A frame whose interrupt arrives wakes the program. One whose interrupt does not (none is
// programmed, the line is broken, or the driver has not opened it again) is there only when the
// program looks later: as it is on a real PC, where it came just after the last look. So a driver
// that relies on an interrupt that it does not get shows the wait.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <utility>
#include <vector>
#include <vtr/e1000/pci.hpp>
#include <vtr/e1000/testing/sim_nic.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/pci/testing/sim_pc.hpp>
#include <vtr/time/time.hpp>

namespace vtr::e1000::testing {

// The PC (above), whose cards all have the chip `Chip`. `World` is a sim::world. It outlives the
// PC, and runs none of its events after the PC's end.
template <class Chip, class World>
class sim_pc : public pci::testing::sim_pc<World, host_dma, machine::testing::host_dma_ref> {
  using base = pci::testing::sim_pc<World, host_dma, machine::testing::host_dma_ref>;

public:
  using chip_model = sim_nic<Chip>;

  using base::base;

  // Puts a card into the next slot, and gives its number, which counts from 0. `interrupts` is
  // what it can send.
  std::size_t add(typename chip_model::options chosen = {},
                  pci::interrupt_kind interrupts = pci::interrupt_kind::msix) {
    chosen.bus_master = false;
    const std::size_t n = seats_.size();
    seats_.emplace_back(*this, n, chosen);
    this->slots.add(seats_.back(), {.vendor = pci_vendor_intel,
                                    .device = Chip::pci_device,
                                    .class_code = 0x020000,
                                    .bytes = register_bytes,
                                    .interrupts = interrupts,
                                    .table_bar = 3});
    return n;
  }
  // An interrupt line, for card_options::interrupt.
  [[nodiscard]] machine::msi_message line(unsigned number) const noexcept {
    return {this->slots.line_address(number), this->slots.line_data(number)};
  }

  // --- the wire ---
  // A frame arrives, or one of `size` bytes for everybody.
  void wire(std::span<const std::byte> frame, std::size_t card = 0) {
    seats_[card].arrives({frame.begin(), frame.end()});
  }
  void wire_frame(std::size_t size, std::size_t card = 0) {
    std::vector<std::byte> frame(size);
    std::fill_n(frame.begin(), std::min<std::size_t>(size, 6), std::byte{0xff});
    seats_[card].arrives(std::move(frame));
  }
  void unplug_cable(std::size_t card = 0) { seats_[card].chip.set_link(false); }
  void plug_cable(std::size_t card = 0) { seats_[card].chip.set_link(true); }

  // The model of a card, with its options, what it sent and the rules that the driver broke.
  [[nodiscard]] chip_model& card(std::size_t number) { return seats_[number].chip; }

  // Puts the frames into memory that came without an interrupt before now.
  bool poll() {
    bool any = false;
    for (seat& each : seats_)
      any = each.arrive_silent() || any;
    return any;
  }

private:
  class seat final : public pci::testing::sim_card {
  public:
    seat(sim_pc& of, std::size_t number, const typename chip_model::options& chosen)
        : chip(of.memory, chosen), pc_(&of), number_(number) {
      chip.interrupt_context = this;
      chip.on_interrupt = [](void* context, unsigned vector) {
        auto& self = *static_cast<seat*>(context);
        self.pc_->wake(self.number_, vector);
      };
    }
    std::uint32_t read32(std::uint32_t offset) override {
      return chip.bus().template read<std::uint32_t>(offset);
    }
    void write32(std::uint32_t offset, std::uint32_t value) override {
      chip.bus().template write<std::uint32_t>(offset, value);
    }
    // Two rules: a card may use the bus only after a reset, since nobody knows what it did before,
    // and one that was not reset meanwhile loses the bus before its memory is given back.
    void bus_master(bool on) override {
      const bool was_reset = chip.resets != resets_;
      if (on && !chip.opts().bus_master && !was_reset)
        chip.violations.push_back("the bus is given to a card that was not reset");
      if (!on && chip.opts().bus_master && !was_reset && pc_->memory.live_static == 0)
        chip.violations.push_back("the memory was given back before the card lost the bus");
      if (on != chip.opts().bus_master)
        resets_ = chip.resets;
      chip.opts().bus_master = on;
    }
    void pulled() override {
      chip.power_on();
      silent_.clear();
    }

    void arrives(std::vector<std::byte> frame) {
      if (silent_.empty() && chip.tells_of_a_frame() && pc_->slots.reaches(number_)) {
        (void)chip.deliver(frame);
        return;
      }
      if (silent_.size() >= chip.free_rx())
        return; // the card has no buffer for it, and drops it
      silent_.push_back(std::move(frame));
      silent_since_ = pc_->world().now();
    }
    bool arrive_silent() {
      if (silent_.empty() || pc_->world().now() <= silent_since_)
        return false;
      for (; !silent_.empty(); silent_.pop_front())
        (void)chip.deliver(silent_.front());
      return true;
    }

    chip_model chip;

  private:
    sim_pc* pc_;
    std::size_t number_;
    decltype(chip_model::resets) resets_ = 0;   // when the card got or lost the bus
    std::deque<std::vector<std::byte>> silent_; // frames that nobody was told of
    time::instant silent_since_{};
  };

  std::deque<seat> seats_;
};

} // namespace vtr::e1000::testing
