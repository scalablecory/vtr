// PCI configuration space: functions, BARs, capabilities (standard and extended), MSI and
// MSI-X, and the host bridge's windows. Portable: the platform supplies configuration
// access (port I/O, ECAM or a simulation) through `config_access`. Resource assignment
// over whole hierarchies is topology.hpp; the PCI Express capability, AER and the
// secondary bus reset are pcie.hpp.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/core/address.hpp>
#include <vtr/pci/kind.hpp> // IWYU pragma: export

namespace vtr::pci {

struct address {
  std::uint8_t bus = 0, device = 0, function = 0;
  friend constexpr bool operator==(address, address) = default;
};

template <class C>
concept config_access = requires(C& c, address a, std::uint16_t off, std::uint32_t v) {
  { c.read32(a, off) } -> std::same_as<std::uint32_t>;
  c.write32(a, off, v);
};

namespace reg {
// Both headers (PCI Local Bus 3.0, 6.1).
inline constexpr std::uint16_t vendor_id = 0x00, command = 0x04, status = 0x06, revision = 0x08,
                               header_type = 0x0e, bar0 = 0x10, capabilities = 0x34,
                               interrupt_line = 0x3c, interrupt_pin = 0x3d;
// The type 1 (bridge) header (PCI-to-PCI Bridge Architecture 1.2, 3.2).
inline constexpr std::uint16_t primary_bus = 0x18, secondary_bus = 0x19, subordinate_bus = 0x1a,
                               io_base = 0x1c, io_limit = 0x1d, secondary_status = 0x1e,
                               memory_base = 0x20, memory_limit = 0x22, prefetch_base = 0x24,
                               prefetch_limit = 0x26, prefetch_base_upper = 0x28,
                               prefetch_limit_upper = 0x2c, io_base_upper = 0x30,
                               io_limit_upper = 0x32, bridge_control = 0x3e;
// Where extended capabilities start (PCIe 6.0, 7.6).
inline constexpr std::uint16_t extended = 0x100;
} // namespace reg
namespace cmd {
inline constexpr std::uint16_t io = 1u << 0, memory = 1u << 1, bus_master = 1u << 2, serr = 1u << 8,
                               intx_disable = 1u << 10;
}
// The status and secondary status registers: the capability-list flag, and the error bits
// (write 1 to clear).
namespace status {
inline constexpr std::uint16_t capability_list = 1u << 4, master_data_parity = 1u << 8,
                               signaled_target_abort = 1u << 11, received_target_abort = 1u << 12,
                               received_master_abort = 1u << 13, signaled_system_error = 1u << 14,
                               detected_parity = 1u << 15, errors = 0xf900;
} // namespace status
namespace bridge_ctl {
inline constexpr std::uint16_t parity = 1u << 0, serr = 1u << 1, secondary_reset = 1u << 6;
}
namespace cap {
inline constexpr std::uint8_t msi = 0x05, vendor = 0x09, pcie = 0x10, msix = 0x11;
}
// The most entries a capability list can have: the dwords from 0x40 to 0xff.
inline constexpr unsigned max_capabilities = 48;
namespace ext_cap {
inline constexpr std::uint16_t aer = 0x0001;
}

// A function is absent when its vendor ID reads all ones (nothing answered) or zero; 0001
// is a Configuration Request Retry Status (a function not ready after reset; PCIe 6.0,
// 2.3.2), which enumeration treats as absent too.
[[nodiscard]] constexpr bool absent(std::uint16_t vendor) noexcept {
  return vendor == 0xffff || vendor == 0 || vendor == 0x0001;
}

// A BAR's base is a PCI bus address (in I/O space for an I/O BAR): the CPU reaches it
// through the host bridge's window (host_bridge::to_phys), not at the same number.
struct bar {
  bus_addr base{};
  std::uint64_t size = 0; // a power of two; 0: not implemented
  bool memory = false;
  bool is64 = false;
  bool prefetchable = false;
  [[nodiscard]] bool present() const noexcept { return size != 0; }
};

// The windows through which a host bridge forwards CPU physical addresses to PCI bus
// addresses (devicetree `ranges`, ACPI _CRS), up to `max_windows`. A BAR range is
// reachable only inside one window of its space: memory BARs through the memory windows
// (32- or 64-bit), I/O BARs through an I/O window (on Arm, I/O space is a memory range of
// the CPU's too).
enum class window_kind : std::uint8_t { memory, memory64, io };
class host_bridge {
public:
  using window = address_window<bus_addr, phys_addr>;
  static constexpr std::size_t max_windows = 4;

  // Bus address == physical address everywhere: a PC, QEMU's q35 and virt.
  [[nodiscard]] static constexpr host_bridge identity() noexcept {
    host_bridge b;
    b.windows_[0] = window::identity();
    b.count_ = 1;
    return b;
  }

  // False (and nothing added) when the table is full or the window is empty.
  constexpr bool add(window w, window_kind k = window_kind::memory) noexcept {
    if (count_ == max_windows || w.size == 0)
      return false;
    windows_[count_] = w;
    kinds_[count_++] = k;
    return true;
  }
  [[nodiscard]] constexpr std::size_t windows() const noexcept { return count_; }
  [[nodiscard]] constexpr window at(std::size_t i) const noexcept {
    return i < count_ ? windows_[i] : window{};
  }
  [[nodiscard]] constexpr window_kind kind(std::size_t i) const noexcept {
    return i < count_ ? kinds_[i] : window_kind::memory;
  }

  // Where the CPU reaches memory range [a, a + size); nothing if no one memory window
  // holds it.
  [[nodiscard]] constexpr std::optional<phys_addr> to_phys(bus_addr a,
                                                           std::uint64_t size) const noexcept {
    return translate(a, size, false);
  }
  // Where the CPU reaches I/O range [a, a + size) (an I/O BAR's), through an I/O window.
  [[nodiscard]] constexpr std::optional<phys_addr> io_to_phys(bus_addr a,
                                                              std::uint64_t size) const noexcept {
    return translate(a, size, true);
  }

private:
  [[nodiscard]] constexpr std::optional<phys_addr> translate(bus_addr a, std::uint64_t size,
                                                             bool io) const noexcept {
    for (std::size_t i = 0; i < count_; ++i)
      if ((kinds_[i] == window_kind::io) == io)
        if (const auto p = windows_[i].translate(a, size))
          return p;
    return std::nullopt;
  }
  window windows_[max_windows]{};
  window_kind kinds_[max_windows]{};
  std::size_t count_ = 0;
};

struct msix_info {
  std::uint16_t table_size = 0; // entries
  std::uint8_t table_bar = 0;
  std::uint32_t table_offset = 0;
  std::uint8_t pba_bar = 0;
  std::uint32_t pba_offset = 0;
  std::uint8_t cap_offset = 0;
  // Whether the table lies inside `b` (its BAR, sized): a table past the BAR's end, or in
  // an absent or I/O BAR, is unusable.
  [[nodiscard]] bool table_fits(const bar& b) const noexcept {
    return b.present() && b.memory && table_offset < b.size &&
           std::uint64_t{table_size} * 16 <= b.size - table_offset;
  }
};

// The MSI capability (PCI Local Bus 3.0, 6.8.1): 32- or 64-bit message address, up to 32
// vectors (2^max_log2), optional per-vector masking.
struct msi_info {
  std::uint8_t cap_offset = 0;
  bool is64 = false;
  bool per_vector_mask = false;
  std::uint8_t max_log2 = 0; // Multiple Message Capable: 0 to 5
};

// The bus numbers that a bridge has: requests for the buses `secondary` to `subordinate` go
// through it. All 0 where nobody has numbered them.
struct bridge_info {
  std::uint8_t primary = 0;     // the bus that it is on
  std::uint8_t secondary = 0;   // the one right below it
  std::uint8_t subordinate = 0; // the highest below it
};

template <config_access C>
class device {
public:
  device(C& c, address a) noexcept : c_(&c), a_(a) {}
  [[nodiscard]] address addr() const noexcept { return a_; }
  [[nodiscard]] C& config() const noexcept { return *c_; }

  // Offsets are of the function's 4 KiB configuration space: past it a read is all ones
  // and a write goes nowhere (a capability pointer near the end cannot alias the start).
  std::uint32_t read32(unsigned off) const noexcept {
    return off < 4096 ? c_->read32(a_, static_cast<std::uint16_t>(off & 0xffc)) : 0xffffffffu;
  }
  std::uint16_t read16(unsigned off) const noexcept {
    return static_cast<std::uint16_t>(read32(off) >> ((off & 2) * 8));
  }
  std::uint8_t read8(unsigned off) const noexcept {
    return static_cast<std::uint8_t>(read32(off) >> ((off & 3) * 8));
  }
  void write32(unsigned off, std::uint32_t v) noexcept {
    if (off < 4096)
      c_->write32(a_, static_cast<std::uint16_t>(off & 0xffc), v);
  }
  // Read-modify-write of the containing dword. `w1c_other` names the write-1-to-clear
  // bits of the dword's other half, which are written as zero rather than written back
  // (the status register's are, always, when writing the command register).
  void write16(unsigned off, std::uint16_t v, std::uint16_t w1c_other = 0) noexcept {
    std::uint32_t d = read32(off);
    const unsigned shift = (off & 2) * 8;
    if ((off & 0xffc) == reg::command && shift == 0)
      w1c_other = 0xffff;
    d &= ~(std::uint32_t{w1c_other} << (16 - shift));
    d = (d & ~(0xffffu << shift)) | (std::uint32_t{v} << shift);
    write32(off, d);
  }

  std::uint16_t vendor() const noexcept { return read16(reg::vendor_id); }
  std::uint16_t device_id() const noexcept { return read16(reg::vendor_id + 2); }
  std::uint8_t class_code() const noexcept { return read8(reg::revision + 3); }
  std::uint8_t subclass() const noexcept { return read8(reg::revision + 2); }
  std::uint8_t header_type() const noexcept { return read8(reg::header_type) & 0x7f; }
  bool multifunction() const noexcept { return read8(reg::header_type) & 0x80; }
  // What it is (kind.hpp), and whether that is `name`.
  [[nodiscard]] pci::kind kind() const noexcept { return {read32(reg::revision) >> 8}; }
  [[nodiscard]] bool is(const pci::kind& name) const noexcept { return kind().is(name); }
  // Its bus numbers, if it is a bridge to another PCI bus.
  [[nodiscard]] std::optional<bridge_info> bridge() const noexcept {
    if (header_type() != 1)
      return std::nullopt;
    const std::uint32_t buses = read32(reg::primary_bus);
    return bridge_info{static_cast<std::uint8_t>(buses), static_cast<std::uint8_t>(buses >> 8),
                       static_cast<std::uint8_t>(buses >> 16)};
  }
  // BARs the header has: six in a type 0 header, two in a bridge's, none otherwise.
  unsigned bar_count() const noexcept {
    const auto h = header_type();
    return h == 0 ? 6 : h == 1 ? 2 : 0;
  }

  void set_command(std::uint16_t set, std::uint16_t clear = 0) noexcept {
    write16(reg::command, static_cast<std::uint16_t>((read16(reg::command) & ~clear) | set));
  }

  // Decodes BAR i, sizing it with decoding disabled; the BAR and the command register
  // are restored. The size is the lowest address bit the BAR implements (a mask with
  // holes sizes as its lowest bit, as hardware decodes it). For the upper half of a
  // 64-bit BAR, and past bar_count(), returns an absent BAR.
  bar read_bar(unsigned i) noexcept {
    if (i >= bar_count())
      return {};
    const unsigned off = reg::bar0 + 4 * i;
    const std::uint16_t saved_cmd = read16(reg::command);
    write16(reg::command, saved_cmd & static_cast<std::uint16_t>(~(cmd::io | cmd::memory)));
    bar b;
    const std::uint32_t lo = read32(off);
    b.memory = !(lo & 1);
    if (b.memory) {
      b.is64 = ((lo >> 1) & 3) == 2;
      b.prefetchable = lo & 8;
      write32(off, ~0u);
      const std::uint32_t mask_lo = read32(off) & ~0xfu;
      write32(off, lo);
      std::uint64_t mask = mask_lo;
      std::uint64_t base = lo & ~0xfull;
      if (b.is64 && i + 1 < bar_count()) {
        const std::uint32_t hi = read32(off + 4);
        write32(off + 4, ~0u);
        const std::uint32_t mask_hi = read32(off + 4);
        write32(off + 4, hi);
        mask |= std::uint64_t{mask_hi} << 32;
        base |= std::uint64_t{hi} << 32;
      } else {
        b.is64 = false; // a 64-bit BAR in the last slot has no upper half: 32 bits
      }
      b.base = bus_addr{base};
      b.size = mask & (~mask + 1); // its lowest set bit; 0 when none is
    } else {
      write32(off, ~0u);
      const std::uint32_t m = read32(off) & 0xfffcu; // I/O decodes 16 bits here
      write32(off, lo);
      b.base = bus_addr{lo & ~0x3u};
      b.size = m & (~m + 1);
    }
    write16(reg::command, saved_cmd);
    return b;
  }

  // Offset of the first capability with `id` after `after` (0 = from the start), or 0.
  // At most max_capabilities entries are walked (a list that loops cannot hang it). A
  // caller that asks for one match after another bounds its own walk by the same number:
  // a list that loops has no last match.
  std::uint8_t find_capability(std::uint8_t id, std::uint8_t after = 0) const noexcept {
    if (!(read16(reg::status) & status::capability_list))
      return 0;
    std::uint8_t p = after ? read8(after + 1) : read8(reg::capabilities);
    for (unsigned guard = 0; p >= 0x40 && guard < max_capabilities; ++guard) {
      p &= 0xfc;
      if (read8(p) == id)
        return p;
      p = read8(p + 1);
    }
    return 0;
  }

  // Offset of the first extended capability with `id` after `after` (0 = from the start),
  // or 0 (PCIe 6.0, 7.6.3: a header of all zeros ends the list, and so does all ones, a
  // function with no extended space). At most 960 entries (the space's dwords) are walked,
  // and every pointer must lie at 0x100 or above.
  std::uint16_t find_ext_capability(std::uint16_t id, std::uint16_t after = 0) const noexcept {
    std::uint16_t p = reg::extended;
    if (after) {
      p = static_cast<std::uint16_t>(read32(after) >> 20) & 0xffc;
      if (p < reg::extended)
        return 0;
    }
    for (int guard = 0; guard < 960; ++guard) {
      const std::uint32_t h = read32(p);
      if (h == 0 || h == 0xffffffffu)
        return 0;
      if ((h & 0xffff) == id)
        return p;
      p = static_cast<std::uint16_t>(h >> 20) & 0xffc;
      if (p < reg::extended)
        return 0;
    }
    return 0;
  }

  bool read_msix(msix_info& out) const noexcept {
    std::uint8_t c = find_capability(cap::msix);
    if (!c)
      return false;
    out.cap_offset = c;
    out.table_size = static_cast<std::uint16_t>((read16(c + 2) & 0x7ff) + 1);
    std::uint32_t t = read32(c + 4), p = read32(c + 8);
    out.table_bar = static_cast<std::uint8_t>(t & 7);
    out.table_offset = t & ~7u;
    out.pba_bar = static_cast<std::uint8_t>(p & 7);
    out.pba_offset = p & ~7u;
    return true;
  }
  // The same, or nothing where it has no MSI-X.
  [[nodiscard]] std::optional<msix_info> msix() const noexcept {
    msix_info found;
    return read_msix(found) ? std::optional(found) : std::nullopt;
  }
  // Enabling sets MSI-X Enable and clears the Function Mask; disabling clears Enable.
  // MSI-X takes the place of INTx: enabling sets the command register's INTx Disable.
  void enable_msix(const msix_info& m, bool enable) noexcept {
    std::uint16_t ctl = read16(m.cap_offset + 2);
    ctl = enable ? static_cast<std::uint16_t>((ctl | 0x8000) & ~0x4000)
                 : static_cast<std::uint16_t>(ctl & ~0x8000);
    write16(m.cap_offset + 2, ctl);
    if (enable)
      set_command(cmd::intx_disable);
  }

  bool read_msi(msi_info& out) const noexcept {
    const std::uint8_t c = find_capability(cap::msi);
    if (!c)
      return false;
    const std::uint16_t ctl = read16(c + 2);
    out.cap_offset = c;
    out.is64 = ctl & (1u << 7);
    out.per_vector_mask = ctl & (1u << 8);
    const unsigned mmc = (ctl >> 1) & 7;
    out.max_log2 = static_cast<std::uint8_t>(mmc > 5 ? 5 : mmc);
    return true;
  }
  // The same, or nothing where it has no MSI.
  [[nodiscard]] std::optional<msi_info> msi() const noexcept {
    msi_info found;
    return read_msi(found) ? std::optional(found) : std::nullopt;
  }
  // Programs the message and enables 2^log2 vectors: vector v writes `data` with its low
  // log2 bits replaced by v (PCI Local Bus 3.0, 6.8.1.6), so those bits of `data` must be
  // zero. Every vector is unmasked where the function masks per vector, and INTx is
  // disabled. False, and nothing changed, for log2 past max_log2, a data value that is
  // not aligned to the count or wider than 16 bits, or an address above 4 GiB on a
  // 32-bit capability (or not dword aligned).
  bool enable_msi(const msi_info& m, dma_addr address, std::uint32_t data,
                  unsigned log2 = 0) noexcept {
    if (log2 > m.max_log2 || data > 0xffff || (data & ((1u << log2) - 1)) || (address.value & 3) ||
        (!m.is64 && address.value > 0xffffffffull))
      return false;
    const std::uint8_t c = m.cap_offset;
    std::uint16_t ctl = read16(c + 2);
    write16(c + 2, static_cast<std::uint16_t>(ctl & ~1u)); // disabled while it changes
    write32(c + 4, static_cast<std::uint32_t>(address.value));
    const std::uint8_t data_at = m.is64 ? 0x0c : 0x08;
    if (m.is64)
      write32(c + 8, static_cast<std::uint32_t>(address.value >> 32));
    write16(c + data_at, static_cast<std::uint16_t>(data));
    if (m.per_vector_mask)
      write32(c + data_at + 4, 0);
    set_command(cmd::intx_disable);
    ctl = static_cast<std::uint16_t>((ctl & ~0x70u) | (log2 << 4) | 1u);
    write16(c + 2, ctl);
    return true;
  }
  // Clears MSI Enable (INTx stays disabled: the caller enables it if it wants it).
  void disable_msi(const msi_info& m) noexcept {
    write16(m.cap_offset + 2, static_cast<std::uint16_t>(read16(m.cap_offset + 2) & ~1u));
  }
  // Masks (or unmasks) vector v where the function masks per vector; false otherwise.
  bool mask_msi(const msi_info& m, unsigned v, bool masked) noexcept {
    if (!m.per_vector_mask || v >= 32)
      return false;
    // Wider than the capability's offset: one near 0xff must not wrap into the header.
    const unsigned at = m.cap_offset + (m.is64 ? 0x10u : 0x0cu);
    const std::uint32_t bits = read32(at);
    write32(at, masked ? bits | (1u << v) : bits & ~(1u << v));
    return true;
  }

private:
  C* c_;
  address a_;
};

// Programs MSI-X table entry `i` (table is the mapped MMIO table) and unmasks it.
inline void write_msix_entry(volatile std::uint32_t* table, unsigned i, std::uint64_t msg_address,
                             std::uint32_t msg_data) noexcept {
  volatile std::uint32_t* e = table + 4 * i;
  e[3] = 1; // mask while updating
  e[0] = static_cast<std::uint32_t>(msg_address);
  e[1] = static_cast<std::uint32_t>(msg_address >> 32);
  e[2] = msg_data;
  e[3] = 0;
}

namespace detail {
// Buses already scanned: bridges that name the same secondary bus (a misconfigured or
// hostile topology) would otherwise rescan it once per path, exponentially in depth.
struct bus_set {
  std::uint32_t bits[8]{};
  bool insert(std::uint8_t b) noexcept {
    const std::uint32_t m = 1u << (b % 32);
    if (bits[b / 32] & m)
      return false;
    bits[b / 32] |= m;
    return true;
  }
};

template <config_access C, class F>
void scan_bus(C& c, std::uint8_t bus, F& f, int depth, bus_set& seen) {
  for (std::uint8_t d = 0; d < 32; ++d) {
    device<C> dev0(c, {bus, d, 0});
    if (absent(dev0.vendor()))
      continue;
    const std::uint8_t nfunc = dev0.multifunction() ? 8 : 1;
    for (std::uint8_t fn = 0; fn < nfunc; ++fn) {
      device<C> dev(c, {bus, d, fn});
      if (absent(dev.vendor()))
        continue;
      f(dev);
      if (dev.header_type() == 1 && depth < 8) {
        std::uint8_t sec = dev.read8(reg::secondary_bus);
        if (sec > bus && seen.insert(sec))
          scan_bus(c, sec, f, depth + 1, seen);
      }
    }
  }
}
} // namespace detail

// Calls f(device<C>&) for every function reachable from bus 0 through bridges as the
// firmware numbered them (nothing is assigned: pci::assign in topology.hpp does that);
// each bus is scanned once.
template <config_access C, class F>
void enumerate(C& c, F&& f) {
  detail::bus_set seen;
  seen.insert(0);
  detail::scan_bus(c, 0, f, 0, seen);
}
// The same from bus `first_bus` on, for a host bridge whose buses do not begin at 0.
template <config_access C, class F>
void enumerate(C& access, std::uint8_t first_bus, F&& visit) {
  detail::bus_set seen;
  seen.insert(first_bus);
  detail::scan_bus(access, first_bus, visit, 0, seen);
}

// Configuration access through ECAM (PCIe 6.0 7.2.2): a mapped window of `buses` buses
// from bus 0, 4 KiB per function at (bus << 20) | (device << 15) | (function << 12). A
// function outside the window reads all ones (no device) and ignores writes, as a missing
// device does. The platform maps the window as device memory.
struct ecam_access {
  volatile std::uint32_t* base = nullptr;
  unsigned buses = 0; // window size / 1 MiB, at most 256

  [[nodiscard]] std::uint32_t read32(address a, std::uint16_t off) const noexcept {
    const auto i = index(a, off);
    return i == npos ? 0xffffffffu : base[i];
  }
  void write32(address a, std::uint16_t off, std::uint32_t v) const noexcept {
    if (const auto i = index(a, off); i != npos)
      base[i] = v;
  }

private:
  static constexpr std::size_t npos = ~std::size_t{0};
  [[nodiscard]] std::size_t index(address a, std::uint16_t off) const noexcept {
    if (!base || a.bus >= buses || a.device >= 32 || a.function >= 8 || off >= 4096)
      return npos;
    return ((std::size_t{a.bus} << 20) | (std::size_t{a.device} << 15) |
            (std::size_t{a.function} << 12) | (off & 0xffcu)) /
           4;
  }
};
static_assert(config_access<ecam_access>);

} // namespace vtr::pci
