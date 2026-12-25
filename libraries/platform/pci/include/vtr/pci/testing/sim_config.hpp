// A simulated PCI configuration space for host tests: functions with 4 KiB of registers
// each, write masks and write-1-to-clear masks (so BAR sizing, bridge windows and status
// registers behave as hardware's do), under a tree of bridges that routes configuration
// requests by the bus numbers written into them, as hardware does (a misnumbered bridge
// hides what is below it, and two bridges claiming one bus make it unreadable). It
// models the secondary bus reset (everything below returns to its reset values, answers
// with retries until it is ready), the link state of PCIe downstream ports, and a clock
// for the waits. Builders add the common capabilities (PCI Express, AER, MSI, MSI-X);
// anything else is raw registers and masks. Portable and allocation-free: a simulated
// device (the RP1 endpoint) can sit behind it. Not for images.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/pci/pci.hpp>
#include <vtr/pci/pcie.hpp>

namespace vtr::pci::testing {

enum class bar_kind : std::uint8_t { mem32, mem32_prefetch, mem64, mem64_prefetch, io };

template <std::size_t N = 32>
class sim_config {
public:
  static constexpr std::size_t none = ~std::size_t{0};
  struct function {
    std::size_t parent = none;
    std::uint8_t device = 0, function = 0;
    std::array<std::uint8_t, 4096> cfg{}, wmask{}, w1c{}, reset{};
    std::uint8_t last_cap = 0;           // the last standard capability's offset
    std::uint16_t last_ext = 0;          // the last extended capability's offset
    std::uint8_t next_cap = 0x40;        // where the next standard capability goes
    std::uint16_t next_ext = 0x100;      // where the next extended capability goes
    std::uint8_t pcie = 0;               // its PCI Express capability's offset
    std::uint64_t ready_after_reset = 0; // retries this long after a secondary bus reset
    std::uint64_t ready_at = 0;          // answering retries until then
    std::uint64_t link_after_reset = 0;  // a downstream port: link back this long after
    std::uint64_t link_at = 0;
    bool has_reset = false; // `reset` holds what a reset goes back to
    bool failed = false;    // reads all ones, ignores writes (a function that died)
    // Answers every device number on its bus (it ignores the field), even below a
    // downstream port that would refuse the others.
    bool any_device = false;
  };

  std::uint64_t now = 0; // microseconds, advanced by the test
  unsigned reads = 0, writes = 0;

  // Empty again: no functions, the clock and counters at zero.
  void clear() {
    for (std::size_t i = 0; i < count_; ++i)
      f_[i] = function{};
    count_ = 0;
    now = 0;
    reads = writes = 0;
    root_bus = 0;
  }

  // A function at device `dev`, function `fn` of the bus below bridge `parent` (none: the
  // root bus, number root_bus). Header 1 makes it a bridge with its bus numbers, memory
  // window and bridge control writable; bridge_windows adds I/O and prefetchable ones.
  std::size_t add(std::size_t parent, std::uint8_t dev, std::uint8_t fn, std::uint16_t vendor,
                  std::uint16_t device_id, std::uint32_t class_code, std::uint8_t header = 0) {
    if (count_ == N)
      return none;
    function& f = f_[count_];
    f = function{};
    f.parent = parent;
    f.device = dev;
    f.function = fn;
    put(f.cfg, 0, std::uint32_t{vendor} | std::uint32_t{device_id} << 16);
    put(f.cfg, reg::revision, class_code << 8 | 1);
    f.cfg[reg::header_type] = header;
    put16(f.wmask, reg::command, 0x0547);
    put16(f.w1c, reg::status, status::errors);
    f.wmask[reg::interrupt_line] = 0xff;
    untouched_ = true;
    if (header == 1) {
      for (unsigned b = reg::primary_bus; b <= reg::subordinate_bus; ++b)
        f.wmask[b] = 0xff;
      put16(f.w1c, reg::secondary_status, status::errors);
      put(f.wmask, reg::memory_base, 0xfff0fff0u);
      put16(f.wmask, reg::bridge_control, 0x0fff);
    }
    return count_++;
  }
  void multifunction(std::size_t i) { f_[i].cfg[reg::header_type] |= 0x80; }
  void pin(std::size_t i, std::uint8_t p) { f_[i].cfg[reg::interrupt_pin] = p; }
  void fail(std::size_t i, bool failed = true) { f_[i].failed = failed; }

  // Bridge i's optional windows: I/O (0: none, 16 or 32 bits) and prefetchable memory (0:
  // none, 32 or 64 bits).
  void bridge_windows(std::size_t i, unsigned io_bits, unsigned prefetch_bits) {
    function& f = f_[i];
    if (io_bits) {
      f.cfg[reg::io_base] = f.cfg[reg::io_limit] = io_bits == 32 ? 1 : 0;
      f.wmask[reg::io_base] = f.wmask[reg::io_limit] = 0xf0;
      if (io_bits == 32)
        put(f.wmask, reg::io_base_upper, 0xffffffffu);
    }
    if (prefetch_bits) {
      const std::uint32_t low = prefetch_bits == 64 ? 1 : 0;
      put(f.cfg, reg::prefetch_base, low | low << 16);
      put(f.wmask, reg::prefetch_base, 0xfff0fff0u);
      if (prefetch_bits == 64) {
        put(f.wmask, reg::prefetch_base_upper, 0xffffffffu);
        put(f.wmask, reg::prefetch_limit_upper, 0xffffffffu);
      }
    }
  }

  // BAR n of size `size` (a power of two; memory at least 16 bytes, I/O at least 4).
  void bar(std::size_t i, unsigned n, std::uint64_t size, bar_kind k) {
    function& f = f_[i];
    const unsigned off = reg::bar0 + 4 * n;
    if (k == bar_kind::io) {
      put(f.cfg, off, 1);
      put(f.wmask, off, static_cast<std::uint32_t>(~(size - 1)) & 0xfffffffcu);
      return;
    }
    const bool is64 = k == bar_kind::mem64 || k == bar_kind::mem64_prefetch;
    const bool pf = k == bar_kind::mem32_prefetch || k == bar_kind::mem64_prefetch;
    put(f.cfg, off, (is64 ? 4u : 0u) | (pf ? 8u : 0u));
    const std::uint64_t mask = ~(size - 1);
    put(f.wmask, off, static_cast<std::uint32_t>(mask) & 0xfffffff0u);
    if (is64)
      put(f.wmask, off + 4, static_cast<std::uint32_t>(mask >> 32));
  }

  // A standard capability of `length` bytes (its two header bytes included), linked at
  // the end of the list; its offset.
  std::uint8_t capability(std::size_t i, std::uint8_t id, std::uint8_t length) {
    function& f = f_[i];
    const std::uint8_t at = f.next_cap;
    f.next_cap = static_cast<std::uint8_t>((at + length + 3) & ~3);
    f.cfg[at] = id;
    if (f.last_cap)
      f.cfg[f.last_cap + 1u] = at;
    else
      f.cfg[reg::capabilities] = at;
    f.last_cap = at;
    f.cfg[reg::status] |= status::capability_list;
    return at;
  }
  // An extended capability of `length` bytes, linked at the end of the list.
  std::uint16_t ext_capability(std::size_t i, std::uint16_t id, std::uint8_t version,
                               std::uint16_t length) {
    function& f = f_[i];
    const std::uint16_t at = f.next_ext;
    f.next_ext = static_cast<std::uint16_t>((at + length + 3) & ~3);
    put(f.cfg, at, std::uint32_t{id} | std::uint32_t{version} << 16);
    if (f.last_ext)
      put(f.cfg, f.last_ext, get(f.cfg, f.last_ext) | std::uint32_t{at} << 20);
    f.last_ext = at;
    return at;
  }

  // The PCI Express capability: port type, link capabilities (speed encoding, lanes,
  // whether it reports Data Link Layer Link Active) with the link negotiated at its
  // maximum, and on a root port Root Control with CRS Software Visibility offered or not.
  std::uint8_t pcie(std::size_t i, port_type t, std::uint8_t speed = 4, std::uint8_t width = 16,
                    bool reports_active = true, bool crs_visibility = true) {
    const std::uint8_t c = capability(i, cap::pcie, 0x3c);
    function& f = f_[i];
    f.pcie = c;
    put16(f.cfg, c + 2u, static_cast<std::uint16_t>(2u | static_cast<unsigned>(t) << 4));
    put16(f.wmask, c + pcie_reg::device_control, 0x7fff);
    put16(f.w1c, c + pcie_reg::device_status, 0x000f);
    put(f.cfg, c + pcie_reg::link_capabilities,
        std::uint32_t{speed} | std::uint32_t{width} << 4 | (reports_active ? 1u << 20 : 0u));
    put16(f.wmask, c + pcie_reg::link_control, 0x0fff);
    put16(f.cfg, c + pcie_reg::link_status, static_cast<std::uint16_t>(speed | width << 4));
    if (t == port_type::root_port) {
      put16(f.wmask, c + pcie_reg::root_control, 0x001f);
      put16(f.cfg, c + pcie_reg::root_capabilities, crs_visibility ? 1 : 0);
    }
    return c;
  }
  // The AER capability (a root port's with its root registers).
  std::uint16_t aer(std::size_t i, bool root = false) {
    const std::uint16_t a = ext_capability(i, ext_cap::aer, 2, root ? 0x38 : 0x2c);
    function& f = f_[i];
    put(f.w1c, a + aer_reg::uncorrectable_status, 0xffffffffu);
    put(f.wmask, a + aer_reg::uncorrectable_mask, 0xffffffffu);
    put(f.wmask, a + aer_reg::uncorrectable_severity, 0xffffffffu);
    put(f.w1c, a + aer_reg::correctable_status, 0xffffffffu);
    put(f.wmask, a + aer_reg::correctable_mask, 0xffffffffu);
    if (root) {
      put(f.wmask, a + aer_reg::root_command, 7);
      put(f.w1c, a + aer_reg::root_status, 0x7f);
    }
    return a;
  }
  // The MSI capability: 32- or 64-bit, per-vector masking or not, 2^log2 vectors.
  std::uint8_t msi(std::size_t i, bool is64, bool per_vector_mask, std::uint8_t log2 = 0) {
    const std::uint8_t len =
        static_cast<std::uint8_t>(10 + (is64 ? 4 : 0) + (per_vector_mask ? 10 : 0));
    const std::uint8_t c = capability(i, cap::msi, len);
    function& f = f_[i];
    put16(f.cfg, c + 2u,
          static_cast<std::uint16_t>(log2 << 1 | (is64 ? 1u << 7 : 0u) |
                                     (per_vector_mask ? 1u << 8 : 0u)));
    put16(f.wmask, c + 2u, 0x0071);
    put(f.wmask, c + 4u, 0xfffffffcu);
    const unsigned data = is64 ? 0x0c : 0x08;
    if (is64)
      put(f.wmask, c + 8u, 0xffffffffu);
    put16(f.wmask, c + data, 0xffff);
    if (per_vector_mask)
      put(f.wmask, c + data + 4, 0xffffffffu);
    return c;
  }
  // The MSI-X capability: `entries` entries, the table and PBA in BARs at offsets.
  std::uint8_t msix(std::size_t i, std::uint16_t entries, std::uint8_t table_bar,
                    std::uint32_t table_offset, std::uint8_t pba_bar, std::uint32_t pba_offset) {
    const std::uint8_t c = capability(i, cap::msix, 12);
    function& f = f_[i];
    put16(f.cfg, c + 2u, static_cast<std::uint16_t>(entries - 1));
    put16(f.wmask, c + 2u, 0xc000);
    put(f.cfg, c + 4u, table_offset | table_bar);
    put(f.cfg, c + 8u, pba_offset | pba_bar);
    return c;
  }

  // What a reset goes back to: the registers as they are when the program writes its first one.
  // For a machine whose firmware has set something up, call this before you set that.
  void snapshot() {
    for (std::size_t i = 0; i < count_; ++i)
      snapshot(i);
  }
  void snapshot(std::size_t index) {
    f_[index].reset = f_[index].cfg;
    f_[index].has_reset = true;
  }

  // Raw access for tests: registers, masks, and a function by index.
  std::uint32_t get32(std::size_t i, unsigned off) const { return get(f_[i].cfg, off); }
  void set32(std::size_t i, unsigned off, std::uint32_t v) { put(f_[i].cfg, off, v); }
  void wmask32(std::size_t i, unsigned off, std::uint32_t m) { put(f_[i].wmask, off, m); }
  void w1c32(std::size_t i, unsigned off, std::uint32_t m) { put(f_[i].w1c, off, m); }
  function& at(std::size_t i) { return f_[i]; }
  [[nodiscard]] const function& at(std::size_t index) const { return f_[index]; }
  [[nodiscard]] std::size_t size() const { return count_; }
  // The address hardware would answer function i at now (through the bus numbers its
  // bridges hold), or nothing if it is unreachable.
  [[nodiscard]] bool reachable(std::size_t i, address a) { return find(a) == i; }

  // --- config_access --------------------------------------------------------------------
  std::uint32_t read32(address a, std::uint16_t off) {
    ++reads;
    bool retry = false;
    const std::size_t i = find(a, &retry);
    if (retry)
      return off == 0 ? 0xffff0001u : 0xffffffffu;
    if (i == none || off >= 4096)
      return 0xffffffffu;
    std::uint32_t v = get(f_[i].cfg, off & 0xffcu);
    const function& f = f_[i];
    if (f.pcie && (off & 0xffcu) == f.pcie + unsigned{pcie_reg::link_control}) {
      v &= ~(1u << 29); // Data Link Layer Link Active, as it is now
      if (link_active(i))
        v |= 1u << 29;
    }
    return v;
  }
  void write32(address a, std::uint16_t off, std::uint32_t v) {
    ++writes;
    for (std::size_t j = 0; untouched_ && j < count_; ++j)
      if (!f_[j].has_reset)
        snapshot(j);
    untouched_ = false;
    bool retry = false;
    const std::size_t i = find(a, &retry);
    if (retry || i == none || off >= 4096)
      return;
    function& f = f_[i];
    const unsigned o = off & 0xffcu;
    const std::uint32_t before = get(f.cfg, o);
    const std::uint32_t wm = get(f.wmask, o), wc = get(f.w1c, o);
    const std::uint32_t after = ((before & ~wm) | (v & wm)) & ~(v & wc);
    put(f.cfg, o, after);
    if (f.cfg[reg::header_type] == 1 || f.cfg[reg::header_type] == 0x81)
      if (o == (reg::bridge_control & 0xffcu)) {
        const bool was = before & (1u << 22), is = after & (1u << 22);
        if (!was && is)
          hold(i);
        if (was && !is)
          release(i);
      }
  }
  // A config_access that is a reference to this one, for a pci::host, which copies it.
  struct reference {
    sim_config* to;
    std::uint32_t read32(address at, std::uint16_t offset) const { return to->read32(at, offset); }
    void write32(address at, std::uint16_t offset, std::uint32_t value) const {
      to->write32(at, offset, value);
    }
  };
  [[nodiscard]] reference access() noexcept { return {this}; }

private:
  static std::uint32_t get(const std::array<std::uint8_t, 4096>& a, unsigned off) {
    return std::uint32_t{a[off]} | std::uint32_t{a[off + 1]} << 8 |
           std::uint32_t{a[off + 2]} << 16 | std::uint32_t{a[off + 3]} << 24;
  }
  static void put(std::array<std::uint8_t, 4096>& a, unsigned off, std::uint32_t v) {
    for (unsigned k = 0; k < 4; ++k)
      a[off + k] = static_cast<std::uint8_t>(v >> (8 * k));
  }
  static void put16(std::array<std::uint8_t, 4096>& a, unsigned off, std::uint16_t v) {
    a[off] = static_cast<std::uint8_t>(v);
    a[off + 1] = static_cast<std::uint8_t>(v >> 8);
  }
  [[nodiscard]] bool bridge(std::size_t i) const {
    return (f_[i].cfg[reg::header_type] & 0x7f) == 1;
  }
  [[nodiscard]] bool held(std::size_t i) const {
    return bridge(i) && (f_[i].cfg[reg::bridge_control] & bridge_ctl::secondary_reset);
  }
  [[nodiscard]] bool downstream(std::size_t i) const {
    if (!f_[i].pcie)
      return false;
    const auto t = static_cast<port_type>((f_[i].cfg[f_[i].pcie + 2u] >> 4) & 0xf);
    return t == port_type::root_port || t == port_type::downstream_port;
  }
  [[nodiscard]] bool link_active(std::size_t i) const {
    if (!downstream(i) || held(i) || now < f_[i].link_at)
      return false;
    for (std::size_t j = 0; j < count_; ++j)
      if (f_[j].parent == i && !f_[j].failed)
        return true;
    return false;
  }
  // Every function below bridge b to its reset values, unreachable while b holds reset.
  void hold(std::size_t b) {
    for (std::size_t j = 0; j < count_; ++j)
      if (below(j, b))
        f_[j].cfg = f_[j].reset;
    f_[b].link_at = ~std::uint64_t{0};
  }
  void release(std::size_t b) {
    for (std::size_t j = 0; j < count_; ++j)
      if (below(j, b))
        f_[j].ready_at = now + f_[j].ready_after_reset;
    f_[b].link_at = now + f_[b].link_after_reset;
  }
  [[nodiscard]] bool below(std::size_t j, std::size_t b) const {
    for (std::size_t p = f_[j].parent, guard = 0; p != none && guard <= N;
         p = f_[p].parent, ++guard)
      if (p == b)
        return true;
    return false;
  }
  // The function a request to `a` reaches: down from the root bus through the one bridge
  // whose secondary to subordinate range holds the bus at each level. `retry`: it reached
  // a function not yet ready, below a root port with CRS Software Visibility enabled.
  std::size_t find(address a, bool* retry = nullptr) {
    std::size_t scope = none;
    unsigned scope_bus = root_bus;
    bool crs = false;
    for (std::size_t guard = 0; guard <= N; ++guard) {
      if (scope != none && f_[scope].pcie && downstream(scope) &&
          static_cast<port_type>((f_[scope].cfg[f_[scope].pcie + 2u] >> 4) & 0xf) ==
              port_type::root_port)
        crs = f_[scope].cfg[f_[scope].pcie + pcie_reg::root_control] & (1u << 4);
      if (a.bus == scope_bus) {
        if (scope != none && held(scope))
          return none;
        for (std::size_t j = 0; j < count_; ++j) {
          const function& f = f_[j];
          if (f.parent != scope || f.function != a.function || f.failed ||
              (f.device != a.device && !f.any_device))
            continue;
          if (scope != none && downstream(scope) && a.device != 0 && !f.any_device)
            return none;
          if (now < f.ready_at) {
            if (retry && crs)
              *retry = true;
            return none;
          }
          return j;
        }
        return none;
      }
      if (scope != none && held(scope))
        return none;
      std::size_t next = none;
      for (std::size_t j = 0; j < count_; ++j) {
        if (f_[j].parent != scope || !bridge(j) || f_[j].failed || now < f_[j].ready_at)
          continue;
        const unsigned sec = f_[j].cfg[reg::secondary_bus], sub = f_[j].cfg[reg::subordinate_bus];
        if (sec <= a.bus && a.bus <= sub && sec > scope_bus) {
          if (next != none)
            return none; // two bridges claim the bus: nothing answers sensibly
          next = j;
        }
      }
      if (next == none)
        return none;
      scope = next;
      scope_bus = f_[next].cfg[reg::secondary_bus];
    }
    return none;
  }

public:
  unsigned root_bus = 0;

private:
  std::array<function, N> f_{};
  std::size_t count_ = 0;
  bool untouched_ = false; // functions were added since the program's last write
};

static_assert(config_access<sim_config<1>>);

} // namespace vtr::pci::testing
