// A consistency check of a mounted FAT volume, as fsck.fat -n would make it (read only):
// every directory from the root (to depth max_check_depth) and every chain is walked, each
// cluster marked in a caller-supplied bitmap, and the FAT compared with what was found.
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

// Words of bitmap check() needs for a volume.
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
  check_report r{};

  bool marked(std::uint32_t c) const noexcept { return (bits[c / 64] >> (c % 64)) & 1; }
  void mark(std::uint32_t c) noexcept { bits[c / 64] |= std::uint64_t{1} << (c % 64); }

  // Marks the chain from `first`; its length in clusters, or 0 when it is broken (counted).
  task<result<std::uint32_t>> chain(std::uint32_t first) {
    const layout& l = v.l_;
    std::uint32_t n = 0;
    for (std::uint32_t c = first;;) {
      if (!l.valid_cluster(c)) {
        ++r.bad_chains;
        co_return 0u;
      }
      if (marked(c)) {
        ++r.cross_links;
        co_return 0u;
      }
      mark(c);
      ++n;
      std::uint32_t next = 0;
      std::uint64_t m = 0;
      while (!v.fat_peek(c, next, m))
        if (auto x = co_await v.load(m, kind::fat); !x)
          co_return std::unexpected(x.error());
      if (l.is_eoc(next))
        co_return n;
      if (next == 0 || next == l.bad()) {
        ++r.bad_chains;
        co_return 0u;
      }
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
          ++r.orphan_lfns;
        in_lfn = false;
        continue;
      }
      if ((a & 0x3f) == attr::long_name) {
        const std::uint8_t seq = first & 0x3f;
        if (first & 0x40) {
          if (in_lfn)
            ++r.orphan_lfns; // the previous sequence never reached its short entry
          in_lfn = seq >= 1 && seq <= 20;
          if (!in_lfn)
            ++r.orphan_lfns;
          expect = static_cast<std::uint8_t>(seq - 1);
          checksum = std::to_integer<std::uint8_t>(e[13]);
        } else if (!in_lfn || seq != expect || std::to_integer<std::uint8_t>(e[13]) != checksum) {
          ++r.orphan_lfns;
          in_lfn = false;
        } else {
          expect = static_cast<std::uint8_t>(seq - 1);
        }
        continue;
      }
      short_name sn;
      for (int k = 0; k < 11; ++k)
        sn[k] = std::to_integer<std::uint8_t>(e[k]);
      if (in_lfn && (expect != 0 || short_name_checksum(sn) != checksum))
        ++r.orphan_lfns;
      in_lfn = false;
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
        if (cl == 0) {
          ++r.bad_chains;
          continue;
        }
        if (marked(cl)) { // a loop back to a directory already walked, or a cross-link
          ++r.cross_links;
          continue;
        }
        auto n = co_await chain(cl);
        if (!n)
          co_return std::unexpected(n.error());
        if (*n == 0)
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
      if (cl == 0) {
        if (size != 0)
          ++r.size_mismatches;
        continue;
      }
      auto n = co_await chain(cl);
      if (!n)
        co_return std::unexpected(n.error());
      if (*n != 0 && *n != need)
        ++r.size_mismatches;
    }
    if (in_lfn)
      ++r.orphan_lfns;
    if (!d.root && (!saw_dot || !saw_dotdot || dots_wrong))
      ++r.bad_dot_entries;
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
    // The tree, depth first; `depths` holds each frame's depth.
    std::array<frame, max_check_depth> stack{};
    std::array<std::size_t, max_check_depth> depths{};
    std::size_t top = 0;
    frame root;
    root.root = true;
    if (l.type == fat_type::fat32) {
      root.first = l.root_cluster;
      auto n = co_await chain(l.root_cluster);
      if (!n)
        co_return std::unexpected(n.error());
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
    // Every cluster the FAT says is in use must have been reached.
    for (std::uint32_t c = 2; c < l.cluster_count + 2; ++c) {
      std::uint32_t f = 0;
      std::uint64_t m = 0;
      while (!v.fat_peek(c, f, m))
        if (auto x = co_await v.load(m, kind::fat); !x)
          co_return std::unexpected(x.error());
      if (f == 0)
        ++r.free_clusters;
      else if (f == l.bad())
        ++r.bad_clusters;
      else if (!marked(c))
        ++r.lost_clusters;
      else
        ++r.used_clusters;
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
            break;
          }
        }
      }
    r.dirty = v.was_dirty();
    r.fsinfo_stale = v.free_hint() != 0xffffffffu && v.free_hint() != r.free_clusters;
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

} // namespace vtr::fat
