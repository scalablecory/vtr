// Arm Generic Interrupt Controller v2 (IHI 0048B) distributor and CPU interface, and the
// GICv2m MSI frame (the Server Base System Architecture's, as QEMU's virt machine has),
// over regs buses: the target's MMIO, or regs::sim_space in the host tests. The GIC-400
// of the Raspberry Pi 4B and 5 and of the Zynq UltraScale+ is this controller, as is
// QEMU virt's `gic-version=2`. Register arrays (one bit, byte or two bits per interrupt)
// are addressed through the bus directly; single registers through regs.
//
// Interrupt IDs: 0 to 15 the software-generated interrupts (SGIs, one core to another),
// 16 to 31 the private peripheral interrupts (PPIs, banked per core: the timers), 32 to
// 1019 the shared peripheral interrupts (SPIs: wired device lines and v2m MSIs).
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::arm::gic {

namespace d { // distributor
struct ctlr : regs::reg<0x000, std::uint32_t, regs::access::rw> {};
struct typer : regs::reg<0x004, std::uint32_t, regs::access::ro> {};
using it_lines = regs::field<typer, 0, 5>; // lines = 32 * (it_lines + 1)
// Software-generated interrupts: TargetListFilter 25:24 (0: the cores in CPUTargetList,
// 1: every core but this one, 2: this core), CPUTargetList 23:16, SGIINTID 3:0.
struct sgir : regs::reg<0xf00, std::uint32_t, regs::access::wo> {};
inline constexpr std::uint32_t isenabler = 0x100, icenabler = 0x180, ispendr = 0x200,
                               icpendr = 0x280, icactiver = 0x380, ipriorityr = 0x400,
                               itargetsr = 0x800, icfgr = 0xc00;
// SGI clear-pending (four registers, a byte per SGI, a bit per source core): ICPENDR0
// does not clear SGIs (IHI 0048B 4.3.8).
inline constexpr std::uint32_t cpendsgir = 0xf10;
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
inline constexpr std::uint32_t sgi_count = 16, first_spi = 32, max_lines = 1020;

template <regs::bus Dist, regs::bus Cpu>
class gicv2 {
public:
  gicv2(Dist dist, Cpu cpu) noexcept : d_(dist), c_(cpu) {}

  // Distributor off; every SPI disabled, not pending, not active, priority
  // default_priority, routed to CPU 0, level-sensitive; then distributor and CPU interface
  // on with priority mask priority_mask and no preemption grouping. Banked SGIs and PPIs
  // keep their reset configuration except that each is disabled, not pending and not
  // active. What an earlier stage left (an interrupt it acknowledged and never ended
  // stays active and is never signalled again; an SGI it sent stays pending) is cleared,
  // as Linux's gic_dist_config and gic_cpu_config do (P13B-12).
  void init() noexcept {
    d_.template write<d::ctlr>(0);
    lines_ = read_lines();
    for (std::uint32_t i = 0; i < lines_ / 32; ++i) {
      w32(d::icenabler + 4 * i, 0xffffffffu);
      w32(d::icpendr + 4 * i, 0xffffffffu);
      w32(d::icactiver + 4 * i, 0xffffffffu);
    }
    clear_sgis();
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
  // disabled, not pending, not active, at default_priority) and its CPU interface on, as
  // init leaves the first core's. The distributor is not touched.
  void init_cpu() noexcept {
    if (lines_ == 0) // a driver object of its own on a controller another core initialized
      lines_ = read_lines();
    w32(d::icenabler, 0xffffffffu);
    w32(d::icpendr, 0xffffffffu);
    w32(d::icactiver, 0xffffffffu);
    clear_sgis();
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
    if (id >= first_spi && id < lines_)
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
  // Edge-triggered (MSIs, edge-wired lines) or level-sensitive; SPIs only (SGIs are fixed,
  // PPIs mostly).
  void set_edge(std::uint32_t id, bool edge) noexcept {
    if (id < first_spi || id >= lines_)
      return;
    const std::uint32_t off = d::icfgr + 4 * (id / 16), bit = 2u << (2 * (id % 16));
    const std::uint32_t v = d_.bus().template read<std::uint32_t>(off);
    w32(off, edge ? v | bit : v & ~bit);
  }
  void set_pending(std::uint32_t id) noexcept {
    if (id < lines_)
      w32(d::ispendr + 4 * (id / 32), 1u << (id % 32));
  }
  // Raises SGI `id` (0 to 15) on the CPU interfaces in `targets` (one bit per interface;
  // this core's included if its bit is set). Stores before it are not ordered with it by
  // the GIC: the caller issues the barrier its protocol needs first. False, with nothing
  // written, for an ID past 15 or no target.
  bool send_sgi(std::uint32_t id, std::uint8_t targets) noexcept {
    if (id >= sgi_count || targets == 0)
      return false;
    d_.template write<d::sgir>((std::uint32_t{targets} << 16) | id);
    return true;
  }
  // Raises SGI `id` on this core alone (TargetListFilter 2): also on a uniprocessor GIC,
  // whose ITARGETSRs read as zero (IHI 0048B 4.3.12), so this_cpu_mask() is 0.
  bool send_sgi_self(std::uint32_t id) noexcept {
    if (id >= sgi_count)
      return false;
    d_.template write<d::sgir>((2u << 24) | id);
    return true;
  }
  // Acknowledges the highest-priority pending interrupt: its IAR value (the interrupt ID
  // in bits 9:0, and for an SGI the sending CPU in bits 12:10; `spurious` when none).
  // Pass the whole value back to end().
  std::uint32_t acknowledge() noexcept { return c_.template read<c::iar>().raw(); }
  void end(std::uint32_t iar) noexcept { c_.template write<c::eoir>(iar); }

private:
  std::uint32_t read_lines() noexcept {
    const std::uint32_t n = 32 * (d_.template get<d::it_lines>() + 1);
    return n > max_lines ? max_lines : n;
  }
  void w32(std::uint32_t off, std::uint32_t v) noexcept {
    d_.bus().template write<std::uint32_t>(off, v);
  }
  // This core's pending SGIs, from every source, cleared (banked).
  void clear_sgis() noexcept {
    for (std::uint32_t i = 0; i < 4; ++i)
      w32(d::cpendsgir + 4 * i, 0xffffffffu);
  }
  regs::block<Dist> d_;
  regs::block<Cpu> c_;
  std::uint32_t lines_ = 0;
};

// What one interrupt entry took, by kind. `foreign`: an interrupt nobody on this core
// claimed (an SPI outside the core's share, a line whose owner never started, a
// misrouted one), acknowledged and ended with no other effect, and counted, as every drop
// is (M3 review M3A-10). `device` counts the lines and the claimed others alike.
struct taken {
  std::uint64_t timer = 0, device = 0, spurious = 0, foreign = 0;
};

// Takes the pending interrupts, at most `max` in one entry: the timer PPI calls
// `on_timer()`, an SPI in [spi_first, spi_first + spi_count) calls `on_line(line)`, any
// other ID is offered to `on_other(id)`, which returns whether it claimed it (an SGI, a
// wired SPI); an unclaimed one is ended and counted as foreign. A first acknowledge that
// finds none (1020 to 1023) counts as spurious. Each taken interrupt is ended after its
// handler ran.
template <class Gic, class OnTimer, class OnLine, class OnOther>
void take_pending(Gic& g, std::uint32_t timer_ppi, std::uint32_t spi_first, std::uint32_t spi_count,
                  taken& counts, OnTimer&& on_timer, OnLine&& on_line, OnOther&& on_other,
                  int max = 32) noexcept {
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
    } else if (on_other(id)) {
      ++counts.device;
    } else {
      ++counts.foreign;
    }
    g.end(iar);
  }
}
// The same with nothing but the timer and the lines claimed.
template <class Gic, class OnTimer, class OnLine>
void take_pending(Gic& g, std::uint32_t timer_ppi, std::uint32_t spi_first, std::uint32_t spi_count,
                  taken& counts, OnTimer&& on_timer, OnLine&& on_line, int max = 32) noexcept {
  take_pending(
      g, timer_ppi, spi_first, spi_count, counts, on_timer, on_line,
      [](std::uint32_t) { return false; }, max);
}

// A wired interrupt's device tree specifier on a GIC (`#interrupt-cells = <3>`): type (0
// SPI, 1 PPI), number (SPI n is ID 32 + n, PPI n is 16 + n), flags (bits 3:0: 1 rising
// edge, 2 falling edge, 4 level high, 8 level low; the GIC takes rising edges and high
// levels only).
struct wired_spec {
  std::uint32_t id = 0;
  bool edge = false;
};
// The SPI a specifier names; {0, false} for a PPI, an out-of-range number or a trigger
// the GIC does not take.
constexpr wired_spec decode_spi(std::uint32_t type, std::uint32_t number,
                                std::uint32_t flags) noexcept {
  if (type != 0 || number >= max_lines - first_spi)
    return {};
  switch (flags & 0xf) {
  case 1:
    return {first_spi + number, true};
  case 4:
    return {first_spi + number, false};
  default:
    return {};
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
    if (m.base < first_spi || m.count == 0 || m.base + m.count > max_lines)
      return {};
    return m;
  }
};

} // namespace vtr::arm::gic
