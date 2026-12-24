// The bodies of what devicetree.hpp declares for references between nodes: interrupts,
// through their controllers and nexuses, and clocks. Included by it, at its end.
#pragma once

#include <vtr/devicetree/devicetree.hpp>

namespace vtr::devicetree {

inline std::optional<blob::specifier> blob::reference(const property& list,
                                                      std::string_view count_name,
                                                      std::uint32_t without,
                                                      std::size_t i) const noexcept {
  for (std::size_t at = 0;; --i) {
    const auto ph = list.cell(at++);
    if (!ph || (*ph == 0 && i == 0))
      return std::nullopt;
    if (*ph == 0)
      continue;
    const auto provider = by_phandle(*ph);
    if (!provider)
      return std::nullopt;
    const auto count = provider->find(count_name);
    const std::uint32_t c = count ? count->cell(0).value_or(no_cells) : without;
    if (c > 4 || at + c > list.cells())
      return std::nullopt;
    if (i == 0)
      return cells_of(*provider, list, at, c);
    at += c;
  }
}

inline std::optional<node> blob::interrupt_parent(const node& n) const noexcept {
  std::array<node, max_depth> path; // from the root down
  std::optional<node> from = n;
  for (unsigned hop = 0; from && hop < max_depth; ++hop) {
    std::size_t at = lineage(*from, path);
    from.reset();
    while (at-- > 0) {
      if (const auto p = path[at].find("interrupt-parent")) {
        from = by_phandle(p->cell(0).value_or(0));
        break;
      }
      if (at > 0 && path[at - 1].find("#interrupt-cells"))
        return path[at - 1];
    }
    if (from && from->find("#interrupt-cells"))
      return from;
  }
  return std::nullopt;
}

inline std::optional<blob::specifier> blob::interrupt(const node& n, std::size_t i) const noexcept {
  std::optional<specifier> s;
  if (const auto extended = n.find("interrupts-extended")) {
    s = reference(*extended, "#interrupt-cells", no_cells, i);
  } else if (const auto p = n.find("interrupts")) {
    if (const auto ctl = interrupt_parent(n)) {
      const std::uint32_t c = ctl->find("#interrupt-cells")->cell(0).value_or(no_cells);
      if (c != 0 && c <= 4 && i < p->cells() / c)
        s = cells_of(*ctl, *p, i * c, c);
    }
  }
  if (!s || s->count == 0)
    return std::nullopt;
  if (!s->provider.find("interrupt-map"))
    return s;
  const auto ac = s->provider.find("#address-cells");
  const std::uint32_t nac = ac ? ac->cell(0).value_or(no_cells) : 0;
  std::array<std::uint32_t, 3> unit{};
  if (nac > unit.size())
    return std::nullopt;
  if (const auto reg = n.find("reg"))
    for (std::uint32_t k = 0; k < nac; ++k)
      unit[k] = reg->cell(k).value_or(0);
  s = map_interrupt(s->provider, std::span(unit).first(nac), std::span(s->cells).first(s->count));
  if (s && s->provider.find("interrupt-map"))
    return std::nullopt;
  return s;
}

inline std::optional<blob::specifier>
blob::map_interrupt(const node& nexus, std::span<const std::uint32_t> unit,
                    std::span<const std::uint32_t> irq) const noexcept {
  const auto map = nexus.find("interrupt-map");
  const auto ic = nexus.find("#interrupt-cells");
  const auto ac = nexus.find("#address-cells");
  const std::uint32_t nac = ac ? ac->cell(0).value_or(99) : 0;
  const std::uint32_t nic = ic ? ic->cell(0).value_or(99) : 99;
  if (!map || nac > 3 || nic == 0 || nic > 4 || unit.size() != nac || irq.size() != nic)
    return std::nullopt;
  const auto mask = nexus.find("interrupt-map-mask");
  const std::size_t child = std::size_t{nac} + nic;
  std::uint32_t want[7];
  for (std::size_t k = 0; k < child; ++k) {
    const std::uint32_t m = mask ? mask->cell(k).value_or(0xffffffffu) : 0xffffffffu;
    want[k] = (k < nac ? unit[k] : irq[k - nac]) & m;
  }
  for (std::size_t at = 0; at + child < map->cells();) {
    bool match = true;
    for (std::size_t k = 0; k < child; ++k) {
      const std::uint32_t m = mask ? mask->cell(k).value_or(0xffffffffu) : 0xffffffffu;
      match = match && (*map->cell(at + k) & m) == want[k];
    }
    const auto parent = by_phandle(*map->cell(at + child));
    if (!parent)
      return std::nullopt;
    const auto pa = parent->find("#address-cells");
    const auto pi = parent->find("#interrupt-cells");
    const std::uint32_t pac = pa ? pa->cell(0).value_or(99) : 0;
    const std::uint32_t pic = pi ? pi->cell(0).value_or(99) : 99;
    if (pac > 3 || pic == 0 || pic > 4)
      return std::nullopt;
    const std::size_t spec = at + child + 1 + pac;
    if (spec + pic > map->cells())
      return std::nullopt;
    if (match)
      return cells_of(*parent, *map, spec, pic);
    at = spec + pic;
  }
  return std::nullopt;
}

inline std::optional<std::uint64_t> blob::clock_rate(const node& n, std::size_t i) const noexcept {
  std::uint64_t times = 1, over = 1;
  auto s = clock(n, i);
  for (unsigned hop = 0; s && hop < max_depth; ++hop) {
    const node& from = s->provider;
    if (from.compatible("fixed-factor-clock")) {
      const auto mult = from.find("clock-mult"), div = from.find("clock-div");
      if (!mult || !div || __builtin_mul_overflow(times, mult->cell(0).value_or(0), &times) ||
          __builtin_mul_overflow(over, div->cell(0).value_or(0), &over) || over == 0)
        return std::nullopt;
    } else if (!from.compatible("gpio-gate-clock") && !from.compatible("brcm,bcm2835-aux")) {
      const auto f = from.find("clock-frequency");
      if (!f || s->count != 0)
        return std::nullopt;
      auto rate = f->number(0, f->cells() == 2 ? 2 : 1);
      if (!rate || __builtin_mul_overflow(*rate, times, &*rate))
        return std::nullopt;
      return *rate / over;
    }
    s = clock(s->provider, 0);
  }
  return std::nullopt;
}

} // namespace vtr::devicetree
