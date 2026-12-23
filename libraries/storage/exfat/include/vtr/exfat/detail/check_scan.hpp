// The checker's walk of one directory (checker::scan): each entry set's hash, lengths and
// clusters checked, and with repair the broken sets, orphan entries and a subdirectory's
// critical primaries (8.2) deleted and the lengths and hashes rewritten. Its declaration and
// contract are in checker (`../check.hpp`), which includes this file at its end; it is not
// included on its own.
#pragma once

namespace vtr::exfat {

template <class V>
task<result<void>> checker<V>::scan(const frame& where, std::array<frame, max_check_depth>& stack,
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
  state.stop_on_broken = fix;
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
    if (st == step::broken) { // repairing: a broken set, an orphan or a misplaced primary
      if (auto x = co_await erase(state.e.slots, state.broken_n); !x)
        co_return x;
      ++fixed.broken_removed;
      continue;
    }
    if (st == step::corrupt) {
      ++r.bad_chains;
      break;
    }
    if (st != step::ok)
      break;
    const entry_info set = state.e;
    const name16 units = state.units;
    bool change = false;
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
        if (!fix)
          continue;
        size = set.size > max_dir_bytes ? max_dir_bytes
                                        : set.size & ~std::uint64_t{geo.cluster_bytes - 1};
        valid = size;
        change = true;
        if (set.first_cluster == 0 || size == 0) {
          if (auto x = co_await erase(set.slots, set.slot_count); !x)
            co_return x;
          ++fixed.sets_removed;
          continue;
        }
      }
    } else {
      ++r.files;
      if (set.first_cluster == 0) {
        if (fix && change)
          if (auto x = co_await rewrite(set, units, size, valid); !x)
            co_return x;
        continue;
      }
    }
    const std::uint64_t n = v.clusters_for(size);
    std::uint64_t walk = n;
    if (n > geo.cluster_count) { // more than the volume has: the length is wrong
      walk = geo.cluster_count;  // a chain ends before that, and says where
      if (set.contiguous) {      // without one, only the valid data length may
        ++r.size_mismatches;
        const std::uint64_t written = v.clusters_for(set.valid);
        if (written > geo.cluster_count) {
          if (fix) // where the file ends is not known: a guess could take the next one's
            co_return std::unexpected(error::corrupt);
          continue;
        }
        walk = written == 0 ? 1 : written;
      }
    }
    auto got = co_await clusters(set.first_cluster, walk, set.contiguous);
    if (!got)
      co_return std::unexpected(got.error());
    if (*got == 0) { // the first cluster is unusable: this set goes, the other keeps it
      if (fix) {
        if (auto x = co_await erase(set.slots, set.slot_count); !x)
          co_return x;
        ++fixed.sets_removed;
      }
      continue;
    }
    if (*got < n) {
      if (!fix)
        continue;
      size = std::uint64_t{*got} << geo.cluster_shift;
      if (valid > size)
        valid = size;
      change = true;
    }
    if (fix && change)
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
