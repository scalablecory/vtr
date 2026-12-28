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

// A sector's place as one number: what it holds in the upper two bits, so a list in the order of
// these numbers is in that of the kinds.
template <class Kind>
[[nodiscard]] constexpr std::uint64_t place_of(const cached_sector<Kind>& sector) noexcept {
  return static_cast<std::uint64_t>(sector.content) << 62 | sector.lba;
}
template <class Kind>
[[nodiscard]] constexpr Kind kind_at(std::uint64_t place) noexcept {
  return static_cast<Kind>(place >> 62);
}
[[nodiscard]] constexpr std::uint64_t lba_at(std::uint64_t place) noexcept {
  return place & (~std::uint64_t{0} >> 2);
}

// Adds the unflushed sectors of a cache whose volume was abandoned to the `count` places of
// `list`, which is in ascending order and has none twice, and gives the new count. They are not
// unflushed any more, so the next call adds none again. File data and what is `not_kept` are left
// out, and so is what the list has no room for.
template <class Kind>
std::size_t take_unflushed(std::span<cached_sector<Kind>> cache, Kind not_kept,
                           std::span<std::uint64_t> list, std::size_t count) noexcept {
  for (cached_sector<Kind>& e : cache) {
    const bool is_unsafe = e.valid && e.unflushed && e.content != Kind{} && e.content != not_kept;
    e.unflushed = false;
    if (!is_unsafe)
      continue;
    const std::uint64_t place = place_of(e);
    std::size_t at = count;
    while (at != 0 && list[at - 1] > place)
      --at;
    if (count == list.size() || (at != 0 && list[at - 1] == place))
      continue;
    for (std::size_t i = count++; i != at; --i)
      list[i] = list[i - 1];
    list[at] = place;
  }
  return count;
}

} // namespace vtr::block
