// How a repair brings back an entry set whose checksum alone is wrong, which is what a torn
// sector leaves of a set that was being updated (the rule is at the top of `../check.hpp`,
// which includes this file at its end; it is not included on its own). Two more passes of
// checker::decide_and_act(), when every sound set has its clusters:
//   start  each such set's first cluster is marked, so that none of them runs into another's;
//   mend   each takes the clusters that follow its first, and is written with their length.
// Directories come before files: the sets in one are unseen until it is back, and what they
// claim must be known before a file's run of clusters is.
//
// Why the larger length found covers every synced byte, when a file's valid data length grew
// from `old` to `next` and decision 0051 holds (a torn sector is new in one stretch, from any
// byte to any byte, and old elsewhere). The valid data length lies before the data length, which
// is never less. If the new stretch ends inside the first, or before it, the second is the old
// one, whole. If it begins inside the first, that has the low bytes of `old` and the high ones
// of `next`, which is no less than `old`, as `next` is the larger. Else the first is whole.
#pragma once

namespace vtr::exfat {

// Every byte that an update writes is one of the lengths, the first cluster, the flags, the
// attributes, the modify time or the checksum: the rest of the set tells whether it is one.
template <class V, bool Fix>
bool checker<V, Fix>::torn(typename V::scan_state& state) const noexcept {
  if (state.broken_n != state.total) // an orphan, or a set that lacks entries
    return false;
  store_le16(state.buf.data() + 2, set_checksum({state.buf.data(), std::size_t{state.total} * 32}));
  return v.finish_set(state) && state.e.hash_ok;
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::settle_broken(typename V::scan_state& state) {
  const bool whole = torn(state);
  if (acting() && whole) {
    ++torn_[state.e.is_dir()];
    co_return result<void>{};
  }
  if (mending()) {
    if (whole && state.e.is_dir() == dirs_)
      co_return co_await mend(state);
    co_return result<void>{};
  }
  ++fixed.broken_removed;
  co_return co_await erase(state.e.slots, state.broken_n);
}

template <class V, bool Fix>
bool checker<V, Fix>::knows_unowned(std::uint32_t cluster, bool& out_unowned) noexcept {
  out_unowned = false;
  if (!v.l_.valid_cluster(cluster) || marked(cluster))
    return true;
  return knows(cluster, out_unowned);
}

template <class V, bool Fix>
task<result<bool>> checker<V, Fix>::unowned(std::uint32_t cluster) {
  bool is_unowned = false;
  if (knows_unowned(cluster, is_unowned))
    co_return is_unowned;
  co_return co_await allocated(cluster);
}

template <class V, bool Fix>
task<result<bool>> checker<V, Fix>::goes_on(std::uint32_t cluster, std::uint32_t next) {
  const std::uint64_t last = v.l_.cluster_sector(next); // it follows: its first sector too
  for (std::uint64_t lba = v.l_.cluster_sector(cluster); lba <= last; ++lba) {
    auto entries = co_await v.sector(lba, kind::dir, V::access::read);
    if (!entries)
      co_return std::unexpected(entries.error());
    const bool behind = lba == last;
    for (std::uint32_t offset = 0; offset < v.ss_; offset += 32) {
      const auto type = std::to_integer<std::uint8_t>((*entries)[offset]);
      if (type == entry_type::end) // a cluster that begins with the end adds nothing
        co_return behind&& offset != 0;
      const auto kept = static_cast<std::uint8_t>(type | entry_type::in_use);
      if (behind && kept != entry_type::file && kept != entry_type::stream &&
          kept != entry_type::name)
        co_return false;
    }
  }
  co_return true;
}

template <class V, bool Fix>
task<result<std::uint32_t>> checker<V, Fix>::follow(const entry_record& set) {
  // A file's length says how far it can go where no chain does.
  const std::uint64_t most = set.is_dir()     ? max_dir_bytes >> v.l_.cluster_shift
                             : set.contiguous ? v.clusters_for(length_found(set))
                                              : v.l_.cluster_count;
  std::uint32_t cluster = set.first_cluster;
  for (std::uint32_t count = 1;; ++count) {
    std::uint32_t next = cluster + 1;
    if (!set.contiguous && !knows_next(cluster, next)) {
      auto link = co_await fat_next(cluster);
      if (!link)
        co_return std::unexpected(link.error());
      next = *link;
    }
    bool is_unowned = false;
    result<bool> more = false;
    if (knows_unowned(next, is_unowned))
      more = is_unowned;
    else
      more = co_await unowned(next);
    if (more && *more && set.contiguous && set.is_dir())
      more = co_await goes_on(cluster, next);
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
task<result<void>> checker<V, Fix>::mend(const typename V::scan_state& state) {
  const entry_record& set = state.e;
  const std::uint32_t first = set.first_cluster;
  const std::uint64_t length = length_found(set);
  const bool empty = !set.is_dir() && length == 0; // also a set without a first cluster
  if (empty && at == pass::start)
    co_return result<void>{};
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
  if (!empty && v.l_.valid_cluster(first) && contested(first)) { // noted by this set or its like
    contest(first, false);
    auto got = co_await follow(set);
    if (!got)
      co_return std::unexpected(got.error());
    count = *got;
  }
  const bool kept = count != 0 || empty;
  std::uint64_t size = std::uint64_t{count} << v.l_.cluster_shift;
  if (!set.is_dir() && v.clusters_for(length) == count)
    size = length;
  if (fixed.notes < notes.size()) {
    repair_note& note = notes[fixed.notes];
    note.name_size = V::name_of(state.buf, note.name);
    note.entry = set.slots[0];
    note.size_before = length;
    note.size_after = size;
    note.removed = !kept;
  }
  ++fixed.notes;
  if (kept) {
    ++fixed.recovered;
    co_return co_await rewrite(set, size, size);
  }
  ++fixed.broken_removed;
  co_return co_await erase(set.slots, set.slot_count);
}

} // namespace vtr::exfat
