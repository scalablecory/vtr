// A consistency check of a mounted exFAT volume, as fsck.exfat -n would make it (read
// only): both boot regions' checksums, every directory from the root (to depth
// max_check_depth) and every file's clusters walked (arithmetic for NoFatChain, the FAT
// otherwise), each cluster marked in a caller-supplied bitmap, and the allocation bitmap
// compared with what was found.
//
// Errors (check_report::clean() is false with any): a boot region whose checksum or boot
// sector is wrong (bad_boot_regions); an entry set whose checksum, stream or name entries
// are wrong (bad_sets) and secondary entries that belong to no set (orphan_entries); a
// NameHash that does not match the up-cased name (bad_hashes); a cluster out of range, or
// a chain that ends in something other than end of chain (bad_chains); a cluster reached
// twice (cross_links, which also stops directory loops), or two entry sets with the same
// first cluster (duplicates: one file or directory under two entries, which a rename or a
// directory's growth cut by power loss leaves; the second is not walked); a data length whose
// cluster count is not the chain's, a valid data length past the data length, a directory whose
// length is not a whole number of clusters (size_mismatches); a cluster in use whose bitmap bit is
// clear (unallocated_in_use); clusters the bitmap marks that nothing reaches
// (lost_clusters); directories deeper than max_check_depth (too_deep, not walked). Not an
// error: VolumeDirty (`dirty`).
//
// The volume is synced first, so the cache and the device agree. Like the volume, the
// checker works on cached sectors with plain functions and awaits only to load one.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vtr/exfat/exfat.hpp>

namespace vtr::exfat {

inline constexpr std::size_t max_check_depth = 32;

struct check_report {
  std::uint32_t files = 0, directories = 0, used_clusters = 0, free_clusters = 0;
  std::uint32_t bad_boot_regions = 0, bad_sets = 0, orphan_entries = 0, bad_hashes = 0,
                bad_chains = 0, cross_links = 0, duplicates = 0, size_mismatches = 0,
                unallocated_in_use = 0, lost_clusters = 0, too_deep = 0;
  bool dirty = false;
  [[nodiscard]] bool clean() const noexcept {
    return bad_boot_regions == 0 && bad_sets == 0 && orphan_entries == 0 && bad_hashes == 0 &&
           bad_chains == 0 && cross_links == 0 && duplicates == 0 && size_mismatches == 0 &&
           unallocated_in_use == 0 && lost_clusters == 0 && too_deep == 0;
  }
};

// Words of bitmap check() needs for a volume (two bits a cluster).
constexpr std::size_t check_bitmap_words(const layout& l) noexcept {
  return 2 * ((std::size_t{l.cluster_count} + 2 + 63) / 64);
}

template <class V>
struct checker {
  using kind = typename V::kind;
  using step = typename V::step;

  V& v;
  std::span<std::uint64_t> bits;
  check_report r{};

  // Two bits a cluster: reached (the first half of `bits`), and the first cluster of an
  // entry (the second half).
  std::size_t half() const noexcept { return bits.size() / 2; }
  bool marked(std::uint32_t c) const noexcept { return (bits[c / 64] >> (c % 64)) & 1; }
  void mark(std::uint32_t c) noexcept { bits[c / 64] |= std::uint64_t{1} << (c % 64); }
  bool starts(std::uint32_t c) const noexcept { return (bits[half() + c / 64] >> (c % 64)) & 1; }
  void mark_start(std::uint32_t c) noexcept {
    bits[half() + c / 64] |= std::uint64_t{1} << (c % 64);
  }

  task<result<bool>> allocated(std::uint32_t c) {
    for (;;) {
      bool used = false;
      std::uint64_t m = 0;
      const step st = v.bit_peek(c, used, m);
      if (st == step::ok)
        co_return used;
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto x = co_await v.load(m, kind::alloc); !x)
        co_return std::unexpected(x.error());
    }
  }

  // Marks one cluster of a file; false (counted) when it cannot be the file's. A first
  // cluster already reached is a second entry for the same file or directory.
  task<result<bool>> take(std::uint32_t c, bool first) {
    if (!v.l_.valid_cluster(c)) {
      ++r.bad_chains;
      co_return false;
    }
    if (marked(c)) {
      ++(first && starts(c) ? r.duplicates : r.cross_links);
      co_return false;
    }
    mark(c);
    if (first)
      mark_start(c);
    auto a = co_await allocated(c);
    if (!a)
      co_return std::unexpected(a.error());
    if (!*a)
      ++r.unallocated_in_use;
    co_return true;
  }

  // Marks the `n` clusters of a file or directory from `first`: consecutive, or along the
  // FAT, whose chain must end at the n-th. False when they could not all be marked.
  task<result<bool>> clusters(std::uint32_t first, std::uint64_t n, bool contiguous) {
    const layout& l = v.l_;
    if (n == 0)
      co_return true;
    if (n > l.cluster_count) {
      ++r.size_mismatches;
      co_return false;
    }
    std::uint32_t c = first;
    for (std::uint64_t i = 0; i < n; ++i) {
      if (contiguous)
        c = static_cast<std::uint32_t>(first + i);
      auto t = co_await take(c, i == 0);
      if (!t)
        co_return std::unexpected(t.error());
      if (!*t)
        co_return false;
      if (contiguous)
        continue;
      std::uint32_t next = 0;
      std::uint64_t m = 0;
      while (!v.fat_peek(c, next, m))
        if (auto x = co_await v.load(m, kind::alloc); !x)
          co_return std::unexpected(x.error());
      if (i + 1 == n) {
        if (next != fat_eoc) {
          if (l.valid_cluster(next))
            ++r.size_mismatches; // the chain is longer than the data length
          else
            ++r.bad_chains;
          co_return false;
        }
        break;
      }
      if (next == fat_eoc) {
        ++r.size_mismatches; // shorter than the data length
        co_return false;
      }
      c = next;
    }
    co_return true;
  }

  struct frame {
    std::uint32_t first = 0;
    std::uint64_t size = 0;
    bool contiguous = false, root = false;
  };

  // One directory's sets; its subdirectories go on `stack`.
  task<result<void>> scan(const frame& d, std::array<frame, max_check_depth>& stack,
                          std::size_t& top, std::size_t depth) {
    const layout& l = v.l_;
    file dir = d.root ? v.root() : file{};
    if (!d.root) {
      dir.attributes = attr::directory;
      dir.first_cluster = d.first;
      dir.size = dir.valid = d.size;
      dir.contiguous = d.contiguous;
      dir.clusters = static_cast<std::uint32_t>(v.clusters_for(d.size));
    }
    dir_cursor c = v.list(dir);
    typename V::scan_state s;
    for (;;) {
      std::uint64_t m = 0;
      kind mk = kind::dir;
      const step st = v.scan_step(c, s, m, mk);
      if (st == step::miss) {
        if (auto x = co_await v.load(m, mk); !x)
          co_return std::unexpected(x.error());
        continue;
      }
      if (st == step::corrupt) {
        ++r.bad_chains;
        break;
      }
      if (st != step::ok)
        break;
      const entry_info& e = s.e;
      if (!e.hash_ok)
        ++r.bad_hashes;
      if (e.valid > e.size)
        ++r.size_mismatches;
      const std::uint64_t n = v.clusters_for(e.size);
      if (e.is_dir()) {
        ++r.directories;
        if (e.first_cluster == 0 || e.size == 0 || (e.size & (l.cluster_bytes - 1)) ||
            e.valid != e.size || e.size > max_dir_bytes) {
          ++r.size_mismatches;
          continue;
        }
        auto ok = co_await clusters(e.first_cluster, n, e.contiguous);
        if (!ok)
          co_return std::unexpected(ok.error());
        if (!*ok)
          continue;
        if (depth + 1 >= max_check_depth || top == stack.size()) {
          ++r.too_deep;
          continue;
        }
        stack[top++] = {e.first_cluster, e.size, e.contiguous, false};
        continue;
      }
      ++r.files;
      if (e.first_cluster == 0)
        continue;
      auto ok = co_await clusters(e.first_cluster, n, e.contiguous);
      if (!ok)
        co_return std::unexpected(ok.error());
    }
    r.bad_sets += s.bad_sets;
    r.orphan_entries += s.orphans;
    co_return result<void>{};
  }

  task<result<check_report>> run() {
    const layout& l = v.l_;
    if (bits.size() < check_bitmap_words(l))
      co_return std::unexpected(error::invalid_argument);
    if (auto s = co_await v.sync(); !s)
      co_return std::unexpected(s.error());
    for (auto& w : bits)
      w = 0;
    for (std::uint64_t base : {std::uint64_t{0}, std::uint64_t{12}}) {
      auto b = co_await v.boot_region(base, l.volume_length);
      if (!b) {
        if (b.error() == error::io)
          co_return std::unexpected(b.error());
        ++r.bad_boot_regions;
      }
    }
    // The system files and the root directory.
    for (const file* f : {&v.bm_, &v.upf_}) {
      auto ok = co_await clusters(f->first_cluster, f->clusters, f->contiguous);
      if (!ok)
        co_return std::unexpected(ok.error());
    }
    {
      auto ok = co_await clusters(v.root_.first_cluster, v.root_.clusters, false);
      if (!ok)
        co_return std::unexpected(ok.error());
    }
    // The tree, depth first; `depths` holds each frame's depth.
    std::array<frame, max_check_depth> stack{};
    std::array<std::size_t, max_check_depth> depths{};
    std::size_t top = 0;
    frame root;
    root.root = true;
    stack[top] = root;
    depths[top++] = 0;
    while (top > 0) {
      --top;
      const frame d = stack[top];
      const std::size_t depth = depths[top];
      const std::size_t before = top;
      if (auto s = co_await scan(d, stack, top, depth); !s)
        co_return std::unexpected(s.error());
      for (std::size_t i = before; i < top; ++i)
        depths[i] = depth + 1;
    }
    // Every cluster the bitmap marks must have been reached.
    for (std::uint32_t c = 2; c < l.cluster_count + 2; ++c) {
      auto a = co_await allocated(c);
      if (!a)
        co_return std::unexpected(a.error());
      if (!*a)
        ++r.free_clusters;
      else if (!marked(c))
        ++r.lost_clusters;
      else
        ++r.used_clusters;
    }
    r.dirty = v.was_dirty();
    co_return r;
  }
};

// Checks a mounted volume (see the top of this file). `bitmap`: at least
// check_bitmap_words(vol.geometry()) words.
template <class V>
task<result<check_report>> check(V& vol, std::span<std::uint64_t> bitmap) {
  checker<V> c{vol, bitmap};
  co_return co_await c.run();
}

} // namespace vtr::exfat
