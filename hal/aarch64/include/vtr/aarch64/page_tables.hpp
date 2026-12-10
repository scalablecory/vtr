// AArch64 stage 1 identity translation tables, 4 KiB granule, 48-bit addresses (Arm ARM
// D8, VMSAv8-64): four levels, 512 entries each; level 0 holds only table descriptors,
// level 1 may hold 1 GiB blocks, level 2 2 MiB blocks, level 3 4 KiB pages. Pure
// descriptor arithmetic over tables in memory, so it is tested on the host; machine.cpp
// installs the result and does the TLB maintenance.
//
// The tables come from a fixed pool the caller supplies. A table's address is its
// pointer value: identity mapped on the target, and a host pointer (below 2^47, 4 KiB
// aligned) in the tests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace vtr::aarch64 {

// MAIR_EL1 attribute indexes. The layout keeps the first four as EDK2's ArmPkg sets them
// (device nGnRnE, normal non-cacheable, write-through, write-back), so switching from the
// firmware's tables to these never reinterprets a live mapping's memory type; index 4 is
// device nGnRE, the type for device registers.
inline constexpr std::uint64_t mair_value =
    0x00ull | (0x44ull << 8) | (0xbbull << 16) | (0xffull << 24) | (0x04ull << 32);
enum class memory : std::uint8_t {
  device_strict = 0,
  normal_nc = 1,
  normal_wt = 2,
  normal = 3,
  device = 4
};

struct mapping {
  memory type = memory::normal;
  bool write = true;
  bool execute = false;
  friend constexpr bool operator==(const mapping&, const mapping&) = default;
};

struct translation {
  mapping attrs;
  unsigned level = 0;           // 1, 2 or 3: the level of the block or page
  std::uint64_t block_size = 0; // 1 GiB, 2 MiB or 4 KiB
};

using table = std::uint64_t[512];

namespace pte {
inline constexpr std::uint64_t valid = 1, table_or_page = 2, af = 1ull << 10, ro = 1ull << 7,
                               sh_inner = 3ull << 8, pxn = 1ull << 53, uxn = 1ull << 54,
                               addr_mask = 0x0000fffffffff000ull;
constexpr std::uint64_t attr_index(memory m) noexcept { return std::uint64_t(m) << 2; }
} // namespace pte

class identity_map {
public:
  static constexpr std::uint64_t page = 4096;
  static constexpr std::uint64_t max_address = std::uint64_t{1} << 48;

  // `pool`: zeroed, 4 KiB-aligned tables; the first becomes level 0.
  explicit identity_map(std::span<table> pool) noexcept : pool_(pool) {
    if (!pool_.empty())
      used_ = 1;
  }

  [[nodiscard]] std::uint64_t root() const noexcept {
    return pool_.empty() ? 0 : reinterpret_cast<std::uint64_t>(&pool_[0][0]);
  }
  [[nodiscard]] std::size_t tables_used() const noexcept { return used_; }
  [[nodiscard]] std::size_t tables_free() const noexcept { return pool_.size() - used_; }

  // Maps [start, end) (page aligned) with `m`, replacing what was there: the largest
  // blocks that fit, a block split into the next level where only part of it changes.
  // False if the range is empty, unaligned or past 2^48, or the pool runs out (the part
  // mapped before stays mapped; the caller treats it as fatal).
  bool map(std::uint64_t start, std::uint64_t end, mapping m) noexcept {
    if (!range_ok(start, end))
      return false;
    return apply(start, end, m, true);
  }
  // Maps [start, end) (page aligned) to the physical memory from `phys` (page aligned)
  // instead of itself: a window the identity map leaves unused (decision 0037: started
  // cores' stacks, with guard pages, without changing a live mapping). Blocks where both
  // sides are block aligned, pages otherwise. False, changing nothing, if the range is bad,
  // `phys` is unaligned or past 2^48, or any page of the range is mapped already; false
  // if the pool runs out (the part mapped before stays mapped).
  bool map_window(std::uint64_t start, std::uint64_t end, std::uint64_t phys, mapping m) noexcept {
    if (!range_ok(start, end) || (phys & (page - 1)) || phys >= max_address ||
        end - start > max_address - phys)
      return false;
    for (std::uint64_t a = start; a < end; a += page)
      if (lookup(a))
        return false;
    offset_ = phys - start; // modulo 2^64: the leaves add it back
    const bool ok = apply(start, end, m, true);
    offset_ = 0;
    return ok;
  }
  // Removes [start, end) (page aligned), splitting blocks that are only partly removed.
  bool unmap(std::uint64_t start, std::uint64_t end) noexcept {
    if (!range_ok(start, end))
      return false;
    return apply(start, end, {}, false);
  }
  // What `addr` translates to, or nullopt if unmapped.
  [[nodiscard]] std::optional<translation> lookup(std::uint64_t addr) const noexcept {
    if (pool_.empty() || addr >= max_address)
      return std::nullopt;
    const std::uint64_t* t = pool_[0];
    for (unsigned level = 0; level < 4; ++level) {
      const std::uint64_t d = t[index(addr, level)];
      if (!(d & pte::valid))
        return std::nullopt;
      if (level < 3 && (d & pte::table_or_page)) {
        t = reinterpret_cast<const std::uint64_t*>(d & pte::addr_mask);
        continue;
      }
      if (level == 0)
        return std::nullopt; // no blocks at level 0
      return translation{decode(d), level, block_size(level)};
    }
    return std::nullopt;
  }
  // The physical address `addr` translates to, or nullopt if unmapped.
  [[nodiscard]] std::optional<std::uint64_t> translate(std::uint64_t addr) const noexcept {
    if (pool_.empty() || addr >= max_address)
      return std::nullopt;
    const std::uint64_t* t = pool_[0];
    for (unsigned level = 0; level < 4; ++level) {
      const std::uint64_t d = t[index(addr, level)];
      if (!(d & pte::valid))
        return std::nullopt;
      if (level < 3 && (d & pte::table_or_page)) {
        t = reinterpret_cast<const std::uint64_t*>(d & pte::addr_mask);
        continue;
      }
      if (level == 0)
        return std::nullopt;
      const std::uint64_t size = block_size(level);
      return (d & pte::addr_mask & ~(size - 1)) | (addr & (size - 1));
    }
    return std::nullopt;
  }
  // Whether every page of [start, end) is unmapped, or mapped with `m`; false for a bad
  // range.
  [[nodiscard]] bool absent_or(std::uint64_t start, std::uint64_t end, mapping m) const noexcept {
    if (!range_ok(start, end))
      return false;
    for (std::uint64_t a = start; a < end;) {
      const auto t = lookup(a);
      if (t && !(t->attrs == m))
        return false;
      // Skip to the end of this block (or of the unmapped 4 KiB, conservatively).
      const std::uint64_t step = t ? t->block_size : page;
      const std::uint64_t next = (a & ~(step - 1)) + step;
      a = next;
    }
    return true;
  }

  static constexpr std::uint64_t block_size(unsigned level) noexcept {
    return std::uint64_t{1} << (12 + 9 * (3 - level));
  }
  static constexpr std::uint64_t encode(std::uint64_t addr, mapping m, unsigned level) noexcept {
    std::uint64_t d = (addr & pte::addr_mask) | pte::valid | pte::af | pte::attr_index(m.type) |
                      pte::sh_inner | pte::uxn;
    if (level == 3)
      d |= pte::table_or_page;
    if (!m.write)
      d |= pte::ro;
    const bool device = m.type == memory::device || m.type == memory::device_strict;
    if (!m.execute || device)
      d |= pte::pxn;
    return d;
  }
  static constexpr mapping decode(std::uint64_t d) noexcept {
    return {static_cast<memory>((d >> 2) & 7), !(d & pte::ro), !(d & pte::pxn)};
  }

private:
  [[nodiscard]] static bool range_ok(std::uint64_t start, std::uint64_t end) noexcept {
    return start < end && end <= max_address && !(start & (page - 1)) && !(end & (page - 1));
  }
  static constexpr unsigned index(std::uint64_t addr, unsigned level) noexcept {
    return static_cast<unsigned>((addr >> (12 + 9 * (3 - level))) & 511);
  }
  std::uint64_t* new_table() noexcept {
    if (used_ >= pool_.size())
      return nullptr;
    std::uint64_t* t = pool_[used_++];
    for (unsigned i = 0; i < 512; ++i)
      t[i] = 0;
    return t;
  }

  bool apply(std::uint64_t start, std::uint64_t end, mapping m, bool present) noexcept {
    return walk(pool_[0], 0, 0, start, end, m, present);
  }
  // Applies the change to [start, end) within the table at `level` covering from `base`.
  bool walk(std::uint64_t* t, unsigned level, std::uint64_t base, std::uint64_t start,
            std::uint64_t end, mapping m, bool present) noexcept {
    const std::uint64_t size = block_size(level);
    for (unsigned i = index(start, level); i < 512; ++i) {
      const std::uint64_t lo = base + std::uint64_t{i} * size, hi = lo + size;
      if (lo >= end)
        break;
      const std::uint64_t s = start > lo ? start : lo, e = end < hi ? end : hi;
      std::uint64_t& d = t[i];
      // A whole entry becomes a block (or page) when its target is aligned to it: always
      // for the identity map, not always for a window (map_window).
      const bool whole = s == lo && e == hi && ((lo + offset_) & (size - 1)) == 0;
      if (whole && level >= 1) {
        d = present ? encode(lo + offset_, m, level) : 0;
        continue;
      }
      // Part of this entry: descend, creating or splitting the next level.
      if (!(d & pte::valid)) {
        if (!present)
          continue;
        std::uint64_t* n = new_table();
        if (!n)
          return false;
        d = reinterpret_cast<std::uint64_t>(n) | pte::valid | pte::table_or_page;
      } else if (!(d & pte::table_or_page)) {
        // A block: split it into the next level with the same attributes and output
        // addresses (the block's own, which a window's block does not share with `lo`).
        std::uint64_t* n = new_table();
        if (!n)
          return false;
        const mapping old = decode(d);
        const std::uint64_t sub = block_size(level + 1), out = d & pte::addr_mask;
        for (unsigned k = 0; k < 512; ++k)
          n[k] = encode(out + std::uint64_t{k} * sub, old, level + 1);
        d = reinterpret_cast<std::uint64_t>(n) | pte::valid | pte::table_or_page;
      }
      if (!walk(reinterpret_cast<std::uint64_t*>(d & pte::addr_mask), level + 1, lo, s, e, m,
                present))
        return false;
    }
    return true;
  }

  std::span<table> pool_;
  std::size_t used_ = 0;
  std::uint64_t offset_ = 0; // physical minus virtual, while map_window applies
};

} // namespace vtr::aarch64
