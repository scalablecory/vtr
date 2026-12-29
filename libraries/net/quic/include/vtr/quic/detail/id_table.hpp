// From the hash of a connection ID or of a reset token to a number: how the endpoint finds the
// connection of a datagram whatever the count of connections.
//
// Open addressing over buckets of 8 bytes, at most half full, kept in the order of their hashes:
// a sorted array with gaps. An entry's first place comes from its hash's high bits, so the order
// holds over the whole array. Three things follow: a search for a hash that is not there ends at
// the first larger one, removal leaves no marks, and growing is one pass from front to back (1 ms
// for 260,000 entries, where a table in no order takes 4 ms and more), so it is done at once.
//
// The hash is the caller's and must be keyed: whoever chooses the bytes must not be able to choose
// where they go. It is 32 bits, so different bytes can share one; the caller confirms each hit.
//
// The buckets are taken from default_pool with the first entry, twice as many when half are used,
// and half as many when an eighth is; with no memory the table stays as it is.
#pragma once

#include <cstddef>
#include <cstdint>

namespace vtr::quic::detail {

class id_table {
public:
  id_table() noexcept = default;
  id_table(const id_table&) = delete;
  id_table& operator=(const id_table&) = delete;
  ~id_table() { give_back(); }

  // Adds `number` (not 0) under `hash`, beside others of the same hash. False without memory.
  [[nodiscard]] bool insert(std::uint32_t hash, std::uint32_t number) noexcept;
  // Takes out one entry that insert put in.
  void erase(std::uint32_t hash, std::uint32_t number) noexcept;

  // The first number under `hash` that `is_it(number)` confirms, or 0.
  template <class Confirm>
  [[nodiscard]] std::uint32_t find(std::uint32_t hash, Confirm&& is_it) const noexcept {
    if (buckets_ == nullptr)
      return 0;
    for (const bucket* b = buckets_ + home(hash); b->number != 0 && b->hash <= hash; ++b)
      if (b->hash == hash && is_it(b->number))
        return b->number;
    return 0;
  }

  [[nodiscard]] std::size_t size() const noexcept { return entries_; }
  // The memory held, in bytes.
  [[nodiscard]] std::size_t bytes() const noexcept {
    return buckets_ == nullptr ? 0 : room(homes_) * sizeof(bucket);
  }
  // Whether every entry is where find looks for it. For tests: reads all buckets.
  [[nodiscard]] bool in_order() const noexcept;

private:
  struct bucket {
    std::uint32_t hash = 0;
    std::uint32_t number = 0; // 0: empty
  };
  static constexpr std::size_t least_homes = 16;
  // Places behind the last home, since a run of entries does not wrap to the front. The very
  // last stays empty and ends every search.
  static constexpr std::size_t tail = 32;
  static constexpr std::size_t room(std::size_t homes) noexcept { return homes + tail; }

  [[nodiscard]] std::size_t home(std::uint32_t hash) const noexcept { return hash >> shift_; }
  // Moves everything into a table with this many homes, a power of two. False without memory.
  bool resize(std::size_t homes) noexcept;
  void give_back() noexcept;

  bucket* buckets_ = nullptr; // room(homes_) of them
  std::size_t homes_ = 0, entries_ = 0;
  unsigned shift_ = 0; // 32 less the bits of homes_
};

} // namespace vtr::quic::detail
