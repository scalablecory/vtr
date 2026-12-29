// The bodies of fat::volume's sector cache (fast, write_back, sector, victim), its dirty
// flag, the FAT (fat_get, fat_peek, fat_poke, fat_put), allocation and chain walks.
// Their declarations and contracts are in `../fat.hpp`, which includes this file at its
// end; included first, it includes fat.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/fat/fat.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::uint32_t>> volume<D, CacheSectors, Letters>::fat_get(std::uint32_t n) {
  if (dev_ == nullptr) // the cache may still have what an earlier mount read
    co_return std::unexpected(error::invalid_argument);
  if (n >= l_.cluster_count + 2)
    co_return std::unexpected(error::corrupt);
  for (;;) {
    std::uint32_t v = 0;
    std::uint64_t m = 0;
    if (fat_peek(n, v, m))
      co_return v;
    if (auto r = co_await load(m, kind::fat); !r)
      co_return std::unexpected(r.error());
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
std::byte* volume<D, CacheSectors, Letters>::fast(std::uint64_t lba, kind k, access a) noexcept {
  ++clock_;
  for (std::size_t i = 0; i < CacheSectors; ++i) {
    cache_entry& e = cache_[i];
    if (e.valid && e.lba == lba) {
      ++stats_.cache_hits;
      e.age = clock_;
      if (a != access::read) {
        e.dirty = true;
        if (k != kind::data)
          e.content = k;
      }
      if (a == access::overwrite) {
        std::memset(memory(i), 0, ss_);
        e.fresh = true;
      }
      return memory(i);
    }
  }
  if (a != access::overwrite)
    return nullptr;
  std::size_t best = CacheSectors;
  for (std::size_t i = 0; i < CacheSectors; ++i) {
    const cache_entry& e = cache_[i];
    if (!e.valid) {
      best = i;
      break;
    }
    if (!e.dirty && !e.unflushed && (best == CacheSectors || e.age < cache_[best].age))
      best = i;
  }
  if (best == CacheSectors)
    return nullptr;
  if (cache_[best].valid)
    ++stats_.evictions;
  std::memset(memory(best), 0, ss_);
  cache_[best] = {lba, clock_, k, true, true, true};
  return memory(best);
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::write_back(std::size_t i, bool copies) {
  cache_entry& e = cache_[i];
  const bool more = !copies && e.content == kind::fat && l_.mirrored && l_.num_fats > 1;
  for (std::uint64_t c = copies ? 1 : 0; c < (copies ? l_.num_fats : 1u); ++c) {
    const std::uint64_t lba = e.lba + c * l_.fat_sectors;
    flush_.written();
    const bool written =
        co_await block::transfer(*dev_, block::direction::write, lba, 1, {memory(i), ss_});
    ++stats_.sector_writes;
    if (!written)
      co_return std::unexpected(error::io);
    // A cached copy of that sector (the checker reads the other copies) stays current.
    if (c != 0)
      for (std::size_t j = 0; j < CacheSectors; ++j)
        if (cache_[j].valid && cache_[j].lba == lba) {
          std::memcpy(memory(j), memory(i), ss_);
          cache_[j].dirty = false;
        }
  }
  e.dirty = more;
  e.unflushed = true;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::byte*>> volume<D, CacheSectors, Letters>::sector(std::uint64_t lba, kind k,
                                                                  access a) {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  if (a != access::read && ro_)
    co_return std::unexpected(error::read_only);
  if (lba >= l_.total_sectors)
    co_return std::unexpected(error::corrupt);
  if (std::byte* p = fast(lba, k, a))
    co_return p;
  auto slot = co_await victim();
  if (!slot)
    co_return std::unexpected(slot.error());
  cache_entry& entry = cache_[*slot];
  entry.valid = false;
  if (a == access::overwrite) {
    std::memset(memory(*slot), 0, ss_);
  } else {
    const bool filled =
        co_await block::transfer(*dev_, block::direction::read, lba, 1, {memory(*slot), ss_});
    ++stats_.sector_reads;
    if (!filled) {
      const bool has_copy = k == kind::fat && tells_copy_ && l_.mirrored && l_.num_fats > 1 &&
                            lba - l_.reserved < l_.fat_sectors;
      if (!has_copy)
        co_return std::unexpected(error::io);
      met_copy_ = true;
      if (by_copies_ == nullptr)
        co_return std::unexpected(error::reads_copy);
      auto reading =
          (this->*by_copies_)(lba, memory(*slot), nullptr); // two steps: GCC fails on one
      const auto copied = co_await std::move(reading);
      if (!copied)
        co_return std::unexpected(copied.error());
    }
  }
  entry = {lba, ++clock_, k, true, a != access::read, a == access::overwrite};
  co_return memory(*slot);
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::second_copy(std::uint64_t lba, std::byte* slot,
                                                                 dir_cursor* place) {
  if (place != nullptr)
    co_return co_await pass_over(lba, *place);
  const bool filled =
      co_await block::transfer(*dev_, block::direction::read, lba + l_.fat_sectors, 1, {slot, ss_});
  ++stats_.sector_reads;
  co_return filled ? result<void>{} : std::unexpected(error::io);
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::pass_over(std::uint64_t lba,
                                                               dir_cursor& place) {
  dir_cursor behind = place;
  if (lba < l_.reserved + std::uint64_t{l_.num_fats} * l_.fat_sectors) {
    behind.done = true;
  } else {
    slot_pos at;
    std::uint64_t miss = 0;
    if (dir_step(behind, at, miss) != step::ok) // it was for the scan, a moment ago
      co_return std::unexpected(error::io);
    behind.index = (place.index | (ss_ / 32 - 1)) + 1;
  }
  ++behind.damaged;
  behind.may_be_deleted = true; // the end mark may have been in it
  // Read from the device, not from the cache: the boot sector that the mount took.
  const auto slot = co_await victim();
  if (!slot)
    co_return std::unexpected(slot.error());
  cache_[*slot].valid = false;
  ++stats_.sector_reads;
  const bool filled = co_await block::transfer(*dev_, block::direction::read,
                                               l_.from_backup ? detail::backup_boot_sector : 0u, 1,
                                               {memory(*slot), ss_});
  if (!filled)
    co_return std::unexpected(error::io);
  const auto now = parse_boot_sector({memory(*slot), ss_}, ss_, dev_->geometry().block_count);
  if (!now || now->volume_id != l_.volume_id || now->total_sectors != l_.total_sectors ||
      now->data_start != l_.data_start || now->cluster_bytes != l_.cluster_bytes)
    co_return std::unexpected(error::io);
  place = behind;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
std::uint32_t volume<D, CacheSectors, Letters>::run_at(file& f, std::uint64_t pos,
                                                       std::uint64_t lba,
                                                       std::span<const std::byte> buffer,
                                                       block::direction way) noexcept {
  if (dev_ == nullptr || pos % ss_ != 0)
    return 0;
  // Final before the chain is walked, so that the handle's position never passes the cluster
  // the caller goes on with.
  const std::uint32_t most =
      block::run_sectors(std::span<const cache_entry>(cache_), limits_, way, lba, buffer);
  std::uint32_t c = f.cached_cluster;
  auto count = static_cast<std::uint32_t>(l_.cluster_sector(c + 1) - lba);
  while (count < most) {
    std::uint32_t next = 0;
    std::uint64_t miss = 0;
    if (cluster_step(f, f.cached_index + 1, false, next, miss) != step::ok || next != ++c)
      break;
    count += l_.sectors_per_cluster;
  }
  if (count > most)
    count = most;
  return count < 2 ? 0 : count;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::size_t>> volume<D, CacheSectors, Letters>::victim() {
  const std::size_t slot = block::slot_to_reuse(std::span<const cache_entry>(cache_));
  const cache_entry& e = cache_[slot];
  if (!e.valid)
    co_return slot;
  ++stats_.evictions;
  if (e.dirty || e.unflushed) {
    if (flush_.lost()) // a read: nothing is written any more, nor is a newer sector dropped
      co_return std::unexpected(error::writes_lost);
    const bool data = group(e) == kind::data;
    if (!data)
      ++stats_.metadata_evictions;
    // Metadata: everything is written, in order. sync() may take this same slot for FSInfo;
    // it writes and flushes that too, so the slot is clean here either way.
    if (auto r = co_await (data ? write_back(slot) : sync()); !r)
      co_return std::unexpected(r.error());
    if (data)
      flush_.left_cache();
  }
  co_return slot;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<bool>> volume<D, CacheSectors, Letters>::dirty_flag() {
  if (l_.type == fat_type::fat12) {
    auto s = co_await sector(0, kind::boot, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    co_return (std::to_integer<std::uint32_t>((*s)[fat12_state_byte]) & fat12_dirty) != 0;
  }
  auto f1 = co_await fat_get(1);
  if (!f1)
    co_return std::unexpected(f1.error());
  co_return !(*f1 & clean_bit());
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::set_dirty_flag(bool dirty) {
  if (l_.type != fat_type::fat12) {
    auto f1 = co_await fat_get(1);
    if (!f1)
      co_return std::unexpected(f1.error());
    if (auto r = co_await fat_put(1, dirty ? *f1 & ~clean_bit() : *f1 | clean_bit()); !r)
      co_return r;
    co_return co_await sync();
  }
  auto s = co_await sector(0, kind::boot, access::write);
  if (!s)
    co_return std::unexpected(s.error());
  std::byte& b = (*s)[fat12_state_byte];
  b = dirty ? (b | std::byte{fat12_dirty}) : (b & ~std::byte{fat12_dirty});
  for (std::size_t i = 0; i < CacheSectors; ++i)
    if (cache_[i].valid && cache_[i].lba == 0 && cache_[i].dirty)
      if (auto r = co_await write_back(i); !r)
        co_return r;
  ++stats_.flushes;
  auto request = dev_->flush();
  flush_.asked();
  const auto answer = co_await std::move(request);
  co_return flush_answered(answer.has_value());
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
bool volume<D, CacheSectors, Letters>::fat_peek(std::uint32_t n, std::uint32_t& v,
                                                std::uint64_t& miss) noexcept {
  const std::uint64_t byte = fat_offset(n);
  const std::uint64_t lba = fat_lba(byte);
  const std::uint32_t off = static_cast<std::uint32_t>(byte % ss_);
  const std::byte* s = fast(lba, kind::fat, access::read);
  if (s == nullptr) {
    miss = lba;
    return false;
  }
  if (l_.type == fat_type::fat32) {
    v = load_le32(s + off) & 0x0fffffffu;
    return true;
  }
  if (l_.type == fat_type::fat16) {
    v = load_le16(s + off);
    return true;
  }
  // FAT12: two bytes, perhaps across a sector boundary.
  const std::uint32_t lo = std::to_integer<std::uint32_t>(s[off]);
  std::uint32_t hi;
  if (off + 1 < ss_) {
    hi = std::to_integer<std::uint32_t>(s[off + 1]);
  } else {
    const std::byte* s2 = fast(lba + 1, kind::fat, access::read);
    if (s2 == nullptr) {
      miss = lba + 1;
      return false;
    }
    hi = std::to_integer<std::uint32_t>(s2[0]);
  }
  const std::uint32_t w = lo | (hi << 8);
  v = (n & 1) ? w >> 4 : w & 0xfff;
  return true;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
bool volume<D, CacheSectors, Letters>::fat_poke(std::uint32_t n, std::uint32_t v,
                                                std::uint64_t& miss) noexcept {
  const std::uint64_t byte = fat_offset(n);
  const std::uint64_t lba = fat_lba(byte);
  const std::uint32_t off = static_cast<std::uint32_t>(byte % ss_);
  const bool straddles = l_.type == fat_type::fat12 && off + 1 == ss_;
  if (fast(lba, kind::fat, access::read) == nullptr) {
    miss = lba;
    return false;
  }
  if (straddles && fast(lba + 1, kind::fat, access::read) == nullptr) {
    miss = lba + 1;
    return false;
  }
  std::byte* s = fast(lba, kind::fat, access::write);
  if (l_.type == fat_type::fat32) {
    store_le32(s + off, (load_le32(s + off) & 0xf0000000u) | (v & 0x0fffffffu));
    return true;
  }
  if (l_.type == fat_type::fat16) {
    store_le16(s + off, static_cast<std::uint16_t>(v));
    return true;
  }
  std::byte& b0 = s[off];
  std::byte& b1 = straddles ? *fast(lba + 1, kind::fat, access::write) : s[off + 1];
  if (n & 1) {
    b0 = static_cast<std::byte>((std::to_integer<unsigned>(b0) & 0x0f) | ((v << 4) & 0xf0));
    b1 = static_cast<std::byte>((v >> 4) & 0xff);
  } else {
    b0 = static_cast<std::byte>(v & 0xff);
    b1 = static_cast<std::byte>((std::to_integer<unsigned>(b1) & 0xf0) | ((v >> 8) & 0x0f));
  }
  return true;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::fat_put(std::uint32_t n, std::uint32_t v) {
  if (n >= l_.cluster_count + 2)
    co_return std::unexpected(error::corrupt);
  if (ro_)
    co_return std::unexpected(error::read_only);
  for (;;) {
    std::uint64_t m = 0;
    if (fat_poke(n, v, m))
      co_return result<void>{};
    if (auto r = co_await load(m, kind::fat); !r)
      co_return r;
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
auto volume<D, CacheSectors, Letters>::alloc_step(std::uint32_t prev, std::uint32_t& out,
                                                  std::uint64_t& miss) noexcept -> step {
  std::uint32_t c = next_free_;
  for (; alloc_tried_ < l_.cluster_count; ++alloc_tried_, ++c) {
    if (!l_.valid_cluster(c))
      c = 2;
    std::uint32_t v = 0, pv = 0;
    if (!fat_peek(c, v, miss)) {
      next_free_ = c;
      return step::miss;
    }
    if (v != 0)
      continue;
    if (prev != 0 && !fat_peek(prev, pv, miss)) {
      next_free_ = c;
      return step::miss;
    }
    if (!fat_poke(c, l_.eoc(), miss)) { // cannot miss: peeked
      next_free_ = c;
      return step::miss;
    }
    if (prev != 0)
      (void)fat_poke(prev, c, miss);
    next_free_ = c + 1;
    alloc_tried_ = 0;
    if (free_count_ == 0)
      free_count_ = 0xffffffffu; // the hint was wrong: unknown from now on
    else if (free_count_ != 0xffffffffu)
      --free_count_;
    fsinfo_dirty_ = true;
    out = c;
    return step::ok;
  }
  alloc_tried_ = 0;
  if (free_count_ != 0) { // the whole FAT scanned: now the count is known
    free_count_ = 0;
    fsinfo_dirty_ = true;
  }
  return step::no_space;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::uint32_t>> volume<D, CacheSectors, Letters>::allocate(std::uint32_t prev,
                                                                       bool zero) {
  if (ro_)
    co_return std::unexpected(error::read_only);
  std::uint32_t c = 0;
  for (;;) {
    std::uint64_t m = 0;
    const step st = alloc_step(prev, c, m);
    if (st == step::ok)
      break;
    if (st == step::no_space)
      co_return std::unexpected(error::no_space);
    if (auto r = co_await load(m, kind::fat); !r) {
      alloc_tried_ = 0;
      co_return std::unexpected(r.error());
    }
  }
  if (zero)
    for (std::uint32_t i = 0; i < l_.sectors_per_cluster; ++i)
      if (fast(l_.cluster_sector(c) + i, kind::data, access::overwrite) == nullptr)
        if (auto s = co_await sector(l_.cluster_sector(c) + i, kind::data, access::overwrite); !s)
          co_return std::unexpected(s.error());
  co_return c;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<void>> volume<D, CacheSectors, Letters>::free_chain(std::uint32_t first) {
  std::uint32_t c = first;
  for (std::uint32_t steps = 0; l_.valid_cluster(c); ++steps) {
    if (steps > l_.cluster_count)
      co_return std::unexpected(error::corrupt);
    std::uint32_t n = 0;
    std::uint64_t m = 0;
    while (!fat_peek(c, n, m))
      if (auto r = co_await load(m, kind::fat); !r)
        co_return r;
    if (n == 0) // already free: the chain ends here (a damaged volume)
      break;
    while (!fat_poke(c, 0, m))
      if (auto r = co_await load(m, kind::fat); !r)
        co_return r;
    if (free_count_ != 0xffffffffu && ++free_count_ > l_.cluster_count)
      free_count_ = 0xffffffffu; // more free than clusters: the hint was wrong
    fsinfo_dirty_ = true;
    if (l_.is_eoc(n))
      break;
    c = n;
  }
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
auto volume<D, CacheSectors, Letters>::cluster_step(file& f, std::uint32_t index, bool extend,
                                                    std::uint32_t& out,
                                                    std::uint64_t& miss) noexcept -> step {
  if (f.first_cluster == 0) {
    if (!extend)
      return step::corrupt;
    std::uint32_t a = 0;
    if (const step r = alloc_step(0, a, miss); r != step::ok)
      return r;
    f.first_cluster = a;
    f.cached_index = 0;
    f.cached_cluster = a;
  }
  if (f.cached_cluster == 0 || f.cached_index > index) {
    f.cached_index = 0;
    f.cached_cluster = f.first_cluster;
  }
  while (f.cached_index < index) {
    const std::uint32_t c = f.cached_cluster;
    if (!l_.valid_cluster(c) || f.cached_index > l_.cluster_count)
      return step::corrupt;
    std::uint32_t n = 0;
    if (!fat_peek(c, n, miss))
      return step::miss;
    if (l_.is_eoc(n)) {
      if (!extend)
        return step::corrupt; // the chain is shorter than the size
      if (const step r = alloc_step(c, n, miss); r != step::ok)
        return r;
    } else if (!l_.valid_cluster(n)) {
      return step::corrupt;
    }
    f.cached_cluster = n;
    ++f.cached_index;
  }
  if (!l_.valid_cluster(f.cached_cluster))
    return step::corrupt;
  out = f.cached_cluster;
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::uint32_t>>
volume<D, CacheSectors, Letters>::cluster_at(file& f, std::uint32_t index, bool extend) {
  for (;;) {
    std::uint32_t c = 0;
    std::uint64_t m = 0;
    const step st = cluster_step(f, index, extend, c, m);
    if (st == step::ok)
      co_return c;
    if (st == step::no_space)
      co_return std::unexpected(error::no_space);
    if (st != step::miss)
      co_return std::unexpected(error::corrupt);
    if (auto r = co_await load(m, kind::fat); !r) {
      alloc_tried_ = 0;
      co_return std::unexpected(r.error());
    }
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::uint32_t>> volume<D, CacheSectors, Letters>::chain_reach(const file& f,
                                                                          std::uint32_t want) {
  if (f.first_cluster == 0 || want == 0)
    co_return 0u;
  std::uint32_t index = f.cached_index, c = f.cached_cluster;
  if (c == 0) {
    index = 0;
    c = f.first_cluster;
  }
  for (;;) {
    if (index + 1 >= want)
      co_return want;
    if (!l_.valid_cluster(c) || index > l_.cluster_count)
      co_return std::unexpected(error::corrupt);
    std::uint32_t n = 0;
    std::uint64_t m = 0;
    while (!fat_peek(c, n, m))
      if (auto r = co_await load(m, kind::fat); !r)
        co_return std::unexpected(r.error());
    if (l_.is_eoc(n))
      co_return index + 1;
    if (!l_.valid_cluster(n))
      co_return std::unexpected(error::corrupt);
    c = n;
    ++index;
  }
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::uint32_t>> volume<D, CacheSectors, Letters>::chain_length(std::uint32_t first) {
  std::uint32_t n = 0;
  for (std::uint32_t c = first; c != 0;) {
    if (!l_.valid_cluster(c) || n > l_.cluster_count)
      co_return std::unexpected(error::corrupt);
    ++n;
    std::uint32_t v = 0;
    std::uint64_t m = 0;
    while (!fat_peek(c, v, m))
      if (auto r = co_await load(m, kind::fat); !r)
        co_return std::unexpected(r.error());
    c = l_.is_eoc(v) ? 0 : v;
  }
  co_return n;
}

template <io::block_device D, std::size_t CacheSectors, class Letters>
task<result<std::uint64_t>>
volume<D, CacheSectors, Letters>::free_bytes(std::span<std::byte> memory) {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  const std::uint32_t end = l_.cluster_count + 2;
  const std::uint32_t entry = l_.type == fat_type::fat32 ? 4 : 2; // bytes; of FAT12 not used
  std::uint32_t free = 0;
  std::uint32_t one_by_one = 0; // until this entry: a run that failed, whose sectors have copies
  for (std::uint32_t n = 2; !counted_ && n < end;) {
    const std::uint64_t at = fat_offset(n);
    if (l_.type != fat_type::fat12 && at % ss_ == 0 && n >= one_by_one) {
      const std::uint64_t left = (fat_offset(end) - at + ss_ - 1) / ss_;
      std::uint32_t run = block::run_sectors(std::span<const cache_entry>(cache_), limits_,
                                             block::direction::read, fat_lba(at), memory);
      if (run > left)
        run = static_cast<std::uint32_t>(left);
      if (run > 1) {
        const auto bytes = memory.first(std::size_t{run} * ss_);
        stats_.sector_reads += run;
        const bool filled =
            co_await block::transfer(*dev_, block::direction::read, fat_lba(at), run, bytes);
        if (!filled) {
          if (!tells_copy_)
            co_return std::unexpected(error::io);
          one_by_one = n + static_cast<std::uint32_t>(bytes.size() / entry);
          continue;
        }
        for (std::size_t i = 0; i < bytes.size() && n < end; i += entry, ++n)
          free += entry == 2 ? load_le16(&bytes[i]) == 0 : (load_le32(&bytes[i]) << 4) == 0;
        continue;
      }
    }
    std::uint32_t value = 0;
    std::uint64_t miss = 0;
    if (fat_peek(n, value, miss)) {
      free += value == 0;
      ++n;
    } else if (auto r = co_await load(miss, kind::fat); !r) {
      co_return std::unexpected(r.error());
    }
  }
  if (!counted_)
    free_count_ = free; // FSInfo gets it with the next allocation: this call writes nothing
  counted_ = true;
  co_return std::uint64_t{free_count_} * l_.cluster_bytes;
}

} // namespace vtr::fat
