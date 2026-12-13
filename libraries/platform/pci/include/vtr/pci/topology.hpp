// Enumeration with resource assignment: numbers every bus below a host bridge depth first
// through bridges and root ports, sizes every BAR and bridge window, places them in the
// host bridge's apertures (largest alignment first, each bridge's window covering its
// children) and programs them, recording what it found in a fixed-capacity topology.
// The topology then answers what drivers and platforms ask of it: where a function's
// BARs are, which root-bus function and pin its INTx leaves through (the swizzle through
// every bridge), and how to program a subtree again after a secondary bus reset. No
// allocation; every loop is bounded by the topology's capacity, 256 buses and 32 bridge
// levels. Decision 0090.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/pcie.hpp>

namespace vtr::pci {

// What a BAR or bridge window decodes: I/O space, non-prefetchable memory (below 4 GiB,
// as every bridge's memory window is), or prefetchable memory (a 64-bit window).
enum class space : std::uint8_t { io = 0, memory = 1, prefetchable = 2 };
inline constexpr unsigned space_count = 3;

// [base, base + size) of bus addresses (I/O space for io); size 0: none.
struct aperture {
  std::uint64_t base = 0, size = 0;
  // One past the last address, saturated at 2^64 - 1.
  [[nodiscard]] constexpr std::uint64_t end() const noexcept {
    return size > ~std::uint64_t{0} - base ? ~std::uint64_t{0} : base + size;
  }
};

// What a host bridge gives enumeration to hand out: bus numbers first_bus (its root bus)
// to last_bus, and an aperture of each space. I/O is placed from 0x1000 up and below
// 64 KiB (port 0 to 0xfff is legacy decoding's, and 16-bit I/O windows end at 64 KiB);
// non-prefetchable memory below 4 GiB; without a prefetchable aperture, prefetchable
// BARs go into the memory one.
struct resources {
  aperture io, memory, prefetchable;
  std::uint8_t first_bus = 0, last_bus = 0;
};

// The host bridge's windows as resources: its first I/O window, its largest memory
// window (clipped at 4 GiB) and its largest 64-bit one as the prefetchable aperture.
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

// A BAR or a bridge window: its size and alignment (powers of two for a BAR; a window's
// size is a multiple of its granule, 4 KiB for I/O and 1 MiB for memory), its space and,
// once assigned, its bus address.
struct resource {
  std::uint64_t base = 0, size = 0, align = 0;
  space kind = space::memory;
  bool is64 = false; // a 64-bit BAR (it takes the next slot too)
  bool assigned = false;
  [[nodiscard]] bool present() const noexcept { return size != 0; }
};

// One function of the topology.
struct node {
  static constexpr std::uint16_t none = 0xffff;
  address addr{};
  std::uint16_t parent = none; // index of the bridge above it; none on the root bus
  std::uint16_t vendor = 0, device_id = 0;
  std::uint32_t class_code = 0;         // class, subclass and programming interface
  std::uint8_t header = 0;              // header type (0 function, 1 bridge), without bit 7
  std::uint8_t pin = 0;                 // INTx pin, 1 to 4 for INTA to INTD; 0: none
  std::uint8_t pcie_cap = 0;            // the PCI Express capability's offset; 0: conventional
  port_type type = port_type::endpoint; // with a PCI Express capability
  resource bar[6]{};
  // A bridge's: its secondary and subordinate bus (both 0 while it routes nothing), its
  // windows by space (size 0: closed), and which windows it implements.
  std::uint8_t secondary = 0, subordinate = 0;
  resource window[space_count]{};
  bool io_window = false, io32 = false, prefetch_window = false, prefetch64 = false;
  // Whether the 64-bit prefetchable BARs below it go to the prefetchable aperture (every
  // bridge on the way has a window that reaches it).
  bool prefetch_below = false;

  [[nodiscard]] bool bridge() const noexcept { return header == 1; }
  // Every BAR it has got an address.
  [[nodiscard]] bool complete() const noexcept {
    for (const auto& b : bar)
      if (b.present() && !b.assigned)
        return false;
    return true;
  }
};

// The INTx a function's pin becomes at the host bridge: the function on the root bus it
// leaves through and the pin there, for the platform's interrupt map (devicetree
// interrupt-map, ACPI _PRT).
struct intx_route {
  address root{};
  std::uint8_t pin = 0;
};

struct assign_result {
  unsigned functions = 0, bridges = 0; // recorded in the topology
  unsigned dropped = 0;      // functions past the topology's capacity: decoding off, unused
  unsigned unassigned = 0;   // BARs that did not fit their aperture or window: no address
  unsigned bus_overflow = 0; // bridges past last_bus or 32 levels: closed, nothing below
  std::uint8_t last_bus = 0; // the highest bus number given out
  [[nodiscard]] bool complete() const noexcept {
    return dropped == 0 && unassigned == 0 && bus_overflow == 0;
  }
};

namespace detail {
inline constexpr std::uint64_t granule[space_count] = {0x1000, 0x10'0000, 0x10'0000};
inline constexpr unsigned max_bridge_depth = 32;
inline constexpr std::uint64_t four_gib = std::uint64_t{1} << 32;
inline constexpr std::uint64_t saturated = ~std::uint64_t{0};

// v rounded up to a (a power of two), saturated.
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

template <config_access C>
class assigner;

// The functions enumeration found, parents before their children. A view over storage
// that `topology<N>` holds.
class topology_view {
public:
  topology_view(const topology_view&) = delete;
  topology_view& operator=(const topology_view&) = delete;

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return cap_; }
  [[nodiscard]] const node& operator[](std::size_t i) const noexcept { return nodes_[i]; }
  [[nodiscard]] const node* begin() const noexcept { return nodes_; }
  [[nodiscard]] const node* end() const noexcept { return nodes_ + count_; }

  [[nodiscard]] std::optional<std::size_t> find(address a) const noexcept {
    for (std::size_t i = 0; i < count_; ++i)
      if (nodes_[i].addr == a)
        return i;
    return std::nullopt;
  }
  // Whether node i lies below bridge `ancestor` (at any depth).
  [[nodiscard]] bool below(std::size_t i, std::size_t ancestor) const noexcept {
    if (i >= count_)
      return false;
    for (std::uint16_t p = nodes_[i].parent; p != node::none; p = nodes_[p].parent)
      if (p == ancestor)
        return true;
    return false;
  }

  // Where function i's INTx pin arrives at the host bridge: at each bridge it passes, the
  // pin turns by the device number below it (PCI-to-PCI Bridge 1.2, 9.1: INTx of device
  // D on the secondary bus is INT((x + D) mod 4) on the primary). Nothing for a function
  // with no pin.
  [[nodiscard]] std::optional<intx_route> intx(std::size_t i) const noexcept {
    if (i >= count_ || nodes_[i].pin < 1 || nodes_[i].pin > 4)
      return std::nullopt;
    unsigned pin = nodes_[i].pin;
    std::size_t at = i;
    while (nodes_[at].parent != node::none) {
      pin = ((pin - 1 + nodes_[at].addr.device) % 4) + 1;
      at = nodes_[at].parent;
    }
    return intx_route{nodes_[at].addr, static_cast<std::uint8_t>(pin)};
  }

  // Programs function i as assign did: its BARs (those assigned), and for a bridge its bus
  // numbers, windows and command (I/O and memory forwarding where a window is open, bus
  // mastering so its children's DMA and MSI writes pass upstream). A function's own
  // decoding stays off: its driver enables it.
  template <config_access C>
  void program(C& c, std::size_t i) const noexcept {
    if (i >= count_)
      return;
    const node& x = nodes_[i];
    device<C> f(c, x.addr);
    for (unsigned b = 0; b < 6; ++b) {
      const resource& r = x.bar[b];
      if (!r.present() || !r.assigned)
        continue;
      const unsigned off = reg::bar0 + 4 * b;
      f.write32(off, static_cast<std::uint32_t>(r.base));
      if (r.is64)
        f.write32(off + 4, static_cast<std::uint32_t>(r.base >> 32));
    }
    if (!x.bridge())
      return;
    detail::set_buses(f, x.addr.bus, x.secondary, x.subordinate);
    std::uint16_t command = cmd::bus_master;
    // I/O: base and limit bits 15:12 in one byte each (3.2.5.6). The dword's upper half is
    // the secondary status, write-1-to-clear: written as zero.
    const resource& io = x.window[0];
    if (io.present() && io.assigned) {
      const std::uint64_t last = io.base + io.size - 1;
      f.write32(reg::io_base,
                static_cast<std::uint32_t>(((last >> 8) & 0xf0) << 8 | ((io.base >> 8) & 0xf0)));
      if (x.io32)
        f.write32(reg::io_base_upper,
                  static_cast<std::uint32_t>((last >> 16) << 16 | ((io.base >> 16) & 0xffff)));
      command |= cmd::io;
    } else if (x.io_window) {
      f.write32(reg::io_base, 0x00f0); // base above limit: closed
      if (x.io32)
        f.write32(reg::io_base_upper, 0);
    }
    // Memory: bits 31:20 of base and limit (3.2.5.8).
    const resource& mem = x.window[1];
    if (mem.present() && mem.assigned) {
      const std::uint64_t last = mem.base + mem.size - 1;
      f.write32(reg::memory_base, static_cast<std::uint32_t>(((last >> 16) & 0xfff0) << 16 |
                                                             ((mem.base >> 16) & 0xfff0)));
      command |= cmd::memory;
    } else {
      f.write32(reg::memory_base, 0x0000fff0);
    }
    // Prefetchable memory: as memory, with bits 63:32 in the upper registers (3.2.5.9).
    const resource& pf = x.window[2];
    if (pf.present() && pf.assigned) {
      const std::uint64_t last = pf.base + pf.size - 1;
      f.write32(reg::prefetch_base, static_cast<std::uint32_t>(((last >> 16) & 0xfff0) << 16 |
                                                               ((pf.base >> 16) & 0xfff0)));
      if (x.prefetch64) {
        f.write32(reg::prefetch_base_upper, static_cast<std::uint32_t>(pf.base >> 32));
        f.write32(reg::prefetch_limit_upper, static_cast<std::uint32_t>(last >> 32));
      }
      command |= cmd::memory;
    } else if (x.prefetch_window) {
      f.write32(reg::prefetch_base, 0x0000fff0);
      if (x.prefetch64) {
        f.write32(reg::prefetch_base_upper, 0);
        f.write32(reg::prefetch_limit_upper, 0);
      }
    }
    f.set_command(command);
  }

  // Programs bridge i and everything below it again, top down: after a secondary bus
  // reset of i, which leaves every function under it at its reset values.
  template <config_access C>
  void restore(C& c, std::size_t i) const noexcept {
    for (std::size_t j = i; j < count_; ++j)
      if (j == i || below(j, i))
        program(c, j);
  }

protected:
  topology_view(node* storage, std::size_t capacity) noexcept : nodes_(storage), cap_(capacity) {}
  ~topology_view() = default;

private:
  template <config_access C>
  friend class assigner;
  node* nodes_;
  std::size_t cap_;
  std::size_t count_ = 0;
};

// Storage for up to N functions (N below 65535). Not copyable: the view points into it.
template <std::size_t N>
class topology : public topology_view {
  static_assert(N > 0 && N < node::none);

public:
  topology() noexcept : topology_view(storage_, N) {}

private:
  node storage_[N]{};
};

template <config_access C>
class assigner {
public:
  assigner(C& c, const resources& r, topology_view& t) noexcept : c_(c), r_(r), t_(t) {}

  assign_result run() noexcept {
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

private:
  // Records every function on `bus` (pass 1: decoding off, BARs and windows sized, every
  // bridge's bus numbers cleared so that none routes a bus number it was left with), then
  // numbers each bridge found and scans below it (pass 2), depth first.
  void scan(unsigned bus, std::uint16_t parent, bool one_device, bool pref_ok,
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
      x.prefetch_below = pref_ok && x.prefetch_window &&
                         (x.prefetch64 || r_.prefetchable.end() <= detail::four_gib);
      const bool downstream =
          x.pcie_cap && (x.type == port_type::root_port || x.type == port_type::downstream_port);
      scan(sec, static_cast<std::uint16_t>(i), downstream, x.prefetch_below, depth + 1);
      x.secondary = static_cast<std::uint8_t>(sec);
      x.subordinate = static_cast<std::uint8_t>(next_bus_ - 1);
      detail::set_buses(f, bus, sec, x.subordinate);
    }
  }

  void record(address a, std::uint16_t parent, bool pref_ok) noexcept {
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
    node& x = t_.nodes_[t_.count_++];
    x = node{};
    x.addr = a;
    x.parent = parent;
    x.vendor = vendor;
    x.device_id = f.device_id();
    x.class_code = f.read32(reg::revision) >> 8;
    x.header = header;
    const std::uint8_t pin = f.read8(reg::interrupt_pin);
    x.pin = pin >= 1 && pin <= 4 ? pin : 0;
    if (const auto p = read_pcie(f)) {
      x.pcie_cap = p->cap_offset;
      x.type = p->type;
    }
    ++res_.functions;
    for (unsigned i = 0; i < f.bar_count(); ++i) {
      const bar b = f.read_bar(i);
      if (!b.present())
        continue;
      resource& r = x.bar[i];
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
    x.io_window = io != 0;
    x.io32 = (io & 0xf) == 1;
    std::uint32_t pf = f.read32(reg::prefetch_base);
    if (pf == 0) {
      f.write32(reg::prefetch_base, 0xfff0fff0u);
      pf = f.read32(reg::prefetch_base);
      f.write32(reg::prefetch_base, 0);
    }
    x.prefetch_window = pf != 0;
    x.prefetch64 = (pf & 0xf) == 1;
  }

  // Every resource directly below `parent` (node::none: the root bus) in space k: the BARs
  // of its functions and the windows of its bridges. f(resource&, bool is_bar).
  template <class F>
  void each_item(std::uint16_t parent, space k, F&& f) noexcept {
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

  // Lays out the items of space k below `parent` from `base`, largest alignment first
  // (every item's alignment then divides the offset it lands at, so nothing is wasted
  // between BARs). With `commit`, items that end past `limit` get no address (and the
  // smaller ones after them may still fit); without it nothing is checked or written.
  // Returns where the last item placed ends (saturated).
  std::uint64_t pack(std::uint16_t parent, space k, std::uint64_t base, std::uint64_t limit,
                     bool commit) noexcept {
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

  // Bottom up (children come after their parents): each bridge's window of each space
  // covers its children's, rounded to the granule and aligned to the largest of theirs.
  void size_windows() noexcept {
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

  // Top down: the root bus's items into the host's apertures, then each bridge's children
  // into its window (a window that got no address takes everything below it with it).
  void place() noexcept {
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
      const node& x = t_.nodes_[i];
      if (!x.bridge())
        continue;
      for (unsigned s = 0; s < space_count; ++s) {
        const resource& w = x.window[s];
        const bool open = w.present() && w.assigned;
        pack(static_cast<std::uint16_t>(i), static_cast<space>(s), open ? w.base : 0,
             open ? w.base + w.size : 0, true);
      }
    }
  }

  C& c_;
  const resources& r_;
  topology_view& t_;
  assign_result res_{};
  unsigned next_bus_ = 1;
};

// Enumerates and assigns everything below a host bridge (decision 0090): every function
// is quiesced first (I/O, memory decoding and bus mastering off), every bus is numbered
// from r.first_bus + 1 depth first, and every BAR and bridge window gets an address from
// `r` and is programmed; bridges forward what their windows hold and master, functions
// stay with decoding off for their drivers to enable. Anything that firmware assigned is
// replaced, so call it at boot before any driver has a function. Below a PCIe root or
// downstream port only device 0 is scanned (without ARI nothing else is forwarded). What
// did not fit (functions past the topology's capacity, bus numbers, BAR space) is counted
// in the result and left without an address and with decoding off; check
// node::complete() before driving a function.
template <config_access C>
assign_result assign(C& c, const resources& r, topology_view& t) noexcept {
  return assigner<C>(c, r, t).run();
}

} // namespace vtr::pci
