// A consistency check of a mounted exFAT volume, as fsck.exfat -n would make it (read
// only), and a repair, as fsck.exfat -y would: both boot regions' checksums, every
// directory from the root (to depth max_check_depth) and every file's clusters walked
// (arithmetic for NoFatChain, the FAT otherwise), each cluster marked in a caller-supplied
// bitmap, and the allocation bitmap compared with what was found.
//
// Errors (check_report::clean() is false with any): a boot region whose checksum or boot
// sector is wrong (bad_boot_regions); an entry set whose checksum, stream or name entries
// are wrong (bad_sets) and secondary entries of no set (orphan_entries: past a benign
// primary's SecondaryCount, or after a critical primary but a file); a NameHash that does
// not match the up-cased name (bad_hashes); a cluster out of range, or a chain that ends in
// something other than end of chain (bad_chains); a cluster reached twice (cross_links,
// which also stops directory loops), whether or not both entry sets start at it: two sets
// naming the same clusters are one file under two names (what a rename or a directory's
// growth cut by power loss leaves) or two files sharing their clusters, which the
// structures cannot tell apart, and either way removing one frees clusters the other uses;
// a data length whose cluster count is not the chain's, a valid data length past the data
// length, a directory whose length is not a whole number of clusters (size_mismatches); a
// cluster in use whose bitmap bit is clear (unallocated_in_use); clusters the bitmap marks
// that nothing reaches (lost_clusters); directories deeper than max_check_depth (too_deep,
// not walked). Not an error: VolumeDirty (`dirty`).
//
// repair() fixes what a power cut can leave (README "Crash consistency") and what a
// damaged volume shows in the same shapes, so that check() then finds it clean: an entry
// set whose first cluster is out of range or already reached (the second of two names
// for one file, or a cross-link) is deleted; a chain is ended at its last cluster before
// an unusable or already reached one, and a data length is cut to the clusters there are
// (a chain longer than the length is cut to it); a valid data length past the length is
// cut to it; a wrong NameHash is recomputed; broken sets and orphan secondary entries are
// deleted (a benign primary's SecondaryCount secondaries are its set, kept); a cluster in
// use is marked in the bitmap, and lost clusters are freed. A damaged boot region is
// left (the mount already chose the good one). It needs the whole tree: with a directory
// deeper than max_check_depth it frees nothing and fails with unsupported. On success the
// volume takes writes again (volume::needs_repair()). The entry changes are made durable
// before any cluster is freed, so a power cut during the repair leaves a volume the next
// repair finishes.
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
                bad_chains = 0, cross_links = 0, size_mismatches = 0, unallocated_in_use = 0,
                lost_clusters = 0, too_deep = 0;
  bool dirty = false;
  [[nodiscard]] bool clean() const noexcept {
    return bad_boot_regions == 0 && bad_sets == 0 && orphan_entries == 0 && bad_hashes == 0 &&
           bad_chains == 0 && cross_links == 0 && size_mismatches == 0 && unallocated_in_use == 0 &&
           lost_clusters == 0 && too_deep == 0;
  }
};

// What repair() changed.
struct repair_report {
  std::uint32_t sets_removed = 0, // a set whose first cluster was unusable or reached before
      broken_removed = 0,         // broken sets and orphan secondary entries deleted
      sets_rewritten = 0,         // a length, valid length or NameHash corrected
      chains_cut = 0,             // a FAT chain ended early
      bits_set = 0,               // clusters in use marked in the bitmap
      clusters_freed = 0;         // lost clusters given back
  [[nodiscard]] bool changed() const noexcept {
    return sets_removed || broken_removed || sets_rewritten || chains_cut || bits_set ||
           clusters_freed;
  }
};

// Words of bitmap check() and repair() need for a volume (a bit a cluster).
constexpr std::size_t check_bitmap_words(const layout& l) noexcept {
  return (std::size_t{l.cluster_count} + 2 + 63) / 64;
}

template <class V>
struct checker {
  using kind = typename V::kind;
  using step = typename V::step;
  using set_bytes = typename V::set_bytes;

  V& v;
  std::span<std::uint64_t> bits;
  bool fix = false;
  check_report r{};
  repair_report fixed{};

  bool marked(std::uint32_t c) const noexcept { return (bits[c / 64] >> (c % 64)) & 1; }
  void mark(std::uint32_t c) noexcept { bits[c / 64] |= std::uint64_t{1} << (c % 64); }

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

  // Marks one cluster of a file; false (counted) when it cannot be the file's: out of
  // range, or reached already (by another set, whether it starts there or not).
  task<result<bool>> take(std::uint32_t c) {
    if (!v.l_.valid_cluster(c)) {
      ++r.bad_chains;
      co_return false;
    }
    if (marked(c)) {
      ++r.cross_links;
      co_return false;
    }
    mark(c);
    auto a = co_await allocated(c);
    if (!a)
      co_return std::unexpected(a.error());
    if (!*a) {
      ++r.unallocated_in_use;
      if (fix) {
        if (auto x = co_await v.bit_put(c, true); !x)
          co_return std::unexpected(x.error());
        ++fixed.bits_set;
      }
    }
    co_return true;
  }

  // Marks the `n` clusters of a file or directory from `first`: consecutive, or along the
  // FAT, whose chain must end at the n-th. The count marked (n when all are). Repairing,
  // a chain is ended at its last good cluster, or at the n-th when it goes on.
  task<result<std::uint32_t>> clusters(std::uint32_t first, std::uint64_t n, bool contiguous) {
    const layout& l = v.l_;
    if (n == 0)
      co_return 0u;
    if (n > l.cluster_count) {
      ++r.size_mismatches;
      co_return 0u;
    }
    std::uint32_t c = first, prev = 0, done = 0;
    for (std::uint64_t i = 0; i < n; ++i) {
      if (contiguous)
        c = static_cast<std::uint32_t>(first + i);
      auto t = co_await take(c);
      if (!t)
        co_return std::unexpected(t.error());
      if (!*t) {
        if (fix && !contiguous && prev != 0) {
          if (auto x = co_await v.fat_put(prev, fat_eoc); !x)
            co_return std::unexpected(x.error());
          ++fixed.chains_cut;
        }
        co_return done;
      }
      ++done;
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
          if (fix) {
            if (auto x = co_await v.fat_put(c, fat_eoc); !x)
              co_return std::unexpected(x.error());
            ++fixed.chains_cut;
          }
        }
        break;
      }
      if (next == fat_eoc) {
        ++r.size_mismatches; // shorter than the data length
        co_return done;
      }
      prev = c;
      c = next;
    }
    co_return done;
  }

  // Repairing: deletes the entries at `slots`.
  task<result<void>> erase(const std::array<slot_pos, max_set_entries>& slots, std::uint8_t n) {
    entry_info gone;
    gone.slots = slots;
    gone.slot_count = n;
    co_return co_await v.delete_set(gone);
  }
  // Repairing: rewrites a set's lengths (a first cluster of 0 when it has none) and its
  // NameHash, from `units`, and the checksum.
  task<result<void>> rewrite(const entry_info& e, const name16& units, std::uint64_t size,
                             std::uint64_t valid) {
    set_bytes buf;
    if (auto x = co_await v.gather(e.slots, e.slot_count, buf); !x)
      co_return x;
    std::byte* st = buf.data() + 32;
    store_le64(st + 8, valid);
    store_le64(st + 24, size);
    std::uint16_t h = 0;
    for (std::size_t i = 0; i < units.size; ++i) {
      const char16_t u = v.up_.up(units.units[i]);
      h = sum16(h, static_cast<std::uint8_t>(u & 0xff));
      h = sum16(h, static_cast<std::uint8_t>(u >> 8));
    }
    store_le16(st + 4, h);
    store_le16(buf.data() + 2, set_checksum({buf.data(), std::size_t{e.slot_count} * 32}));
    if (auto x = co_await v.put_entries(e.slots, 0, 2, buf); !x)
      co_return x;
    ++fixed.sets_rewritten;
    co_return result<void>{};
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
    s.stop_on_broken = fix;
    for (;;) {
      std::uint64_t m = 0;
      kind mk = kind::dir;
      const step st = v.scan_step(c, s, m, mk);
      if (st == step::miss) {
        if (auto x = co_await v.load(m, mk); !x)
          co_return std::unexpected(x.error());
        continue;
      }
      if (st == step::broken) { // repairing: a broken set or an orphan entry
        if (auto x = co_await erase(s.e.slots, s.broken_n); !x)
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
      const entry_info e = s.e;
      const name16 units = s.units;
      bool change = false;
      std::uint64_t size = e.size, valid = e.valid;
      if (!e.hash_ok) {
        ++r.bad_hashes;
        change = true;
      }
      if (e.valid > e.size) {
        ++r.size_mismatches;
        valid = size;
        change = true;
      }
      if (e.is_dir()) {
        ++r.directories;
        if (e.first_cluster == 0 || e.size == 0 || (e.size & (l.cluster_bytes - 1)) ||
            e.valid != e.size || e.size > max_dir_bytes) {
          ++r.size_mismatches;
          if (!fix)
            continue;
          size =
              e.size > max_dir_bytes ? max_dir_bytes : e.size & ~std::uint64_t{l.cluster_bytes - 1};
          valid = size;
          change = true;
          if (e.first_cluster == 0 || size == 0) {
            if (auto x = co_await erase(e.slots, e.slot_count); !x)
              co_return x;
            ++fixed.sets_removed;
            continue;
          }
        }
      } else {
        ++r.files;
        if (e.first_cluster == 0) {
          if (fix && change)
            if (auto x = co_await rewrite(e, units, size, valid); !x)
              co_return x;
          continue;
        }
      }
      const std::uint64_t n = v.clusters_for(size);
      auto got = co_await clusters(e.first_cluster, n, e.contiguous);
      if (!got)
        co_return std::unexpected(got.error());
      if (*got == 0) { // the first cluster is unusable: this set goes, the other keeps it
        if (fix) {
          if (auto x = co_await erase(e.slots, e.slot_count); !x)
            co_return x;
          ++fixed.sets_removed;
        }
        continue;
      }
      if (*got < n) {
        if (!fix)
          continue;
        size = std::uint64_t{*got} << l.cluster_shift;
        if (valid > size)
          valid = size;
        change = true;
      }
      if (fix && change)
        if (auto x = co_await rewrite(e, units, size, valid); !x)
          co_return x;
      if (!e.is_dir())
        continue;
      if (depth + 1 >= max_check_depth || top == stack.size()) {
        ++r.too_deep;
        continue;
      }
      stack[top++] = {e.first_cluster, size, e.contiguous, false};
    }
    r.bad_sets += s.bad_sets;
    r.orphan_entries += s.orphans;
    co_return result<void>{};
  }

  task<result<check_report>> run() {
    const layout& l = v.l_;
    if (bits.size() < check_bitmap_words(l))
      co_return std::unexpected(error::invalid_argument);
    if (fix && v.ro_)
      co_return std::unexpected(error::read_only);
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
    // The system files and the root directory: not cut by a repair (corrupt instead).
    for (const file* f : {&v.bm_, &v.upf_, &v.root_}) {
      auto got = co_await clusters(f->first_cluster, f->clusters, f->contiguous && !f->root);
      if (!got)
        co_return std::unexpected(got.error());
      if (fix && *got != f->clusters)
        co_return std::unexpected(error::corrupt);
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
    if (fix) {
      // Unwalked directories would make their clusters look lost: free nothing.
      if (r.too_deep != 0)
        co_return std::unexpected(error::unsupported);
      // The entry sets first: once durable, nothing names what is freed next.
      if (auto s = co_await v.sync(); !s)
        co_return std::unexpected(s.error());
    }
    // Every cluster the bitmap marks must have been reached.
    for (std::uint32_t c = 2; c < l.cluster_count + 2; ++c) {
      auto a = co_await allocated(c);
      if (!a)
        co_return std::unexpected(a.error());
      if (!*a) {
        ++r.free_clusters;
      } else if (!marked(c)) {
        ++r.lost_clusters;
        if (fix) {
          if (auto x = co_await v.bit_put(c, false); !x)
            co_return std::unexpected(x.error());
          ++fixed.clusters_freed;
          ++r.free_clusters;
        }
      } else {
        ++r.used_clusters;
      }
    }
    r.dirty = v.was_dirty();
    if (fix) {
      if (auto s = co_await v.sync(); !s)
        co_return std::unexpected(s.error());
      v.repaired();
    }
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

// Repairs a volume mounted for writing (see the top of this file); what it found is in
// the check_report (as check() counts it, before the fixes), what it changed in `out`.
// Run it when was_dirty() (volume::needs_repair()): until it succeeds, a volume found dirty
// refuses writes.
template <class V>
task<result<check_report>> repair(V& vol, std::span<std::uint64_t> bitmap,
                                  repair_report* out = nullptr) {
  checker<V> c{vol, bitmap, true};
  auto r = co_await c.run();
  if (out != nullptr)
    *out = c.fixed;
  co_return r;
}

} // namespace vtr::exfat
