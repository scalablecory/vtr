// QPACK's dynamic table (RFC 9204 3.2) over caller storage: a FIFO of entries addressed
// by absolute index (the count of insertions before it, 3.2.4), with a capacity the
// encoder sets up to the decoder's maximum. One class serves both sides: the decoder
// applies the peer's encoder instructions to it, the encoder keeps its copy of the
// peer's table in one.
//
// Storage: `bytes` holds the names and values contiguously, oldest first (compacted to the
// front when the end is reached, at most max_capacity() octets moved); `slots` holds one
// record per entry, a ring. bytes.size() is the maximum capacity (what the decoder
// advertises as SETTINGS_QPACK_MAX_TABLE_CAPACITY), and slots must hold
// bytes.size() / 32 records, the most entries that capacity allows. Nothing allocates.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/qpack/static_table.hpp>

namespace vtr::qpack {

// RFC 9204 3.2.1: an entry's size is its name and value lengths plus 32.
inline constexpr std::uint64_t entry_overhead = 32;

// The size an entry of this name and value takes in a table.
constexpr std::uint64_t entry_size(std::string_view name, std::string_view value) noexcept {
  return std::uint64_t{name.size()} + value.size() + entry_overhead;
}

// The dynamic table (see the top of this file).
class dynamic_table {
public:
  // One entry's place in `bytes`.
  struct slot {
    std::uint32_t offset, name_size, value_size;
  };

  dynamic_table() noexcept = default;
  // The storage must outlive the table; slots.size() >= bytes.size() / 32 (asserted).
  dynamic_table(std::span<char> bytes, std::span<slot> slots) noexcept;

  [[nodiscard]] std::uint64_t max_capacity() const noexcept { return bytes_.size(); }
  [[nodiscard]] std::uint64_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] std::uint64_t size() const noexcept { return size_; }
  [[nodiscard]] std::uint64_t count() const noexcept { return count_; }
  // Entries ever inserted (the Insert Count, 2.1.4); the next entry's absolute index.
  [[nodiscard]] std::uint64_t insert_count() const noexcept { return inserted_; }
  // The oldest entry's absolute index (insert_count() when empty): entries below it were
  // evicted.
  [[nodiscard]] std::uint64_t first() const noexcept { return inserted_ - count_; }

  // Sets the capacity, evicting the oldest entries to fit (3.2.2, 4.3.1). False (nothing
  // changed) when it is over max_capacity().
  bool set_capacity(std::uint64_t capacity) noexcept;
  // The absolute index below which entries go to make room for an entry of `size`: those
  // in [first(), returned) would be evicted. `insert_count() + 1` when it cannot fit at
  // all (over the capacity).
  [[nodiscard]] std::uint64_t evicted_by(std::uint64_t size) const noexcept;
  // Adds an entry (its name lowercased when `lowercase`), evicting the oldest to make room.
  // False (nothing changed) when its size is over the capacity. Name and value must not
  // point into this table's storage (copy a referenced entry first).
  bool insert(std::string_view name, std::string_view value, bool lowercase = false) noexcept;
  // Entry `absolute`, which must be in [first(), insert_count()). Views into the storage,
  // valid until the next insert or set_capacity.
  [[nodiscard]] field_line get(std::uint64_t absolute) const noexcept;
  // The newest entries with this name (compared case-insensitively against the entries'
  // names, which the encoder stores lowercased) and value, and with this name, among those
  // with absolute index in [from, below).
  [[nodiscard]] table_match find(std::string_view name, std::string_view value, std::uint64_t from,
                                 std::uint64_t below) const noexcept;

private:
  void evict_one() noexcept;
  [[nodiscard]] const slot& slot_of(std::uint64_t absolute) const noexcept;
  std::span<char> bytes_;
  std::span<slot> slots_;
  std::uint64_t capacity_ = 0;        // set by set_capacity, at most bytes_.size()
  std::uint64_t size_ = 0;            // sum of entry_size over the entries
  std::uint64_t count_ = 0;           // entries held
  std::uint64_t inserted_ = 0;        // entries ever inserted
  std::uint32_t oldest_ = 0;          // slot index of the oldest entry
  std::uint32_t begin_ = 0, end_ = 0; // live bytes
};

} // namespace vtr::qpack
