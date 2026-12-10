// PCI configuration space: enumeration, BARs, capabilities and MSI-X. Portable: the platform
// supplies configuration access (port I/O, ECAM or a simulation) through `config_access`.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/core/address.hpp>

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
inline constexpr std::uint16_t vendor_id = 0x00, command = 0x04, status = 0x06, revision = 0x08,
                               header_type = 0x0e, bar0 = 0x10, secondary_bus = 0x19,
                               capabilities = 0x34;
}
namespace cmd {
inline constexpr std::uint16_t io = 1u << 0, memory = 1u << 1, bus_master = 1u << 2,
                               intx_disable = 1u << 10;
}
namespace cap {
inline constexpr std::uint8_t msi = 0x05, vendor = 0x09, msix = 0x11;
}

// A BAR's base is a PCI bus address (in I/O space for an I/O BAR): the CPU reaches it
// through the host bridge's window (host_bridge::to_phys), not at the same number.
struct bar {
  bus_addr base{};
  std::uint64_t size = 0;
  bool memory = false;
  bool is64 = false;
  bool prefetchable = false;
  [[nodiscard]] bool present() const noexcept { return size != 0; }
};

// The memory windows through which a host bridge forwards CPU physical addresses to PCI
// bus addresses (devicetree `ranges`, ACPI _CRS), up to `max_windows`. A BAR range is
// reachable only inside one window.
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
  constexpr bool add(window w) noexcept {
    if (count_ == max_windows || w.size == 0)
      return false;
    windows_[count_++] = w;
    return true;
  }
  [[nodiscard]] constexpr std::size_t windows() const noexcept { return count_; }

  // Where the CPU reaches bus range [a, a + size); nothing if no one window holds it.
  [[nodiscard]] constexpr std::optional<phys_addr> to_phys(bus_addr a,
                                                           std::uint64_t size) const noexcept {
    for (std::size_t i = 0; i < count_; ++i)
      if (const auto p = windows_[i].translate(a, size))
        return p;
    return std::nullopt;
  }

private:
  window windows_[max_windows]{};
  std::size_t count_ = 0;
};

struct msix_info {
  std::uint16_t table_size = 0; // entries
  std::uint8_t table_bar = 0;
  std::uint32_t table_offset = 0;
  std::uint8_t pba_bar = 0;
  std::uint32_t pba_offset = 0;
  std::uint8_t cap_offset = 0;
};

template <config_access C>
class device {
public:
  device(C& c, address a) noexcept : c_(&c), a_(a) {}
  [[nodiscard]] address addr() const noexcept { return a_; }

  std::uint32_t read32(std::uint16_t off) const noexcept { return c_->read32(a_, off & 0xffc); }
  std::uint16_t read16(std::uint16_t off) const noexcept {
    return static_cast<std::uint16_t>(read32(off) >> ((off & 2) * 8));
  }
  std::uint8_t read8(std::uint16_t off) const noexcept {
    return static_cast<std::uint8_t>(read32(off) >> ((off & 3) * 8));
  }
  void write32(std::uint16_t off, std::uint32_t v) noexcept { c_->write32(a_, off & 0xffc, v); }
  // Read-modify-write of the containing dword. The status register's write-1-to-clear bits
  // are never written back.
  void write16(std::uint16_t off, std::uint16_t v) noexcept {
    std::uint32_t d = read32(off);
    if ((off & 0xffc) == reg::command)
      d &= 0x0000ffffu;
    const unsigned shift = (off & 2) * 8;
    d = (d & ~(0xffffu << shift)) | (std::uint32_t{v} << shift);
    write32(off, d);
  }

  std::uint16_t vendor() const noexcept { return read16(reg::vendor_id); }
  std::uint16_t device_id() const noexcept { return read16(reg::vendor_id + 2); }
  std::uint8_t class_code() const noexcept { return read8(reg::revision + 3); }
  std::uint8_t subclass() const noexcept { return read8(reg::revision + 2); }
  std::uint8_t header_type() const noexcept { return read8(reg::header_type) & 0x7f; }
  bool multifunction() const noexcept { return read8(reg::header_type) & 0x80; }

  void set_command(std::uint16_t set, std::uint16_t clear = 0) noexcept {
    write16(reg::command, static_cast<std::uint16_t>((read16(reg::command) & ~clear) | set));
  }

  // Decodes BAR i, sizing it with decoding disabled. For the upper half of a 64-bit BAR
  // returns an absent BAR.
  bar read_bar(unsigned i) noexcept {
    if (i >= 6 || header_type() != 0)
      return {};
    const std::uint16_t off = static_cast<std::uint16_t>(reg::bar0 + 4 * i);
    const std::uint16_t saved_cmd = read16(reg::command);
    write16(reg::command, saved_cmd & static_cast<std::uint16_t>(~(cmd::io | cmd::memory)));
    bar b;
    std::uint32_t lo = read32(off);
    b.memory = !(lo & 1);
    if (b.memory) {
      b.is64 = ((lo >> 1) & 3) == 2;
      b.prefetchable = lo & 8;
      write32(off, ~0u);
      std::uint32_t mask_lo = read32(off) & ~0xfu;
      write32(off, lo);
      std::uint64_t mask = 0xffffffff00000000ull | mask_lo;
      std::uint64_t base = lo & ~0xfull;
      if (b.is64 && i < 5) {
        std::uint32_t hi = read32(off + 4);
        write32(off + 4, ~0u);
        std::uint32_t mask_hi = read32(off + 4);
        write32(off + 4, hi);
        mask = (std::uint64_t{mask_hi} << 32) | mask_lo;
        base |= std::uint64_t{hi} << 32;
      }
      b.base = bus_addr{base};
      b.size = mask_lo == 0 && !b.is64 ? 0 : (~mask + 1);
    } else {
      write32(off, ~0u);
      std::uint32_t m = read32(off) & ~0x3u;
      write32(off, lo);
      b.base = bus_addr{lo & ~0x3u};
      b.size = m ? ((~m & 0xffffu) + 1) : 0;
    }
    write16(reg::command, saved_cmd);
    return b;
  }

  // Offset of the first capability with `id` after `after` (0 = from the start), or 0.
  std::uint8_t find_capability(std::uint8_t id, std::uint8_t after = 0) const noexcept {
    if (!(read16(reg::status) & (1u << 4)))
      return 0;
    std::uint8_t p = after ? read8(after + 1) : read8(reg::capabilities);
    for (int guard = 0; p >= 0x40 && guard < 48; ++guard) {
      p &= 0xfc;
      if (read8(p) == id)
        return p;
      p = read8(p + 1);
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
  void enable_msix(const msix_info& m, bool enable) noexcept {
    std::uint16_t ctl = read16(m.cap_offset + 2);
    ctl = enable ? static_cast<std::uint16_t>((ctl | 0x8000) & ~0x4000)
                 : static_cast<std::uint16_t>(ctl & ~0x8000);
    write16(m.cap_offset + 2, ctl);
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
    if (dev0.vendor() == 0xffff)
      continue;
    const std::uint8_t nfunc = dev0.multifunction() ? 8 : 1;
    for (std::uint8_t fn = 0; fn < nfunc; ++fn) {
      device<C> dev(c, {bus, d, fn});
      if (dev.vendor() == 0xffff)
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

// Calls f(device<C>&) for every function reachable from bus 0 through bridges; each bus
// is scanned once.
template <config_access C, class F>
void enumerate(C& c, F&& f) {
  detail::bus_set seen;
  seen.insert(0);
  detail::scan_bus(c, 0, f, 0, seen);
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
