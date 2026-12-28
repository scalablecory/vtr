// A consistency check of a mounted FAT volume, as fsck.fat -n would make it (read only),
// and a repair, as fsck.fat -a would: every directory from the root (to depth
// max_check_depth) and every chain is walked, each cluster marked in a caller-supplied
// bitmap, and the FAT compared with what was found.
//
// Errors (check_report::clean() is false with any): a chain that reaches a free, bad or
// out-of-range cluster (bad_chains), a cluster reached twice (cross_links, which also stops
// directory loops), a file whose size needs more clusters than its chain has or fewer than it has
// (size_mismatches; one of size 0 claims no cluster, whatever it names, so its chain is not
// walked), a directory without its "." and ".." entries or with wrong clusters in them
// (bad_dot_entries, once per directory), long-name entries that belong to no short entry or whose
// checksum or sequence is wrong (orphan_lfns), allocated clusters nothing reaches (lost_clusters),
// FAT copies that differ (fat_copy_mismatches, sectors), and directories deeper than
// max_check_depth (too_deep, not walked). Notes that are not errors: the dirty flag (`dirty`),
// FSInfo's free count differing from the count (`fsinfo_stale`: a hint, recomputed by fsck.fat).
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
// A sector of the first FAT that the device cannot read (`unreadable`): repair() looks for such
// sectors before it writes anything, and takes the second FAT's bytes only when they are what a
// power cut during a sync leaves (checker::proven). Else it fails with reads_copy, and with io
// when the sector stays bad; the volume can then be read and not written. What was found by such a
// sector is counted and named (repair_report::files_by_copy). FAT32's sector 0 is written by
// repair_from_copies() alone. check() of a volume with a lost sector fails with reads_copy, unless
// mount_from_copies() mounted it.
//
// Clusters two entries claim. An entry proves its clusters when its chain ends and has as
// many as its size needs; a directory, which has no size, when its first cluster begins with
// a "." and a ".." that name itself and its parent; and either only in a directory that
// proves its own. An entry that proves nothing is cut before a cluster that another proves,
// wherever the two stand in the tree: a wrong size, first cluster or link costs no other
// file anything. Two that prove one cluster and claim the same (first cluster and size) are
// one file under two names: the one found second (depth first, in directory order) loses
// it. Two that differ cannot be told apart: repair() then changes nothing and fails with
// corrupt, and repair_report::undecided counts them. repair_options say what to do instead when
// one of the two is a file; two directories stay undecided. Of entries that prove nothing the one
// found first keeps a cluster. The root keeps its chain against any entry.
//
// The volume is synced first, so the cache and the device agree. Like the volume, the
// checker works on cached sectors with plain functions and awaits only to load one. The
// bodies of checker's walk are in detail/check_impl.hpp, detail/check_claims.hpp and
// detail/check_settle.hpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/fat/fat.hpp>

namespace vtr::fat {

inline constexpr std::size_t max_check_depth = 32;

struct check_report {
  std::uint32_t files = 0, directories = 0, used_clusters = 0, free_clusters = 0, bad_clusters = 0;
  std::uint32_t bad_chains = 0, cross_links = 0, size_mismatches = 0, bad_dot_entries = 0,
                orphan_lfns = 0, lost_clusters = 0, fat_copy_mismatches = 0, too_deep = 0;
  bool dirty = false, fsinfo_stale = false;
  bool unreadable = false; // sector 0 or one of the FAT could not be read, but its copy
  [[nodiscard]] bool clean() const noexcept {
    return bad_chains == 0 && cross_links == 0 && size_mismatches == 0 && bad_dot_entries == 0 &&
           orphan_lfns == 0 && lost_clusters == 0 && fat_copy_mismatches == 0 && too_deep == 0 &&
           !unreadable;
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
      undecided = 0,              // times two entries proved one cluster: nothing was changed
      tails = 0;                  // files whose chain was longer than their size
  std::uint64_t tail_bytes = 0;   // the clusters past the size of all of those
  // Files and directories of which only the second FAT said where all their parts are, and the 8.3
  // names of the first few. It looked as new as the first one, and still **such a file can have
  // another one's bytes in it**: whoever knows what is in it can look.
  std::uint32_t files_by_copy = 0;
  std::array<short_name, 8> names_by_copy{};
  // Only repair() with options sets these.
  std::uint32_t tails_kept = 0, // files made as long as their chain
      files_copied = 0,         // files given clusters of their own
      notes = 0;                // files a repair_note was due for
  [[nodiscard]] bool changed() const noexcept {
    return chains_cut || sizes_cut || first_clusters_cleared || entries_removed || lfns_removed ||
           clusters_freed || fat_sectors_copied || tails_kept || files_copied;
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

// What repair() does when a file proves a cluster that another entry proves too. Of two files
// it is done to the one found second, of a file and a directory to the file.
enum class shared_clusters : std::uint8_t {
  // What repair() without options does: changes nothing and fails with corrupt, except that of
  // two files with the same first cluster and size the one found second is emptied.
  refuse,
  // Gives it clusters of its own with the same bytes, so that both entries keep their name,
  // size and contents. Also when they make the same claim: a torn new entry may have the bytes
  // of an older file, and which of the two is right a person can tell. Fails with no_space on a
  // volume without room for the copy, not counting lost clusters; both can be read then.
  copy,
  // Makes it an empty file and frees the clusters that were its alone. It may be the older and
  // rightful one: for a full volume, after its files were read.
  empty
};

// A file whose entry or chain repair() changed. A FAT entry does not say which directory it is
// in: `name` is the 8.3 name, which other directories may have too, and `entry` the slot, which
// fat::file::entry and fat::entry_info::where() give for a path.
struct repair_note {
  short_name name{};
  slot_pos entry{};
  std::uint32_t size_before = 0, size_after = 0;
  // The clusters past the size, in bytes: freed, or with keep_tails now part of the file.
  std::uint64_t tail_bytes = 0;
  bool copied = false; // it had clusters of another entry, and has its own now
};

// What repair() leaves to its caller, and where it says what became of each file.
struct repair_options {
  shared_clusters on_shared = shared_clusters::refuse;
  // A file whose chain is longer than its size gets the size of its chain, to the end of the
  // last cluster, rather than losing the rest. Such a tail is an append that no sync made
  // durable, or synced bytes whose size a torn directory sector lost: nothing on the volume
  // tells the two apart, and what follows the last byte written is whatever was there before.
  bool keep_tails = false;
  // Filled in the order settled; repair_report::notes counts those that had no room too.
  std::span<repair_note> notes{};
};

// `Job`: a program that only checks has none of the repair's code, and one that repairs
// without options none of theirs.
template <class V, check_job Job>
struct checker {
  using kind = typename V::kind;
  using access = typename V::access;
  using step = typename V::step;

  V& v;
  std::span<std::uint64_t> bits;
  static constexpr bool looks = Job == check_job::prove, restores = Job == check_job::restore,
                        settles = Job == check_job::settle, fix = Job != check_job::check && !looks;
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

  struct nothing {};
  struct walked {
    std::uint32_t n = 0; // clusters marked
    bool broken = false; // it reached a free, bad, out-of-range or already reached cluster
    // Repairing: clusters past `limit` that no other entry had, cut off.
    [[no_unique_address]] std::conditional_t<fix, std::uint32_t, nothing> tail{};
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
  // The slots of the directory `in`, from the first.
  dir_cursor slots_of(const frame& in) const noexcept {
    file dir;
    dir.root = in.root;
    dir.first_cluster = in.first;
    dir.attributes = attr::directory;
    return v.list(dir);
  }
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
            .parent = in.root || !directory ? 0u : in.first, // a file may be in any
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
  // A file's entry.
  struct found_file {
    slot_pos entry{};
    short_name name{};
    claim what{};
  };
  // Reserves the chain from `first`; it ends at one that is reserved: undecided, unless the
  // file whose chain it is `gives_way`, and then waits for give_way().
  task<result<void>> reserve(std::uint32_t first, const found_file* gives_way);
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

  // --- one file's entry (detail/check_settle.hpp) ------------------------------------------
  // Clusters of the chain from `first` that no entry has yet.
  task<result<std::uint32_t>> length(std::uint32_t first);
  // Reports a change: the file's new size, and the clusters it had past the old one.
  void note(const found_file& at, std::uint32_t size, std::uint32_t tail,
            bool copied = false) noexcept;
  // Repairing: marks the file's chain, and makes its size and its chain agree.
  task<result<void>> settle(found_file at, bool sound)
    requires fix;
  // What settle() counts, without its repairs.
  task<result<void>> count(found_file at);
  task<result<void>> settle_or_count(const found_file& at, bool sound) {
    if constexpr (fix)
      return settle(at, sound);
    else
      return count(at);
  }
  // With options: copies or empties a file that proves a cluster another entry proves.
  task<result<void>> give_way(const found_file& at)
    requires settles;

  // What only repair() with options holds.
  struct settling {
    repair_options how{};
    // Clusters that a directory proves and a file found before it proved too: a directory
    // cannot be copied, so files keep away from them.
    std::array<std::uint32_t, 8> yielded{};
    std::size_t yield_count = 0;
    bool yield_added = false; // by this survey, which is then made again
    // The files that give way after this survey.
    std::array<found_file, 8> waiting{};
    std::size_t waiting_count = 0;
    // With keep_tails: entries of size 0 that name a cluster, settled after all others (`last`);
    // `empty_left`: there were more, which another run finds.
    std::array<found_file, 8> empty{};
    std::size_t empty_count = 0;
    bool last = false, empty_left = false;

    bool yields(std::uint32_t cluster) const noexcept {
      return std::find(yielded.begin(), yielded.begin() + yield_count, cluster) !=
             yielded.begin() + yield_count;
    }
    // False when it is there already (another directory proves it) or there is no room.
    bool yield(std::uint32_t cluster) noexcept {
      if (yields(cluster) || yield_count == yielded.size())
        return false;
      yielded[yield_count++] = cluster;
      return yield_added = true;
    }
  };
  [[no_unique_address]] std::conditional_t<settles, settling, nothing> extra{};

  // The tree from `root`, depth first: survey_dir() or scan() for each directory.
  // (`noinline`: see volume::sector().)
  [[gnu::noinline]] task<result<void>> walk(const frame& root, bool surveying);

  std::uint64_t clusters_for(std::uint32_t size) const noexcept {
    return (std::uint64_t{size} + v.l_.cluster_bytes - 1) / v.l_.cluster_bytes;
  }

  // The "." and ".." a directory was seen to have.
  struct dot_entries {
    bool self = false, parent = false, wrong = false;
    void see(const frame& in, bool one_dot, std::uint64_t index, std::uint32_t cluster) noexcept {
      if (one_dot && index == 0 && cluster == in.first)
        self = true;
      else if (!one_dot && index == 1 && cluster == in.parent)
        parent = true;
      else
        wrong = true;
    }
    bool good() const noexcept { return self && parent && !wrong; }
  };

  // One directory's raw slots: long-name sequences, the entries, "." and ".."; its
  // subdirectories go on `stack`.
  task<result<void>> scan(const frame& d, pending& stack);

  // --- what the device cannot read (detail/check_copies.hpp) -------------------------------
  // Sectors of the FAT and FSInfo that it cannot read, ascending but for FSInfo.
  std::array<std::uint64_t, 16> lost_{};
  std::size_t lost_count_ = 0;
  bool looked_ = false; // a repair with options runs several times, and looks once
  bool is_lost(std::uint64_t lba) const noexcept {
    return std::find(lost_.begin(), lost_.begin() + lost_count_, lba) !=
           lost_.begin() + lost_count_;
  }
  bool of_first_copy(std::uint64_t lba) const noexcept {
    return lba >= v.l_.reserved && lba - v.l_.reserved < v.l_.fat_sectors;
  }
  bool of_second_copy(std::uint64_t lba) const noexcept {
    const std::uint64_t second = std::uint64_t{v.l_.reserved} + v.l_.fat_sectors;
    return v.l_.mirrored && v.l_.num_fats > 1 && lba >= second && lba - second < v.l_.fat_sectors;
  }
  // Whether a part of the first FAT's entry of `cluster` is in a lost sector.
  bool is_entry_lost(std::uint32_t cluster) const noexcept {
    const std::uint64_t byte = v.fat_offset(cluster);
    return is_lost(v.l_.reserved + byte / v.l_.sector_size) ||
           is_lost(v.l_.reserved + (byte + 1) / v.l_.sector_size); // FAT12's can be in two
  }
  // Repairing, before anything is written: fills lost_, and empties the cache, which must have
  // nothing to write. Then the volume's boot sector is read again: io when it is not the one that
  // was mounted, or when more is lost than there is room for.
  [[gnu::noinline]] task<result<void>> find_lost()
    requires fix;
  // Whether what is lost of the first FAT may be taken from the second: it is what a cut of a sync
  // can have left. They differ in fewer sectors than one sync writes, no cluster leads to another
  // one than in the first, both say dirty, and by the second alone every entry has the clusters
  // that it needs. One that says clean was cut as it was marked: then they differ in the mark
  // alone, every entry has just what it needs, no other cluster is in use, and FSInfo has the
  // count. After a sector 0 from its backup, too, they differ in the mark alone.
  // What still passes: a second copy that is old in the lost sector alone, and gives each file
  // there a chain of the right length. repair_report::files_by_copy has those files.
  [[gnu::noinline]] task<result<bool>> proven()
    requires fix;
  // The look of proven() at the tree, by the FAT that the volume reads now. `exact`: as after an
  // unmount.
  [[gnu::noinline]] task<result<bool>> holds(bool exact)
    requires looks;
  // What only that look holds: what the last chain() met, and files with too few clusters.
  struct proof {
    bool passes_lost = false; // it went on from a cluster whose entry is lost
    bool ends_lost = false;   // it ended in one
    std::uint32_t short_files = 0;
  };
  struct no_proof {};
  [[no_unique_address]] std::conditional_t<looks, proof, no_proof> proof_{};
  void found_by_copy(const short_name& name) noexcept {
    if (fixed.files_by_copy < fixed.names_by_copy.size())
      fixed.names_by_copy[fixed.files_by_copy] = name;
    ++fixed.files_by_copy;
  }
  // Repairing, before anything else is written: lost sectors of the second FAT are written from
  // the first, or those of the first from the second when that is proven; and for
  // repair_from_copies() sector 0 from its backup. What the volume reads is read back. Else
  // reads_copy.
  [[gnu::noinline]] task<result<void>> take_copies()
    requires fix;
  [[gnu::noinline]] task<result<void>> restore_first()
    requires fix;
  [[gnu::noinline]] task<result<void>> restore_second()
    requires fix;
  [[gnu::noinline]] task<result<void>> restore_boot()
    requires restores;
  task<result<void>> put_back(std::byte* sector, std::uint64_t lba)
    requires fix;
  std::uint32_t most_proven = 0xffff'ffff; // repair()'s
  // repair_from_copies(), whose volume is mounted here.
  template <class D>
  task<result<check_report>> mount_and_run(D& dev, std::span<std::byte> cache)
    requires restores;

  // The volume once: the survey and, unless it found files that give way, the tree, the FAT,
  // its copies and FSInfo.
  task<result<check_report>> run();
  // With options: until no file gives way.
  task<result<check_report>> run_all()
    requires settles;
};

// Checks a mounted volume (see the top of this file). `bitmap`: at least
// check_bitmap_words(vol.geometry()) words.
template <class V>
task<result<check_report>> check(V& vol, std::span<std::uint64_t> bitmap) {
  checker<V, check_job::check> c{vol, bitmap};
  co_return co_await c.run();
}

// Repairs a volume mounted for writing (see the top of this file). `bitmap`: at least
// repair_bitmap_words(vol.geometry()) words. What it found is in the check_report (as check()
// counts it, before the fixes), what it changed in `out`. Run it when was_dirty()
// (volume::needs_repair()): until it succeeds, a volume found dirty refuses writes, and so does
// one it failed on. That one stays marked dirty, unless a clean one was refused with reads_copy.
//
// `most_proven`: on a volume with more clusters, a lost sector of the first FAT is reads_copy as
// soon as both FATs were looked through once, as each repair does. To make sure of the second one
// reads all directories and both FATs once more, which can take a minute on a large card.
template <class V>
task<result<check_report>> repair(V& vol, std::span<std::uint64_t> bitmap,
                                  repair_report* out = nullptr,
                                  std::uint32_t most_proven = 0xffff'ffff) {
  checker<V, check_job::repair> c{vol, bitmap};
  c.most_proven = most_proven;
  auto r = co_await c.run();
  if (out != nullptr)
    *out = c.fixed;
  co_return r;
}

// The same with options, for a volume on which two files share clusters, or whose files' tails
// are wanted or are to be named. `how.notes` must outlive the task.
template <class V>
task<result<check_report>> repair(V& vol, std::span<std::uint64_t> bitmap, repair_options how,
                                  repair_report* out = nullptr) {
  checker<V, check_job::settle> c{vol, bitmap};
  c.extra.how = how;
  auto r = co_await c.run_all();
  if (out != nullptr)
    *out = c.fixed;
  co_return r;
}

// Repairs a volume that mount() refuses with reads_copy, because the device cannot read FAT32's
// sector 0: that is written from its backup when both FATs are the same and every entry has its
// clusters, and then the rest is done as repair() does it. **Only for a person who says that nobody
// else has used this disk since**: the backup can be of a volume that was here before, and then
// what stands in its place now is gone. `vol` is not mounted, and takes writes when this succeeds;
// after a failure it is not mounted, and nothing was written unless the repair had begun. `bitmap`:
// as repair()'s, whose geometry() mount_from_copies() gives.
template <class V, class D>
task<result<check_report>> repair_from_copies(V& vol, D& dev, std::span<std::byte> cache,
                                              std::span<std::uint64_t> bitmap,
                                              repair_report* out = nullptr) {
  checker<V, check_job::restore> c{vol, bitmap};
  auto r = co_await c.mount_and_run(dev, cache);
  if (out != nullptr)
    *out = c.fixed;
  co_return r;
}

} // namespace vtr::fat

#include <vtr/fat/detail/check_claims.hpp> // who keeps a contested cluster
#include <vtr/fat/detail/check_copies.hpp> // what the device cannot read
#include <vtr/fat/detail/check_settle.hpp> // one file's entry

#include <vtr/fat/detail/check_impl.hpp> // IWYU pragma: export
