// How a repair decides who keeps a cluster that two entry sets claim, before it changes
// anything (the rule is at the top of `../check.hpp`, which includes this file at its end; it
// is not included on its own). The passes of checker::run():
//   survey  every set's claim is walked, whatever another set claims, and each cluster claimed
//           twice is noted (contested());
//   judge   the repair without a write: a set gives up a contested cluster it does not prove,
//           and two sets that prove the same one, or none that does, leave it undecided;
//   act     the same decisions, written (what follows for torn sets: check_torn.hpp).
// What a set's proof rests on (the allocation bitmap, its own chain) changes only after the
// last set was looked at, so judge and act decide alike.
#pragma once

namespace vtr::exfat {

template <class V, bool Fix>
task<result<std::uint32_t>> checker<V, Fix>::fat_next(std::uint32_t cluster) {
  std::uint32_t next = 0;
  std::uint64_t m = 0;
  while (!v.fat_peek(cluster, next, m))
    if (auto x = co_await v.load(m, kind::alloc); !x)
      co_return std::unexpected(x.error());
  co_return next;
}

// Brent's cycle search runs along a chain, so that a loop is counted once: `anchor` is a
// cluster behind the walk, moved up to it each time the walk is `power` steps past it.
template <class V, bool Fix>
auto checker<V, Fix>::measure(std::uint32_t first, std::uint64_t count, bool contiguous)
    -> task<result<extent>> {
  extent out;
  out.proven = true;
  std::uint32_t cluster = first, anchor = first, power = 1, behind = 0;
  for (std::uint64_t i = 0; i < count; ++i) {
    if (!v.l_.valid_cluster(cluster)) {
      out.proven = false;
      co_return out;
    }
    bool is_used = false;
    if (!knows(cluster, is_used)) {
      auto used = co_await allocated(cluster);
      if (!used)
        co_return std::unexpected(used.error());
      is_used = *used;
    }
    out.proven = out.proven && is_used;
    ++out.clusters;
    if (contiguous) {
      ++cluster;
      continue;
    }
    std::uint32_t next = 0;
    if (!knows_next(cluster, next)) {
      auto link = co_await fat_next(cluster);
      if (!link)
        co_return std::unexpected(link.error());
      next = *link;
    }
    if (i + 1 == count || next == fat_eoc) { // both at once, or the length is not the chain's
      out.proven = out.proven && i + 1 == count && next == fat_eoc;
      co_return out;
    }
    cluster = next;
    ++behind;
    if (cluster == anchor) { // a loop of `behind` clusters: how many come before it?
      std::uint32_t lead = first, trail = first, before = 0;
      for (std::uint32_t k = 0; k < behind || lead != trail; ++k) {
        if (k >= behind) { // `lead` is that far ahead: both go on until they meet
          ++before;
          if (!knows_next(trail, trail)) {
            auto n = co_await fat_next(trail);
            if (!n)
              co_return std::unexpected(n.error());
            trail = *n;
          }
        }
        if (!knows_next(lead, lead)) {
          auto n = co_await fat_next(lead);
          if (!n)
            co_return std::unexpected(n.error());
          lead = *n;
        }
      }
      out.clusters = before + behind;
      out.proven = false;
      co_return out;
    }
    if (behind == power) {
      anchor = cluster;
      power *= 2;
      behind = 0;
    }
  }
  co_return out;
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::survey(std::uint32_t first, std::uint32_t count,
                                           bool contiguous) {
  std::uint32_t cluster = first;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (marked(cluster))
      contest(cluster, true);
    else
      mark(cluster);
    if (i + 1 == count)
      break;
    if (contiguous) {
      ++cluster;
      continue;
    }
    std::uint32_t next = 0;
    if (!knows_next(cluster, next)) {
      auto link = co_await fat_next(cluster);
      if (!link)
        co_return std::unexpected(link.error());
      next = *link;
    }
    cluster = next;
  }
  co_return result<void>{};
}

template <class V, bool Fix>
bool checker<V, Fix>::second_name(const typename V::scan_state& state,
                                  const frame& where) noexcept {
  const entry_record& set = state.e;
  for (std::size_t i = 0; i < shared_count_; ++i) {
    shared_start& start = shared_[i];
    if (start.first != set.first_cluster)
      continue;
    std::uint64_t name = 0xcbf29ce484222325ull ^ where.first; // FNV-1a
    for (std::size_t k = 0; k < std::to_integer<std::size_t>(state.buf[32 + 3]); ++k)
      name = (name ^ load_le16(&state.buf[unit_place(k)])) * 0x100000001b3ull;
    if (!start.seen) {
      start.seen = true;
      start.name = name;
      start.size = set.size;
      start.valid = set.valid;
      start.contiguous = set.contiguous;
      start.directory = set.is_dir();
      return false;
    }
    if (start.directory && set.is_dir() && start.name == name) // it grew: two lengths
      return true;
    return start.directory == set.is_dir() && start.size == set.size && start.valid == set.valid &&
           start.contiguous == set.contiguous;
  }
  return false;
}

template <class V, bool Fix>
bool checker<V, Fix>::enter(std::uint32_t first, bool reached) noexcept {
  if (!reached)
    return true;
  if (first == v.root_.first_cluster)
    return false;
  for (std::size_t i = 0; i < shared_count_; ++i)
    if (shared_[i].first == first && !std::exchange(shared_[i].entered, true))
      return true;
  unseen_ = true;
  return false;
}

template <class V, bool Fix>
std::uint32_t checker<V, Fix>::unclaimed() const noexcept {
  std::uint32_t count = 0;
  for (std::uint32_t c = 2; c < v.l_.cluster_count + 2; ++c)
    count += contested(c) && !marked(c);
  return count;
}

template <class V, bool Fix>
void checker<V, Fix>::begin(pass which) noexcept {
  at = which;
  const std::size_t words = check_bitmap_words(v.l_);
  if (which == pass::survey || which == pass::start)
    std::fill_n(bits.begin() + static_cast<std::ptrdiff_t>(words), words, std::uint64_t{0});
  if (mending()) // the clusters that the sound sets have stay marked
    return;
  const std::uint32_t boot = r.bad_boot_regions;
  r = {};
  r.bad_boot_regions = boot;
  std::fill_n(bits.begin(), words, std::uint64_t{0});
  if (which == pass::look) {
    shared_count_ = 0;
    unseen_ = false;
  }
  if (which == pass::act)
    torn_ = {};
  for (shared_start& start : shared_)
    start.seen = start.entered = false;
}

} // namespace vtr::exfat
