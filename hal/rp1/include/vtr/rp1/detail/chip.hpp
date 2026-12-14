// The bodies of rp1.hpp's templates: identify, map_bars, chip, peripheral, firmware_wait.
// Contracts are in rp1.hpp.
#pragma once

#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1 {

template <pci::config_access C>
result<function_info> identify(pci::device<C>& dev) noexcept {
  const std::uint16_t vendor = dev.vendor();
  if (vendor == 0xffff)
    return std::unexpected(error::device_gone);
  if (vendor != vendor_id || dev.device_id() != device_id)
    return std::unexpected(error::not_rp1);
  if (dev.read8(pci::reg::revision) != revision_c0)
    return std::unexpected(error::unsupported);
  function_info f;
  for (unsigned i = 0; i < f.bars.size(); ++i)
    f.bars[i] = dev.read_bar(i);
  for (const unsigned i : {peripheral_bar, sram_bar})
    if (!f.bars[i].present() || !f.bars[i].memory)
      return std::unexpected(error::bar_unassigned);
  if (f.bars[peripheral_bar].size <= bar1_uninitialised_max)
    return std::unexpected(error::firmware_not_running);
  if (f.bars[sram_bar].size < sram_bytes)
    return std::unexpected(error::unsupported);
  if (dev.read_msix(f.msix) && f.msix.table_bar < f.bars.size())
    f.msix_usable = f.msix.table_fits(f.bars[f.msix.table_bar]);
  return f;
}

template <class Barriers, class Map>
  requires machine::mmio_mapper<std::remove_cvref_t<Map>>
result<bar_windows<mmio_window<Barriers>>>
map_bars(const function_info& found, const pci::host_bridge& bridge, Map&& map) noexcept {
  const function_info& f = found;
  // A BAR's CPU view, or why it has none. Assignment places a BAR at a multiple of its size
  // (PCI Local Bus 3.0, 6.2.5.1), so a misaligned base was never assigned.
  const auto place = [&](const pci::bar& b, std::uint64_t offset,
                         std::uint64_t bytes) -> result<volatile void*> {
    if (!b.present() || !b.memory || b.base.value % b.size != 0)
      return std::unexpected(error::bar_unassigned);
    const auto phys = bridge.to_phys(b.base + offset, bytes);
    if (!phys)
      return std::unexpected(error::bar_unassigned);
    volatile void* p = map(*phys, bytes);
    if (p == nullptr)
      return std::unexpected(error::map_failed);
    return p;
  };
  bar_windows<mmio_window<Barriers>> w;
  const pci::bar& b1 = f.bars[peripheral_bar];
  const auto periph = place(b1, 0, b1.size);
  if (!periph)
    return std::unexpected(periph.error());
  const auto sram = place(f.bars[sram_bar], 0, sram_bytes);
  if (!sram)
    return std::unexpected(sram.error());
  w.peripherals = mmio_window<Barriers>(*periph);
  w.sram = mmio_window<Barriers>(*sram);
  w.peripheral_bytes = b1.size;
  if (f.msix_usable) {
    const std::uint64_t bytes = std::uint64_t{f.msix.table_size} * 16;
    if (const auto t = place(f.bars[f.msix.table_bar], f.msix.table_offset, bytes)) {
      w.msix_table = mmio_window<Barriers>(*t);
      w.msix_entries = f.msix.table_size;
    }
  }
  return w;
}

// --- chip -------------------------------------------------------------------------------

template <window W>
template <pci::config_access C>
result<void> chip<W>::start(pci::device<C>& dev, const function_info& found,
                            const bar_windows<W>& windows, const chip_config& config) noexcept {
  const function_info& f = found;
  const bar_windows<W>& w = windows;
  if (started_)
    return std::unexpected(error::busy);
  if (!config.valid())
    return std::unexpected(error::invalid_argument);
  // BAR1 answers only with memory decoding on; MSI-X writes and RP1's DMA need mastering.
  dev.set_command(pci::cmd::memory | pci::cmd::bus_master);
  regs::block<W> sys(w.peripherals);
  const std::uint32_t id = sys.template read<sysinfo::chip_id>().raw();
  if (id == 0xffffffffu)
    return std::unexpected(error::device_gone);
  if (id != chip_id_c0)
    return std::unexpected(error::unsupported);
  w_ = w;
  // Only a capability identify found usable is enabled, and never past its table.
  if (!f.msix_usable)
    w_.msix_entries = 0;
  else if (w_.msix_entries > f.msix.table_size)
    w_.msix_entries = f.msix.table_size;
  msix_ = f.msix;
  config_ = config;
  claims_ = {};
  line_ = {};
  for (unsigned v = 0; v < pcie_cfg::msix_cfg_count; ++v)
    mask_vector(v);
  if (w_.msix_entries != 0)
    dev.enable_msix(msix_, true);
  started_ = true;
  return {};
}

template <window W>
template <pci::config_access C>
result<void> chip<W>::stop(pci::device<C>& dev) noexcept {
  if (!started_)
    return std::unexpected(error::not_started);
  for (const std::uint32_t word : claims_)
    if (word != 0)
      return std::unexpected(error::busy);
  for (unsigned v = 0; v < pcie_cfg::msix_cfg_count; ++v)
    mask_vector(v);
  if (w_.msix_entries != 0)
    dev.enable_msix(msix_, false);
  started_ = false;
  return {};
}

template <window W>
result<peripheral<W>> chip<W>::claim(block_id block) noexcept {
  const block_id b = block;
  if (!started_)
    return std::unexpected(error::not_started);
  if (claimed(b))
    return std::unexpected(error::in_use);
  const block_info& i = info(b);
  if (bar_of(b) == peripheral_bar && std::uint64_t{i.offset} + i.bytes > w_.peripheral_bytes)
    return std::unexpected(error::bar_unassigned);
  const auto n = static_cast<unsigned>(b);
  claims_[n / 32] |= 1u << (n % 32);
  return peripheral<W>(this, b);
}

template <window W>
bool chip<W>::claimed(block_id block) const noexcept {
  const auto n = static_cast<unsigned>(block);
  return n < block_count && ((claims_[n / 32] >> (n % 32)) & 1u) != 0;
}

template <window W>
result<std::uint64_t> chip<W>::pending_sources() noexcept {
  if (!started_)
    return std::unexpected(error::not_started);
  W p = pcie();
  const std::uint32_t low = p.template read<std::uint32_t>(pcie_cfg::intstat_low);
  const std::uint32_t high = p.template read<std::uint32_t>(pcie_cfg::intstat_high);
  if (high == 0xffffffffu) // sources 61 to 63 do not exist: only a dead link sets them
    return std::unexpected(error::device_gone);
  return std::uint64_t{low} | std::uint64_t{high} << 32;
}

template <window W>
std::uint32_t chip<W>::clock_hz(clock_id clock) const noexcept {
  return clock < clock_id::none ? config_.clock_hz[static_cast<unsigned>(clock)] : 0;
}

template <window W>
void chip<W>::set_clock_hz(clock_id clock, std::uint32_t hz) noexcept {
  if (clock < clock_id::none)
    config_.clock_hz[static_cast<unsigned>(clock)] = hz;
}

template <window W>
void chip<W>::mask_vector(unsigned v) noexcept {
  pcie().template write<std::uint32_t>(pcie_cfg::msix_cfg(v), 0);
  if (v < w_.msix_entries) {
    W t = w_.msix_table;
    t.template write<std::uint32_t>(v * 16 + 12, 1); // Vector Control: masked
  }
  if (v < source_count)
    line_[v] = 0;
}

template <window W>
void chip<W>::release(block_id block) noexcept {
  const block_id b = block;
  const block_info& i = info(b);
  if (started_)
    for (unsigned k = 0; k < i.sources; ++k)
      if (line_[i.first_source + k] != 0)
        mask_vector(i.first_source + k);
  const auto n = static_cast<unsigned>(b);
  claims_[n / 32] &= ~(1u << (n % 32));
}

// --- peripheral -------------------------------------------------------------------------

template <window W>
peripheral<W>& peripheral<W>::operator=(peripheral&& other) noexcept {
  if (this != &other) {
    if (chip_)
      chip_->release(id_);
    chip_ = other.chip_;
    id_ = other.id_;
    other.chip_ = nullptr;
  }
  return *this;
}

template <window W>
peripheral<W>::~peripheral() {
  if (chip_)
    chip_->release(id_);
}

template <window W>
W peripheral<W>::registers() const noexcept {
  return bar_of(id_) == sram_bar ? chip_->w_.sram : chip_->w_.peripherals.at(info(id_).offset);
}

template <window W>
std::optional<W> peripheral<W>::atomic(alias kind) const noexcept {
  if (!info(id_).atomic)
    return std::nullopt;
  return registers().at(static_cast<std::uint32_t>(kind) * 0x1000);
}

template <window W>
std::uint32_t peripheral<W>::clock_hz() const noexcept {
  return chip_->clock_hz(info(id_).clock);
}

template <window W>
template <class Lines>
result<void> peripheral<W>::route(unsigned nth, const Lines& lines, unsigned line) noexcept {
  const unsigned k = nth;
  if (k >= sources())
    return std::unexpected(error::invalid_argument);
  chip<W>& c = *chip_;
  if (c.w_.msix_entries == 0)
    return std::unexpected(error::no_msi);
  const unsigned v = info(id_).first_source + k;
  if (v >= c.w_.msix_entries || line >= lines.lines() || line >= 0xff)
    return std::unexpected(error::no_vector);
  const machine::msi_message m = lines.message_for(line);
  if (m.address.value == 0)
    return std::unexpected(error::no_msi);
  c.mask_vector(v); // disabled while the entry changes
  W t = c.w_.msix_table;
  t.template write<std::uint32_t>(v * 16 + 0, static_cast<std::uint32_t>(m.address.value));
  t.template write<std::uint32_t>(v * 16 + 4, static_cast<std::uint32_t>(m.address.value >> 32));
  t.template write<std::uint32_t>(v * 16 + 8, m.data);
  t.template write<std::uint32_t>(v * 16 + 12, 0);
  // A level source also writes IACK, so no mask left from an earlier routing holds it: a
  // source already high sends its MSI now.
  const std::uint32_t cfg =
      edge_source(v) ? pcie_cfg::enable : pcie_cfg::enable | pcie_cfg::iack_en | pcie_cfg::iack;
  c.pcie().template write<std::uint32_t>(pcie_cfg::msix_cfg(v), cfg);
  c.line_[v] = static_cast<std::uint8_t>(line + 1);
  return {};
}

template <window W>
void peripheral<W>::unroute(unsigned nth) noexcept {
  if (nth < sources() && chip_->line_[info(id_).first_source + nth] != 0)
    chip_->mask_vector(info(id_).first_source + nth);
}

template <window W>
std::optional<unsigned> peripheral<W>::line(unsigned nth) const noexcept {
  if (nth >= sources())
    return std::nullopt;
  const std::uint8_t routed = chip_->line_[info(id_).first_source + nth];
  return routed ? std::optional<unsigned>(routed - 1u) : std::nullopt;
}

template <window W>
void peripheral<W>::acknowledge(unsigned nth) noexcept {
  if (nth >= sources())
    return;
  const unsigned v = info(id_).first_source + nth;
  if (chip_->line_[v] == 0 || edge_source(v))
    return;
  chip_->pcie().template write<std::uint32_t>(
      pcie_cfg::msix_cfg(v), pcie_cfg::enable | pcie_cfg::iack_en | pcie_cfg::iack);
}

template <window W>
result<bool> peripheral<W>::pending(unsigned nth) noexcept {
  if (nth >= sources())
    return std::unexpected(error::invalid_argument);
  const auto all = chip_->pending_sources();
  if (!all)
    return std::unexpected(all.error());
  return ((*all >> (info(id_).first_source + nth)) & 1u) != 0;
}

// --- firmware_wait ----------------------------------------------------------------------

template <pci::config_access C>
std::optional<std::uint64_t> firmware_wait<C>::poll(std::uint64_t now_us) noexcept {
  if (outcome_)
    return std::nullopt;
  const std::uint16_t vendor = dev_.vendor();
  if (vendor != 0xffff && vendor != 0x0001) {
    if (vendor != vendor_id || dev_.device_id() != device_id) {
      outcome_ = std::unexpected(error::not_rp1);
      return std::nullopt;
    }
    if (const pci::bar b = dev_.read_bar(peripheral_bar);
        b.present() && b.size > bar1_uninitialised_max) {
      outcome_ = result<void>{};
      return std::nullopt;
    }
  }
  if (now_us - start_ >= t_.bound_us) {
    outcome_ =
        std::unexpected(vendor == 0xffff || vendor == 0x0001 ? error::device_gone : error::timeout);
    return std::nullopt;
  }
  return now_us + t_.poll_us;
}

} // namespace vtr::rp1
