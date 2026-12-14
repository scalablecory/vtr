// A simulated RP1 on the simulated PCIe bus (pci::testing::sim_config), for the endpoint
// layer's tests and every RP1 block driver's: the PCI function (vendor, device, revision,
// three 32-bit BARs, the MSI-X capability with its table and PBA in BAR0), and the BARs'
// contents behind windows that satisfy rp1::window, as map_bars' mmio_window does on
// hardware. Not for images.
//
// BAR1 is dispatched by RP1 Peripherals 2.3.1 (Table 2): the access goes to the block whose
// range holds it, and within a block with atomic access 2.4's aliases are decoded (bits 13:12:
// +0x1000 XOR on write and a read without side effects, +0x2000 set, +0x3000 clear, done as
// peek, modify, write on the block's model). Blocks are `block_device`s
// (block_models.hpp): SYSINFO, PCIE_CFG, CLOCKS_MAIN and the PLLs are built in; a later
// block's model attaches with attach(). An access to a block with no model reads 0 and is
// counted in `unmodelled` (a test asserts it stays 0), as are accesses past BAR1's end and
// widths other than 32 bits (`faults`). BAR2 is the 64 KiB SRAM, any width. RP1's own bus
// masters (a DMA engine's model) reach the SRAM and the blocks by system address through
// device_access().
//
// MSIs: a vector the PCIE_CFG logic fires is sent as the MSI-X table entry's message when
// the function has MSI-X enabled, the function and the entry are unmasked and bus mastering
// is on, and recorded in `msis()`; a masked one sets its PBA bit and is sent when unmasked;
// with MSI-X disabled or mastering off it is counted in `msis_lost`.
//
// Failure switches: `options` (another identity or CHIP_ID, firmware not run: BAR1 64 KiB,
// no MSI-X, a small table, a PLL that never locks) and link_down(): every BAR access reads
// all ones and writes are dropped, as is configuration space (sim_config's `fail`). A BAR
// accessed with memory decoding off reads all ones too.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/pci/testing/sim_config.hpp>
#include <vtr/rp1/rp1.hpp>
#include <vtr/rp1/testing/block_models.hpp>

namespace vtr::rp1::testing {

// One message the model sent.
struct msi_record {
  unsigned vector = 0;
  std::uint64_t address = 0;
  std::uint32_t data = 0;
};

// The simulated RP1 (see the header comment), for configuration spaces of N functions.
template <std::size_t N>
class rp1_model {
public:
  // What the model is: an RP1 C0 whose firmware ran, by default; each field a failure test's
  // switch.
  struct options {
    std::uint16_t vendor = vendor_id, device = device_id;
    std::uint8_t revision = revision_c0;
    std::uint32_t chip_id = chip_id_c0;
    bool firmware_ran = true;        // BAR1 4 MiB; 64 KiB when false
    bool msix = true;                // the MSI-X capability
    std::uint16_t msix_entries = 64; // its table's size, at most 64
    std::uint64_t pll_lock_us = 200; // a powered PLL's time to lock
    bool pll_never_locks = false;
  };
  static constexpr std::uint64_t bar0_bytes = 16 * 1024, pba_offset = 0x2000;
  static constexpr std::uint64_t bar1_bytes = 4 * 1024 * 1024;

  // Adds the function at `device` of the bus below `parent` and snapshots the space's
  // reset values. The configuration space must outlive the model.
  rp1_model(pci::testing::sim_config<N>& cfg, std::size_t parent, std::uint8_t device,
            const options& opts = {})
      : cfg_(&cfg), o_(opts) {
    const options& o = o_;
    fn_ = cfg.add(parent, device, 0, o.vendor, o.device, 0xff0000);
    cfg.set32(fn_, pci::reg::revision, (cfg.get32(fn_, pci::reg::revision) & ~0xffu) | o.revision);
    cfg.bar(fn_, 0, bar0_bytes, pci::testing::bar_kind::mem32);
    cfg.bar(fn_, 1, o.firmware_ran ? bar1_bytes : bar1_uninitialised_max,
            pci::testing::bar_kind::mem32);
    cfg.bar(fn_, 2, sram_bytes, pci::testing::bar_kind::mem32);
    if (o.msix)
      msix_cap_ = cfg.msix(fn_, o.msix_entries, 0, 0, 0, static_cast<std::uint32_t>(pba_offset));
    cfg.snapshot();
    for (unsigned e = 0; e < 64; ++e)
      table_[e * 4 + 3] = 1; // Vector Control's mask is set at reset (PCIe 6.0, 7.7.2.5)
    sysinfo_.chip_id = o.chip_id;
    pcie_.fire = &fire_thunk;
    pcie_.ctx = this;
    for (pll_model* p : {&pll_[0], &pll_[1], &pll_[2]}) {
      p->now = &cfg.now;
      p->lock_us = o.pll_lock_us;
      p->never_lock = o.pll_never_locks;
    }
    attach(block_id::sysinfo, sysinfo_);
    attach(block_id::pcie, pcie_);
    attach(block_id::clocks_main, clocks_);
    attach(block_id::pll_sys, pll_[0]);
    attach(block_id::pll_audio, pll_[1]);
    attach(block_id::pll_video, pll_[2]);
  }
  rp1_model(const rp1_model&) = delete;
  rp1_model& operator=(const rp1_model&) = delete;

  // A BAR's contents, from `base` bytes in: an rp1::window.
  class bus {
  public:
    constexpr bus() noexcept = default;
    bus(rp1_model* model, unsigned bar, std::uint32_t base) noexcept
        : m_(model), bar_(bar), base_(base) {}
    template <regs::word T>
    T read(std::uint32_t off) noexcept {
      return static_cast<T>(m_->access(bar_, base_ + off, sizeof(T), false, 0));
    }
    template <regs::word T>
    void write(std::uint32_t off, T value) noexcept {
      (void)m_->access(bar_, base_ + off, sizeof(T), true, value);
    }
    [[nodiscard]] bus at(std::uint32_t off) const noexcept { return bus(m_, bar_, base_ + off); }

  private:
    rp1_model* m_ = nullptr;
    unsigned bar_ = 0;
    std::uint32_t base_ = 0;
  };

  // The windows map_bars would give, as the model's: BAR1, BAR2 and the table in BAR0.
  [[nodiscard]] bar_windows<bus> windows() noexcept {
    bar_windows<bus> w;
    w.peripherals = bus(this, 1, 0);
    w.sram = bus(this, 2, 0);
    w.msix_table = bus(this, 0, 0);
    w.peripheral_bytes = o_.firmware_ran ? bar1_bytes : bar1_uninitialised_max;
    w.msix_entries = o_.msix ? o_.msix_entries : 0;
    return w;
  }

  // Puts `device` behind `block` (replacing any model there); it must outlive the model's
  // use.
  void attach(block_id block, block_device& device) noexcept {
    blocks_[static_cast<unsigned>(block)] = &device;
  }

  // The device side.
  void set_source(unsigned source, bool high) noexcept { pcie_.set_source(source, high); }
  void pulse_source(unsigned source) noexcept {
    pcie_.set_source(source, true);
    pcie_.set_source(source, false);
  }
  void link_down(bool down = true) noexcept {
    down_ = down;
    cfg_->fail(fn_, down);
  }
  [[nodiscard]] std::size_t function() const noexcept { return fn_; }
  [[nodiscard]] pcie_cfg_model& pcie() noexcept { return pcie_; }
  // 0 sys, 1 audio, 2 video.
  [[nodiscard]] pll_model& pll(unsigned index) noexcept { return pll_[index]; }
  [[nodiscard]] clocks_model& clocks() noexcept { return clocks_; }
  [[nodiscard]] sysinfo_model& sysinfo() noexcept { return sysinfo_; }
  [[nodiscard]] std::uint8_t* sram() noexcept { return sram_.data(); }
  // An access by one of RP1's own bus masters (its DMA engine) at a 40-bit system address
  // (Table 1): the SRAM at system_sram_base, any width; a block at system_peripheral_base
  // plus its offset, as BAR1 dispatches it but in any width (the value as the low bytes of
  // a 32-bit write; an atomic alias as on BAR1). Neither the link nor decoding applies: it
  // stays inside the chip. False (and `out` 0) outside both, counted in `device_faults`.
  bool device_access(std::uint64_t system_address, unsigned size, bool write,
                     std::uint32_t& out) noexcept {
    const std::uint64_t p = system_address - system_peripheral_base;
    const std::uint64_t s = system_address - system_sram_base;
    if (system_address >= system_sram_base && s + size <= sram_.size()) {
      out =
          static_cast<std::uint32_t>(sram_access(static_cast<std::uint32_t>(s), size, write, out));
      return true;
    }
    const std::uint64_t limit = o_.firmware_ran ? bar1_bytes : bar1_uninitialised_max;
    if (system_address >= system_peripheral_base && p + size <= limit) {
      const std::uint32_t r = peripheral_access(static_cast<std::uint32_t>(p), write, out);
      out = write ? 0 : r & (size == 4 ? ~0u : (1u << (8 * size)) - 1);
      return true;
    }
    ++device_faults;
    out = 0;
    return false;
  }
  // The MSI-X table entry's dwords, and its PBA bit.
  [[nodiscard]] std::uint32_t table(unsigned entry, unsigned dword) const noexcept {
    return table_[entry * 4 + dword];
  }
  [[nodiscard]] bool pba(unsigned vector) const noexcept { return (pba_ >> vector) & 1u; }

  [[nodiscard]] const msi_record* msis() const noexcept { return log_.data(); }
  [[nodiscard]] unsigned msi_count() const noexcept { return log_count_; }
  // How many MSIs `vector` sent since the last clear.
  [[nodiscard]] unsigned msis_for(unsigned vector) const noexcept {
    unsigned n = 0;
    for (unsigned i = 0; i < log_count_ && i < log_.size(); ++i)
      n += log_[i].vector == vector;
    return n;
  }
  void clear_msis() noexcept { log_count_ = 0; }

  unsigned unmodelled = 0;    // accesses to a block with no model
  unsigned faults = 0;        // past a BAR's end, or a width the BAR does not take
  unsigned msis_lost = 0;     // fired with MSI-X disabled or bus mastering off
  unsigned decode_off = 0;    // accesses with memory decoding off
  unsigned gone_accesses = 0; // accesses while the link is down
  unsigned device_faults = 0; // device_access outside the SRAM and the peripherals

private:
  static void fire_thunk(void* ctx, unsigned v) noexcept { static_cast<rp1_model*>(ctx)->fire(v); }

  [[nodiscard]] std::uint16_t msix_control() const noexcept {
    return static_cast<std::uint16_t>(cfg_->get32(fn_, msix_cap_) >> 16);
  }
  [[nodiscard]] bool deliverable(unsigned v) const noexcept {
    return !(msix_control() & 0x4000) && !(table_[v * 4 + 3] & 1u);
  }
  void fire(unsigned v) noexcept {
    if (!o_.msix || v >= o_.msix_entries || !(msix_control() & 0x8000) ||
        !(cfg_->get32(fn_, pci::reg::command) & pci::cmd::bus_master)) {
      ++msis_lost;
      return;
    }
    if (!deliverable(v)) {
      pba_ |= std::uint64_t{1} << v;
      return;
    }
    send(v);
  }
  void send(unsigned v) noexcept {
    pba_ &= ~(std::uint64_t{1} << v);
    if (log_count_ < log_.size())
      log_[log_count_] = {v, table_[v * 4] | std::uint64_t{table_[v * 4 + 1]} << 32,
                          table_[v * 4 + 2]};
    ++log_count_;
  }
  // A pending vector goes out once its entry and the function are unmasked.
  void flush_pending() noexcept {
    for (unsigned v = 0; v < o_.msix_entries && v < 64; ++v)
      if (pba(v) && deliverable(v))
        send(v);
  }

  std::uint64_t access(unsigned bar, std::uint32_t off, unsigned size, bool write,
                       std::uint64_t v) noexcept {
    if (down_) {
      ++gone_accesses;
      return ~std::uint64_t{0};
    }
    if (!(cfg_->get32(fn_, pci::reg::command) & pci::cmd::memory)) {
      ++decode_off;
      return ~std::uint64_t{0};
    }
    if (bar == 2)
      return sram_access(off, size, write, v);
    if (size != 4) {
      ++faults;
      return ~std::uint64_t{0};
    }
    if (bar == 0)
      return table_access(off, write, static_cast<std::uint32_t>(v));
    return peripheral_access(off, write, static_cast<std::uint32_t>(v));
  }
  std::uint64_t sram_access(std::uint32_t off, unsigned size, bool write,
                            std::uint64_t v) noexcept {
    if (std::uint64_t{off} + size > sram_.size()) {
      ++faults;
      return ~std::uint64_t{0};
    }
    std::uint64_t r = 0;
    for (unsigned i = 0; i < size; ++i) {
      if (write)
        sram_[off + i] = static_cast<std::uint8_t>(v >> (8 * i));
      r |= std::uint64_t{sram_[off + i]} << (8 * i);
    }
    return r;
  }
  std::uint32_t table_access(std::uint32_t off, bool write, std::uint32_t v) noexcept {
    const std::uint32_t table_end = 16u * o_.msix_entries;
    if (off >= pba_offset && off < pba_offset + 8)
      return write ? 0u : static_cast<std::uint32_t>(pba_ >> (off == pba_offset ? 0 : 32));
    if (!o_.msix || off >= table_end || off >= table_.size() * 4) {
      ++faults;
      return 0xffffffffu;
    }
    if (write) {
      table_[off / 4] = v;
      if (off % 16 == 12)
        flush_pending();
    }
    return table_[off / 4];
  }
  std::uint32_t peripheral_access(std::uint32_t off, bool write, std::uint32_t v) noexcept {
    const std::uint64_t limit = o_.firmware_ran ? bar1_bytes : bar1_uninitialised_max;
    if (off >= limit) {
      ++faults;
      return 0xffffffffu;
    }
    for (unsigned b = 0; b + 1 < block_count; ++b) {
      const block_info& i = info(static_cast<block_id>(b));
      if (off < i.offset || off >= i.offset + i.bytes)
        continue;
      block_device* d = blocks_[b];
      if (d == nullptr) {
        ++unmodelled;
        return 0;
      }
      const std::uint32_t local = off - i.offset;
      const unsigned a = i.atomic ? (local >> 12) & 3 : 0;
      const std::uint32_t reg = i.atomic ? local & 0xfff : local;
      if (!write)
        return a == 1 ? d->peek(reg) : d->read(reg);
      const std::uint32_t held = a ? d->peek(reg) : 0;
      d->write(reg, a == 0 ? v : a == 1 ? held ^ v : a == 2 ? (held | v) : (held & ~v));
      return 0;
    }
    ++unmodelled; // a gap in Table 2's map
    return 0;
  }

  pci::testing::sim_config<N>* cfg_;
  options o_;
  std::size_t fn_ = 0;
  std::uint8_t msix_cap_ = 0;
  bool down_ = false;
  sysinfo_model sysinfo_;
  pcie_cfg_model pcie_;
  clocks_model clocks_;
  std::array<pll_model, 3> pll_{};
  std::array<block_device*, block_count> blocks_{};
  std::array<std::uint32_t, 64 * 4> table_{};
  std::uint64_t pba_ = 0;
  alignas(4096) std::array<std::uint8_t, sram_bytes> sram_{}; // aligned as a mapped BAR
  std::array<msi_record, 64> log_{};
  unsigned log_count_ = 0;
};

} // namespace vtr::rp1::testing
