// What the simulated PCs of the card drivers share (nvme::testing::sim_pc and its like). Not for
// images. It is a pci::host over sim_slots, with the memory that the cards' DMA goes to, the
// faults of a slot, and an event source for exec::run. A driver's sim_pc derives from it, and adds
// the models of its cards.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/testing/sim_slots.hpp>

namespace vtr::pci::testing {

// What a sim_pc has besides its host, which keeps pointers to it.
template <class Memory>
struct sim_pc_parts {
  sim_slots slots;
  Memory memory;
};

// The PC (above). `Dma` is a machine::dma_domain made from a pointer to a `Memory`. `World` is a
// sim::world: it outlives the PC, and runs none of its events after the PC's end.
template <class World, class Memory, class Dma>
class sim_pc : protected sim_pc_parts<Memory>, public host<sim_slots::space, sim_slots::map, Dma> {
  using parts = sim_pc_parts<Memory>;
  using host_type = host<sim_slots::space, sim_slots::map, Dma>;

public:
  // For a sim_pc whose component does not depend on this one, as xhci's.
  using card_type = sim_card;
  using card_facts = sim_card_facts;

  explicit sim_pc(World& world)
      : host_type({&this->slots}, host_bridge::identity(), {&this->slots}, Dma{&this->memory}),
        world_(&world) {}

  [[nodiscard]] static address place(std::size_t card) noexcept { return sim_slots::place(card); }

  // --- faults ---
  void pull(std::size_t card) { this->slots.pull(card); }
  void plug(std::size_t card) { this->slots.plug(card); }
  // A line that never fires.
  void break_line(unsigned line, bool broken = true) { this->slots.break_line(line, broken); }

  // --- what it saw ---
  [[nodiscard]] std::uint64_t interrupts(unsigned line) const {
    return this->slots.interrupts(line);
  }
  [[nodiscard]] Memory& mappings() noexcept { return this->memory; }
  [[nodiscard]] sim_slots& cards() noexcept { return this->slots; }

  // Only an interrupt wakes the program: next to it, a sim_pc is an event source that asks for
  // nothing.
  [[nodiscard]] auto next_deadline() const noexcept { return decltype(world_->now())::max(); }

protected:
  [[nodiscard]] World& world() const noexcept { return *world_; }
  // The card in slot `from` sends its interrupt, which wakes the program if it arrives.
  bool wake(std::size_t from, unsigned vector = 0) {
    const bool arrived = this->slots.interrupt(from, vector);
    if (arrived)
      world_->after({}, [] {});
    return arrived;
  }

private:
  World* world_;
};

} // namespace vtr::pci::testing
