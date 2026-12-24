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
// Clusters two entries claim. An entry proves its clusters when its chain ends and has as
// many as its size needs; a directory, which has no size, when its first cluster begins with
// a "." and a ".." that name itself and its parent; and either only in a directory that
// proves its own. An entry that proves nothing is cut before a cluster that another proves,
// wherever the two stand in the tree: a wrong size, first cluster or link costs no other
// file anything. Two that prove one cluster and claim the same (first cluster and size) are
// one file under two names: the one found second (depth first, in directory order) loses
// it. Two that differ cannot be told apart: repair() then changes nothing and fails with
// corrupt, and repair_report::undecided counts them. Of entries that prove nothing the one
// found first keeps a cluster. The root keeps its chain against any entry.
//
// The volume is synced first, so the cache and the device agree. Like the volume, the
// checker works on cached sectors with plain functions and awaits only to load one. The
// bodies of checker's walk are in detail/check_impl.hpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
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
  std::uint32_t chains_cut = 0,   // a chain ended early (broken, cross-linked, past the size)
      sizes_cut = 0,              // a file's size cut to its chain
      first_clusters_cleared = 0, // a file whose first cluster was unusable, now empty
      entries_removed = 0,        // a directory entry whose first cluster was unusable
      lfns_removed = 0,           // orphan long-name slots deleted
      clusters_freed = 0,         // lost clusters given back
      fat_sectors_copied = 0,     // FAT sectors whose copies differed
      undecided = 0; // times two entries proved one cluster: with any, nothing was changed
  [[nodiscard]] bool changed() const noexcept {
    return chains_cut || sizes_cut || first_clusters_cleared || entries_removed || lfns_removed ||
           clusters_freed || fat_sectors_copied;
  }
};

// Words of bitmap check() needs for a volume (a bit a cluster: reached).
constexpr std::size_t check_bitmap_words(const layout& l) noexcept {
  return (std::size_t{l.cluster_count} + 2 + 63) / 64;
}

// The same for repair() (a second bit a cluster: an entry proved it).
constexpr std::size_t repair_bitmap_words(const layout& geo) noexcept {
  return 2 * check_bitmap_words(geo);
}

// `Fix`: repair() rather than check(), so that a program that only checks has none of the
// repair's code.
template <class V, bool Fix>
struct checker {
  using kind = typename V::kind;
  using access = typename V::access;
  using step = typename V::step;

  V& v;
  std::span<std::uint64_t> bits;
  static constexpr bool fix = Fix;
  check_report r{};
  repair_report fixed{};

  bool marked(std::uint32_t c) const noexcept { return (bits[c / 64] >> (c % 64)) & 1; }
  void mark(std::uint32_t c) noexcept { bits[c / 64] |= std::uint64_t{1} << (c % 64); }
  // Repairing: a cluster that an entry proved, found by the survey.
  bool reserved(std::uint32_t cluster) const noexcept {
    return fix && ((bits[check_bitmap_words(v.l_) + cluster / 64] >> (cluster % 64)) & 1);
  }
  // A short entry's first cluster, and whether it is "." or "..".
  std::uint32_t first_cluster(const std::byte* entry) const noexcept {
    const std::uint32_t high = v.l_.type == fat_type::fat32 ? load_le16(entry + 20) : 0u;
    return (high << 16) | load_le16(entry + 26);
  }
  static bool is_dot(const std::byte* entry) noexcept {
    const std::byte dot{'.'}, space{' '};
    return entry[0] == dot && (entry[1] == space || (entry[1] == dot && entry[2] == space));
  }

  // The writable cache sector holding `p`'s slot.
  task<result<std::byte*>> slot(slot_pos p) {
    auto s = co_await v.sector(p.lba, kind::dir, access::write);
    if (!s)
      co_return std::unexpected(s.error());
    co_return *s + p.offset;
  }
  task<result<void>> erase(std::span<const slot_pos> slots);
  // A short entry's first cluster and size.
  task<result<void>> set_entry(slot_pos p, std::uint32_t first, std::uint32_t size);

  struct walked {
    std::uint32_t n = 0; // clusters marked
    bool broken = false; // it reached a free, bad, out-of-range or already reached cluster
  };
  // Marks the chain from `first` (counting what is wrong). Repairing, a broken chain is
  // ended at its last good cluster, and one longer than `limit` clusters (0: no limit) at
  // the limit; the clusters cut off are not marked. A reserved cluster is another entry's
  // unless this one is `sound`.
  task<result<walked>> chain(std::uint32_t first, std::uint32_t limit, bool sound);

  struct frame {
    std::uint32_t first = 0, parent = 0;
    bool root = false;
    bool sound = false; // repairing: the root, or its entry and every one above it proved theirs
    std::uint32_t depth = 0;
  };
  // The directories still to be walked.
  struct pending {
    std::array<frame, max_check_depth> frames{};
    std::size_t count = 0;
    // False: `next` is too deep, or there is no room for it.
    bool push(const frame& next) noexcept {
      if (next.depth >= max_check_depth || count == frames.size())
        return false;
      frames[count++] = next;
      return true;
    }
  };

  // --- who keeps a contested cluster (detail/check_claims.hpp) -----------------------------
  // What an entry says of its clusters. `parent`: the ".." a directory must have.
  struct claim {
    std::uint32_t first = 0, size = 0, parent = 0;
    bool directory = false;
    bool operator==(const claim&) const = default;
  };
  task<result<std::uint32_t>> fat_next(std::uint32_t cluster); // the FAT's entry of `cluster`
  // The claim of the short entry `entry` in the directory `in`.
  claim claim_of(const frame& in, const std::byte* entry) const noexcept {
    const bool directory = (std::to_integer<unsigned>(entry[11]) & attr::directory) != 0;
    return {.first = first_cluster(entry),
            .size = directory ? 0 : load_le32(entry + 28),
            .parent = in.root ? 0u : in.first,
            .directory = directory};
  }
  // Whether the chain and, of a directory, its "." and ".." are what the entry says.
  task<result<bool>> proves(const claim& what);
  // Repairing: whether the clusters of `what`, an entry of `in`, were reserved for it.
  task<result<bool>> keeps(const frame& in, const claim& what) {
    if (!in.sound || !v.l_.valid_cluster(what.first) || !reserved(what.first))
      co_return false;
    co_return co_await proves(what);
  }
  // Reserves the chain from `first`; it ends at one that is reserved (undecided).
  task<result<void>> reserve(std::uint32_t first);
  // A sound entry whose first cluster is reserved already. Undecided unless the entry it was
  // reserved for made the same claim: one file under two names.
  void second_name(const claim& what) noexcept;
  // Reserves the clusters of every entry that proves them, in the directories that do.
  task<result<void>> survey();
  task<result<void>> survey_dir(const frame& in, pending& stack);
  // The first clusters that two sound entries have, each with the claim of the entry found
  // first; only `first` is set until this survey meets it, which no sound claim equals.
  std::array<claim, 8> shared_{};
  std::size_t shared_count_ = 0;

  // The tree from `root`, depth first: survey_dir() or scan() for each directory.
  task<result<void>> walk(const frame& root, bool surveying);

  // One directory's raw slots: long-name sequences, the entries, "." and ".."; its
  // subdirectories go on `stack`.
  task<result<void>> scan(const frame& d, pending& stack);

  task<result<check_report>> run();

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
  checker<V, false> c{vol, bitmap};
  co_return co_await c.run();
}

// Repairs a volume mounted for writing (see the top of this file). `bitmap`: at least
// repair_bitmap_words(vol.geometry()) words. What it found is in the check_report (as check()
// counts it, before the fixes), what it changed in `out`. Run it when was_dirty()
// (volume::needs_repair()): until it succeeds, a volume found dirty refuses writes, and so does
// one it failed on, which stays marked dirty.
template <class V>
task<result<check_report>> repair(V& vol, std::span<std::uint64_t> bitmap,
                                  repair_report* out = nullptr) {
  checker<V, true> c{vol, bitmap};
  auto r = co_await c.run();
  if (out != nullptr)
    *out = c.fixed;
  co_return r;
}

} // namespace vtr::fat

#include <vtr/fat/detail/check_claims.hpp> // who keeps a contested cluster

#include <vtr/fat/detail/check_impl.hpp> // IWYU pragma: export
