// What a file system's small cache of device sectors is made of: one slot's state
// (cached_sector) and which slot to give up for another sector (slot_to_reuse). The file
// system owns the array of slots and the sectors' memory beside it, and does the I/O.
//
// A valid entry is the sector `lba`; a dirty one is newer than the device and must be written
// before its slot is reused. An unflushed one was sent, and no flush has succeeded since: when
// one fails it must be sent again (flush_state.hpp). No two valid entries have the same `lba`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::block {

// One slot of a sector cache. `Kind` is the file system's own enum: what the sector holds,
// which decides when it is written. Its zero value is file data.
template <class Kind>
struct cached_sector {
  std::uint64_t lba = 0;
  std::uint64_t age = 0; // the cache's clock when it was last used: no two are alike
  Kind content{};
  bool valid = false, dirty = false; // dirty only with valid
  bool fresh = false;     // dirty or unflushed, and written whole without reading the old bytes
  bool unflushed = false; // sent to the device, and not safe there yet; only with valid
};

// The most sectors that one step of a file system may need in the cache at the same time. A
// file system states what its steps need and refuses, at compile time, a smaller cache.
inline constexpr std::size_t sectors_together = 4;

// The slot to take for a sector that is not in the cache: an unused one, else the least
// recently used one that is clean, else one with file data, else any. The caller makes a
// dirty or unflushed one safe to drop first, with what must precede it.
//
// The last sectors_together - 1 slots used are not taken. A step runs on cached sectors only:
// it uses those it needs in turn, and at the first that is missing the caller loads it and
// runs the step again from the start. So the slots it passed over since then are the last
// ones used, and all stay: each run of the step gets at least one sector further, and after
// at most sectors_together loads it has them all. If a clean slot were taken whatever its
// age, two sectors would replace each other without end once every other slot is dirty.
template <class Kind>
[[nodiscard]] std::size_t slot_to_reuse(std::span<const cached_sector<Kind>> cache) noexcept {
  std::size_t best = 0;
  int best_rank = -1;
  for (std::size_t i = 0; i < cache.size(); ++i) {
    const cached_sector<Kind>& e = cache[i];
    if (!e.valid)
      return i;
    std::size_t newer = 0;
    for (const cached_sector<Kind>& other : cache)
      newer += other.age > e.age;
    int rank = 0; // the oldest slot of all is never among the last ones used
    if (newer >= sectors_together - 1)
      rank = !e.dirty && !e.unflushed ? 2 : e.fresh || e.content == Kind{} ? 1 : 0;
    if (rank > best_rank || (rank == best_rank && e.age < cache[best].age)) {
      best = i;
      best_rank = rank;
    }
  }
  return best;
}

} // namespace vtr::block
