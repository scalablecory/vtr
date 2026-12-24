// The checker's walk of one directory (checker::scan): each entry set's hash, lengths and
// clusters checked, and with repair the broken sets, orphan entries and a subdirectory's
// critical primaries (8.2) deleted and the lengths and hashes rewritten. Its declaration and
// contract are in checker (`../check.hpp`), which includes this file at its end; it is not
// included on its own.
#pragma once

namespace vtr::exfat {

template <class V, bool Fix>
auto checker<V, Fix>::claim(const entry_info& set, std::uint64_t size, bool possible)
    -> task<result<std::optional<std::uint32_t>>> {
  const std::uint32_t most = v.l_.cluster_count, first = set.first_cluster;
  std::uint64_t count = v.clusters_for(size);
  if (count > most) {     // more than the volume has: the length is wrong
    count = most;         // a chain ends before that, and says where
    if (set.contiguous) { // without one, only the valid data length may
      ++r.size_mismatches;
      const std::uint64_t written = v.clusters_for(set.valid);
      if (written > most) {
        if (looking())
          co_return std::nullopt;
        co_return std::unexpected(error::corrupt); // a guess could take the next file's
      }
      count = written == 0 ? 1 : written;
    }
    possible = false;
  }
  if (!looking()) {
    auto reach = co_await measure(first, count, set.contiguous);
    if (!reach)
      co_return std::unexpected(reach.error());
    if (at == pass::survey) {
      if (reach->clusters == 0)
        co_return std::nullopt;
      const bool reached = marked(first);
      if (auto x = co_await survey(first, reach->clusters, set.contiguous); !x)
        co_return std::unexpected(x.error());
      if (!set.is_dir() || !enter(first, reached))
        co_return std::nullopt;
      co_return reach->clusters;
    }
    proof_ = possible && reach->proven ? v.clusters_for(set.valid) : 0;
  }
  auto got = co_await clusters(first, count, set.contiguous);
  if (!got)
    co_return std::unexpected(got.error());
  co_return *got;
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::remove_set(const entry_info& set) {
  if (acting()) {
    if (auto x = co_await erase(set.slots, set.slot_count); !x)
      co_return x;
    ++fixed.sets_removed;
  }
  co_return result<void>{};
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::scan(const frame& where,
                                         std::array<frame, max_check_depth>& stack,
                                         std::size_t& top, std::size_t depth) {
  const layout& geo = v.l_;
  file dir = where.root ? v.root() : file{};
  if (!where.root) {
    dir.attributes = attr::directory;
    dir.first_cluster = where.first;
    dir.size = dir.valid = where.size;
    dir.contiguous = where.contiguous;
    dir.clusters = static_cast<std::uint32_t>(v.clusters_for(where.size));
  }
  dir_cursor c = v.list(dir);
  typename V::scan_state state;
  state.stop_on_broken = acting() || mending();
  state.in_root = where.root;
  for (;;) {
    std::uint64_t m = 0;
    kind mk = kind::dir;
    const step st = v.scan_step(c, state, m, mk);
    if (st == step::miss) {
      if (auto x = co_await v.load(m, mk); !x)
        co_return std::unexpected(x.error());
      continue;
    }
    if (fix && st == step::broken) { // repairing: a broken set, an orphan or a misplaced primary
      if (auto x = co_await settle_broken(state); !x)
        co_return x;
      continue;
    }
    if (st == step::corrupt) {
      ++r.bad_chains;
      break;
    }
    if (st != step::ok)
      break;
    if (mending()) { // this set is settled; no deeper than the pass before went
      if (state.e.is_dir())
        stack[top++] = {state.e.first_cluster, state.e.size, state.e.contiguous, false};
      continue;
    }
    const entry_info set = state.e;
    const name16 units = state.units;
    bool change = false, gone = false; // the set is to be rewritten; to be deleted
    bool possible = set.valid <= set.size;
    std::uint64_t size = set.size, valid = set.valid;
    if (!set.hash_ok) {
      ++r.bad_hashes;
      change = true;
    }
    if (set.valid > set.size) {
      ++r.size_mismatches;
      valid = size;
      change = true;
    }
    if (set.is_dir()) {
      ++r.directories;
      if (set.first_cluster == 0 || set.size == 0 || (set.size & (geo.cluster_bytes - 1)) ||
          set.valid != set.size || set.size > max_dir_bytes) {
        ++r.size_mismatches;
        if (looking())
          continue;
        size = set.size > max_dir_bytes ? max_dir_bytes
                                        : set.size & ~std::uint64_t{geo.cluster_bytes - 1};
        valid = size;
        change = true;
        possible = false;
        gone = set.first_cluster == 0 || size == 0;
      }
    } else {
      ++r.files;
      if (size == 0 && set.first_cluster != 0) { // an empty file has no cluster (6.3.5)
        ++r.size_mismatches;
        change = true;
      }
      if (size == 0) {
        if (acting() && change)
          if (auto x = co_await rewrite(set, units, size, valid); !x)
            co_return x;
        continue;
      }
    }
    if (!gone && !looking() && second_name(set, where)) {
      ++r.cross_links;
      gone = true;
    }
    std::uint32_t kept = 0;
    if (!gone) {
      auto got = co_await claim(set, size, possible);
      if (!got)
        co_return std::unexpected(got.error());
      if (!*got)
        continue;
      kept = **got;
    }
    if (kept == 0) { // the first cluster is unusable, or another set's: this one goes
      if (auto x = co_await remove_set(set); !x)
        co_return x;
      continue;
    }
    if (kept < v.clusters_for(size)) {
      if (looking())
        continue;
      size = std::uint64_t{kept} << geo.cluster_shift;
      if (valid > size)
        valid = size;
      change = true;
    }
    if (acting() && change)
      if (auto x = co_await rewrite(set, units, size, valid); !x)
        co_return x;
    if (!set.is_dir())
      continue;
    if (depth + 1 >= max_check_depth || top == stack.size()) {
      ++r.too_deep;
      continue;
    }
    stack[top++] = {set.first_cluster, size, set.contiguous, false};
  }
  r.bad_sets += state.bad_sets;
  r.orphan_entries += state.orphans;
  r.invalid_directories += state.misplaced != 0;
  co_return result<void>{};
}

} // namespace vtr::exfat
