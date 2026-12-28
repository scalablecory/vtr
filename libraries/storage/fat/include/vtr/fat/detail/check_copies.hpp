// The bodies of fat::checker's work with the second copies of what the device cannot read:
// find_lost (which sectors those are), proven and holds (whether the second FAT may stand for
// the first), restore_first, restore_second and restore_boot (the writes), and
// repair_from_copies()'s mount. Their declarations are in `../check.hpp`, which includes this
// file at its end; included first, it includes check.hpp, which then finishes this file's
// definitions.
//
// Everything is read before anything is written: find_lost() and proven() write nothing, and
// find_lost() has the medium show that it is the one that was mounted.
#pragma once

#include <vtr/fat/check.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <class V, check_job Job>
task<result<void>> checker<V, Job>::find_lost()
  requires fix
{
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
  if (!co_await reads(geo.from_backup ? detail::backup_boot_sector : 0, 1))
    co_return std::unexpected(error::io);
  const auto now = parse_boot_sector({v.memory(0), geo.sector_size}, geo.sector_size,
                                     v.dev_->geometry().block_count);
  if (!now || now->volume_id != geo.volume_id || now->total_sectors != geo.total_sectors ||
      now->reserved != geo.reserved || now->fat_sectors != geo.fat_sectors ||
      now->root_cluster != geo.root_cluster || now->label != geo.label)
    co_return std::unexpected(error::io); // another medium, or formatted since the mount
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<bool>> checker<V, Job>::proven()
  requires fix
{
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
  // The first two entries are of no cluster, and have the mark.
  const std::uint32_t marks = geo.type == fat_type::fat32 ? 8 : geo.type == fat_type::fat16 ? 4 : 0;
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
      const std::uint32_t skipped = i == 0 ? marks : 0;
      sums[lba == second] = detail::hash({*s + skipped, geo.sector_size - skipped});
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
      if (is_entry_lost(n))
        continue;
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
    co_return false;          // and which copy is in use, only sector 0 said
  bool clean = !v.was_dirty_; // and then what the tables say now is the mark of this mount
  for (std::uint8_t k = is_lost(geo.reserved) ? 1 : 0; k < std::min<std::uint8_t>(geo.num_fats, 2);
       ++k) {
    copy.take(k);
    auto dirty = co_await v.dirty_flag();
    if (!dirty)
      co_return std::unexpected(dirty.error());
    clean = clean || !*dirty;
  }
  if (clean && others != 0) // a sync of ours had marked both before
    co_return false;
  checker<V, check_job::prove> look{v, bits};
  look.lost_ = lost_;
  look.lost_count_ = lost_count_;
  auto good = co_await look.holds(clean);
  fixed.files_by_copy = look.fixed.files_by_copy;
  fixed.names_by_copy = look.fixed.names_by_copy;
  co_return good;
}

template <class V, check_job Job>
task<result<bool>> checker<V, Job>::holds(bool exact)
  requires looks
{
  const layout& geo = v.l_;
  std::fill(bits.begin(), bits.end(), 0);
  frame root{.root = true};
  if (geo.type == fat_type::fat32) {
    root.first = geo.root_cluster;
    if (auto n = co_await chain(geo.root_cluster, 0, false); !n)
      co_return std::unexpected(n.error());
  }
  if (auto x = co_await walk(root, false); !x)
    co_return std::unexpected(x.error());
  if (r.bad_chains != 0 || r.cross_links != 0 || r.bad_dot_entries != 0 || r.too_deep != 0 ||
      proof_.short_files != 0)
    co_return false;
  if (!exact)
    co_return true;
  if (r.size_mismatches != 0)
    co_return false;
  for (std::uint32_t c = 2; c < geo.cluster_count + 2; ++c) {
    std::uint32_t next = 0;
    std::uint64_t m = 0;
    while (!v.fat_peek(c, next, m)) // no coroutine for each cluster: they would nest at -O0
      if (auto x = co_await v.load(m, kind::fat); !x)
        co_return std::unexpected(x.error());
    r.free_clusters += next == 0;
    if (next != 0 && next != geo.bad() && !marked(c))
      co_return false;
  }
  if (geo.fsinfo_sector == 0 || is_lost(geo.fsinfo_sector))
    co_return true;
  auto s = co_await v.sector(geo.fsinfo_sector, kind::boot, access::read);
  if (!s)
    co_return std::unexpected(s.error());
  const std::uint32_t count = load_le32(*s + 488);
  co_return count == 0xffffffffu || count == r.free_clusters;
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::restore_first()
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
      ++fixed.fat_sectors_copied;
    }
    if (!back)
      if (auto x = co_await v.sync(); !x) // its flush
        co_return x;
    v.empty_cache();
  }
  lost_count_ = left;
  co_return result<void>{};
}

// They stay in lost_: whether the device keeps them is not asked, since the volume does not read
// them, and one that stays bad is no reason to take no more writes.
template <class V, check_job Job>
task<result<void>> checker<V, Job>::restore_second()
  requires fix
{
  for (std::size_t i = 0; i < lost_count_; ++i) {
    if (!of_second_copy(lost_[i]))
      continue;
    auto s = co_await v.sector(lost_[i] - v.l_.fat_sectors, kind::boot, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    if (auto x = co_await put_back(*s, lost_[i]); !x)
      co_return x;
  }
  co_return co_await v.sync(); // its flush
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
  requires restores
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
  if (auto x = co_await find_lost(); !x)
    co_return x;
  bool first = false, second = false;
  for (std::size_t i = 0; i < lost_count_; ++i) {
    first = first || of_first_copy(lost_[i]);
    second = second || of_second_copy(lost_[i]);
  }
  r.unreadable = first || geo.from_backup;
  if (!r.unreadable && !second)
    co_return result<void>{};
  if (!r.unreadable)
    co_return co_await restore_second();
  if (first && (geo.num_fats < 2 || !geo.mirrored))
    co_return std::unexpected(error::io);
  if (first && (geo.from_backup || geo.cluster_count > most_proven))
    co_return std::unexpected(error::reads_copy);
  auto good = co_await proven();
  if (!good)
    co_return std::unexpected(good.error());
  if (!*good)
    co_return std::unexpected(error::reads_copy);
  if constexpr (restores)
    if (geo.from_backup) {
      // It is not to be written over when it can be read now: a new mount takes it.
      if (co_await v.load(0, kind::boot))
        co_return std::unexpected(error::reads_copy);
      if (auto x = co_await restore_boot(); !x)
        co_return x;
    }
  if (first)
    co_return co_await restore_first();
  co_return result<void>{};
}

template <class V, check_job Job>
template <class D>
task<result<check_report>> checker<V, Job>::mount_and_run(D& dev, std::span<std::byte> cache)
  requires restores
{
  if (v.mounted())
    co_return std::unexpected(error::invalid_argument);
  struct unless_done {
    V* of;
    ~unless_done() {
      if (of != nullptr)
        of->abandon();
    }
  } forgets{&v};
  if (auto x = co_await v.mount_with(dev, cache, {}, nullptr, true); !x)
    co_return std::unexpected(x.error());
  auto done = co_await run();
  if (done)
    forgets.of = nullptr;
  co_return done;
}

} // namespace vtr::fat
