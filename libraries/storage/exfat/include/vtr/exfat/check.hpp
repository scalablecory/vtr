// A consistency check of a mounted exFAT volume, as fsck.exfat -n would make it (read
// only), and a repair, as fsck.exfat -y would: both boot regions' checksums, every
// directory from the root (to depth max_check_depth) and every file's clusters walked
// (arithmetic for NoFatChain, the FAT otherwise), each cluster marked in a caller-supplied
// bitmap, and the allocation bitmap compared with what was found.
//
// Errors (check_report::clean() is false with any): a boot region whose checksum or boot sector is
// wrong or that cannot be read (bad_boot_regions); an entry set whose checksum, stream or name
// entries are wrong (bad_sets) and secondary entries of no set (orphan_entries: past a benign
// primary's SecondaryCount, or after a critical primary but a file); a NameHash that does not match
// the up-cased name (bad_hashes); a cluster out of range, or a chain that ends in something other
// than end of chain (bad_chains); a cluster reached twice (cross_links, which also stops directory
// loops), whether or not both entry sets start at it: two sets naming the same clusters are one
// file under two names (what a rename or a directory's growth cut by power loss leaves) or two
// files sharing their clusters, which the structures cannot tell apart, and either way removing one
// frees clusters the other uses; a data length whose cluster count is not the chain's, a valid data
// length past the data length, a directory whose length is not a whole number of clusters
// (size_mismatches); a cluster in use whose bitmap bit is clear (unallocated_in_use); clusters the
// bitmap marks that nothing reaches (lost_clusters); directories deeper than max_check_depth
// (too_deep, not walked); a directory other than the root holding a critical primary entry other
// than a file (invalid_directories, 8.2; one the root holds unknown fails the mount). Not an error:
// VolumeDirty (`dirty`).
//
// repair() fixes what a power cut can leave (README "Crash consistency") and what a damaged volume
// shows in the same shapes, so that check() then finds it clean: an entry set whose first cluster
// is out of range or given up (below) is deleted; a chain is ended at its last cluster before an
// unusable one or one given up, and a data length is cut to the clusters there are (a chain longer
// than the length is cut to it; a contiguous file of more clusters than the volume has is cut to
// its valid data length, all that was written to it); a valid data length past the length is cut to
// it; an empty file loses a first cluster; a wrong NameHash is recomputed; broken sets and orphan
// secondary entries are deleted (a benign primary's SecondaryCount secondaries are its set, kept),
// and so is a critical primary that makes a subdirectory invalid (its files keep; its secondaries
// are orphans then); a cluster in use is marked in the bitmap, and lost clusters are freed; a
// sector of the bitmap that cannot be read is made anew from the sets. The backup region is only
// reported, never written (3: "implementations should not modify the contents of the Backup Boot
// region"). Nor does repair() write the main one from it: whose the disk is by now, a lost sector 0
// does not say. repair_from_copies() is the call for who was asked. A disk with another volume than
// the one that was mounted gives io. A volume
// whose root holds an unknown critical primary does not mount, so repair never deletes an entry a
// newer implementation may need. It needs the whole tree: with a directory deeper than
// max_check_depth it changes nothing and fails with unsupported. It fails with corrupt, changing
// nothing, for a contiguous file whose valid data length is more than the volume holds too: nothing
// says where it ends. On success the volume takes writes again (volume::needs_repair()). The entry
// changes are made durable before any cluster is freed, so a power cut during the repair leaves a
// volume the next repair finishes.
//
// Clusters two sets claim. Two sets with one first cluster are one file under two names when their
// lengths and flags are equal (a rename), or when they are directories of one name in one directory
// (one that grew): the one found second (depth first, in directory order) is deleted, which frees
// nothing the other uses. Otherwise a set proves a cluster when it lies within the set's valid data
// length, the bitmap marks every cluster the set claims, and its lengths are possible and those of
// its chain. Of two sets, the one that does not prove a contested cluster is cut before it: a file
// whose length is wrong gives up what it runs into, and a tail nothing was written to costs
// nothing. Two that prove it, or none, cannot be told apart: repair() then changes nothing and
// fails with corrupt, and repair_report::undecided counts the clusters. The bitmap, the up-case
// table and the root keep their clusters against any set.
//
// A torn sector. A set whose checksum alone is wrong (its entries, its name and its NameHash
// are right) is one that an update left half written: lengths, first cluster, flags and times
// may each mix old bytes and new. When every other set has its clusters, such a set is brought
// back with those that nothing else has and the bitmap marks: along its chain, or, without one,
// those that follow its first, as many as its length needs. That length is the larger of the
// two found, which a torn update never leaves shorter than the synced one (detail/check_torn.hpp
// says why), but it may be longer; and where a chain has more clusters than it needs, or there
// are fewer, the length is that of the clusters. So the file has all that was synced, and after
// it perhaps bytes of an append that was not, or of other files, deleted ones too. A set whose
// first cluster is free, out of range or another's is deleted, and what it had is lost. Nothing
// tells a torn set from one that was damaged in those fields otherwise. Each is counted
// (repair_report::recovered, notes) and named in a repair_note. A torn directory comes back
// the same way, before the files (without a chain, as far as its clusters hold entries), and
// the passes start again with the sets in it; only then can a repair that fails have changed
// something.
//
// The volume is synced first, so the cache and the device agree. Like the volume, the
// checker works on cached sectors with plain functions and awaits only to load one.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/exfat/exfat.hpp>

namespace vtr::exfat {

inline constexpr std::size_t max_check_depth = 32;

struct check_report {
  std::uint32_t files = 0, directories = 0, used_clusters = 0, free_clusters = 0;
  std::uint32_t bad_boot_regions = 0, bad_sets = 0, orphan_entries = 0, bad_hashes = 0,
                bad_chains = 0, cross_links = 0, size_mismatches = 0, unallocated_in_use = 0,
                lost_clusters = 0, too_deep = 0, invalid_directories = 0;
  bool dirty = false;
  [[nodiscard]] bool clean() const noexcept {
    return bad_boot_regions == 0 && bad_sets == 0 && orphan_entries == 0 && bad_hashes == 0 &&
           bad_chains == 0 && cross_links == 0 && size_mismatches == 0 && unallocated_in_use == 0 &&
           lost_clusters == 0 && too_deep == 0 && invalid_directories == 0;
  }
};

// What repair() changed.
struct repair_report {
  std::uint32_t sets_removed = 0, // a set whose first cluster was unusable or another's
      broken_removed = 0, // broken sets, orphans and a subdirectory's critical primaries deleted
      sets_rewritten = 0, // a length, valid length, NameHash or checksum corrected
      chains_cut = 0,     // a FAT chain ended early
      bits_set = 0,       // clusters in use marked in the bitmap
      clusters_freed = 0, // lost clusters given back
      recovered = 0,      // of sets_rewritten, those whose checksum was wrong: the end is unsure
      undecided = 0;      // clusters two sets claim alike: with any, nothing was changed
  // The sets whose checksum alone was wrong, brought back or deleted: a repair_note each, also
  // those that had no room.
  std::uint32_t notes = 0;
  [[nodiscard]] bool changed() const noexcept {
    return sets_removed || broken_removed || sets_rewritten || chains_cut || bits_set ||
           clusters_freed;
  }
};

// What repair() did with a file or directory whose set had a wrong checksum and was otherwise
// whole. `name` is its own name (UTF-8), without the directories above it. A file brought back
// can hold bytes of other files, deleted ones too, after its own: cut it at the end of what
// the application knows to be its own before handing it on.
struct repair_note {
  std::array<char, max_name_bytes> name{};
  std::size_t name_size = 0;
  slot_pos entry{};              // its set's first entry
  std::uint64_t size_before = 0; // the larger of the two lengths found: may be neither old nor new
  std::uint64_t size_after = 0;  // the one given: what was synced ends there or before it
  bool removed = false;          // its first cluster was not usable: the set is deleted
  [[nodiscard]] std::string_view name_view() const noexcept { return {name.data(), name_size}; }
};

// Words of bitmap check() needs for a volume (a bit a cluster: reached).
constexpr std::size_t check_bitmap_words(const layout& l) noexcept {
  return (std::size_t{l.cluster_count} + 2 + 63) / 64;
}

// The same for repair() (a second bit a cluster: two sets claim it).
constexpr std::size_t repair_bitmap_words(const layout& geo) noexcept {
  return 2 * check_bitmap_words(geo);
}

// `Fix`: repair() rather than check(), so that a program that only checks has none of the
// repair's code.
template <class V, bool Fix>
struct checker {
  using kind = typename V::kind;
  using step = typename V::step;
  using set_bytes = typename V::set_bytes;

  V& v;
  std::span<std::uint64_t> bits;
  static constexpr bool fix = Fix; // the passes after `look` run too
  check_report r{};
  repair_report fixed{};

  // What the walk of the tree is for (detail/check_claims.hpp, and detail/check_torn.hpp for
  // the last two); check() only looks. `none` is no pass: the end of them.
  enum class pass : std::uint8_t { look, survey, judge, act, start, mend, none };
  pass at = pass::look;
  bool looking() const noexcept { return !fix || at == pass::look; }
  bool acting() const noexcept { return fix && at == pass::act; }
  bool mending() const noexcept { return fix && at >= pass::start; }

  bool marked(std::uint32_t c) const noexcept { return (bits[c / 64] >> (c % 64)) & 1; }
  void mark(std::uint32_t c) noexcept { bits[c / 64] |= std::uint64_t{1} << (c % 64); }

  // Whether the bitmap marks `c`. Repairing, a sector of the bitmap that cannot be read counts as
  // all marked, and is written so: what no set has is freed at the end like any lost cluster.
  // Before the main boot region is restored it only counts so, and nothing is written.
  task<result<bool>> allocated(std::uint32_t c);
  // The same where the cache has the answer; false: ask allocated(). A loop over clusters asks here
  // first, and knows_next() before fat_next(), knows_unowned() before unowned(): tasks that end at
  // once nest on the stack in a build with GCC at -O0.
  bool knows(std::uint32_t cluster, bool& out_used) noexcept {
    std::uint64_t miss = 0;
    return v.bit_peek(cluster, out_used, miss) == step::ok;
  }
  bool knows_next(std::uint32_t cluster, std::uint32_t& out_next) noexcept {
    std::uint64_t miss = 0;
    return v.fat_peek(cluster, out_next, miss);
  }
  [[gnu::noinline]] task<result<void>> all_used(std::uint32_t cluster, std::uint64_t lba);
  // repair_from_copies(), whose volume is mounted here.
  template <class D>
  task<result<check_report>> mount_and_run(D& dev, std::span<std::byte> cache,
                                           std::span<std::uint32_t> upcase);
  // For it, before the first write: whether the main region may be written from the backup. The
  // main one cannot be used now either, and nothing on the disk is as no power cut leaves it (with
  // a sector of the bitmap lost: nothing is wrong at all): else reads_copy. The backup is still
  // this volume's: else io.
  [[gnu::noinline]] task<result<void>> may_restore();
  // Then writes the main boot region again from the backup that the mount used, marked dirty,
  // and reads it back; io when it is still not whole, and then nothing else is written.
  [[gnu::noinline]] task<result<void>> restore_boot_region();
  // Repairing, after the last sync: whether the bitmap can be read now.
  [[gnu::noinline]] task<result<void>> read_bitmap_back();
  bool remade_ = false;   // all_used() wrote a sector of the bitmap
  bool map_lost_ = false; // may_restore() could not read one

  // Repairing: clusters two sets claim, found by the survey.
  bool contested(std::uint32_t cluster) const noexcept {
    return (bits[check_bitmap_words(v.l_) + cluster / 64] >> (cluster % 64)) & 1;
  }
  void contest(std::uint32_t cluster, bool on) noexcept {
    std::uint64_t& word = bits[check_bitmap_words(v.l_) + cluster / 64];
    const std::uint64_t bit = std::uint64_t{1} << (cluster % 64);
    word = on ? (word | bit) : (word & ~bit);
  }

  // Marks one cluster of a file, its `index`-th; false (counted) when it cannot be the
  // file's: out of range, reached already (by another set, whether it starts there or not),
  // or contested and not proven by the set being taken.
  bool take(std::uint32_t c, std::uint64_t index) noexcept;

  // Marks the `n` clusters of a file or directory from `first`: consecutive, or along the
  // FAT, whose chain must end at the n-th. The count marked (n when all are). Repairing,
  // a chain is ended at its last good cluster, or at the n-th when it goes on. An `n` past
  // the volume's clusters marks nothing (a caller that can cut the length does so first).
  task<result<std::uint32_t>> clusters(std::uint32_t first, std::uint64_t n, bool contiguous);

  // Repairing: marks the first `n` entries at `slots` not in use. Clearing InUse in a type of
  // 80h would make it the end mark, which hides the rest of the directory: it becomes 01h.
  task<result<void>> erase(const set_places& slots, std::uint8_t n);
  // Repairing: rewrites a set's lengths (a first cluster of 0 for an empty file) and its
  // NameHash and the checksum. (`noinline`: see volume::sector().)
  [[gnu::noinline]] task<result<void>> rewrite(const entry_record& e, std::uint64_t size,
                                               std::uint64_t valid);

  struct frame {
    std::uint32_t first = 0;
    std::uint64_t size = 0;
    bool contiguous = false, root = false;
  };

  // --- who keeps a contested cluster (detail/check_claims.hpp) -----------------------------
  // What a claim comes to: the distinct clusters it reaches, and whether the bitmap marks
  // them all and the chain, if there is one, ends at the claim's last.
  struct extent {
    std::uint32_t clusters = 0;
    bool proven = false;
  };
  // A first cluster that the look found reached already, and the first set a later pass meets
  // there.
  struct shared_start {
    std::uint32_t first = 0;
    std::uint64_t size = 0, valid = 0;
    std::uint64_t name = 0; // its name's hash and its directory's, for a directory
    bool contiguous = false, directory = false;
    bool seen = false;    // this pass met that set: the fields above are its own
    bool entered = false; // the survey walked a directory here whose cluster was reached
  };

  task<result<std::uint32_t>> fat_next(std::uint32_t cluster); // the FAT's entry of `cluster`
  task<result<extent>> measure(std::uint32_t first, std::uint64_t count, bool contiguous);
  // Marks a claim's clusters, contesting those marked before.
  task<result<void>> survey(std::uint32_t first, std::uint32_t count, bool contiguous);
  // Whether the set in `state`, in the directory `where`, is a second name of the set this pass
  // met first at its first cluster.
  bool second_name(const typename V::scan_state& state, const frame& where) noexcept;
  // Whether the survey walks the directory at `first` (`reached`: another set had marked it):
  // at most once more for each shared start, so that a loop of directories ends.
  bool enter(std::uint32_t first, bool reached) noexcept;
  // More of them than there is room for are not told from other collisions.
  void note_shared(std::uint32_t first) noexcept {
    if (shared_count_ < shared_.size())
      shared_[shared_count_++].first = first;
  }
  std::uint32_t unclaimed() const noexcept; // contested clusters that no set took
  void begin(pass which) noexcept;          // clears what the pass before left

  std::array<shared_start, 8> shared_{};
  std::size_t shared_count_ = 0;
  std::uint64_t proof_ = 0; // how many clusters, from its first, the set being taken proves
  bool system_ = false;     // a system file is being taken
  bool unseen_ = false;     // the survey left a directory out: any collision is undecided

  // --- sets whose checksum alone is wrong (detail/check_torn.hpp) ---------------------------
  // Whether the broken set in `state` is one: decoded into state.e if so.
  bool torn(typename V::scan_state& state) const noexcept;
  // What a pass that writes does with the broken entries in `state`.
  [[gnu::noinline]] task<result<void>> settle_broken(typename V::scan_state& state);
  static std::uint64_t length_found(const entry_record& set) noexcept {
    return set.valid > set.size ? set.valid : set.size;
  }
  // Whether the bitmap marks `cluster` and no set has it.
  task<result<bool>> unowned(std::uint32_t cluster);
  bool knows_unowned(std::uint32_t cluster, bool& out_unowned) noexcept;
  // Whether a directory without a chain goes on from `cluster` into `next`, the one behind it:
  // no end mark in the first, and entries in the second, which can be a file's in it instead.
  task<result<bool>> goes_on(std::uint32_t cluster, std::uint32_t next);
  // Marks the clusters that go on from the set's first, for a file without a chain as many as
  // its length needs; their count, the first included.
  task<result<std::uint32_t>> follow(const entry_record& set);
  // The passes `start` and `mend` for one set.
  task<result<void>> mend(const typename V::scan_state& state);

  std::span<repair_note> notes{};
  std::array<std::uint32_t, 2> torn_{}; // the files and the directories that `act` left
  bool dirs_ = false;                   // which of the two these passes bring back

  // One directory's sets; its subdirectories go on `stack`. In detail/check_scan.hpp.
  [[gnu::noinline]] task<result<void>> scan(const frame& where,
                                            std::array<frame, max_check_depth>& stack,
                                            std::size_t& top, std::size_t depth);
  // Walks the clusters of the set being scanned, for `size` bytes (`possible`: its lengths are
  // ones a sound set can have). The count it keeps, 0 when it cannot have its first cluster;
  // nullopt when this pass needs nothing more of the set.
  [[gnu::noinline]] task<result<std::optional<std::uint32_t>>>
  claim(const entry_record& set, std::uint64_t size, bool possible);
  // Deletes a set that keeps no cluster, in the pass that writes.
  task<result<void>> remove_set(const entry_record& set);

  // One pass: the system files, then the tree from the root.
  [[gnu::noinline]] task<result<void>> walk();

  // Repairing: everything is decided before the first change is made.
  task<result<void>> decide_and_act();

  task<result<check_report>> run();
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
// one it failed on, which stays marked dirty. `notes` gets one for each file whose end is not
// sure any more (repair_report::notes counts them, also those without room), and must outlive
// the task.
template <class V>
task<result<check_report>> repair(V& vol, std::span<std::uint64_t> bitmap,
                                  repair_report* out = nullptr, std::span<repair_note> notes = {}) {
  checker<V, true> c{vol, bitmap};
  c.notes = notes;
  auto r = co_await c.run();
  if (out != nullptr)
    *out = c.fixed;
  co_return r;
}

// Repairs a volume that mount() refuses with reads_copy, because its main boot region is lost: that
// is written again from the backup, marked dirty, before anything else, and read back (io when it
// is still not whole); then the rest is done as repair() does it. **Only for a person who says that
// nobody else has used this disk since**: the backup can be of a volume that was here before, and
// then what stands in its place now is gone. It looks at the whole volume first, and fails with
// reads_copy, nothing written, when something is as no power cut leaves it. `vol` is not mounted,
// and takes writes when this succeeds; after a failure it is not mounted. `bitmap`: as repair()'s,
// whose geometry() mount_from_copies() gives.
template <class V, class D>
task<result<check_report>>
repair_from_copies(V& vol, D& dev, std::span<std::byte> cache, std::span<std::uint32_t> upcase,
                   std::span<std::uint64_t> bitmap, repair_report* out = nullptr,
                   std::span<repair_note> notes = {}) {
  checker<V, true> c{vol, bitmap};
  c.notes = notes;
  auto r = co_await c.mount_and_run(dev, cache, upcase);
  if (out != nullptr)
    *out = c.fixed;
  co_return r;
}

} // namespace vtr::exfat

#include <vtr/exfat/detail/check_claims.hpp> // who keeps a contested cluster
#include <vtr/exfat/detail/check_scan.hpp>   // checker::scan
#include <vtr/exfat/detail/check_torn.hpp>   // sets that a torn sector left

#include <vtr/exfat/detail/check_impl.hpp> // IWYU pragma: export
