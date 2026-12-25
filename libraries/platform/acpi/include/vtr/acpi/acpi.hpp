// Read-only ACPI table discovery: RSDP, XSDT/RSDT, table lookup with checksum validation,
// and what a starting kernel asks of the MADT, the MCFG and the SRAT. Portable: tables are
// addressed through a caller-supplied physical-to-virtual translation (identity on the M1
// platform). Every length is bounds-checked; malformed tables are rejected, not trusted.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/acpi/entries.hpp>
#include <vtr/acpi/madt.hpp>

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

// What `basic_tables` reads memory through: maps a physical address and a length to readable
// memory, or answers nullptr. It must not throw.
template <class F>
concept translation = requires(const F& f, std::uint64_t phys, std::size_t len) {
  { f(phys, len) } -> std::convertible_to<const std::byte*>;
};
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

// Where the root pointer is in `mapped`, the memory from physical address `address` on: its
// own address, or nothing. A BIOS leaves it on a multiple of 16 between 0xe0000 and 1 MiB;
// UEFI says where it is, and there is nothing to search. A pointer counts if all of it is in
// `mapped` and its checksums are right.
[[nodiscard]] inline std::optional<std::uint64_t> search(std::span<const std::byte> mapped,
                                                         std::uint64_t address) noexcept {
  for (std::size_t at = -address % 16; at < mapped.size(); at += 16) {
    const auto rest = mapped.subspan(at);
    if (rest.size() < 20 || std::memcmp(rest.data(), "RSD PTR ", 8) != 0 ||
        !checksum_ok(rest.data(), 20))
      continue;
    if (load<std::uint8_t>(rest.data() + 15) >= 2) {
      const std::uint32_t len = rest.size() < 36 ? 0 : load<std::uint32_t>(rest.data() + 20);
      if (len < 36 || len > rest.size() || !checksum_ok(rest.data(), len))
        continue;
    }
    return address + at;
  }
  return std::nullopt;
}

// One table, checked. The bytes are the firmware's.
class table {
public:
  table() = default;
  // `bytes` is a whole table, 36 bytes at least.
  explicit table(std::span<const std::byte> bytes) noexcept : bytes_(bytes) {}
  // Its four letters, "APIC" for one.
  [[nodiscard]] std::string_view name() const noexcept {
    return bytes_.empty() ? std::string_view()
                          : std::string_view(reinterpret_cast<const char*>(bytes_.data()), 4);
  }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return bytes_; }

private:
  std::span<const std::byte> bytes_; // from the first letter on
};

// The tables of a machine, read through a translation that it holds. The class `tables`
// below is the one whose translation is a plain function.
template <translation Translate>
class basic_tables {
public:
  // There are no tables until `init` has found them.
  constexpr explicit basic_tables(Translate translate) noexcept : tr_(std::move(translate)) {}

  // Validates the RSDP (and its extended checksum for revision >= 2) and the list of tables.
  std::expected<void, error> init(std::uint64_t rsdp_phys) noexcept {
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

  // At one table, or at the end. Forward only. It points to the `basic_tables`.
  class iterator {
  public:
    using value_type = table;
    using difference_type = std::ptrdiff_t;

    iterator() = default;
    [[nodiscard]] table operator*() const noexcept { return now_; }
    iterator& operator++() noexcept {
      next();
      return *this;
    }
    iterator operator++(int) noexcept {
      const iterator old = *this;
      next();
      return old;
    }
    friend bool operator==(const iterator& a, const iterator& b) noexcept {
      return a.rest_.data() == b.rest_.data() && a.now_.bytes().data() == b.now_.bytes().data();
    }
    friend bool operator==(const iterator& here, std::default_sentinel_t) noexcept {
      return here.now_.bytes().empty();
    }

  private:
    friend class basic_tables;
    void next() noexcept {
      now_ = {};
      while (now_.bytes().empty() && rest_.size() >= of_->entry_size_) {
        const std::byte* h =
            of_->header_at(of_->entry_size_ == 8 ? load<std::uint64_t>(rest_.data())
                                                 : load<std::uint32_t>(rest_.data()));
        rest_ = rest_.subspan(of_->entry_size_);
        if (h)
          now_ = table({h, load<std::uint32_t>(h + 4)});
      }
    }

    const basic_tables* of_ = nullptr;
    std::span<const std::byte> rest_; // of the list, behind the table at now_
    table now_;                       // empty at the end
  };

  // Every table in the list, in its order. As with `find`, a damaged one is not there. The
  // checksum of each is computed as the loop comes to it.
  [[nodiscard]] iterator begin() const noexcept {
    iterator first;
    first.of_ = this;
    if (const std::byte* root = header_at(root_))
      first.rest_ = {root + 36, load<std::uint32_t>(root + 4) - 36};
    first.next();
    return first;
  }
  [[nodiscard]] static std::default_sentinel_t end() noexcept { return {}; }

  // The memory of each node, from the SRAT, in its order: a range of `memory_piece`. Empty
  // on a machine that does not say; one with a single node need not.
  [[nodiscard]] auto memory_nodes() const noexcept {
    return detail::answers<memory_piece, &detail::memory_of>(find("SRAT"));
  }
  // The node of each processor, from the SRAT: a range of `processor`. It is no list of the
  // processors that run: a place where one can be plugged in may be in it.
  [[nodiscard]] auto processor_nodes() const noexcept {
    return detail::answers<processor, &detail::processor_of>(find("SRAT"));
  }

  // Where the legacy (ISA) interrupt `irq`, 0 to 15, arrives: 4 is the first serial port's.
  // Nothing if no I/O APIC has it, or if the number belongs to another interrupt (2, where
  // the timer has moved there). How many inputs the I/O APIC has is in its version register
  // only: compare `pin` with it.
  [[nodiscard]] std::optional<interrupt_pin> interrupt_input(unsigned irq) const noexcept {
    return detail::interrupt_input(find("APIC"), irq);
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
  // Calls `visit(apic_id)` for each processor the MADT marks enabled (flags bit 0; an
  // online-capable one is not running and is skipped), local APIC (type 0) and x2APIC
  // (type 9) entries alike, in table order; stops early when it returns false. A truncated
  // or malformed entry ends the walk. Returns the number of calls.
  template <class F>
  unsigned for_each_processor(F&& visit) const noexcept {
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
      if (!visit(id))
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
  // The same ids into `out`, and whether no processor is missing from them. Not complete: a
  // longer list than `out`, no MADT, or one that cannot be read to its end.
  [[nodiscard]] processor_list list_processors(std::span<std::uint32_t> out,
                                               std::uint32_t boot) const noexcept {
    return detail::list_processors(find("APIC"), out, boot);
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

protected:
  Translate tr_; // how it reads memory

private:
  std::uint64_t root_ = 0; // the list of tables, once `init` has found it
  std::uint32_t entry_size_ = 8;
  std::uint8_t revision_ = 0;
};

// The tables of a machine whose memory is read through a plain function.
class tables : public basic_tables<translate_fn> {
public:
  constexpr tables() noexcept : basic_tables(&identity) {}
  // As basic_tables::init, through `t`.
  std::expected<void, error> init(std::uint64_t rsdp_phys, translate_fn t = &identity) noexcept {
    tr_ = t;
    return basic_tables::init(rsdp_phys);
  }
};

} // namespace vtr::acpi
