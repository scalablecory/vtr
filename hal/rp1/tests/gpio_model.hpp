// A register model of RP1's GPIO bank 0 for rp1_model (vtr/rp1/testing/rp1_model.hpp):
// IO_BANK0, SYS_RIO0 and PADS_BANK0 as three block_devices sharing the 28 pins' state, and
// the bank's interrupt as the endpoint's source 0. 2.4's aliases are the dispatcher's.
//
// From the datasheet (RP1 Peripherals 3.1, Tables 6 to 21): CTRL's fields (FUNCSEL, F_M
// stored, OUTOVER, OEOVER, INOVER, the eight IRQMASK bits, self-clearing IRQRESET clearing
// both edge latches, IRQOVER) and its reset value; STATUS (OUTFROMPERI, OUTTOPAD,
// OEFROMPERI, OETOPAD, INFROMPAD, INTOPERI, the edges latched until IRQRESET, the levels
// unlatched, IRQCOMBINED, IRQTOPROC); INTR, PCIE_INTE, PCIE_INTF and PCIE_INTS; the pads'
// OD, IE, DRIVE, PUE, PDE (both: bus keeper), SCHMITT, SLEWFAST with Table 21's reset, and
// VOLTAGE_SELECT. A pin drives its line when its output enable (after OEOVER) is on and OD
// is off; its input is the line while IE is on, else 0 (Figure 4). Interrupts follow the
// pad's input before INOVER.
//
// From Linux's pinctrl-rp1 behaviour, not the datasheet: SYS_RIO0's OUT at 0x00, OE at
// 0x04, the input at 0x08 (and 0x0c, read the same), and FUNCSEL a5 giving OUT and OE to
// the pin. Which pins reset with a pull-up ("varies", Table 21) is the `pull_up_at_reset`
// option (none by default: a pull-down).
//
// Not modelled: the filtered and debounced events (F_M counts IO_BANK0 ticks, 3.8; their
// STATUS bits read 0), PROC0 and PROC1's interrupt registers (stored, without effect), any
// function other than SYS_RIO driving a pin (a peripheral's output enable is 0), and the
// supply itself (`supply_1v8` says what it is; VOLTAGE_SELECT at 1.8 V on 3.3 V counts
// `overvolted`).
//
// The test's side: drive(), release(), the wire level and its changes, `stick` faults through
// drive(), the counters below, `on_ints_read`, `on_status_read` and `on_irqreset`, called
// after each PCIE_INTS read, STATUS read and IRQRESET (to move a line while the driver
// handles an edge), and `on_pin`, called when a line changes.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/testing/block_models.hpp>

namespace rp1_tests {

template <class Rp1>
class gpio_model {
  using block_device = vtr::rp1::testing::block_device;

public:
  static constexpr std::uint32_t pins = vtr::rp1::gpio_regs::pin_count;
  struct options {
    std::uint32_t pull_up_at_reset = 0; // pins whose pad resets with PUE, not PDE
    bool supply_1v8 = false;
  };

  struct pin_state {
    std::uint32_t ctrl = vtr::rp1::gpio_regs::ctrl_reset;
    std::uint32_t pad = 0;
    bool edge_low = false, edge_high = false; // STATUS's latches
    bool driven = false, external = false;    // the test drives the line from outside
    bool wire = false;                        // the line's level now
    bool drives = false;                      // the pin drives its line (OE to the pad, not OD)
    bool in = false;                          // the pad's input (IE gated) now
    unsigned wire_changes = 0;
    unsigned contention = 0; // the pin drove while the test drove the other level
  };

  explicit gpio_model(Rp1& rp1, const options& o = {}) : rp1_(&rp1), opts_(o) {
    for (std::uint32_t n = 0; n < pins; ++n) {
      using namespace vtr::rp1::gpio_regs;
      p_[n].pad = pad_od | 1u << pad_drive_shift | pad_schmitt |
                  (((o.pull_up_at_reset >> n) & 1u) != 0 ? pad_pue : pad_pde);
      p_[n].wire = ((o.pull_up_at_reset >> n) & 1u) != 0;
    }
    rp1.attach(vtr::rp1::block_id::io_bank0, io_);
    rp1.attach(vtr::rp1::block_id::sys_rio0, rio_);
    rp1.attach(vtr::rp1::block_id::pads_bank0, pads_);
  }
  gpio_model(const gpio_model&) = delete;
  gpio_model& operator=(const gpio_model&) = delete;

  // --- the test's side --------------------------------------------------------------------
  void drive(std::uint32_t n, bool level) {
    p_[n].driven = true;
    p_[n].external = level;
    update(n);
  }
  void release(std::uint32_t n) {
    p_[n].driven = false;
    update(n);
  }
  [[nodiscard]] bool wire(std::uint32_t n) const { return p_[n].wire; }
  [[nodiscard]] const pin_state& state(std::uint32_t n) const { return p_[n]; }
  [[nodiscard]] std::uint32_t pcie_ints() const { return (intr() & pcie_inte_) | pcie_intf_; }
  [[nodiscard]] std::uint32_t rio_out() const { return rio_out_; }
  [[nodiscard]] std::uint32_t rio_oe() const { return rio_oe_; }
  [[nodiscard]] std::uint32_t pcie_inte() const { return pcie_inte_; }
  [[nodiscard]] std::uint32_t voltage_select() const { return voltage_; }
  void set_pcie_intf(std::uint32_t v) {
    pcie_intf_ = v & 0x0fff'ffffu;
    signal();
  }

  void (*on_ints_read)(void* ctx) = nullptr;
  void (*on_status_read)(void* ctx, std::uint32_t n) = nullptr;
  void (*on_irqreset)(void* ctx, std::uint32_t n) = nullptr;
  // Called after pin `n`'s wire level or whether it drives the wire changed (a bus model
  // follows the line through it).
  void (*on_pin)(void* ctx, std::uint32_t n) = nullptr;
  void* hook_ctx = nullptr;

  unsigned unknown = 0;          // an access to an offset the model has no register at
  unsigned read_only_writes = 0; // STATUS, INTR, PCIE_INTS, RIO's inputs
  unsigned ctrl_writes = 0, pad_writes = 0, status_reads = 0;
  unsigned reserved_selects = 0; // FUNCSEL written with a value Table 4 leaves empty
  unsigned overvolted = 0;       // 1.8 V thresholds selected on a 3.3 V supply

private:
  // --- the pin logic ----------------------------------------------------------------------
  static bool over(unsigned mode, bool v) { return mode == 0 ? v : mode == 1 ? !v : mode == 3; }
  [[nodiscard]] bool rio_owns(std::uint32_t n) const {
    return (p_[n].ctrl & vtr::rp1::gpio_regs::ctrl_funcsel_mask) ==
           static_cast<std::uint32_t>(vtr::rp1::gpio_function::sys_rio);
  }
  [[nodiscard]] bool peri_out(std::uint32_t n) const {
    return rio_owns(n) && ((rio_out_ >> n) & 1u) != 0;
  }
  [[nodiscard]] bool peri_oe(std::uint32_t n) const {
    return rio_owns(n) && ((rio_oe_ >> n) & 1u) != 0;
  }
  [[nodiscard]] bool out_to_pad(std::uint32_t n) const {
    return over((p_[n].ctrl >> 12) & 3u, peri_out(n));
  }
  [[nodiscard]] bool oe_to_pad(std::uint32_t n) const {
    return over((p_[n].ctrl >> 14) & 3u, peri_oe(n));
  }
  [[nodiscard]] std::uint32_t status(std::uint32_t n) const {
    using namespace vtr::rp1::gpio_regs;
    const pin_state& s = p_[n];
    std::uint32_t v = (peri_out(n) ? st_outfromperi : 0u) | (out_to_pad(n) ? st_outtopad : 0u) |
                      (peri_oe(n) ? st_oefromperi : 0u) | (oe_to_pad(n) ? st_oetopad : 0u) |
                      (s.in ? st_infrompad : 0u) |
                      (over((s.ctrl >> 16) & 3u, s.in) ? 1u << 19 : 0u) |
                      (s.edge_low ? st_edge_low : 0u) | (s.edge_high ? st_edge_high : 0u) |
                      (s.in ? st_level_high : st_level_low);
    const bool combined = (v & s.ctrl & 0x0ff0'0000u) != 0;
    v |= combined ? st_irqcombined : 0u;
    v |= over(s.ctrl >> 30, combined) ? st_irqtoproc : 0u;
    return v;
  }
  [[nodiscard]] std::uint32_t intr() const {
    std::uint32_t v = 0;
    for (std::uint32_t n = 0; n < pins; ++n)
      v |= (status(n) & vtr::rp1::gpio_regs::st_irqtoproc) != 0 ? 1u << n : 0u;
    return v;
  }
  void signal() { rp1_->set_source(0, pcie_ints() != 0); }

  void update(std::uint32_t n) {
    using namespace vtr::rp1::gpio_regs;
    pin_state& s = p_[n];
    const bool drives = oe_to_pad(n) && (s.pad & pad_od) == 0;
    bool level = s.wire;
    if (drives)
      level = out_to_pad(n);
    else if (s.driven)
      level = s.external;
    else if ((s.pad & (pad_pue | pad_pde)) == pad_pue)
      level = true;
    else if ((s.pad & (pad_pue | pad_pde)) == pad_pde)
      level = false;
    if (drives && s.driven && s.external != level)
      ++s.contention;
    const bool changed = level != s.wire;
    if (changed) {
      s.wire = level;
      ++s.wire_changes;
    }
    const bool in = (s.pad & pad_ie) != 0 && s.wire;
    if (in != s.in) {
      (in ? s.edge_high : s.edge_low) = true;
      s.in = in;
    }
    const bool drive_changed = drives != s.drives;
    s.drives = drives;
    signal();
    if ((changed || drive_changed) && on_pin != nullptr)
      on_pin(hook_ctx, n);
  }
  void update_all() {
    for (std::uint32_t n = 0; n < pins; ++n)
      update(n);
  }

  // --- the three blocks -------------------------------------------------------------------
  class io_block final : public block_device {
  public:
    explicit io_block(gpio_model* m) : m_(m) {}
    std::uint32_t read(std::uint32_t off) noexcept override {
      const std::uint32_t v = peek(off);
      if (off == vtr::rp1::gpio_regs::pcie_ints && m_->on_ints_read != nullptr)
        m_->on_ints_read(m_->hook_ctx);
      if (off < 8 * pins && off % 8 == 0) {
        ++m_->status_reads;
        if (m_->on_status_read != nullptr)
          m_->on_status_read(m_->hook_ctx, off / 8);
      }
      return v;
    }
    std::uint32_t peek(std::uint32_t off) noexcept override {
      using namespace vtr::rp1::gpio_regs;
      if (off < 8 * pins)
        return off % 8 == 0 ? m_->status(off / 8) : m_->p_[off / 8].ctrl;
      namespace r = vtr::rp1::gpio_regs; // the model's members share their names
      switch (off) {
      case r::intr:
        return m_->intr();
      case r::pcie_inte:
        return m_->pcie_inte_;
      case r::pcie_intf:
        return m_->pcie_intf_;
      case r::pcie_ints:
        return m_->pcie_ints();
      default:
        if (off >= 0x104 && off < 0x11c)
          return m_->proc_[(off - 0x104) / 4];
        ++m_->unknown;
        return 0;
      }
    }
    void write(std::uint32_t off, std::uint32_t value) noexcept override {
      using namespace vtr::rp1::gpio_regs;
      if (off < 8 * pins) {
        if (off % 8 == 0) {
          ++m_->read_only_writes;
          return;
        }
        m_->write_ctrl(off / 8, value);
        return;
      }
      namespace r = vtr::rp1::gpio_regs;
      switch (off) {
      case r::pcie_inte:
        m_->pcie_inte_ = value & 0x0fff'ffffu;
        m_->signal();
        return;
      case r::pcie_intf:
        m_->set_pcie_intf(value);
        return;
      case r::intr:
      case r::pcie_ints:
        ++m_->read_only_writes;
        return;
      default:
        if (off >= 0x104 && off < 0x11c) {
          m_->proc_[(off - 0x104) / 4] = value;
          return;
        }
        ++m_->unknown;
      }
    }

  private:
    gpio_model* m_;
  };

  class rio_block final : public block_device {
  public:
    explicit rio_block(gpio_model* m) : m_(m) {}
    std::uint32_t read(std::uint32_t off) noexcept override {
      switch (off) {
      case 0x00:
        return m_->rio_out_;
      case 0x04:
        return m_->rio_oe_;
      case 0x08:
      case 0x0c: {
        std::uint32_t v = 0;
        for (std::uint32_t n = 0; n < pins; ++n)
          v |= m_->p_[n].in ? 1u << n : 0u;
        return v;
      }
      default:
        ++m_->unknown;
        return 0;
      }
    }
    void write(std::uint32_t off, std::uint32_t value) noexcept override {
      if (off == 0x00 || off == 0x04) {
        (off == 0 ? m_->rio_out_ : m_->rio_oe_) = value & 0x0fff'ffffu;
        m_->update_all();
      } else if (off == 0x08 || off == 0x0c) {
        ++m_->read_only_writes;
      } else {
        ++m_->unknown;
      }
    }

  private:
    gpio_model* m_;
  };

  class pads_block final : public block_device {
  public:
    explicit pads_block(gpio_model* m) : m_(m) {}
    std::uint32_t read(std::uint32_t off) noexcept override {
      if (off == vtr::rp1::gpio_regs::voltage_select)
        return m_->voltage_;
      if (off % 4 == 0 && off >= 4 && off < 4 + 4 * pins)
        return m_->p_[off / 4 - 1].pad;
      ++m_->unknown;
      return 0;
    }
    void write(std::uint32_t off, std::uint32_t value) noexcept override {
      if (off == vtr::rp1::gpio_regs::voltage_select) {
        m_->voltage_ = value & 1u;
        if (m_->voltage_ != 0 && !m_->opts_.supply_1v8)
          ++m_->overvolted;
        return;
      }
      if (off % 4 == 0 && off >= 4 && off < 4 + 4 * pins) {
        ++m_->pad_writes;
        m_->p_[off / 4 - 1].pad = value & 0xffu;
        m_->update(off / 4 - 1);
        return;
      }
      ++m_->unknown;
    }

  private:
    gpio_model* m_;
  };

  void write_ctrl(std::uint32_t n, std::uint32_t value) {
    using namespace vtr::rp1::gpio_regs;
    ++ctrl_writes;
    const auto f = static_cast<vtr::rp1::gpio_function>(value & ctrl_funcsel_mask);
    if (!vtr::rp1::has_function(n, f))
      ++reserved_selects;
    // Bits 29 and 19:18 are reserved; IRQRESET clears both edge latches and reads 0.
    p_[n].ctrl = value & ~(1u << 29) & ~(3u << 18) & ~ctrl_irqreset;
    if ((value & ctrl_irqreset) != 0)
      p_[n].edge_low = p_[n].edge_high = false;
    update(n);
    if ((value & ctrl_irqreset) != 0 && on_irqreset != nullptr)
      on_irqreset(hook_ctx, n);
  }

  Rp1* rp1_;
  options opts_;
  std::array<pin_state, pins> p_{};
  std::uint32_t rio_out_ = 0, rio_oe_ = 0, pcie_inte_ = 0, pcie_intf_ = 0, voltage_ = 0;
  std::array<std::uint32_t, 6> proc_{}; // PROC0/PROC1 INTE, INTF, INTS: stored only
  io_block io_{this};
  rio_block rio_{this};
  pads_block pads_{this};
};

} // namespace rp1_tests
