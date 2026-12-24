// How a repair decides who keeps a cluster that two entries claim, before it changes anything
// (the rule is at the top of `../check.hpp`, which includes this file at its end; it is not
// included on its own). survey() walks the entries that can prove their clusters and reserves
// those; the walk that repairs then lets no other entry have one. What a proof rests on is not
// changed by the repair, since no entry that is cut has a reserved cluster: the second walk
// comes to the same proofs.
#pragma once

namespace vtr::fat {

template <class V, check_job Job>
task<result<std::uint32_t>> checker<V, Job>::fat_next(std::uint32_t cluster) {
  std::uint32_t next = 0;
  std::uint64_t m = 0;
  while (!v.fat_peek(cluster, next, m))
    if (auto x = co_await v.load(m, kind::fat); !x)
      co_return std::unexpected(x.error());
  co_return next;
}

// A chain of exactly the clusters the size needs; for a directory, whose entry has no size,
// one that ends, from a cluster that begins with the directory's own "." and "..".
template <class V, check_job Job>
task<result<bool>> checker<V, Job>::proves(const claim& what) {
  const layout& geo = v.l_;
  // A directory has at most 65536 entries.
  const std::uint64_t bytes = what.directory ? 65536u * 32 : what.size;
  const std::uint64_t most = (bytes + geo.cluster_bytes - 1) / geo.cluster_bytes;
  std::uint32_t cluster = what.first;
  for (std::uint64_t n = 1;; ++n) {
    if (!geo.valid_cluster(cluster) || n > most || n > geo.cluster_count)
      co_return false;
    auto next = co_await fat_next(cluster);
    if (!next)
      co_return std::unexpected(next.error());
    if (geo.is_eoc(*next)) {
      if (!what.directory)
        co_return n == most;
      break;
    }
    cluster = *next; // a free or bad cluster's entry holds no valid cluster
  }
  auto s = co_await v.sector(geo.cluster_sector(what.first), kind::dir, access::read);
  if (!s)
    co_return std::unexpected(s.error());
  const std::byte *dot = *s, *dotdot = dot + 32;
  const bool named =
      std::memcmp(dot, ".          ", 11) == 0 && std::memcmp(dotdot, "..         ", 11) == 0;
  const std::uint32_t self = first_cluster(dot), parent = first_cluster(dotdot);
  const bool proven = named && self == what.first && parent == what.parent;
  co_return proven;
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::reserve(std::uint32_t first, const found_file* gives_way) {
  for (std::uint32_t c = first; v.l_.valid_cluster(c);) {
    if constexpr (settles) {
      if (gives_way != nullptr && (reserved(c) || extra.yields(c))) {
        if (extra.waiting_count < extra.waiting.size()) // else a later survey finds it again
          extra.waiting[extra.waiting_count++] = *gives_way;
        break;
      }
      if (reserved(c) && extra.yield(c))
        break; // the next survey's files keep away from it
    }
    if (reserved(c)) { // another entry's chain, joined past its first cluster
      ++fixed.undecided;
      break;
    }
    bits[check_bitmap_words(v.l_) + c / 64] |= std::uint64_t{1} << (c % 64);
    auto next = co_await fat_next(c);
    if (!next)
      co_return std::unexpected(next.error());
    c = *next;
  }
  co_return result<void>{};
}

template <class V, check_job Job>
void checker<V, Job>::second_name(const claim& what) noexcept {
  if (v.l_.type == fat_type::fat32 && what.first == v.l_.root_cluster)
    return; // the root keeps its chain against any entry
  for (std::size_t i = 0; i < shared_count_; ++i)
    if (shared_[i].first == what.first) {
      if (shared_[i] != what)
        ++fixed.undecided;
      return;
    }
  if (shared_count_ == shared_.size())
    ++fixed.undecided; // more than there is room for
  else
    shared_[shared_count_++].first = what.first;
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::survey_dir(const frame& in, pending& stack) {
  file dir;
  dir.root = in.root;
  dir.first_cluster = in.first;
  dir.attributes = attr::directory;
  dir_cursor at = v.list(dir);
  for (;;) {
    slot_pos p;
    std::uint64_t m = 0;
    const step st = v.dir_step(at, p, m);
    if (st == step::miss) {
      if (auto x = co_await v.load(m, kind::fat); !x)
        co_return std::unexpected(x.error());
      continue;
    }
    if (st != step::ok)
      break;
    auto s = co_await v.sector(p.lba, kind::dir, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    const std::byte* entry = *s + p.offset;
    if (entry[0] == std::byte{0})
      break;
    if (entry[0] == std::byte{0xe5} || is_dot(entry) ||
        (std::to_integer<unsigned>(entry[11]) & attr::volume_id) != 0) // a long name's part too
      continue;
    found_file self{.entry = p, .what = claim_of(in, entry)};
    std::memcpy(self.name.data(), entry, self.name.size());
    const claim& what = self.what;
    auto sound = co_await proves(what);
    if (!sound)
      co_return std::unexpected(sound.error());
    if (!*sound)
      continue;
    const found_file* gives_way = nullptr;
    if constexpr (settles) {
      if (!what.directory && extra.how.on_shared != shared_clusters::refuse)
        gives_way = &self;
      else if (what.directory && reserved(what.first) && extra.yield(what.first))
        continue; // the next survey's files keep away from it
    }
    if (reserved(what.first) && gives_way == nullptr) {
      second_name(what);
      continue;
    }
    for (std::size_t i = 0; i < shared_count_; ++i)
      if (shared_[i].first == what.first)
        shared_[i] = what;
    if (auto x = co_await reserve(what.first, gives_way); !x)
      co_return x;
    if (what.directory &&
        !stack.push(
            {.first = what.first, .parent = what.parent, .sound = true, .depth = in.depth + 1}))
      co_return std::unexpected(error::unsupported);
  }
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::survey() {
  for (;;) {
    const std::size_t shared = shared_count_, words = check_bitmap_words(v.l_);
    fixed.undecided = 0;
    if constexpr (settles) {
      extra.yield_added = false;
      extra.waiting_count = 0;
    }
    std::fill_n(bits.begin() + static_cast<std::ptrdiff_t>(words), words, std::uint64_t{0});
    for (claim& start : shared_)
      start = {.first = start.first};
    frame root{.root = true, .sound = true};
    if (v.l_.type == fat_type::fat32) {
      root.first = v.l_.root_cluster;
      if (auto x = co_await reserve(root.first, nullptr); !x)
        co_return x;
      fixed.undecided = 0; // a root chain that loops is the repair's to end
    }
    if (auto x = co_await walk(root, true); !x)
      co_return x;
    if constexpr (settles)
      if (extra.yield_added)
        continue;
    // Two entries at one cluster are compared once the first is known to be one of two.
    if (shared_count_ == shared)
      break;
  }
  if (fixed.undecided != 0)
    co_return std::unexpected(error::corrupt);
  co_return result<void>{};
}

} // namespace vtr::fat
