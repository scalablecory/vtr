// A consistency check of a mounted FAT volume, as fsck.fat -n would make it (read only),
// and a repair, as fsck.fat -a would: every directory from the root (to depth
// max_check_depth) and every chain is walked, each cluster marked in a caller-supplied
// bitmap, and the FAT compared with what was found.
//
// Errors (check_report::clean() is false with any): a chain that reaches a free, bad or
// out-of-range cluster (bad_chains), a cluster reached twice (cross_links, which also
// stops directory loops), a file whose size needs more clusters than its chain has or
// fewer than it has (size_mismatches), a directory without its "." and ".." entries or
// with wrong clusters in them (bad_dot_entries, once per directory), long-name entries
// that belong to no short entry or whose checksum or sequence is wrong (orphan_lfns),
// allocated clusters nothing reaches (lost_clusters), FAT copies that differ
// (fat_copy_mismatches, sectors), and directories deeper than max_check_depth (too_deep,
// not walked). Notes that are not errors: the dirty flag (`dirty`), FSInfo's free count
// differing from the count (`fsinfo_stale`: a hint, recomputed by fsck.fat).
//
// repair() fixes what a power cut can leave (README "Crash consistency") and what a
// damaged volume shows in the same shapes, so that check() then finds it clean: a chain
// is ended at its last cluster before a free, bad, out-of-range or already reached one;
// a file's chain is cut at its size (the rest is lost, then freed) and a size its chain
// cannot hold is cut to the chain; an entry whose first cluster is unusable loses it (a
// file: empty; a directory: the entry is deleted); orphan long-name entries are deleted;
// lost clusters are freed; FAT copies take copy 0's sectors; FSInfo takes the count. A
// wrong "." or ".." is left (power cuts never make one). It needs the whole tree: with a
// directory deeper than max_check_depth it frees nothing and fails with unsupported. On
// success the volume takes writes again (volume::needs_repair()). Each step is ordered
// so a power cut during the repair leaves a volume the next repair finishes.
//
// The volume is synced first, so the cache and the device agree. Like the volume, the
// checker works on cached sectors with plain functions and awaits only to load one.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vtr/fat/fat.hpp>

namespace vtr::fat {

inline constexpr std::size_t max_check_depth = 32;

struct check_report {
  std::uint32_t files = 0, directories = 0, used_clusters = 0, free_clusters = 0, bad_clusters = 0;
  std::uint32_t bad_chains = 0, cross_links = 0, size_mismatches = 0, bad_dot_entries = 0,
                orphan_lfns = 0, lost_clusters = 0, fat_copy_mismatches = 0, too_deep = 0;
  bool dirty = false, fsinfo_stale = false;
  [[nodiscard]] bool clean() const noexcept {
    return bad_chains == 0 && cross_links == 0 && size_mismatches == 0 && bad_dot_entries == 0 &&
           orphan_lfns == 0 && lost_clusters == 0 && fat_copy_mismatches == 0 && too_deep == 0;
  }
};

// What repair() changed.
struct repair_report {
  std::uint32_t chains_cut = 0,    // a chain ended early (broken, cross-linked, past the size)
      sizes_cut = 0,               // a file's size cut to its chain
      first_clusters_cleared = 0,  // a file whose first cluster was unusable, now empty
      entries_removed = 0,         // a directory entry whose first cluster was unusable
      lfns_removed = 0,            // orphan long-name slots deleted
      clusters_freed = 0,          // lost clusters given back
      fat_sectors_copied = 0;      // FAT sectors whose copies differed
  [[nodiscard]] bool changed() const noexcept {
    return chains_cut || sizes_cut || first_clusters_cleared || entries_removed || lfns_removed ||
           clusters_freed || fat_sectors_copied;
  }
};

// Words of bitmap check() and repair() need for a volume.
constexpr std::size_t check_bitmap_words(const layout& l) noexcept {
  return (std::size_t{l.cluster_count} + 2 + 63) / 64;
}

template <class V>
struct checker {
  using kind = typename V::kind;
  using access = typename V::access;
  using step = typename V::step;

  V& v;
  std::span<std::uint64_t> bits;
  bool fix = false;
  check_report r{};
  repair_report fixed{};

  bool marked(std::uint32_t c) const noexcept { return (bits[c / 64] >> (c % 64)) & 1; }
  void mark(std::uint32_t c) noexcept { bits[c / 64] |= std::uint64_t{1} << (c % 64); }

  // The writable cache sector holding `p`'s slot.
  task<result<std::byte*>> slot(slot_pos p) {
    auto s = co_await v.sector(p.lba, kind::dir, access::write);
    if (!s)
      co_return std::unexpected(s.error());
    co_return *s + p.offset;
  }
  task<result<void>> erase(std::span<const slot_pos> slots) {
    for (const slot_pos& p : slots) {
      auto s = co_await slot(p);
      if (!s)
        co_return std::unexpected(s.error());
      (*s)[0] = std::byte{0xe5};
    }
    co_return result<void>{};
  }
  // A short entry's first cluster and size.
  task<result<void>> set_entry(slot_pos p, std::uint32_t first, std::uint32_t size) {
    auto s = co_await slot(p);
    if (!s)
      co_return std::unexpected(s.error());
    store_le16(*s + 20, static_cast<std::uint16_t>(first >> 16));
    store_le16(*s + 26, static_cast<std::uint16_t>(first));
    store_le32(*s + 28, size);
    co_return result<void>{};
  }

  struct walked {
    std::uint32_t n = 0; // clusters marked
    bool broken = false; // it reached a free, bad, out-of-range or already reached cluster
  };
  // Marks the chain from `first` (counting what is wrong). Repairing, a broken chain is
  // ended at its last good cluster, and one longer than `limit` clusters (0: no limit) at
  // the limit; the clusters cut off are not marked.
  task<result<walked>> chain(std::uint32_t first, std::uint32_t limit) {
    const layout& l = v.l_;
    walked w;
    std::uint32_t prev = 0;
    for (std::uint32_t c = first;;) {
      bool bad = false;
      std::uint32_t next = 0;
      if (!l.valid_cluster(c)) {
        ++r.bad_chains;
        bad = true;
      } else if (marked(c)) {
        ++r.cross_links;
        bad = true;
      } else {
        std::uint64_t m = 0;
        while (!v.fat_peek(c, next, m))
          if (auto x = co_await v.load(m, kind::fat); !x)
            co_return std::unexpected(x.error());
        if (next == 0 || next == l.bad()) { // c itself is free or bad
          ++r.bad_chains;
          bad = true;
        }
      }
      if (bad) {
        w.broken = true;
        if (fix && prev != 0) {
          if (auto x = co_await v.fat_put(prev, l.eoc()); !x)
            co_return std::unexpected(x.error());
          ++fixed.chains_cut;
        }
        co_return w;
      }
      mark(c);
      ++w.n;
      if (l.is_eoc(next))
        co_return w;
      if (fix && limit != 0 && w.n == limit) {
        if (auto x = co_await v.fat_put(c, l.eoc()); !x)
          co_return std::unexpected(x.error());
        ++fixed.chains_cut;
        co_return w;
      }
      prev = c;
      c = next;
    }
  }

  struct frame {
    std::uint32_t first = 0, parent = 0;
    bool root = false;
  };

  // One directory's raw slots: long-name sequences, the entries, "." and ".."; its
  // subdirectories go on `stack`.
  task<result<void>> scan(const frame& d, std::array<frame, max_check_depth>& stack,
                          std::size_t& top, std::size_t depth) {
    const layout& l = v.l_;
    file dir;
    dir.root = d.root;
    dir.first_cluster = d.first;
    dir.attributes = attr::directory;
    dir_cursor c = v.list(dir);
    std::uint8_t expect = 0, checksum = 0;
    bool in_lfn = false, saw_dot = false, saw_dotdot = false, dots_wrong = false;
    // The slots of the long-name sequence being read (deleted when it proves an orphan).
    std::array<slot_pos, 20> run{};
    std::size_t run_n = 0;
    const auto orphan_run = [&]() -> std::span<const slot_pos> {
      ++r.orphan_lfns;
      const std::size_t n = run_n;
      run_n = 0;
      in_lfn = false;
      if (!fix)
        return {};
      fixed.lfns_removed += static_cast<std::uint32_t>(n);
      return {run.data(), n};
    };
    for (std::uint64_t index = 0;; ++index) {
      slot_pos p;
      std::uint64_t m = 0;
      const step st = v.dir_step(c, p, m);
      if (st == step::miss) {
        if (auto x = co_await v.load(m, kind::fat); !x)
          co_return std::unexpected(x.error());
        --index;
        continue;
      }
      if (st == step::corrupt) {
        ++r.bad_chains; // a directory longer than the volume (its chain was marked)
        break;
      }
      if (st != step::ok)
        break;
      const std::byte* s = v.fast(p.lba, kind::dir, access::read);
      if (s == nullptr) {
        auto x = co_await v.sector(p.lba, kind::dir, access::read);
        if (!x)
          co_return std::unexpected(x.error());
        s = *x;
      }
      std::array<std::byte, 32> e;
      std::memcpy(e.data(), s + p.offset, 32);
      const auto first = std::to_integer<std::uint8_t>(e[0]);
      const auto a = std::to_integer<std::uint8_t>(e[11]);
      if (first == 0x00)
        break;
      if (first == 0xe5) {
        if (in_lfn)
          if (auto x = co_await erase(orphan_run()); !x)
            co_return x;
        continue;
      }
      if ((a & 0x3f) == attr::long_name) {
        const std::uint8_t seq = first & 0x3f;
        if (first & 0x40) {
          if (in_lfn) // the previous sequence never reached its short entry
            if (auto x = co_await erase(orphan_run()); !x)
              co_return x;
          if (seq < 1 || seq > 20) {
            ++r.orphan_lfns;
            if (fix) {
              if (auto x = co_await erase(std::span(&p, 1)); !x)
                co_return x;
              ++fixed.lfns_removed;
            }
            continue;
          }
          in_lfn = true;
          run[0] = p;
          run_n = 1;
          expect = static_cast<std::uint8_t>(seq - 1);
          checksum = std::to_integer<std::uint8_t>(e[13]);
        } else if (!in_lfn || seq != expect || std::to_integer<std::uint8_t>(e[13]) != checksum) {
          if (in_lfn) { // this slot and the sequence it breaks: one orphan
            if (auto x = co_await erase(orphan_run()); !x)
              co_return x;
          } else {
            ++r.orphan_lfns;
          }
          if (fix) {
            if (auto x = co_await erase(std::span(&p, 1)); !x)
              co_return x;
            ++fixed.lfns_removed;
          }
        } else {
          if (run_n < run.size())
            run[run_n++] = p;
          expect = static_cast<std::uint8_t>(seq - 1);
        }
        continue;
      }
      short_name sn;
      for (int k = 0; k < 11; ++k)
        sn[k] = std::to_integer<std::uint8_t>(e[k]);
      if (in_lfn && (expect != 0 || short_name_checksum(sn) != checksum))
        if (auto x = co_await erase(orphan_run()); !x)
          co_return x;
      // The entry's slots (its long name's, then its own), for deleting it.
      std::array<slot_pos, 21> slots{};
      std::size_t slot_n = in_lfn ? run_n : 0;
      for (std::size_t k = 0; k < slot_n; ++k)
        slots[k] = run[k];
      slots[slot_n++] = p;
      in_lfn = false;
      run_n = 0;
      if (a & attr::volume_id)
        continue;
      std::uint32_t cl = (std::uint32_t{load_le16(e.data() + 20)} << 16) | load_le16(e.data() + 26);
      if (l.type != fat_type::fat32)
        cl &= 0xffff;
      const bool dot = sn[0] == '.' && sn[1] == ' ';
      const bool dotdot = sn[0] == '.' && sn[1] == '.' && sn[2] == ' ';
      if (dot || dotdot) {
        if (d.root) // the root has none
          ++r.bad_dot_entries;
        else if (dot && index == 0 && cl == d.first)
          saw_dot = true;
        else if (dotdot && index == 1 && cl == d.parent)
          saw_dotdot = true;
        else
          dots_wrong = true;
        continue;
      }
      if (a & attr::directory) {
        ++r.directories;
        bool usable = true;
        if (cl == 0) {
          ++r.bad_chains;
          usable = false;
        } else if (marked(cl)) { // a loop back to a directory already walked, or a cross-link
          ++r.cross_links;
          usable = false;
        }
        walked w;
        if (usable) {
          auto n = co_await chain(cl, 0);
          if (!n)
            co_return std::unexpected(n.error());
          w = *n;
          usable = w.n != 0;
        }
        if (!usable) {
          if (fix) {
            if (auto x = co_await erase({slots.data(), slot_n}); !x)
              co_return x;
            ++fixed.entries_removed;
          }
          continue;
        }
        if (w.broken && !fix)
          continue;
        if (depth + 1 >= max_check_depth || top == stack.size()) {
          ++r.too_deep;
          continue;
        }
        stack[top++] = {cl, d.root ? 0u : d.first, false};
        continue;
      }
      ++r.files;
      const std::uint32_t size = load_le32(e.data() + 28);
      const std::uint64_t need = (std::uint64_t{size} + l.cluster_bytes - 1) / l.cluster_bytes;
      if (cl == 0 || (fix && need == 0)) {
        if ((cl == 0) != (size == 0))
          ++r.size_mismatches;
        if (fix && (cl != 0 || size != 0)) { // a chain with no size, or a size with no chain
          if (auto x = co_await set_entry(p, 0, 0); !x)
            co_return x;
          ++fixed.first_clusters_cleared;
        }
        continue;
      }
      auto n = co_await chain(cl, static_cast<std::uint32_t>(need));
      if (!n)
        co_return std::unexpected(n.error());
      if (!n->broken && n->n != need)
        ++r.size_mismatches;
      if (fix && n->n == 0) { // the first cluster is unusable: an empty file
        if (auto x = co_await set_entry(p, 0, 0); !x)
          co_return x;
        ++fixed.first_clusters_cleared;
      } else if (fix && n->n < need) { // the size, to the chain that is there
        if (auto x = co_await set_entry(p, cl, n->n * l.cluster_bytes); !x)
          co_return x;
        ++fixed.sizes_cut;
      }
    }
    if (in_lfn)
      if (auto x = co_await erase(orphan_run()); !x)
        co_return x;
    if (!d.root && (!saw_dot || !saw_dotdot || dots_wrong))
      ++r.bad_dot_entries;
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
    // The tree, depth first; `depths` holds each frame's depth.
    std::array<frame, max_check_depth> stack{};
    std::array<std::size_t, max_check_depth> depths{};
    std::size_t top = 0;
    frame root;
    root.root = true;
    if (l.type == fat_type::fat32) {
      root.first = l.root_cluster;
      auto n = co_await chain(l.root_cluster, 0);
      if (!n)
        co_return std::unexpected(n.error());
      if (fix && n->n == 0)
        co_return std::unexpected(error::corrupt); // no root directory to repair into
    }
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
      // The entries and chain ends first: once durable, nothing names what is freed next.
      if (auto s = co_await v.sync(); !s)
        co_return std::unexpected(s.error());
    }
    // Every cluster the FAT says is in use must have been reached.
    for (std::uint32_t c = 2; c < l.cluster_count + 2; ++c) {
      std::uint32_t f = 0;
      std::uint64_t m = 0;
      while (!v.fat_peek(c, f, m))
        if (auto x = co_await v.load(m, kind::fat); !x)
          co_return std::unexpected(x.error());
      if (f == 0) {
        ++r.free_clusters;
      } else if (f == l.bad()) {
        ++r.bad_clusters;
      } else if (!marked(c)) {
        ++r.lost_clusters;
        if (fix) {
          if (auto x = co_await v.fat_put(c, 0); !x)
            co_return std::unexpected(x.error());
          ++fixed.clusters_freed;
          ++r.free_clusters;
        }
      } else {
        ++r.used_clusters;
      }
    }
    // FAT copies: each sector of each copy against copy 0's, by a 64-bit hash.
    if (l.mirrored)
      for (std::uint32_t i = 0; i < l.fat_sectors; ++i) {
        std::uint64_t h0 = 0;
        for (std::uint8_t k = 0; k < l.num_fats; ++k) {
          const std::uint64_t lba =
              std::uint64_t{l.reserved} + std::uint64_t{k} * l.fat_sectors + i;
          const std::byte* s = v.fast(lba, kind::fat, access::read);
          if (s == nullptr) {
            auto x = co_await v.sector(lba, kind::fat, access::read);
            if (!x)
              co_return std::unexpected(x.error());
            s = *x;
          }
          const std::uint64_t h = hash({s, l.sector_size});
          if (k == 0) {
            h0 = h;
          } else if (h != h0) {
            ++r.fat_copy_mismatches;
            if (fix) { // copy 0 (what the volume reads) is written to every copy
              const std::uint64_t lba0 = std::uint64_t{l.reserved} + i;
              if (auto x = co_await v.sector(lba0, kind::fat, access::write); !x)
                co_return std::unexpected(x.error());
              ++fixed.fat_sectors_copied;
            }
            break;
          }
        }
      }
    r.dirty = v.was_dirty();
    // FSInfo as written (the volume stops trusting it once dirty, but other systems read it).
    if (l.fsinfo_sector != 0) {
      auto s = co_await v.sector(l.fsinfo_sector, kind::boot, access::read);
      if (!s)
        co_return std::unexpected(s.error());
      const std::uint32_t hint = load_le32(*s + 488);
      r.fsinfo_stale = hint != 0xffffffffu && hint != r.free_clusters;
    } else {
      r.fsinfo_stale = v.free_hint() != 0xffffffffu && v.free_hint() != r.free_clusters;
    }
    if (fix) {
      v.free_count_ = r.free_clusters;
      v.fsinfo_dirty_ = true;
      if (auto s = co_await v.sync(); !s)
        co_return std::unexpected(s.error());
      v.repaired();
    }
    co_return r;
  }

  static std::uint64_t hash(std::span<const std::byte> s) noexcept {
    std::uint64_t h = 0xcbf29ce484222325ull; // FNV-1a
    for (std::byte b : s)
      h = (h ^ std::to_integer<std::uint64_t>(b)) * 0x100000001b3ull;
    return h;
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

} // namespace vtr::fat
