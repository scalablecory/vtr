// A simulated PC with NVMe drives, for the tests of nvme::drive and a program's own. Not for
// images. It stands where a platform's pci::host does, and is one of exec::run's sources:
//
//   sim::world world;
//   nvme::testing::sim_pc pc(world);
//   pc.add({.blocks = 1'000'000});
//   nvme::drive drive(pc, time);
//   exec::run(time, work(drive, pc.line(0)), world, pc, drive);
//
// The drives are sim_controllers in the slots of pci::testing::sim_slots. An I/O command is
// answered `latency` after it was given, an admin command at once. A drive becomes ready
// `ready_after` its enabling.
//
// An answer whose interrupt arrives wakes the program. One whose interrupt does not (none is
// programmed, the line is broken, or the drive's one MSI message was sent before and its answers
// were not all taken) is there only when the program looks later: as it is on a real PC, where it
// came just after the last look. So a driver that relies on an interrupt that it does not get
// shows the wait.
//
// It does not model what a volatile cache loses with its power, and a command moves its data when
// it is given, not when it is answered.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/testing/host_dma.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/nvme/testing/sim_controller.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/testing/sim_slots.hpp>
#include <vtr/time/time.hpp>

namespace vtr::nvme::testing {

// A drive of the simulated PC: what it is, and the faults that it has.
struct sim_drive_options {
  std::uint64_t blocks = 2048;
  std::uint32_t block_size = 512;
  std::uint16_t metadata_bytes = 0; // beside each block
  bool volatile_cache = true;
  time::duration latency = time::microseconds(100);
  time::duration ready_after{};
  time::duration ready_limit = time::seconds(1); // what it says that it needs (CAP.TO)
  pci::interrupt_kind interrupts = pci::interrupt_kind::msix;
  bool never_ready = false;
  int mute_after = -1; // commands that it answers, six for a start, before it goes mute (-1: all)
};

// What sim_pc has besides its host, which keeps pointers to it.
struct sim_pc_parts {
  pci::testing::sim_slots slots;
  machine::testing::host_dma memory;
};

// The PC (above). `World` is a sim::world. It outlives the PC, and runs none of its events after
// the PC's end.
template <class World>
class sim_pc : private sim_pc_parts,
               public pci::host<pci::testing::sim_slots::config, pci::testing::sim_slots::map,
                                machine::testing::host_dma_ref> {
  using host_type = pci::host<pci::testing::sim_slots::config, pci::testing::sim_slots::map,
                              machine::testing::host_dma_ref>;

public:
  explicit sim_pc(World& world)
      : host_type({&slots}, pci::host_bridge::identity(), {&slots}, {&memory}), world_(&world) {}

  // Puts a drive into the next slot, and gives its number, which counts from 0.
  std::size_t add(const sim_drive_options& chosen = {}) {
    sim_options what;
    what.block_size = chosen.block_size;
    what.blocks = chosen.blocks;
    what.metadata = chosen.metadata_bytes;
    what.vwc = chosen.volatile_cache;
    what.never_ready = chosen.never_ready;
    what.slow_ready = chosen.ready_after > time::duration{};
    what.answers = chosen.mute_after;
    what.window = registers_size;
    what.timeout_500ms = static_cast<std::uint8_t>(chosen.ready_limit.count_ms() / 500);
    const std::size_t n = drives_.size();
    drives_.emplace_back(*this, n, what, chosen);
    slots.add(drives_.back(), {.vendor = 0x1b36,
                               .device = 0x0010,
                               .class_code = 0x010802,
                               .bytes = registers_size,
                               .interrupts = chosen.interrupts,
                               .table_offset = registers_size / 2});
    return n;
  }

  // An interrupt line, for drive_options::interrupt.
  [[nodiscard]] machine::msi_message line(unsigned number) const noexcept {
    return {slots.line_address(number), slots.line_data(number)};
  }
  [[nodiscard]] pci::address place(std::size_t drive) const noexcept { return slots.place(drive); }

  // --- faults ---
  void pull(std::size_t drive) { slots.pull(drive); }
  void plug(std::size_t drive) { slots.plug(drive); }
  // A reset that the driver did not ask for.
  void reset(std::size_t drive) { drives_[drive].chip.reset(); }
  // A line that never fires.
  void break_line(unsigned line, bool broken = true) { slots.break_line(line, broken); }

  // --- what it saw ---
  // The model of a drive, with its options, its store and the rules that the driver broke.
  [[nodiscard]] sim_controller& drive(std::size_t number) { return drives_[number].chip; }
  [[nodiscard]] std::uint64_t interrupts(unsigned line) const { return slots.interrupts(line); }
  [[nodiscard]] machine::testing::host_dma& mappings() noexcept { return memory; }
  [[nodiscard]] pci::testing::sim_slots& cards() noexcept { return slots; }

  // --- an event source ---
  // Posts the answers that came without an interrupt before now.
  bool poll() {
    bool any = false;
    for (card& each : drives_)
      any = each.post_silent(world_->now()) || any;
    return any;
  }
  // Only the drives' interrupts wake the program.
  [[nodiscard]] time::instant next_deadline() const noexcept { return time::instant::max(); }

private:
  static constexpr std::uint32_t registers_size = 0x4000;

  class card final : public pci::testing::sim_card {
  public:
    card(sim_pc& of, std::size_t number, const sim_options& what, const sim_drive_options& chosen)
        : chip(what), pc_(&of), number_(number), chosen_(chosen) {
      chip.hold = true;
    }
    std::uint32_t read32(std::uint32_t offset) override { return chip.read32(offset); }
    void write32(std::uint32_t offset, std::uint32_t value) override {
      const std::size_t before = chip.held();
      const bool waited = chip.getting_ready();
      chip.write32(offset, value);
      if (offset == reg::cc && chip.held() == 0) {
        ++life_; // answers of before are not given any more
        silent_ = 0;
      }
      if (offset == reg::cc && chip.getting_ready() && !waited)
        pc_->world_->after(chosen_.ready_after, [this, life = life_] {
          if (life == life_ && chip.getting_ready())
            chip.become_ready();
        });
      for (std::size_t i = before; i < chip.held(); ++i)
        pc_->world_->after(chosen_.latency, [this, life = life_] {
          if (life == life_)
            answer();
        });
      if (offset == reg::intms)
        masked_ = masked_ || (value & 1) != 0;
      if (offset == reg::intmc && (value & 1) != 0) {
        masked_ = false;
        if (chosen_.interrupts == pci::interrupt_kind::msi &&
            (silent_ != 0 || chip.answer_waits()) && chip.interrupts_wanted() &&
            pc_->slots.interrupt(number_)) {
          post_all();
          pc_->world_->after({}, [] {}); // which wakes the program
        }
      }
    }
    void bus_master(bool on) override { on ? chip.start_dma() : chip.stop_dma(); }
    void pulled() override {
      chip.reset();
      ++life_;
      silent_ = 0;
    }
    bool post_silent(time::instant now) {
      if (silent_ == 0 || now <= silent_since_)
        return false;
      post_all();
      return true;
    }

    sim_controller chip;

  private:
    void post_all() {
      for (; silent_ != 0; --silent_)
        chip.release_one();
    }
    // The oldest answer is due.
    void answer() {
      if (chip.held() == silent_)
        return;
      // MSI: one message when there was no answer to take before (Base 3.1.4).
      const bool sends =
          chip.interrupts_wanted() && silent_ == 0 &&
          (chosen_.interrupts != pci::interrupt_kind::msi || (!masked_ && !chip.answer_waits()));
      if (sends && pc_->slots.interrupt(number_)) {
        chip.release_one();
        return;
      }
      ++silent_;
      silent_since_ = pc_->world_->now();
    }

    sim_pc* pc_;
    std::size_t number_;
    sim_drive_options chosen_;
    std::uint64_t life_ = 0; // counts what makes the drive forget its commands
    std::size_t silent_ = 0; // answers that are given, and that nobody was told of
    time::instant silent_since_{};
    bool masked_ = false; // INTMS
  };

  World* world_;
  std::deque<card> drives_;
};

template <class World>
sim_pc(World&) -> sim_pc<World>;

} // namespace vtr::nvme::testing
