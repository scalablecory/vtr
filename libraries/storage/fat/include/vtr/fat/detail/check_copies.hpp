// The bodies of fat::checker's work with the second copies of what the device cannot read:
// find_lost (which sectors those are), proven (whether the second FAT may stand for the first),
// restore and restore_boot (the writes), and check()'s look by the second FAT. Their
// declarations are in `../check.hpp`, which includes this file at its end; included first, it
// includes check.hpp, which then finishes this file's definitions.
//
// Everything is read before anything is written: find_lost() and proven() write nothing, and
// after a read that failed the medium shows again that it is the one that was mounted.
#pragma once

#include <vtr/fat/check.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <class V, check_job Job>
task<result<void>> checker<V, Job>::find_lost() {
  const layout& geo = v.l_;
  v.empty_cache(); // whose memory is free for longer requests now
  lost_count_ = 0;
  const auto most =
      std::min<std::uint64_t>(v.cache_.size(), std::max<std::uint32_t>(v.limits_.max_sectors, 1));
  const auto reads = [&](std::uint64_t lba, std::uint64_t count) {
    ++v.stats_.sector_reads;
    return block::transfer(*v.dev_, block::direction::read, lba, static_cast<std::uint32_t>(count),
                           {v.memory(0), static_cast<std::size_t>(count) * geo.sector_size});
  };
  const bool all = geo.mirrored || geo.from_backup;
  std::uint64_t at = std::uint64_t{geo.reserved} + (all ? 0 : geo.active_fat * geo.fat_sectors);
  const std::uint64_t end = all ? geo.root_start : at + geo.fat_sectors;
  for (std::uint64_t alone = 0; at < end;) { // before `alone` one by one, to know which it is
    const std::uint64_t count = at < alone ? 1 : std::min(most, end - at);
    if (co_await reads(at, count)) {
      at += count;
    } else if (count > 1) {
      alone = at + count;
    } else if (lost_count_ == lost_.size()) {
      co_return std::unexpected(error::io); // no sector is lost: the device is
    } else {
      lost_[lost_count_++] = at++;
    }
  }
  if (geo.fsinfo_sector != 0 && lost_count_ < lost_.size())
    if (!co_await reads(geo.fsinfo_sector, 1))
      lost_[lost_count_++] = geo.fsinfo_sector;
  if (lost_count_ == 0 && !geo.from_backup)
    co_return result<void>{};
  if (!co_await reads(geo.from_backup ? detail::backup_boot_sector : 0, 1))
    co_return std::unexpected(error::io);
  const auto now = parse_boot_sector({v.memory(0), geo.sector_size}, geo.sector_size,
                                     v.dev_->geometry().block_count);
  if (!now || now->volume_id != geo.volume_id || now->total_sectors != geo.total_sectors ||
      now->reserved != geo.reserved || now->fat_sectors != geo.fat_sectors ||
      now->root_cluster != geo.root_cluster || now->label != geo.label)
    co_return std::unexpected(error::io); // another medium
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<bool>> checker<V, Job>::proven() {
  layout& geo = v.l_;
  // Which copy the volume's own steps read. It goes back with the scope.
  struct view {
    layout& of;
    const bool mirrored = of.mirrored;
    const std::uint8_t active = of.active_fat;
    void take(std::uint8_t copy) noexcept {
      of.mirrored = false;
      of.active_fat = copy;
    }
    ~view() {
      of.mirrored = mirrored;
      of.active_fat = active;
    }
  } copy{geo};
  const std::uint32_t sector_bits = geo.sector_size * 8;
  std::uint32_t others = 0; // sectors that differ, and can be read in both
  for (std::uint32_t i = 0; geo.num_fats > 1 && i < geo.fat_sectors; ++i) {
    const std::uint64_t first = std::uint64_t{geo.reserved} + i, second = first + geo.fat_sectors;
    if (is_lost(second))
      co_return false;
    if (is_lost(first))
      continue;
    std::uint64_t sums[2]{};
    for (const std::uint64_t lba : {first, second}) {
      auto s = co_await v.sector(lba, kind::boot, access::read);
      if (!s)
        co_return std::unexpected(s.error());
      sums[lba == second] = detail::hash({*s, geo.sector_size});
    }
    if (sums[0] == sums[1])
      continue;
    // One sync writes no more sectors of the first copy than the cache has, and then the second.
    if (++others >= v.cache_.size())
      co_return false;
    // What a sync adds goes on where a chain ended: it leads no cluster to another one than before.
    const auto from = static_cast<std::uint32_t>(std::uint64_t{i} * sector_bits / geo.entry_bits());
    const std::uint32_t to = from + sector_bits / geo.entry_bits() + 1;
    for (std::uint32_t n = from < 2 ? 2 : from; n <= to && geo.valid_cluster(n); ++n) {
      const std::uint64_t byte = v.fat_offset(n);
      if (is_lost(geo.reserved + byte / geo.sector_size) ||
          is_lost(geo.reserved + (byte + 1) / geo.sector_size))
        continue; // FAT12: a part of the entry is in the lost sector
      std::uint32_t next[2]{};
      for (const std::uint8_t k : {std::uint8_t{0}, std::uint8_t{1}}) {
        copy.take(k);
        auto x = co_await v.fat_get(n);
        if (!x)
          co_return std::unexpected(x.error());
        next[k] = *x;
      }
      if (next[0] != next[1] && geo.valid_cluster(next[0]) && geo.valid_cluster(next[1]))
        co_return false;
    }
  }
  if (geo.from_backup && others != 0)
    co_return false; // and which copy is in use, only sector 0 said
  if (geo.num_fats > 1)
    copy.take(1);
  if (others != 0) { // a sync of ours was cut, and it had marked both copies before
    auto dirty = co_await v.dirty_flag();
    if (!dirty)
      co_return std::unexpected(dirty.error());
    if (!*dirty)
      co_return false;
  }
  // The second copy is the volume of the last sync: every entry has its clusters there, and no
  // two the same. Clusters that nothing names, and more than a size needs, a sync can leave.
  std::fill(bits.begin(), bits.end(), 0);
  const check_report before = std::exchange(r, check_report{});
  short_files_ = 0;
  dry_ = true;
  frame root{.root = true};
  if (geo.type == fat_type::fat32) {
    root.first = geo.root_cluster;
    if (auto n = co_await chain(geo.root_cluster, 0, false); !n)
      co_return std::unexpected(n.error());
  }
  if (auto x = co_await walk(root, false); !x)
    co_return std::unexpected(x.error());
  dry_ = false;
  const check_report found = std::exchange(r, before);
  co_return found.bad_chains == 0 && found.cross_links == 0 && found.bad_dot_entries == 0 &&
      found.too_deep == 0 && short_files_ == 0;
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::restore()
  requires fix
{
  const layout& geo = v.l_;
  std::size_t left = 0; // of lost_: what is not of the first copy is written by the repair
  for (const bool back : {false, true}) {
    for (std::size_t i = 0; i < lost_count_; ++i) {
      const std::uint64_t lba = lost_[i];
      if (!of_first_copy(lba)) {
        if (back)
          lost_[left++] = lba;
        continue;
      }
      auto s = co_await v.sector(back ? lba : lba + geo.fat_sectors, kind::boot, access::read);
      if (!s) // read back: the sector stays bad
        co_return std::unexpected(s.error());
      if (back)
        continue;
      // The mark says dirty until the repair is done, whatever the second copy says.
      if (lba == geo.reserved && geo.type == fat_type::fat16)
        store_le16(*s + 2, static_cast<std::uint16_t>(load_le16(*s + 2) & ~v.clean_bit()));
      else if (lba == geo.reserved && geo.type == fat_type::fat32)
        store_le32(*s + 4, load_le32(*s + 4) & ~v.clean_bit());
      if (auto x = co_await put_back(*s, lba); !x)
        co_return x;
    }
    if (!back)
      if (auto x = co_await v.sync(); !x) // its flush
        co_return x;
    v.empty_cache();
  }
  lost_count_ = left;
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::put_back(std::byte* sector, std::uint64_t lba)
  requires fix
{
  v.flush_.written();
  ++v.stats_.sector_writes;
  const bool written = co_await block::transfer(*v.dev_, block::direction::write, lba, 1,
                                                {sector, v.l_.sector_size});
  co_return written ? result<void>{} : std::unexpected(error::io);
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::restore_boot()
  requires settles
{
  auto s = co_await v.sector(detail::backup_boot_sector, kind::boot, access::read);
  if (!s)
    co_return std::unexpected(s.error());
  if (auto x = co_await put_back(*s, 0); !x)
    co_return x;
  if (auto x = co_await v.sync(); !x) // its flush
    co_return x;
  v.empty_cache();
  if (auto x = co_await v.load(0, kind::boot); !x)
    co_return x;
  v.l_.from_backup = false;
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::take_copies()
  requires fix
{
  const layout& geo = v.l_;
  bool by_name = false;
  if constexpr (settles)
    by_name = extra.how.from_copies;
  if (geo.from_backup) {
    // It may be the boot sector of a volume that is no more: nobody writes it unasked. And one
    // that can be read now is not to be written over: a new mount takes it.
    if (!by_name)
      co_return std::unexpected(error::reads_copy);
    const auto now = co_await v.load(0, kind::boot);
    if (now)
      co_return std::unexpected(error::reads_copy);
  }
  if (auto x = co_await find_lost(); !x)
    co_return x;
  bool first = false;
  for (std::size_t i = 0; i < lost_count_; ++i)
    first = first || of_first_copy(lost_[i]);
  r.unreadable = first || geo.from_backup;
  if (!r.unreadable)
    co_return result<void>{};
  if (first && (geo.num_fats < 2 || !geo.mirrored))
    co_return std::unexpected(error::io);
  if (first && (geo.from_backup || geo.cluster_count > most_proven))
    co_return std::unexpected(error::reads_copy);
  auto good = co_await proven();
  if (!good)
    co_return std::unexpected(good.error());
  if (!*good)
    co_return std::unexpected(error::reads_copy);
  if constexpr (settles)
    if (geo.from_backup)
      if (auto x = co_await restore_boot(); !x)
        co_return x;
  if (first)
    co_return co_await restore();
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<check_report>> checker<V, Job>::run_by_copies() {
  if (auto x = co_await find_lost(); !x)
    co_return std::unexpected(x.error());
  bool first = v.l_.from_backup;
  for (std::size_t i = 0; i < lost_count_; ++i)
    first = first || of_first_copy(lost_[i]);
  if (!first) // it can be read again
    co_return std::unexpected(error::io);
  auto good = co_await proven();
  if (!good)
    co_return std::unexpected(good.error());
  using use = typename V::copy_use;
  struct scope {
    use& of;
    use after;
    ~scope() { of = after; }
  } copies{v.copies_, v.copies_};
  v.copies_ = use::given;
  r = {};
  auto done = co_await run();
  if (done && *good)
    copies.after = use::given;
  co_return done;
}

} // namespace vtr::fat
