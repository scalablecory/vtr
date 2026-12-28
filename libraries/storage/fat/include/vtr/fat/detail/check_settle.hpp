// What a repair does with a file's entry: its size and its chain made to agree, and, when
// repair_options ask for it, a file that proves a cluster another entry proves too given a copy
// or emptied. The rules are at the top of `../check.hpp`, which includes this file at its end;
// it is not included on its own.
#pragma once

namespace vtr::fat {

template <class V, check_job Job>
task<result<std::uint32_t>> checker<V, Job>::length(std::uint32_t first) {
  std::uint32_t n = 0;
  for (std::uint32_t c = first;
       v.l_.valid_cluster(c) && !marked(c) && !reserved(c) && n < v.l_.cluster_count; ++n) {
    std::uint32_t next = 0;
    std::uint64_t m = 0;
    while (!v.fat_peek(c, next, m))
      if (auto x = co_await v.load(m, kind::fat); !x)
        co_return std::unexpected(x.error());
    if (next == 0 || next == v.l_.bad())
      break;
    c = next; // an end of chain is no valid cluster
  }
  co_return n;
}

template <class V, check_job Job>
void checker<V, Job>::note(const found_file& at, std::uint32_t size, std::uint32_t tail,
                           bool copied) noexcept {
  const std::uint64_t bytes = std::uint64_t{tail} * v.l_.cluster_bytes;
  if (tail != 0) {
    ++fixed.tails;
    fixed.tail_bytes += bytes;
  }
  if constexpr (settles) {
    const std::size_t i = fixed.notes++;
    if (i < extra.how.notes.size())
      extra.how.notes[i] = {.name = at.name,
                            .entry = at.entry,
                            .size_before = at.what.size,
                            .size_after = size,
                            .tail_bytes = bytes,
                            .copied = copied};
  }
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::count(found_file at) {
  const claim& what = at.what;
  const std::uint64_t need = clusters_for(what.size);
  walked had;
  if (what.first != 0 && need != 0) {
    auto n = co_await chain(what.first, 0, false);
    if (!n)
      co_return std::unexpected(n.error());
    had = *n;
    r.size_mismatches += !had.broken && had.n != need;
    if constexpr (looks)
      if (proof_.passes_lost)
        found_by_copy(at.name);
  } else {
    r.size_mismatches += what.first != 0 || need != 0; // without a size it claims no cluster
  }
  if constexpr (looks)
    proof_.short_files += had.n < need;
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::settle(found_file at, bool sound)
  requires fix
{
  const layout& geo = v.l_;
  const claim& what = at.what;
  bool keep = false; // the clusters past the size
  if constexpr (settles)
    keep = extra.how.keep_tails;
  const std::uint64_t need = clusters_for(what.size);
  if constexpr (settles)
    if (keep && need == 0 && what.first != 0 && !extra.last) {
      // A size torn to 0, or a torn cluster number that names a cluster of any other file: that
      // file's chain, which may be longer than its size too, is to be marked first.
      if (extra.empty_count < extra.empty.size())
        extra.empty[extra.empty_count++] = at;
      else
        extra.empty_left = true;
      co_return result<void>{};
    }
  if (what.first == 0 || (need == 0 && !keep)) {
    if ((what.first == 0) != (what.size == 0))
      ++r.size_mismatches;
    if (what.first != 0 || what.size != 0) { // a chain with no size, or the reverse
      auto tail = co_await length(what.first);
      if (!tail)
        co_return std::unexpected(tail.error());
      note(at, 0, *tail);
      if (auto x = co_await set_entry(at.entry, 0, 0); !x)
        co_return x;
      ++fixed.first_clusters_cleared;
    }
    co_return result<void>{};
  }
  auto n = co_await chain(what.first, keep ? 0 : static_cast<std::uint32_t>(need), sound);
  if (!n)
    co_return std::unexpected(n.error());
  if (!n->broken && (n->n != need || n->tail != 0))
    ++r.size_mismatches;
  if (n->n == 0) { // the first cluster is unusable: an empty file
    note(at, 0, 0);
    if (auto x = co_await set_entry(at.entry, 0, 0); !x)
      co_return x;
    ++fixed.first_clusters_cleared;
  } else if (n->n != need) { // the size, to the chain that is there
    const std::uint64_t held = std::uint64_t{n->n} * geo.cluster_bytes;
    const auto size = static_cast<std::uint32_t>(std::min<std::uint64_t>(held, 0xffffffffu));
    const bool longer = n->n > need;
    note(at, size, longer ? static_cast<std::uint32_t>(n->n - need) : 0);
    if (auto x = co_await set_entry(at.entry, what.first, size); !x)
      co_return x;
    ++(longer ? fixed.tails_kept : fixed.sizes_cut);
  } else if (n->tail != 0) {
    note(at, what.size, n->tail);
  }
  co_return result<void>{};
}

// Before the pass that repairs, which may write into a cluster that a directory has too. The
// clusters taken are free ones that a broken chain may still name; the next survey reserves them
// for this file. The new chain and its bytes are durable before the entry names them, and the
// clusters it had alone are freed by that pass: a power cut leaves either entry, and lost
// clusters.
template <class V, check_job Job>
task<result<void>> checker<V, Job>::give_way(const found_file& at)
  requires settles
{
  const layout& geo = v.l_;
  if (extra.how.on_shared == shared_clusters::empty) {
    note(at, 0, 0);
    ++fixed.first_clusters_cleared;
    co_return co_await set_entry(at.entry, 0, 0);
  }
  std::uint32_t first = 0, last = 0;
  for (std::uint32_t c = at.what.first; geo.valid_cluster(c);) {
    auto to = co_await v.allocate(last, false);
    if (!to) {
      if (first != 0)
        (void)co_await v.free_chain(first);
      co_return std::unexpected(to.error());
    }
    last = *to;
    if (first == 0)
      first = last;
    for (std::uint32_t i = 0; i < geo.sectors_per_cluster;) {
      auto out = co_await v.sector(geo.cluster_sector(last) + i, kind::data, access::overwrite);
      if (!out)
        co_return std::unexpected(out.error());
      const std::uint64_t from = geo.cluster_sector(c) + i;
      if (const std::byte* in = v.fast(from, kind::data, access::read)) {
        std::memcpy(*out, in, geo.sector_size);
        ++i;
      } else if (auto x = co_await v.load(from, kind::data); !x) {
        co_return x;
      }
    }
    std::uint32_t next = 0;
    std::uint64_t m = 0;
    while (!v.fat_peek(c, next, m))
      if (auto x = co_await v.load(m, kind::fat); !x)
        co_return std::unexpected(x.error());
    c = next;
  }
  if (auto x = co_await set_entry(at.entry, first, at.what.size); !x)
    co_return x;
  if (auto x = co_await v.sync(); !x)
    co_return x;
  ++fixed.files_copied;
  note(at, at.what.size, 0, true);
  co_return result<void>{};
}

} // namespace vtr::fat
