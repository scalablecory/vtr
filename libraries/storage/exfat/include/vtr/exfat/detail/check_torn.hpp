// How a repair brings back an entry set whose checksum alone is wrong, which is what a torn
// sector leaves of a set that was being updated (the rule is at the top of `../check.hpp`,
// which includes this file at its end; it is not included on its own). Two more passes of
// checker::decide_and_act(), when every sound set has its clusters:
//   start  each such set's first cluster is marked, so that none of them runs into another's;
//   mend   each takes the clusters that follow its first, and is written with their length.
// Directories come before files: the sets in one are unseen until it is back, and what they
// claim must be known before a file's run of clusters is.
#pragma once

namespace vtr::exfat {

// Every byte that an update writes is one of the lengths, the first cluster, the flags, the
// attributes, the modify time or the checksum: the rest of the set tells whether it is one.
template <class V, bool Fix>
bool checker<V, Fix>::torn(typename V::scan_state& s) const noexcept {
  if (s.broken_n != s.total) // an orphan, or a set that lacks entries
    return false;
  store_le16(s.buf.data() + 2, set_checksum({s.buf.data(), std::size_t{s.total} * 32}));
  return v.finish_set(s) && s.e.hash_ok;
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::settle_broken(typename V::scan_state& s) {
  const bool whole = torn(s);
  if (acting() && whole) {
    ++torn_[s.e.is_dir()];
    co_return result<void>{};
  }
  if (mending()) {
    if (whole && s.e.is_dir() == dirs_)
      co_return co_await mend(s.e, s.units);
    co_return result<void>{};
  }
  ++fixed.broken_removed;
  co_return co_await erase(s.e.slots, s.broken_n);
}

template <class V, bool Fix>
task<result<bool>> checker<V, Fix>::unowned(std::uint32_t cluster) {
  if (!v.l_.valid_cluster(cluster) || marked(cluster))
    co_return false;
  co_return co_await allocated(cluster);
}

template <class V, bool Fix>
task<result<std::uint32_t>> checker<V, Fix>::follow(const entry_info& set) {
  const std::uint64_t most =
      set.is_dir() ? max_dir_bytes >> v.l_.cluster_shift : v.l_.cluster_count;
  std::uint32_t cluster = set.first_cluster;
  for (std::uint32_t count = 1;; ++count) {
    std::uint32_t next = cluster + 1;
    if (!set.contiguous) {
      auto link = co_await fat_next(cluster);
      if (!link)
        co_return std::unexpected(link.error());
      next = *link;
    }
    auto more = co_await unowned(next);
    if (!more)
      co_return std::unexpected(more.error());
    if (!*more || count == most) {
      if (!set.contiguous && next != fat_eoc) {
        if (auto x = co_await v.fat_put(cluster, fat_eoc); !x)
          co_return std::unexpected(x.error());
        ++fixed.chains_cut;
      }
      co_return count;
    }
    mark(next);
    cluster = next;
  }
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::mend(const entry_info& set, const name16& units) {
  const std::uint32_t first = set.first_cluster;
  if (at == pass::start) {
    auto free = co_await unowned(first);
    if (!free)
      co_return std::unexpected(free.error());
    if (*free) {
      mark(first);
      contest(first, true);
    }
    co_return result<void>{};
  }
  std::uint32_t count = 0;
  if (v.l_.valid_cluster(first) && contested(first)) { // noted by this set, or by one like it
    contest(first, false);
    auto got = co_await follow(set);
    if (!got)
      co_return std::unexpected(got.error());
    count = *got;
  }
  const bool kept = count != 0 || (first == 0 && !set.is_dir());
  const std::uint64_t size = std::uint64_t{count} << v.l_.cluster_shift;
  if (fixed.notes < notes.size()) {
    repair_note& note = notes[fixed.notes];
    note.name = set.name;
    note.name_size = set.name_size;
    note.entry = set.slots[0];
    note.size_before = set.valid > set.size ? set.valid : set.size;
    note.size_after = size;
    note.removed = !kept;
  }
  ++fixed.notes;
  if (kept) {
    ++fixed.recovered;
    co_return co_await rewrite(set, units, size, size);
  }
  ++fixed.broken_removed;
  co_return co_await erase(set.slots, set.slot_count);
}

} // namespace vtr::exfat
