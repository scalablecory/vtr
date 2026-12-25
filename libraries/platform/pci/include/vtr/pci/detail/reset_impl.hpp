// The bodies of reset.hpp's functions. Their declarations and contracts are in `../reset.hpp`,
// which includes this file at its end.
#pragma once

#include <vtr/pci/reset.hpp> // IWYU pragma: keep

namespace vtr::pci {

namespace detail {

// Whether only device 0 can be on the bus below `bridge`: it is a downstream port.
template <config_access C>
bool leads_to_one(const device<C>& bridge) noexcept {
  const auto p = read_pcie(bridge);
  return p && p->downstream();
}

// The function on `bus` that is a bridge with a secondary bus `below` it, up to `target` and
// not past it. All of them: the first; a machine whose numbers overlap has no right answer.
template <config_access C>
std::optional<device<C>> bridge_towards(C& access, std::uint8_t bus, std::uint8_t target) noexcept {
  for (std::uint8_t d = 0; d < 32; ++d) {
    const device<C> first(access, {bus, d, 0});
    if (absent(first.vendor()))
      continue;
    const std::uint8_t functions = first.multifunction() ? 8 : 1;
    for (std::uint8_t f = 0; f < functions; ++f) {
      const device<C> found(access, {bus, d, f});
      if (absent(found.vendor()))
        continue;
      if (const auto buses = found.bridge(); buses && buses->secondary > bus &&
                                             buses->secondary <= target &&
                                             target <= buses->subordinate)
        return found;
    }
  }
  return std::nullopt;
}

// Offsets inside the PCI Express capability that pcie_reg does not have (PCI Express 6.0, 7.5.3).
inline constexpr unsigned device_control_2 = 0x28;
// Link Status: Link Bandwidth Management Status and Link Autonomous Bandwidth Status.
inline constexpr std::uint16_t link_status_w1c = 0xc000;

} // namespace detail

template <config_access C>
std::optional<device<C>> port_above(const device<C>& function, std::uint8_t first_bus) noexcept {
  const std::uint8_t target = function.addr().bus;
  std::optional<device<C>> port;
  // Each step goes to a higher bus, so this ends.
  for (std::uint8_t bus = first_bus; bus < target;) {
    port = detail::bridge_towards(function.config(), bus, target);
    if (!port)
      return std::nullopt;
    bus = port->bridge()->secondary;
  }
  return port;
}

template <config_access C>
bool saved_functions::save_bus(C& access, std::size_t bridge) noexcept {
  const std::uint8_t bus = static_cast<std::uint8_t>(places_[bridge].words[6] >> 8);
  const device<C> above(access, places_[bridge].addr);
  const std::uint8_t devices = detail::leads_to_one(above) ? 1 : 32;
  for (std::uint8_t d = 0; d < devices; ++d) {
    std::uint8_t functions = 1;
    for (std::uint8_t f = 0; f < functions; ++f) {
      const device<C> found(access, {bus, d, f});
      if (absent(found.vendor()))
        continue; // without a function 0 there is no device
      if (f == 0 && found.multifunction())
        functions = 8;
      if (count_ == places_.size() || count_ == node::none)
        return false;
      saved_function& kept = places_[count_++];
      kept = {.addr = found.addr(),
              .parent = static_cast<std::uint16_t>(bridge),
              .header = found.header_type()};
      for (unsigned i = 0; i < 16; ++i)
        kept.words[i] = found.read32(4 * i);
      if (const auto p = read_pcie(found)) {
        kept.pcie = p->cap_offset;
        kept.device_control = found.read16(p->cap_offset + pcie_reg::device_control);
        if (p->has_link())
          kept.link_control = found.read16(p->cap_offset + pcie_reg::link_control);
        if (p->version >= 2)
          kept.device_control_2 = found.read16(p->cap_offset + detail::device_control_2);
      }
      if (const auto m = found.msi()) {
        kept.msi = m->cap_offset;
        for (unsigned i = 0; i < 6; ++i)
          kept.message[i] = found.read32(m->cap_offset + 4 * i);
      }
      if (const auto m = found.msix()) {
        kept.msix = m->cap_offset;
        kept.msix_control = found.read16(m->cap_offset + 2u);
      }
    }
  }
  return true;
}

template <config_access C>
bool saved_functions::save(const device<C>& port) noexcept {
  count_ = 0;
  if (places_.empty() || absent(port.vendor()) || !port.bridge())
    return false;
  places_[0] = {.addr = port.addr(), .header = 1};
  places_[0].words[6] = port.read32(reg::primary_bus);
  count_ = 1;
  root_ = port.addr();
  for (std::optional<device<C>> up = port_above(port); up; up = port_above(*up))
    root_ = up->addr();

  detail::bus_set seen; // a bus that two bridges name is read once
  for (std::size_t i = 0; i < count_; ++i) {
    if (places_[i].header != 1)
      continue;
    const std::uint8_t below = static_cast<std::uint8_t>(places_[i].words[6] >> 8);
    if (below <= places_[i].addr.bus || !seen.insert(below))
      continue;
    if (!save_bus(port.config(), i)) {
      count_ = 0;
      return false;
    }
  }
  return true;
}

template <config_access C>
bool saved_functions::program(C& access, std::size_t index) const noexcept {
  if (index == 0)
    return true;
  const saved_function& kept = places_[index];
  device<C> f(access, kept.addr);
  if (f.read32(reg::vendor_id) != kept.words[0])
    return false;
  const bool bridge = kept.header == 1;
  // Cache line size and latency timer; not the self test in the upper byte.
  f.write32(0x0c, kept.words[3] & 0x00ff'ffff);
  const unsigned bars = bridge ? 2 : kept.header == 0 ? 6 : 0;
  for (unsigned b = 0; b < bars; ++b)
    f.write32(reg::bar0 + 4 * b, kept.words[4 + b]);
  if (bridge) {
    f.write32(reg::primary_bus, kept.words[6]);
    f.write32(reg::io_base, kept.words[7] & 0xffff); // the secondary status is not written
    for (unsigned at = reg::memory_base; at <= reg::io_base_upper; at += 4)
      f.write32(at, kept.words[at / 4]);
    f.write32(0x38, kept.words[14]); // the expansion ROM's address
  } else if (kept.header == 0) {
    f.write32(0x30, kept.words[12]);
  }
  // The interrupt line, and a bridge's control register: one that held a reset ends it.
  f.write32(reg::interrupt_line,
            kept.words[15] & ~(bridge ? std::uint32_t{bridge_ctl::secondary_reset} << 16 : 0u));

  if (kept.pcie != 0) {
    const auto p = read_pcie(f);
    f.write16(kept.pcie + pcie_reg::device_control, kept.device_control, 0xf);
    if (p && p->has_link())
      f.write16(kept.pcie + pcie_reg::link_control, kept.link_control, detail::link_status_w1c);
    if (p && p->version >= 2)
      f.write16(kept.pcie + detail::device_control_2, kept.device_control_2, 0xffff);
  }
  if (kept.msi != 0) {
    const std::uint32_t control = kept.message[0] >> 16;
    const bool wide = control & (1u << 7), masks = control & (1u << 8);
    const unsigned last = 2 + (wide ? 1 : 0) + (masks ? 1 : 0); // the last word that is written
    for (unsigned word = 1; word <= last; ++word)
      f.write32(kept.msi + 4 * word, kept.message[word]);
    f.write16(kept.msi + 2u, static_cast<std::uint16_t>(control)); // on again, if it was
  }
  if (kept.msix != 0)
    f.write16(kept.msix + 2u, kept.msix_control);
  f.write16(reg::command, static_cast<std::uint16_t>(kept.words[1]));
  return true;
}

template <config_access C, class Now, class Sleep>
reset_report reset_below(device<C> port, std::span<saved_function> storage, Now&& now,
                         Sleep&& sleep, reset_timing timing) noexcept {
  reset_report report;
  if (absent(port.vendor()) || !port.bridge())
    return report;
  saved_functions saved(storage);
  if (!saved.save(port)) {
    report.state = reset_state::no_room;
    return report;
  }
  report.functions = saved.functions();
  for (std::size_t i = 1; i < saved.size(); ++i)
    report.empty_tables += saved[i].msix != 0 && (saved[i].msix_control & 0x8000) != 0;
  const std::uint64_t start = now();
  subtree_reset<C> resetting(port.config(), saved, start, timing);
  while (const auto next = resetting.poll(now())) {
    const std::uint64_t at = now();
    if (*next > at)
      sleep(*next - at);
  }
  report.state = resetting.state();
  report.missing = resetting.missing();
  report.took_us = now() - start;
  return report;
}

} // namespace vtr::pci
