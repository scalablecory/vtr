// The slots of a simulated PC, for the models of PCI cards. Not for images. A component's sim_pc
// puts a pci::host over it, with `space` and `map` below, and its models into the slots.
//
// It models what lies between a driver and a card: the configuration space (sim_config, one
// function to a slot, all on bus 0, addressed as firmware leaves them), the routing of a register
// access by the BARs as they are now and by the memory decoding bit, the bus master bit, and
// message-signalled interrupts: MSI-X with its table in a BAR and its two masks, or MSI with one
// message. A card can be pulled out, and is back with its registers at their reset values.
//
// It does not model bridges, legacy interrupts, 8, 16 or 64 bit register accesses, or time: an
// interrupt arrives at once or, for good, not at all.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>
#include <vtr/core/address.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/pci/host.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/testing/sim_config.hpp>

namespace vtr::pci::testing {

// The model of a card, as its slot sees it. Offsets are into its BAR 0.
class sim_card {
public:
  virtual std::uint32_t read32(std::uint32_t offset) = 0;
  virtual void write32(std::uint32_t offset, std::uint32_t value) = 0;
  // The bus master bit changed: without it the card reads and writes no memory.
  virtual void bus_master(bool on) = 0;
  // It lost its power: everything but what it stores is forgotten.
  virtual void pulled() = 0;

protected:
  ~sim_card() = default;
};

// What a slot says of its card.
struct sim_card_facts {
  std::uint16_t vendor = 0, device = 0;
  std::uint32_t class_code = 0; // class, subclass and interface, a byte each
  std::uint32_t bytes = 0;      // of BAR 0, a power of two
  interrupt_kind interrupts = interrupt_kind::msix;
  std::uint8_t table_bar = 0; // of the MSI-X table: 0, or a BAR of its own
  std::uint32_t table_offset = 0;
};

// The slots (above). It outlives the hosts over it and does not move; the cards outlive it.
class sim_slots {
public:
  static constexpr std::size_t most = 16;
  static constexpr std::uint16_t vectors = 4; // of a card with MSI-X

  sim_slots() = default;
  sim_slots(const sim_slots&) = delete;
  sim_slots& operator=(const sim_slots&) = delete;

  // Puts `card` into the next slot, and gives the slot's number, which counts from 0.
  std::size_t add(sim_card& card, const sim_card_facts& facts) {
    VTR_ASSERT(cards_.size() < most);
    const std::size_t n = cards_.size();
    const auto device = static_cast<std::uint8_t>(n + 1);
    config_.add(sim_config<most>::none, device, 0, facts.vendor, facts.device, facts.class_code);
    config_.bar(n, 0, facts.bytes, bar_kind::mem64);
    slot added{.card = &card, .facts = facts};
    if (facts.interrupts == interrupt_kind::msix) {
      if (facts.table_bar != 0)
        config_.bar(n, facts.table_bar, table_bytes, bar_kind::mem32);
      added.capability = config_.msix(n, vectors, facts.table_bar, facts.table_offset,
                                      facts.table_bar, facts.table_offset + vectors * 16u);
    } else if (facts.interrupts == interrupt_kind::msi) {
      added.capability = config_.msi(n, true, false);
    }
    config_.at(n).reset = config_.at(n).cfg;
    config_.set32(n, reg::bar0, static_cast<std::uint32_t>(home(n)) | 4);
    if (facts.table_bar != 0)
      config_.set32(n, reg::bar0 + 4u * facts.table_bar,
                    static_cast<std::uint32_t>(home(n) + stride / 2));
    cards_.push_back(added);
    return n;
  }
  [[nodiscard]] static address place(std::size_t slot) noexcept {
    return {0, static_cast<std::uint8_t>(slot + 1), 0};
  }

  // Takes the card out: its registers read all ones, writes go nowhere, its DMA is over.
  void pull(std::size_t from) {
    config_.fail(from);
    cards_[from].table = {};
    cards_[from].card->bus_master(false);
    cards_[from].card->pulled();
  }
  // The card is back, or another of its kind. Its BARs read 0, and it decodes nothing.
  void plug(std::size_t into) {
    config_.at(into).cfg = config_.at(into).reset;
    config_.fail(into, false);
  }

  // Interrupt line `line` as a message: what a device writes, and where.
  [[nodiscard]] static dma_addr line_address(unsigned line) noexcept {
    return dma_addr{0xfee0'0000 + std::uint64_t{line} * 0x1000};
  }
  [[nodiscard]] static std::uint32_t line_data(unsigned line) noexcept { return 0x40 + line; }
  // How many interrupts arrived on a line. A broken line loses them.
  [[nodiscard]] std::uint64_t interrupts(unsigned line) const {
    const auto at = arrived_.find(line);
    return at == arrived_.end() ? 0 : at->second;
  }
  void break_line(unsigned line, bool broken = true) { broken_[line] = broken; }

  // The card in slot `from` sends the interrupt of its vector. Whether it arrived: it does if the
  // card may master the bus, the vector is programmed and open, and its message is a line's.
  bool interrupt(std::size_t from, unsigned vector = 0) {
    const unsigned line = line_of(from, vector);
    if (line == lines)
      return false;
    ++arrived_[line];
    return true;
  }
  // Whether that interrupt would arrive.
  [[nodiscard]] bool reaches(std::size_t from, unsigned vector = 0) const {
    return line_of(from, vector) != lines;
  }

  [[nodiscard]] sim_config<most>& configuration() noexcept { return config_; }

  // --- for pci::host, which copies them ---
  // The way to the configuration space.
  struct space {
    sim_slots* to;
    std::uint32_t read32(address at, std::uint16_t offset) const {
      return to->config_.read32(at, offset);
    }
    void write32(address at, std::uint16_t offset, std::uint32_t value) const {
      to->write_config(at, offset, value);
    }
  };
  // Registers at a physical address, whoever has it at each access.
  class window {
  public:
    window() noexcept = default;
    window(sim_slots& of, std::uint64_t at) noexcept : of_(&of), at_(at) {}
    explicit operator bool() const noexcept { return of_ != nullptr; }
    template <class T>
    [[nodiscard]] T read(std::uint64_t offset) const {
      static_assert(sizeof(T) == 4);
      return of_->read(at_ + offset);
    }
    template <class T>
    void write(std::uint64_t offset, T value) const {
      static_assert(sizeof(T) == 4);
      of_->write(at_ + offset, value);
    }

  private:
    sim_slots* of_ = nullptr;
    std::uint64_t at_ = 0;
  };
  // The mapping of registers.
  struct map {
    sim_slots* of;
    window operator()(phys_addr at, std::uint64_t) const noexcept { return {*of, at.value}; }
  };

private:
  static constexpr std::uint64_t base = 0xc000'0000, stride = 0x0100'0000;
  static constexpr std::uint32_t table_bytes = 4096;
  static constexpr unsigned lines = 64;

  // The line that an interrupt of slot `n` arrives on, or `lines`.
  [[nodiscard]] unsigned line_of(std::size_t n, unsigned vector) const {
    const slot& s = cards_[n];
    if (config_.at(n).failed || (command_of(n) & cmd::bus_master) == 0)
      return lines;
    std::uint64_t to = 0;
    std::uint32_t data = 0;
    if (s.facts.interrupts == interrupt_kind::msix) {
      const std::uint32_t control = config_.get32(n, s.capability) >> 16;
      if ((control & 0xc000) != 0x8000 || vector >= vectors || (s.table[vector * 4 + 3] & 1) != 0)
        return lines;
      to = s.table[vector * 4] | std::uint64_t{s.table[vector * 4 + 1]} << 32;
      data = s.table[vector * 4 + 2];
    } else if (s.facts.interrupts == interrupt_kind::msi) {
      if ((config_.get32(n, s.capability) >> 16 & 1) == 0)
        return lines;
      to = config_.get32(n, s.capability + 4u) | std::uint64_t{config_.get32(n, s.capability + 8u)}
                                                     << 32;
      data = config_.get32(n, s.capability + 12u) & 0xffff;
    } else {
      return lines;
    }
    for (unsigned line = 0; line < lines; ++line)
      if (to == line_address(line).value && data == line_data(line)) {
        const auto broken = broken_.find(line);
        return broken != broken_.end() && broken->second ? lines : line;
      }
    return lines;
  }

  struct slot {
    sim_card* card = nullptr;
    sim_card_facts facts{};
    std::uint8_t capability = 0;                    // MSI's or MSI-X's
    std::array<std::uint32_t, vectors * 4> table{}; // of MSI-X
  };
  // Where a register access goes: a slot, or none, and whether to the table.
  struct target {
    std::size_t slot = most;
    std::uint64_t offset = 0;
    bool table = false;
  };

  [[nodiscard]] static std::uint64_t home(std::size_t n) noexcept { return base + n * stride; }
  [[nodiscard]] std::uint32_t command_of(std::size_t n) const {
    return config_.get32(n, reg::command) & 0xffff;
  }

  target find(std::uint64_t at) const {
    for (std::size_t n = 0; n < cards_.size(); ++n) {
      if (config_.at(n).failed || (command_of(n) & cmd::memory) == 0)
        continue;
      const sim_card_facts& facts = cards_[n].facts;
      const bool has_table = facts.interrupts == interrupt_kind::msix;
      const std::uint64_t bar0 = (config_.get32(n, reg::bar0) & ~0xfu) |
                                 std::uint64_t{config_.get32(n, reg::bar0 + 4)} << 32;
      const std::uint64_t table_at =
          facts.table_bar == 0
              ? bar0 + facts.table_offset
              : (config_.get32(n, reg::bar0 + 4u * facts.table_bar) & ~0xfu) + facts.table_offset;
      if (has_table && at >= table_at && at < table_at + vectors * 16u)
        return {n, at - table_at, true};
      if (at >= bar0 && at < bar0 + facts.bytes)
        return {n, at - bar0, false};
    }
    return {};
  }
  std::uint32_t read(std::uint64_t at) {
    const target to = find(at);
    if (to.slot == most)
      return ~0u;
    slot& s = cards_[to.slot];
    return to.table ? s.table[to.offset / 4]
                    : s.card->read32(static_cast<std::uint32_t>(to.offset));
  }
  void write(std::uint64_t at, std::uint32_t value) {
    const target to = find(at);
    if (to.slot == most)
      return;
    slot& s = cards_[to.slot];
    if (to.table)
      s.table[to.offset / 4] = value;
    else
      s.card->write32(static_cast<std::uint32_t>(to.offset), value);
  }
  void write_config(address a, std::uint16_t offset, std::uint32_t value) {
    config_.write32(a, offset, value);
    if (a.bus == 0 && a.device >= 1 && a.device <= cards_.size() && a.function == 0 &&
        (offset & 0xffcu) == reg::command && !config_.at(a.device - 1u).failed)
      cards_[a.device - 1u].card->bus_master((command_of(a.device - 1u) & cmd::bus_master) != 0);
  }

  sim_config<most> config_{};
  std::vector<slot> cards_;
  std::map<unsigned, std::uint64_t> arrived_;
  std::map<unsigned, bool> broken_;
};

} // namespace vtr::pci::testing
