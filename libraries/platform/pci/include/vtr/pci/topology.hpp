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

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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
                                               std::uint8_t last_bus) noexcept;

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
constexpr std::uint64_t round_up(std::uint64_t v, std::uint64_t a) noexcept;
constexpr std::uint64_t add_sat(std::uint64_t a, std::uint64_t b) noexcept;

template <config_access C>
void set_buses(device<C>& f, unsigned primary, unsigned secondary, unsigned subordinate) noexcept;
} // namespace detail

template <config_access C>
class assigner;

// The functions enumeration found, parents before their children. A view over the caller's
// storage, or over that of a `topology<N>`.
class topology_view {
public:
  // Room for as many functions as `storage` has nodes (65534 at most), which must outlive the
  // view.
  explicit topology_view(std::span<node> storage) noexcept
      : topology_view(storage.data(),
                      storage.size() < node::none ? storage.size() : std::size_t{node::none} - 1) {}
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
  void program(C& c, std::size_t i) const noexcept;

  // Programs bridge i and everything below it again, top down, without waiting: after a
  // secondary bus reset of i, which leaves every function under it at its reset values.
  // Returns how many of them did not answer and so were not programmed. Behind a switch
  // that is what a device not yet ready does: subtree_restore waits for those.
  template <config_access C>
  [[nodiscard]] unsigned restore(C& c, std::size_t i) const noexcept;

protected:
  topology_view(node* storage, std::size_t capacity) noexcept : nodes_(storage), cap_(capacity) {}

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

namespace detail {
// subtree_restore (below), over any list of functions that has the parents before their
// children, an `addr` and a `parent` for each, and a `program(access, i)` that may say with a
// false that the function is not the one of the list. `root` is the root port above `bridge`.
template <config_access C, class List>
class level_restore {
public:
  level_restore(C& access, const List& found, std::size_t bridge, address root,
                std::uint64_t now_us, reset_timing timing) noexcept;

  // Goes on at `now_us`; returns when to call again, or nothing once finished.
  std::optional<std::uint64_t> poll(std::uint64_t now_us) noexcept;
  [[nodiscard]] bool finished() const noexcept { return phase_ == phase::finished; }
  // The functions that never answered and were not programmed; whole once finished.
  [[nodiscard]] unsigned missing() const noexcept { return missing_; }

private:
  enum class phase : std::uint8_t { ready, link, settling, finished };

  [[nodiscard]] bool answers(std::size_t i) const noexcept {
    return !absent(device<C>(c_, found_[i].addr).vendor());
  }
  // f(i) for every function `level_` bridges below the one restored; whether there is any.
  template <class F>
  bool each_here(F&& f) const noexcept;
  // Whether function i is what the list says, and is programmed.
  bool program(std::size_t i) noexcept {
    if constexpr (std::same_as<decltype(found_.program(c_, i)), bool>) {
      return found_.program(c_, i);
    } else {
      found_.program(c_, i);
      return true;
    }
  }

  C& c_;
  const List& found_;
  std::size_t bridge_;
  reset_timing timing_;
  retry_visibility<C> retries_;
  std::uint64_t start_, at_ = 0; // when this phase's bound began; when settling ends
  unsigned level_ = 0;
  unsigned missing_ = 0;
  phase phase_ = phase::ready;
};

// The root bus function that bridge i lies behind (i itself on the root bus).
inline address root_of(const topology_view& found, std::size_t i) noexcept {
  while (found[i].parent != node::none)
    i = found[i].parent;
  return found[i].addr;
}
} // namespace detail

// Programs a bridge and everything below it again after its secondary bus reset has said
// `done`, a level at a time: each level's bridges first, then the waits that 6.6.1 asks
// for below them (the link of each port that reports one, the settle time), then until
// every function of the next level that the topology holds answers, at most ready_us.
// Each wait has its bound, and what does not answer costs the bound once: nothing waits
// for what lies behind it. Drive it as secondary_reset: `poll` says when to call again.
// While it runs, retries are visible at the root port (retry_visibility). `found` and the
// configuration access must outlive it; `bridge` is an index into `found`. Its functions are
// level_restore's, above. For a machine whose firmware gave the addresses there is no
// topology: subtree_reset (reset.hpp) remembers what was there.
template <config_access C>
class subtree_restore : public detail::level_restore<C, topology_view> {
public:
  subtree_restore(C& access, const topology_view& found, std::size_t bridge, std::uint64_t now_us,
                  reset_timing timing = {}) noexcept
      : detail::level_restore<C, topology_view>(access, found, bridge,
                                                detail::root_of(found, bridge), now_us, timing) {}
};

// The blocking form, with `now` and `sleep` as reset_secondary_bus takes them. Returns
// how many functions never answered.
template <config_access C, class Now, class Sleep>
[[nodiscard]] unsigned restore_subtree(C& access, const topology_view& found, std::size_t bridge,
                                       Now&& now, Sleep&& sleep, reset_timing timing = {}) noexcept;

template <config_access C>
class assigner {
public:
  assigner(C& c, const resources& r, topology_view& t) noexcept : c_(c), r_(r), t_(t) {}

  assign_result run() noexcept;

private:
  // Records every function on `bus` (pass 1: decoding off, BARs and windows sized, every
  // bridge's bus numbers cleared so that none routes a bus number it was left with), then
  // numbers each bridge found and scans below it (pass 2), depth first.
  void scan(unsigned bus, std::uint16_t parent, bool one_device, bool pref_ok,
            unsigned depth) noexcept;

  void record(address a, std::uint16_t parent, bool pref_ok) noexcept;

  // Every resource directly below `parent` (node::none: the root bus) in space k: the BARs
  // of its functions and the windows of its bridges. f(resource&, bool is_bar).
  template <class F>
  void each_item(std::uint16_t parent, space k, F&& f) noexcept;

  // Lays out the items of space k below `parent` from `base`, largest alignment first
  // (every item's alignment then divides the offset it lands at, so nothing is wasted
  // between BARs). With `commit`, items that end past `limit` get no address (and the
  // smaller ones after them may still fit); without it nothing is checked or written.
  // Returns where the last item placed ends (saturated).
  std::uint64_t pack(std::uint16_t parent, space k, std::uint64_t base, std::uint64_t limit,
                     bool commit) noexcept;

  // Bottom up (children come after their parents): each bridge's window of each space
  // covers its children's, rounded to the granule and aligned to the largest of theirs.
  void size_windows() noexcept;

  // Top down: the root bus's items into the host's apertures, then each bridge's children
  // into its window (a window that got no address takes everything below it with it).
  void place() noexcept;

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
// in the result and left without an address and with decoding off, and so is what lies
// below a bridge whose window, or whose own BAR of that kind (memory or I/O), did not fit:
// one function that asks for too much can take its siblings behind the same bridge with
// it. Check node::complete() before driving a function.
template <config_access C>
assign_result assign(C& c, const resources& r, topology_view& t) noexcept;

} // namespace vtr::pci

#include <vtr/pci/detail/topology_impl.hpp> // IWYU pragma: export
