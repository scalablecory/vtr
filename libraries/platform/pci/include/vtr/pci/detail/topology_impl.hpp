// The bodies of topology.hpp's functions. Their declarations and contracts are in
// `../topology.hpp`, which includes this file at its end; included first, it includes
// topology.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/pci/topology.hpp> // IWYU pragma: keep

namespace vtr::pci {

[[nodiscard]] constexpr resources resources_of(const host_bridge& b, std::uint8_t first_bus,
                                               std::uint8_t last_bus) noexcept {
  constexpr std::uint64_t four_gib = std::uint64_t{1} << 32;
  resources r;
  r.first_bus = first_bus;
  r.last_bus = last_bus < first_bus ? first_bus : last_bus;
  for (std::size_t i = 0; i < b.windows(); ++i) {
    const auto w = b.at(i);
    aperture a{w.from.value, w.size};
    switch (b.kind(i)) {
    case window_kind::io:
      if (r.io.size == 0)
        r.io = a;
      break;
    case window_kind::memory:
      if (a.base >= four_gib)
        break;
      if (a.end() > four_gib)
        a.size = four_gib - a.base;
      if (a.size > r.memory.size)
        r.memory = a;
      break;
    case window_kind::memory64:
      if (a.size > r.prefetchable.size)
        r.prefetchable = a;
      break;
    }
  }
  return r;
}

} // namespace vtr::pci

namespace vtr::pci {

namespace detail {

constexpr std::uint64_t round_up(std::uint64_t v, std::uint64_t a) noexcept {
  return v > saturated - (a - 1) ? saturated : (v + a - 1) & ~(a - 1);
}

constexpr std::uint64_t add_sat(std::uint64_t a, std::uint64_t b) noexcept {
  return a > saturated - b ? saturated : a + b;
}

template <config_access C>
void set_buses(device<C>& f, unsigned primary, unsigned secondary, unsigned subordinate) noexcept {
  const std::uint32_t d = f.read32(reg::primary_bus);
  f.write32(reg::primary_bus, (d & 0xff000000u) | (subordinate & 0xffu) << 16 |
                                  (secondary & 0xffu) << 8 | (primary & 0xffu));
}

} // namespace detail

} // namespace vtr::pci

namespace vtr::pci {

template <config_access C>
void topology_view::program(C& c, std::size_t i) const noexcept {
  if (i >= count_)
    return;
  const node& self = nodes_[i];
  device<C> f(c, self.addr);
  for (unsigned b = 0; b < 6; ++b) {
    const resource& r = self.bar[b];
    if (!r.present() || !r.assigned)
      continue;
    const unsigned off = reg::bar0 + 4 * b;
    f.write32(off, static_cast<std::uint32_t>(r.base));
    if (r.is64)
      f.write32(off + 4, static_cast<std::uint32_t>(r.base >> 32));
  }
  if (!self.bridge())
    return;
  detail::set_buses(f, self.addr.bus, self.secondary, self.subordinate);
  std::uint16_t command = cmd::bus_master;
  // I/O: base and limit bits 15:12 in one byte each (3.2.5.6). The dword's upper half is
  // the secondary status, write-1-to-clear: written as zero.
  const resource& io = self.window[0];
  if (io.present() && io.assigned) {
    const std::uint64_t last = io.base + io.size - 1;
    f.write32(reg::io_base,
              static_cast<std::uint32_t>(((last >> 8) & 0xf0) << 8 | ((io.base >> 8) & 0xf0)));
    if (self.io32)
      f.write32(reg::io_base_upper,
                static_cast<std::uint32_t>((last >> 16) << 16 | ((io.base >> 16) & 0xffff)));
    command |= cmd::io;
  } else if (self.io_window) {
    f.write32(reg::io_base, 0x00f0); // base above limit: closed
    if (self.io32)
      f.write32(reg::io_base_upper, 0);
  }
  // Memory: bits 31:20 of base and limit (3.2.5.8).
  const resource& mem = self.window[1];
  if (mem.present() && mem.assigned) {
    const std::uint64_t last = mem.base + mem.size - 1;
    f.write32(reg::memory_base, static_cast<std::uint32_t>(((last >> 16) & 0xfff0) << 16 |
                                                           ((mem.base >> 16) & 0xfff0)));
    command |= cmd::memory;
  } else {
    f.write32(reg::memory_base, 0x0000fff0);
  }
  // Prefetchable memory: as memory, with bits 63:32 in the upper registers (3.2.5.9).
  const resource& pf = self.window[2];
  if (pf.present() && pf.assigned) {
    const std::uint64_t last = pf.base + pf.size - 1;
    f.write32(reg::prefetch_base, static_cast<std::uint32_t>(((last >> 16) & 0xfff0) << 16 |
                                                             ((pf.base >> 16) & 0xfff0)));
    if (self.prefetch64) {
      f.write32(reg::prefetch_base_upper, static_cast<std::uint32_t>(pf.base >> 32));
      f.write32(reg::prefetch_limit_upper, static_cast<std::uint32_t>(last >> 32));
    }
    command |= cmd::memory;
  } else if (self.prefetch_window) {
    f.write32(reg::prefetch_base, 0x0000fff0);
    if (self.prefetch64) {
      f.write32(reg::prefetch_base_upper, 0);
      f.write32(reg::prefetch_limit_upper, 0);
    }
  }
  f.set_command(command);
}

template <config_access C>
unsigned topology_view::restore(C& c, std::size_t i) const noexcept {
  unsigned missing = 0;
  for (std::size_t j = i; j < count_; ++j) {
    if (j != i && !below(j, i))
      continue;
    if (absent(device<C>(c, nodes_[j].addr).vendor()))
      ++missing;
    else
      program(c, j);
  }
  return missing;
}

namespace detail {
// The root bus function that bridge i lies behind (i itself on the root bus).
inline address root_of(const topology_view& found, std::size_t i) noexcept {
  while (found[i].parent != node::none)
    i = found[i].parent;
  return found[i].addr;
}
} // namespace detail

template <config_access C>
subtree_restore<C>::subtree_restore(C& access, const topology_view& found, std::size_t bridge,
                                    std::uint64_t now_us, reset_timing timing) noexcept
    : c_(access), found_(found), bridge_(bridge), timing_(timing),
      retries_(device<C>(access, detail::root_of(found, bridge))), start_(now_us) {}

template <config_access C>
template <class F>
bool subtree_restore<C>::each_here(F&& f) const noexcept {
  bool any = false;
  for (std::size_t i = bridge_; i < found_.size(); ++i) {
    std::size_t up = i;
    unsigned steps = 0;
    for (; steps < level_ && found_[up].parent != node::none; ++steps)
      up = found_[up].parent;
    if (steps != level_ || up != bridge_)
      continue;
    any = true;
    f(i);
  }
  return any;
}

template <config_access C>
std::optional<std::uint64_t> subtree_restore<C>::poll(std::uint64_t now_us) noexcept {
  if (phase_ == phase::ready) {
    bool wait = false;
    if (now_us - start_ < timing_.ready_us)
      each_here([&](std::size_t i) {
        wait = wait || (!answers(i) && (level_ == 0 || answers(found_[i].parent)));
      });
    if (wait)
      return now_us + timing_.poll_us;
    each_here([&](std::size_t i) {
      if (answers(i))
        found_.program(c_, i);
      else
        ++missing_;
    });
    ++level_;
    start_ = at_ = now_us;
    phase_ = phase::link;
  }
  if (phase_ == phase::link) {
    // Below the bridge that was reset, the reset itself has waited.
    bool down = false;
    std::uint32_t settle = 0;
    const bool any = each_here([&](std::size_t i) {
      const device<C> up(c_, found_[found_[i].parent].addr);
      if (level_ == 1 || absent(up.vendor()))
        return;
      const auto p = read_pcie(up);
      if (p && p->type == port_type::upstream_port)
        return; // the bus inside a switch: its ports are there with it
      const std::uint32_t needs =
          p && p->downstream() ? timing_.settle_us : timing_.conventional_settle_us;
      settle = needs > settle ? needs : settle;
      const auto link = read_link(up);
      down = down || (p && p->downstream() && link && link->active_reporting && !link->active);
    });
    if (!any) {
      phase_ = phase::finished;
      retries_.put_back();
      return std::nullopt;
    }
    if (down && now_us - start_ < timing_.link_us)
      return now_us + timing_.poll_us;
    at_ = now_us + settle;
    phase_ = phase::settling;
  }
  if (phase_ == phase::settling) {
    if (now_us >= at_) {
      phase_ = phase::ready;
      start_ = now_us;
    }
    return at_;
  }
  return std::nullopt;
}

template <config_access C, class Now, class Sleep>
unsigned restore_subtree(C& access, const topology_view& found, std::size_t bridge, Now&& now,
                         Sleep&& sleep, reset_timing timing) noexcept {
  subtree_restore<C> restoring(access, found, bridge, now(), timing);
  while (const auto next = restoring.poll(now())) {
    const std::uint64_t at = now();
    if (*next > at)
      sleep(*next - at);
  }
  return restoring.missing();
}

template <config_access C>
assign_result assigner<C>::run() noexcept {
  t_.count_ = 0;
  next_bus_ = unsigned{r_.first_bus} + 1;
  scan(r_.first_bus, node::none, false, r_.prefetchable.size != 0, 0);
  res_.last_bus = static_cast<std::uint8_t>(next_bus_ - 1);
  size_windows();
  place();
  for (std::size_t i = 0; i < t_.count_; ++i)
    t_.program(c_, i);
  return res_;
}

template <config_access C>
void assigner<C>::scan(unsigned bus, std::uint16_t parent, bool one_device, bool pref_ok,
                       unsigned depth) noexcept {
  const std::size_t first = t_.count_;
  const unsigned devices = one_device ? 1 : 32;
  for (unsigned d = 0; d < devices; ++d) {
    device<C> f0(c_, {static_cast<std::uint8_t>(bus), static_cast<std::uint8_t>(d), 0});
    if (absent(f0.vendor()))
      continue;
    const unsigned functions = f0.multifunction() ? 8 : 1;
    for (unsigned fn = 0; fn < functions; ++fn)
      record({static_cast<std::uint8_t>(bus), static_cast<std::uint8_t>(d),
              static_cast<std::uint8_t>(fn)},
             parent, pref_ok);
  }
  const std::size_t last = t_.count_;
  for (std::size_t i = first; i < last; ++i) {
    node& x = t_.nodes_[i];
    if (!x.bridge())
      continue;
    if (depth + 1 >= detail::max_bridge_depth || next_bus_ > r_.last_bus) {
      ++res_.bus_overflow; // closed: its bus numbers stay 0, nothing below is reached
      continue;
    }
    const unsigned sec = next_bus_++;
    device<C> f(c_, x.addr);
    // Subordinate at the last bus while scanning below, so that every bus number the
    // scan gives out is routed through it; then the highest one it gave out.
    detail::set_buses(f, bus, sec, r_.last_bus);
    x.prefetch_below =
        pref_ok && x.prefetch_window && (x.prefetch64 || r_.prefetchable.end() <= detail::four_gib);
    const bool downstream =
        x.pcie_cap && (x.type == port_type::root_port || x.type == port_type::downstream_port);
    scan(sec, static_cast<std::uint16_t>(i), downstream, x.prefetch_below, depth + 1);
    x.secondary = static_cast<std::uint8_t>(sec);
    x.subordinate = static_cast<std::uint8_t>(next_bus_ - 1);
    detail::set_buses(f, bus, sec, x.subordinate);
  }
}

template <config_access C>
void assigner<C>::record(address a, std::uint16_t parent, bool pref_ok) noexcept {
  device<C> f(c_, a);
  const std::uint16_t vendor = f.vendor();
  if (absent(vendor))
    return;
  f.write16(reg::command, static_cast<std::uint16_t>(f.read16(reg::command) &
                                                     ~(cmd::io | cmd::memory | cmd::bus_master)));
  const std::uint8_t header = f.header_type();
  if (header == 1)
    detail::set_buses(f, 0, 0, 0);
  if (t_.count_ == t_.cap_) {
    ++res_.dropped;
    return;
  }
  node& found = t_.nodes_[t_.count_++];
  found = node{};
  found.addr = a;
  found.parent = parent;
  found.vendor = vendor;
  found.device_id = f.device_id();
  found.class_code = f.read32(reg::revision) >> 8;
  found.header = header;
  const std::uint8_t pin = f.read8(reg::interrupt_pin);
  found.pin = pin >= 1 && pin <= 4 ? pin : 0;
  if (const auto p = read_pcie(f)) {
    found.pcie_cap = p->cap_offset;
    found.type = p->type;
  }
  ++res_.functions;
  for (unsigned i = 0; i < f.bar_count(); ++i) {
    const bar b = f.read_bar(i);
    if (!b.present())
      continue;
    resource& r = found.bar[i];
    r.size = r.align = b.size;
    r.is64 = b.is64;
    r.kind = !b.memory                             ? space::io
             : b.prefetchable && b.is64 && pref_ok ? space::prefetchable
                                                   : space::memory;
    if (b.is64)
      ++i; // its upper half
  }
  if (header != 1)
    return;
  ++res_.bridges;
  // A window is implemented when its base register keeps a value written to it (3.2.5.6,
  // 3.2.5.9); the low nibble says whether it is 32-bit I/O or 64-bit memory.
  std::uint32_t io = f.read32(reg::io_base) & 0xffff;
  if (io == 0) {
    f.write32(reg::io_base, 0xf0f0);
    io = f.read32(reg::io_base) & 0xffff;
    f.write32(reg::io_base, 0);
  }
  found.io_window = io != 0;
  found.io32 = (io & 0xf) == 1;
  std::uint32_t pf = f.read32(reg::prefetch_base);
  if (pf == 0) {
    f.write32(reg::prefetch_base, 0xfff0fff0u);
    pf = f.read32(reg::prefetch_base);
    f.write32(reg::prefetch_base, 0);
  }
  found.prefetch_window = pf != 0;
  found.prefetch64 = (pf & 0xf) == 1;
}

template <config_access C>
template <class F>
void assigner<C>::each_item(std::uint16_t parent, space k, F&& f) noexcept {
  const std::size_t from = parent == node::none ? 0 : std::size_t{parent} + 1;
  for (std::size_t j = from; j < t_.count_; ++j) {
    node& x = t_.nodes_[j];
    if (x.parent != parent)
      continue;
    for (auto& b : x.bar)
      if (b.present() && b.kind == k)
        f(b, true);
    if (x.bridge() && x.window[static_cast<unsigned>(k)].present())
      f(x.window[static_cast<unsigned>(k)], false);
  }
}

template <config_access C>
std::uint64_t assigner<C>::pack(std::uint16_t parent, space k, std::uint64_t base,
                                std::uint64_t limit, bool commit) noexcept {
  std::uint64_t aligns = 0; // bit n: an item aligned to 2^n
  each_item(parent, k, [&](resource& r, bool) { aligns |= r.align; });
  std::uint64_t at = base;
  while (aligns) {
    const std::uint64_t a = std::uint64_t{1} << (63 - __builtin_clzll(aligns));
    aligns &= ~a;
    each_item(parent, k, [&](resource& r, bool is_bar) {
      if (r.align != a)
        return;
      const std::uint64_t start = detail::round_up(at, a);
      const std::uint64_t end = detail::add_sat(start, r.size);
      if (!commit) {
        at = end;
        return;
      }
      if (start == detail::saturated || end == detail::saturated || end > limit) {
        r.assigned = false;
        if (is_bar)
          ++res_.unassigned;
        return;
      }
      r.base = start;
      r.assigned = true;
      at = end;
    });
  }
  return at;
}

template <config_access C>
void assigner<C>::size_windows() noexcept {
  for (std::size_t i = t_.count_; i-- > 0;) {
    node& x = t_.nodes_[i];
    if (!x.bridge())
      continue;
    for (unsigned s = 0; s < space_count; ++s) {
      const space k = static_cast<space>(s);
      resource& w = x.window[s];
      w = resource{};
      w.kind = k;
      if ((k == space::io && !x.io_window) || (k == space::prefetchable && !x.prefetch_below))
        continue; // not implemented: the BARs below that need it get no address
      std::uint64_t align = detail::granule[s];
      each_item(static_cast<std::uint16_t>(i), k, [&](resource& r, bool) {
        if (r.align > align)
          align = r.align;
      });
      const std::uint64_t extent = pack(static_cast<std::uint16_t>(i), k, 0, 0, false);
      if (extent == 0)
        continue; // nothing below: closed
      w.size = detail::round_up(extent, detail::granule[s]);
      w.align = align;
    }
  }
}

template <config_access C>
void assigner<C>::place() noexcept {
  std::uint64_t lo[space_count], hi[space_count];
  const aperture* ap[space_count] = {&r_.io, &r_.memory, &r_.prefetchable};
  for (unsigned s = 0; s < space_count; ++s) {
    lo[s] = ap[s]->base;
    hi[s] = ap[s]->size ? ap[s]->end() : ap[s]->base;
  }
  lo[0] = lo[0] < 0x1000 ? 0x1000 : lo[0];
  hi[0] = hi[0] > 0x10000 ? 0x10000 : hi[0];
  hi[1] = hi[1] > detail::four_gib ? detail::four_gib : hi[1];
  for (unsigned s = 0; s < space_count; ++s)
    pack(node::none, static_cast<space>(s), lo[s], hi[s] > lo[s] ? hi[s] : lo[s], true);
  for (std::size_t i = 0; i < t_.count_; ++i) {
    node& x = t_.nodes_[i];
    if (!x.bridge())
      continue;
    // One bit of the command register turns on a bridge's windows and its own BARs, for
    // I/O and for memory: with a BAR of its own left out, the windows stay closed too.
    bool io_off = false, memory_off = false;
    for (const auto& b : x.bar)
      if (b.present() && !b.assigned)
        (b.kind == space::io ? io_off : memory_off) = true;
    for (unsigned s = 0; s < space_count; ++s) {
      resource& w = x.window[s];
      if (static_cast<space>(s) == space::io ? io_off : memory_off)
        w.assigned = false;
      const bool open = w.present() && w.assigned;
      pack(static_cast<std::uint16_t>(i), static_cast<space>(s), open ? w.base : 0,
           open ? w.base + w.size : 0, true);
    }
  }
}

template <config_access C>
assign_result assign(C& c, const resources& r, topology_view& t) noexcept {
  return assigner<C>(c, r, t).run();
}

} // namespace vtr::pci
