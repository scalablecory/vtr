// Arm Generic Interrupt Controller v2 (IHI 0048B) distributor and CPU interface, and the
// GICv2m MSI frame (the Server Base System Architecture's, as QEMU's virt machine has),
// over regs buses: the target's MMIO, or regs::sim_space in the host tests. One core:
// every SPI is routed to CPU interface 0. Register arrays (one bit, byte or two bits per
// interrupt) are addressed through the bus directly; single registers through regs.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::aarch64::gic {

namespace d { // distributor
struct ctlr : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
struct typer : regs::reg<0x004, std::uint32_t, regs::access::ro> {};
using it_lines = regs::field<typer, 0, 5>; // lines = 32 * (it_lines + 1)
inline constexpr std::uint32_t isenabler = 0x100, icenabler = 0x180, ispendr = 0x200,
                               icpendr = 0x280, ipriorityr = 0x400, itargetsr = 0x800,
                               icfgr = 0xc00;
} // namespace d
namespace c { // CPU interface
struct ctlr : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
struct pmr : regs::reg<0x004, std::uint32_t, regs::access::rw> {};
struct bpr : regs::reg<0x008, std::uint32_t, regs::access::rw> {};
// Reading IAR acknowledges the interrupt (a side effect the read must not repeat).
struct iar : regs::reg<0x00c, std::uint32_t, regs::access::rc> {};
struct eoir : regs::reg<0x010, std::uint32_t, regs::access::wo> {};
} // namespace c
namespace v2m {
struct typer : regs::reg<0x008, std::uint32_t, regs::access::ro> {};
using base_spi = regs::field<typer, 16, 10>;
using spi_count = regs::field<typer, 0, 10>;
inline constexpr std::uint32_t setspi_ns = 0x040;
} // namespace v2m

inline constexpr std::uint32_t spurious = 1023;
inline constexpr std::uint32_t default_priority = 0xa0;
inline constexpr std::uint32_t priority_mask = 0xf0; // PMR: interrupts above 0xf0 pass

template <regs::bus Dist, regs::bus Cpu>
class gicv2 {
public:
  gicv2(Dist dist, Cpu cpu) noexcept : d_(dist), c_(cpu) {}

  // Distributor off; every SPI disabled, not pending, priority default_priority, routed to
  // CPU 0, level-sensitive; then distributor and CPU interface on with priority mask
  // priority_mask and no preemption grouping. Banked SGIs and PPIs keep their reset
  // configuration except that each is disabled.
  void init() noexcept {
    d_.template write<d::ctlr>(0);
    lines_ = 32 * (d_.template get<d::it_lines>() + 1);
    if (lines_ > 1020)
      lines_ = 1020;
    for (std::uint32_t i = 0; i < lines_ / 32; ++i) {
      w32(d::icenabler + 4 * i, 0xffffffffu);
      w32(d::icpendr + 4 * i, 0xffffffffu);
    }
    const std::uint32_t prio = default_priority * 0x01010101u;
    for (std::uint32_t i = 0; i < lines_ / 4; ++i)
      w32(d::ipriorityr + 4 * i, prio);
    for (std::uint32_t i = 8; i < lines_ / 4; ++i) // SPIs only; SGI and PPI targets are read-only
      w32(d::itargetsr + 4 * i, 0x01010101u);
    for (std::uint32_t i = 2; i < lines_ / 16; ++i) // SPIs only
      w32(d::icfgr + 4 * i, 0);
    d_.template write<d::ctlr>(1);
    c_.template write<c::pmr>(priority_mask);
    c_.template write<c::bpr>(0);
    c_.template write<c::ctlr>(1);
  }

  // On a core started after init (decision 0037): its banked state (SGIs and PPIs
  // disabled, not pending, at default_priority) and its CPU interface on, as init leaves
  // the first core's. The distributor is not touched.
  void init_cpu() noexcept {
    w32(d::icenabler, 0xffffffffu);
    w32(d::icpendr, 0xffffffffu);
    for (std::uint32_t i = 0; i < 8; ++i)
      w32(d::ipriorityr + 4 * i, default_priority * 0x01010101u);
    c_.template write<c::pmr>(priority_mask);
    c_.template write<c::bpr>(0);
    c_.template write<c::ctlr>(1);
  }
  // This core's CPU interface bit: ITARGETSR0 to 7 are banked and read as it (IHI 0048B
  // 4.3.12), in each byte.
  [[nodiscard]] std::uint8_t this_cpu_mask() noexcept {
    return static_cast<std::uint8_t>(d_.bus().template read<std::uint32_t>(d::itargetsr) & 0xff);
  }
  // Routes SPI `id` to the CPU interfaces in `mask`. A byte write (the register is byte
  // accessible): cores routing their own SPIs at once do not undo each other's.
  void route(std::uint32_t id, std::uint8_t mask) noexcept {
    if (id >= 32 && id < lines_)
      d_.bus().template write<std::uint8_t>(d::itargetsr + id, mask);
  }
  [[nodiscard]] std::uint32_t lines() const noexcept { return lines_; }

  void enable(std::uint32_t id) noexcept {
    if (id < lines_)
      w32(d::isenabler + 4 * (id / 32), 1u << (id % 32));
  }
  void disable(std::uint32_t id) noexcept {
    if (id < lines_)
      w32(d::icenabler + 4 * (id / 32), 1u << (id % 32));
  }
  // Edge-triggered (MSIs) or level-sensitive; SPIs only (SGIs are fixed, PPIs mostly).
  void set_edge(std::uint32_t id, bool edge) noexcept {
    if (id < 32 || id >= lines_)
      return;
    const std::uint32_t off = d::icfgr + 4 * (id / 16), bit = 2u << (2 * (id % 16));
    const std::uint32_t v = d_.bus().template read<std::uint32_t>(off);
    w32(off, edge ? v | bit : v & ~bit);
  }
  void set_pending(std::uint32_t id) noexcept {
    if (id < lines_)
      w32(d::ispendr + 4 * (id / 32), 1u << (id % 32));
  }
  // Acknowledges the highest-priority pending interrupt: its IAR value (the interrupt ID
  // in bits 9:0; `spurious` when none). Pass the value back to end().
  std::uint32_t acknowledge() noexcept { return c_.template read<c::iar>().raw(); }
  void end(std::uint32_t iar) noexcept { c_.template write<c::eoir>(iar); }

private:
  void w32(std::uint32_t off, std::uint32_t v) noexcept {
    d_.bus().template write<std::uint32_t>(off, v);
  }
  regs::block<Dist> d_;
  regs::block<Cpu> c_;
  std::uint32_t lines_ = 0;
};

// What one interrupt entry took, by kind. `foreign`: an SPI outside the core's share (a
// line whose owner never started, a misrouted one), acknowledged and ended with no other
// effect, and counted, as every drop is (M3 review M3A-10).
struct taken {
  std::uint64_t timer = 0, device = 0, spurious = 0, foreign = 0;
};

// Takes the pending interrupts, at most `max` in one entry: the timer PPI calls
// `on_timer()`, an SPI in [spi_first, spi_first + spi_count) calls `on_line(line)`, any
// other ID is ended and counted as foreign; a first acknowledge that finds none (1020 to
// 1023) counts as spurious.
template <class Gic, class OnTimer, class OnLine>
void take_pending(Gic& g, std::uint32_t timer_ppi, std::uint32_t spi_first, std::uint32_t spi_count,
                  taken& counts, OnTimer&& on_timer, OnLine&& on_line, int max = 32) noexcept {
  for (int n = 0; n < max; ++n) {
    const std::uint32_t iar = g.acknowledge();
    const std::uint32_t id = iar & 0x3ff;
    if (id >= 1020) {
      if (n == 0)
        ++counts.spurious;
      return;
    }
    if (id == timer_ppi) {
      on_timer();
      ++counts.timer;
    } else if (id >= spi_first && id - spi_first < spi_count) {
      ++counts.device;
      on_line(id - spi_first);
    } else {
      ++counts.foreign;
    }
    g.end(iar);
  }
}

// A GICv2m frame: the SPIs it turns MSIs into, and the doorbell address.
struct msi_frame {
  std::uint32_t base = 0, count = 0;
  // Frames reporting SPIs outside 32..1019 are refused (count 0).
  template <regs::bus B>
  static msi_frame probe(B bus) noexcept {
    regs::block<B> f(bus);
    const auto t = f.template read<v2m::typer>();
    msi_frame m{t.template get<v2m::base_spi>(), t.template get<v2m::spi_count>()};
    if (m.base < 32 || m.count == 0 || m.base + m.count > 1020)
      return {};
    return m;
  }
};

} // namespace vtr::aarch64::gic
