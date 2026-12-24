// Read-only ACPI table discovery: RSDP, XSDT/RSDT, table lookup with checksum validation,
// and the MADT fields the platform needs. Portable: tables are addressed through a
// caller-supplied physical-to-virtual translation (identity on the M1 platform). Every
// length is bounds-checked; malformed tables are rejected, not trusted.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>

namespace vtr::acpi {

struct table_header {
  char signature[4];
  std::uint32_t length;
  std::uint8_t revision;
  std::uint8_t checksum;
  char oem_id[6];
  char oem_table_id[8];
  std::uint32_t oem_revision;
  std::uint32_t creator_id;
  std::uint32_t creator_revision;
};
static_assert(sizeof(table_header) == 36);

inline bool checksum_ok(const void* p, std::size_t n) noexcept {
  std::uint8_t s = 0;
  auto* b = static_cast<const std::uint8_t*>(p);
  for (std::size_t i = 0; i < n; ++i)
    s = static_cast<std::uint8_t>(s + b[i]);
  return s == 0;
}

template <class T>
T load(const std::byte* p) noexcept {
  T v;
  std::memcpy(&v, p, sizeof v);
  return v;
}

// Maps a physical address and length to readable memory, or nullptr.
using translate_fn = const std::byte* (*)(std::uint64_t phys, std::size_t len) noexcept;

inline const std::byte* identity(std::uint64_t phys, std::size_t) noexcept {
  return reinterpret_cast<const std::byte*>(static_cast<std::uintptr_t>(phys));
}

// One ECAM window of the MCFG (PCI Firmware Specification 3.3, 4.1.2): configuration space
// of buses first_bus to last_bus, bus b's at base + (b << 20). `base` is where bus 0's
// would be even when first_bus is not 0 (as the specification and Linux read it).
struct mcfg_window {
  std::uint64_t base = 0; // 0: no window
  std::uint8_t first_bus = 0, last_bus = 0;
};

struct madt_info {
  std::uint32_t local_apic_address = 0;
  unsigned processors = 0; // enabled or online-capable local APICs / x2APICs
  std::uint32_t io_apic_address = 0;
  bool has_8259 = false;
};

// Why there are no tables.
enum class error : std::uint8_t {
  no_root_pointer,  // nothing readable at the address, or no RSDP there
  bad_root_pointer, // an RSDP whose checksum or length is wrong
  bad_table_list,   // the XSDT or RSDT it points to is missing, or fails the same checks
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::no_root_pointer:
    return "no ACPI tables at this address";
  case error::bad_root_pointer:
    return "the pointer to the ACPI tables is damaged";
  case error::bad_table_list:
    return "the list of ACPI tables is missing or damaged";
  }
  return "unknown error";
}

class tables {
public:
  // Validates the RSDP (and its extended checksum for revision >= 2) and the list of tables.
  std::expected<void, error> init(std::uint64_t rsdp_phys, translate_fn t = &identity) noexcept {
    tr_ = t;
    const std::byte* r = tr_(rsdp_phys, 36);
    if (!r || std::memcmp(r, "RSD PTR ", 8) != 0)
      return std::unexpected(error::no_root_pointer);
    if (!checksum_ok(r, 20))
      return std::unexpected(error::bad_root_pointer);
    revision_ = load<std::uint8_t>(r + 15);
    if (revision_ >= 2) {
      // The extended length comes from the table: map that much before summing it.
      std::uint32_t len = load<std::uint32_t>(r + 20);
      if (len < 36 || len > 4096 || !(r = tr_(rsdp_phys, len)) || !checksum_ok(r, len))
        return std::unexpected(error::bad_root_pointer);
      root_ = load<std::uint64_t>(r + 24);
      entry_size_ = 8;
    } else {
      root_ = load<std::uint32_t>(r + 16);
      entry_size_ = 4;
    }
    const std::byte* h = header_at(root_);
    if (!h || std::memcmp(h, entry_size_ == 8 ? "XSDT" : "RSDT", 4) != 0)
      return std::unexpected(error::bad_table_list);
    return {};
  }

  // The `index`th table (from 0) with `sig`, validated, or an empty span.
  std::span<const std::byte> find(const char (&sig)[5], unsigned index = 0) const noexcept {
    const std::byte* root = header_at(root_);
    if (!root)
      return {};
    const std::uint32_t len = load<std::uint32_t>(root + 4);
    for (std::uint32_t off = 36; off + entry_size_ <= len; off += entry_size_) {
      std::uint64_t p =
          entry_size_ == 8 ? load<std::uint64_t>(root + off) : load<std::uint32_t>(root + off);
      const std::byte* h = header_at(p);
      if (h && std::memcmp(h, sig, 4) == 0 && index-- == 0)
        return {h, load<std::uint32_t>(h + 4)};
    }
    return {};
  }

  [[nodiscard]] madt_info madt() const noexcept {
    madt_info m;
    auto t = find("APIC");
    if (t.size() < 44)
      return m;
    m.local_apic_address = load<std::uint32_t>(t.data() + 36);
    m.has_8259 = load<std::uint32_t>(t.data() + 40) & 1;
    for (std::size_t off = 44; off + 2 <= t.size();) {
      const auto type = load<std::uint8_t>(t.data() + off);
      const auto len = load<std::uint8_t>(t.data() + off + 1);
      if (len < 2 || off + len > t.size())
        break;
      const std::byte* e = t.data() + off;
      if (type == 0 && len >= 8 && (load<std::uint32_t>(e + 4) & 3))
        ++m.processors;
      else if (type == 9 && len >= 16 && (load<std::uint32_t>(e + 8) & 3))
        ++m.processors;
      else if (type == 1 && len >= 12 && !m.io_apic_address)
        m.io_apic_address = load<std::uint32_t>(e + 4);
      off += len;
    }
    return m;
  }
  // Calls `f(apic_id)` for each processor the MADT marks enabled (flags bit 0; an
  // online-capable one is not running and is skipped), local APIC (type 0) and x2APIC
  // (type 9) entries alike, in table order; stops early when `f` returns false. A truncated
  // or malformed entry ends the walk. Returns the number of calls.
  template <class F>
  unsigned for_each_processor(F&& f) const noexcept {
    auto t = find("APIC");
    unsigned n = 0;
    if (t.size() < 44)
      return n;
    for (std::size_t off = 44; off + 2 <= t.size();) {
      const auto type = load<std::uint8_t>(t.data() + off);
      const auto len = load<std::uint8_t>(t.data() + off + 1);
      if (len < 2 || off + len > t.size())
        break;
      const std::byte* e = t.data() + off;
      off += len;
      std::uint32_t id = 0;
      if (type == 0 && len >= 8 && (load<std::uint32_t>(e + 4) & 1))
        id = load<std::uint8_t>(e + 3);
      else if (type == 9 && len >= 16 && (load<std::uint32_t>(e + 8) & 1))
        id = load<std::uint32_t>(e + 4);
      else
        continue;
      ++n;
      if (!f(id))
        break;
    }
    return n;
  }
  // The distinct enabled processor ids, `first` (the boot core's) at out[0]: an id listed
  // twice (a LAPIC and an x2APIC entry for one core: firmware is untrusted input) is
  // reported once, so a caller starting each core starts none twice (M3 review M3A-5).
  // Returns how many ids were stored, at most out.size().
  unsigned processor_ids(std::span<std::uint32_t> out, std::uint32_t first) const noexcept {
    if (out.empty())
      return 0;
    out[0] = first;
    unsigned n = 1;
    for_each_processor([&](std::uint32_t id) {
      for (unsigned i = 0; i < n; ++i)
        if (out[i] == id)
          return true;
      if (n == out.size())
        return false;
      out[n++] = id;
      return true;
    });
    return n;
  }
  // The MCFG's window for PCI segment `segment` (the first entry naming it), or an empty
  // one: no MCFG, none for that segment, or the entry is malformed (no base, a bus range
  // that ends before it starts, or a base whose window would wrap past 2^64).
  [[nodiscard]] mcfg_window mcfg(std::uint16_t segment = 0) const noexcept {
    auto t = find("MCFG");
    for (std::size_t off = 44; off + 16 <= t.size(); off += 16) {
      const std::byte* e = t.data() + off;
      if (load<std::uint16_t>(e + 8) != segment)
        continue;
      mcfg_window w{load<std::uint64_t>(e), load<std::uint8_t>(e + 10), load<std::uint8_t>(e + 11)};
      if (w.base == 0 || w.last_bus < w.first_bus || (w.base & 0xfffff) != 0 ||
          w.base > ~std::uint64_t{0} - ((std::uint64_t{w.last_bus} + 1) * (1u << 20) - 1))
        return {};
      return w;
    }
    return {};
  }
  [[nodiscard]] std::uint8_t revision() const noexcept { return revision_; }

private:
  const std::byte* header_at(std::uint64_t phys) const noexcept {
    if (!phys)
      return nullptr;
    const std::byte* h = tr_(phys, 36);
    if (!h)
      return nullptr;
    std::uint32_t len = load<std::uint32_t>(h + 4);
    if (len < 36 || len > (1u << 24))
      return nullptr;
    h = tr_(phys, len);
    return h && checksum_ok(h, len) ? h : nullptr;
  }

  translate_fn tr_ = &identity;
  std::uint64_t root_ = 0;
  std::uint32_t entry_size_ = 8;
  std::uint8_t revision_ = 0;
};

} // namespace vtr::acpi
