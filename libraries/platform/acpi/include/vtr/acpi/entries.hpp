// The records inside an ACPI table, one after the other, for a `for` loop, and what the
// SRAT's records say about memory and processors (ACPI 6.5, 5.2.12 and 5.2.16).
//
// Everything here points into the table's bytes, which must outlive it. A record that is
// shorter than its own two first bytes, or longer than what is left of the table, ends the
// loop: nothing says where the next one would be. A whole loop reads each byte at most
// twice.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>

namespace vtr::acpi {

// The number at `from`, at any alignment.
template <class T>
T load(const std::byte* from) noexcept {
  T v;
  std::memcpy(&v, from, sizeof v);
  return v;
}

// One record. `bytes` begins with its type and its length, as the specification counts its
// offsets, and has at least those two.
struct entry {
  std::uint8_t type = 0;
  std::span<const std::byte> bytes;
};

// The records of a table from some offset on.
class entry_range {
public:
  // At one record, or at the end. Forward only.
  class iterator {
  public:
    using value_type = entry;
    using difference_type = std::ptrdiff_t;

    iterator() = default;
    explicit iterator(std::span<const std::byte> rest) noexcept : rest_(rest) { settle(); }
    [[nodiscard]] entry operator*() const noexcept {
      return {load<std::uint8_t>(rest_.data()), rest_.first(length_)};
    }
    iterator& operator++() noexcept {
      rest_ = rest_.subspan(length_);
      settle();
      return *this;
    }
    iterator operator++(int) noexcept {
      const iterator old = *this;
      ++*this;
      return old;
    }
    friend bool operator==(const iterator& a, const iterator& b) noexcept {
      return a.rest_.data() == b.rest_.data() && a.length_ == b.length_;
    }
    friend bool operator==(const iterator& here, std::default_sentinel_t) noexcept {
      return here.length_ == 0;
    }

  private:
    void settle() noexcept {
      length_ = rest_.size() < 2 ? 0 : load<std::uint8_t>(rest_.data() + 1);
      if (length_ < 2 || length_ > rest_.size())
        length_ = 0;
    }

    std::span<const std::byte> rest_; // the table from this record on
    std::size_t length_ = 0;          // of this record; 0 at the end
  };

  explicit entry_range(std::span<const std::byte> records) noexcept : records_(records) {}
  [[nodiscard]] iterator begin() const noexcept { return iterator(records_); }
  [[nodiscard]] static std::default_sentinel_t end() noexcept { return {}; }

private:
  std::span<const std::byte> records_;
};

// The records of `table` from `offset` on, for a table whose records begin with a type and
// a length of one byte each. None if the table is not that long.
[[nodiscard]] inline entry_range entries(std::span<const std::byte> table,
                                         std::size_t offset) noexcept {
  return entry_range(table.subspan(offset < table.size() ? offset : table.size()));
}

// The records of an MADT ("APIC") or an SRAT. None for any other table: where its records
// begin, if it has any, is for the caller to say.
[[nodiscard]] inline entry_range entries(std::span<const std::byte> table) noexcept {
  const auto is = [&](const char (&name)[5]) {
    return table.size() >= 4 && std::memcmp(table.data(), name, 4) == 0;
  };
  return entries(table, is("APIC") ? 44 : is("SRAT") ? 48 : table.size());
}

// Memory that belongs to a node, from the SRAT.
struct memory_piece {
  std::uint32_t node = 0; // the "proximity domain": any number, not counted from 0
  std::uint64_t address = 0, size = 0;
  bool hot_plug = false;   // a place where memory can be added: there may be none now
  bool persistent = false; // keeps its content without power: not for an allocator
};

// A processor's node, from the SRAT.
struct processor {
  std::uint32_t id = 0;   // its APIC id
  std::uint32_t node = 0; // as in memory_piece
};

namespace detail {
// What one record of an SRAT of this revision says, if it says that. Before revision 2 a
// node has one byte, and the bytes that hold the rest of it now were reserved.
inline std::optional<memory_piece> memory_of(entry record, std::uint8_t revision) noexcept {
  const std::byte* p = record.bytes.data();
  if (record.type != 1 || record.bytes.size() < 40)
    return std::nullopt;
  const auto flags = load<std::uint32_t>(p + 28);
  const memory_piece piece{load<std::uint32_t>(p + 2) & (revision < 2 ? 0xffu : ~0u),
                           load<std::uint64_t>(p + 8), load<std::uint64_t>(p + 16),
                           (flags & 2) != 0, (flags & 4) != 0};
  // Not in use, empty, or running past the last address.
  if ((flags & 1) == 0 || piece.size == 0 || piece.size - 1 > ~piece.address)
    return std::nullopt;
  return piece;
}

inline std::optional<processor> processor_of(entry record, std::uint8_t revision) noexcept {
  const std::byte* p = record.bytes.data();
  if (record.type == 0 && record.bytes.size() >= 16 && (load<std::uint32_t>(p + 4) & 1)) {
    const std::uint32_t high = revision < 2 ? 0 : load<std::uint32_t>(p + 8) & 0xffff'ff00;
    return processor{load<std::uint8_t>(p + 3), high | load<std::uint8_t>(p + 2)};
  }
  if (record.type == 2 && record.bytes.size() >= 24 && (load<std::uint32_t>(p + 12) & 1))
    return processor{load<std::uint32_t>(p + 8), load<std::uint32_t>(p + 4)};
  return std::nullopt;
}

// The records of an SRAT for which `Decode` has an answer, as that answer.
template <class T, std::optional<T> (*Decode)(entry, std::uint8_t) noexcept>
class answers {
public:
  // At one answer, or at the end. Forward only.
  class iterator {
  public:
    using value_type = T;
    using difference_type = std::ptrdiff_t;

    iterator() = default;
    iterator(entry_range::iterator at, std::uint8_t revision) noexcept
        : at_(at), revision_(revision) {
      settle();
    }
    [[nodiscard]] T operator*() const noexcept { return now_; }
    iterator& operator++() noexcept {
      ++at_;
      settle();
      return *this;
    }
    iterator operator++(int) noexcept {
      const iterator old = *this;
      ++*this;
      return old;
    }
    friend bool operator==(const iterator& a, const iterator& b) noexcept { return a.at_ == b.at_; }
    friend bool operator==(const iterator& here, std::default_sentinel_t end) noexcept {
      return here.at_ == end;
    }

  private:
    void settle() noexcept {
      for (; at_ != std::default_sentinel; ++at_)
        if (const auto answer = Decode(*at_, revision_)) {
          now_ = *answer;
          return;
        }
    }

    entry_range::iterator at_;
    T now_;                     // what the record at at_ says
    std::uint8_t revision_ = 0; // the table's
  };

  explicit answers(std::span<const std::byte> srat) noexcept : srat_(srat) {}
  [[nodiscard]] iterator begin() const noexcept {
    return {entries(srat_).begin(),
            srat_.size() < 9 ? std::uint8_t{0} : load<std::uint8_t>(srat_.data() + 8)};
  }
  [[nodiscard]] static std::default_sentinel_t end() noexcept { return {}; }

private:
  std::span<const std::byte> srat_; // empty if the machine has none
};
} // namespace detail

} // namespace vtr::acpi
