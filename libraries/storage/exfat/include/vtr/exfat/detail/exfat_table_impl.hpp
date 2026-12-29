// The bodies of exfat::volume's sector cache (fast, write_back, sector, victim), the boot region
// (boot_region, write_flags, load_upcase), the FAT and the allocation bitmap, allocation
// (take_step, alloc_step, grow, extend, to_chain, attach_step, release_tail) and chain walks. Their
// declarations and contracts are in `../exfat.hpp`, which includes this file at its end; included
// first, it includes exfat.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/exfat/exfat.hpp> // IWYU pragma: keep

namespace vtr::exfat {

template <io::block_device D, std::size_t CacheSectors>
std::byte* volume<D, CacheSectors>::fast(std::uint64_t lba, kind k, access a) noexcept {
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

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::write_back(std::size_t i) {
  cache_entry& e = cache_[i];
  flush_.written();
  const bool written =
      co_await block::transfer(*dev_, block::direction::write, e.lba, 1, {memory(i), ss_});
  ++stats_.sector_writes;
  if (!written)
    co_return std::unexpected(error::io);
  e.dirty = false;
  e.unflushed = true;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<std::byte*>> volume<D, CacheSectors>::sector(std::uint64_t lba, kind k, access a) {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  if (a != access::read && ro_)
    co_return std::unexpected(error::read_only);
  if (lba >= l_.volume_length && l_.volume_length != 0)
    co_return std::unexpected(error::corrupt);
  if (std::byte* p = fast(lba, k, a))
    co_return p;
  auto slot = co_await victim();
  if (!slot)
    co_return std::unexpected(slot.error());
  cache_entry& e = cache_[*slot];
  e.valid = false;
  if (a == access::overwrite) {
    std::memset(memory(*slot), 0, ss_);
  } else {
    const bool filled =
        co_await block::transfer(*dev_, block::direction::read, lba, 1, {memory(*slot), ss_});
    ++stats_.sector_reads;
    if (!filled)
      co_return std::unexpected(error::io);
  }
  e = {lba, ++clock_, k, true, a != access::read, a == access::overwrite};
  co_return memory(*slot);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::answers(std::uint64_t lba) {
  auto slot = co_await victim();
  if (!slot)
    co_return std::unexpected(slot.error());
  cache_[*slot].valid = false;
  ++stats_.sector_reads;
  const bool filled =
      co_await block::transfer(*dev_, block::direction::read, lba, 1, {memory(*slot), ss_});
  if (!filled)
    co_return std::unexpected(error::io);
  if (lba == 0 || lba == 12) {
    const auto now = parse_boot_sector({memory(*slot), ss_}, ss_, dev_->geometry().block_count);
    if (!now || !same_volume(*now))
      co_return std::unexpected(error::io);
  }
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<bool> volume<D, CacheSectors>::backup_counts(error why) {
  if (why == error::io) {
    // A FAT32 that was written over an exFAT can leave that one's backup, and has its own here.
    auto sixth = co_await sector(6, kind::boot, access::read);
    co_return !(sixth && detail::names_fat32({*sixth, ss_}));
  }
  if (why != error::not_exfat)
    co_return false;
  auto first = co_await sector(0, kind::boot, access::read);
  const bool named = first && detail::names_exfat({*first, ss_});
  co_return named;
}

template <io::block_device D, std::size_t CacheSectors>
std::uint32_t volume<D, CacheSectors>::run_at(file& f, std::uint64_t pos, std::uint32_t cluster,
                                              std::uint64_t lba, std::span<const std::byte> buffer,
                                              block::direction way) noexcept {
  if (dev_ == nullptr || (pos & (ss_ - 1)) != 0)
    return 0;
  // Final before the chain is walked, so that the handle's position never passes the cluster
  // the caller goes on with.
  const std::uint32_t most =
      block::run_sectors(std::span<const cache_entry>(cache_), limits_, way, lba, buffer);
  std::uint64_t count = l_.cluster_sector(cluster + 1) - lba;
  std::uint32_t index = cluster_index(pos);
  while (count < most) {
    std::uint32_t next = 0;
    std::uint64_t miss = 0;
    if (cluster_step(f, ++index, next, miss) != step::ok || next != ++cluster)
      break;
    count += l_.sectors_per_cluster;
  }
  if (count > most)
    count = most;
  return count < 2 ? 0 : static_cast<std::uint32_t>(count);
}

template <io::block_device D, std::size_t CacheSectors>
task<result<std::size_t>> volume<D, CacheSectors>::victim() {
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
    // Metadata: everything is written, in order.
    if (auto r = co_await (data ? write_back(slot) : sync()); !r)
      co_return std::unexpected(r.error());
    if (data)
      flush_.left_cache();
  }
  co_return slot;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<layout>> volume<D, CacheSectors>::boot_region(std::uint64_t base,
                                                          std::uint64_t blocks) {
  if (blocks < base + 12)
    co_return std::unexpected(error::not_exfat);
  auto s = co_await sector(base, kind::boot, access::read);
  if (!s)
    co_return std::unexpected(s.error());
  auto parsed = parse_boot_sector({*s, ss_}, ss_, blocks);
  if (!parsed)
    co_return parsed;
  std::uint32_t sum = 0;
  for (std::uint32_t i = 0; i < 12; ++i) {
    const std::byte* p = fast(base + i, kind::boot, access::read);
    if (p == nullptr) {
      auto r = co_await sector(base + i, kind::boot, access::read);
      if (!r)
        co_return std::unexpected(r.error());
      p = *r;
    }
    if (i < 11) {
      sum = boot_checksum(sum, {p, ss_}, i);
      continue;
    }
    for (std::uint32_t k = 0; k < ss_; k += 4)
      if (load_le32(p + k) != sum)
        co_return std::unexpected(error::not_exfat);
  }
  if (base != 0) { // 3.1.13 and 3.1.18: in the backup these two fields are stale
    parsed->from_backup = true;
    parsed->flags = 0;
    parsed->active_fat = 0;
    parsed->percent_in_use = 0xff;
  }
  co_return parsed;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::write_flags(std::uint16_t flags) {
  auto s = co_await sector(0, kind::boot, access::write);
  if (!s)
    co_return std::unexpected(s.error());
  store_le16(*s + 106, flags);
  (*s)[112] = std::byte{0xff}; // 3.1.18: how full it is changes from here on, and nobody counts
  l_.percent_in_use = 0xff;
  l_.flags = flags;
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

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::load_upcase() {
  upcase_reader rd;
  rd.map = &up_;
  for (std::uint64_t pos = 0; pos < upf_.size;) {
    std::uint32_t c = 0;
    for (;;) {
      std::uint64_t m = 0;
      const step st = cluster_step(upf_, cluster_index(pos), c, m);
      if (st == step::ok)
        break;
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return r;
    }
    const std::uint64_t lba =
        l_.cluster_sector(c) + ((pos & (l_.cluster_bytes - 1)) >> l_.sector_shift);
    auto s = co_await sector(lba, kind::data, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    const std::uint64_t n = upf_.size - pos < ss_ ? upf_.size - pos : ss_;
    rd.feed({*s, static_cast<std::size_t>(n)});
    if (rd.too_long)
      co_return std::unexpected(error::corrupt);
    pos += n;
  }
  if (rd.checksum != up_sum_)
    co_return std::unexpected(error::corrupt);
  if (rd.overflow)
    co_return std::unexpected(error::unsupported);
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
bool volume<D, CacheSectors>::fat_peek(std::uint32_t n, std::uint32_t& v,
                                       std::uint64_t& miss) noexcept {
  const std::uint64_t lba = l_.fat_sector(n);
  const std::byte* s = fast(lba, kind::alloc, access::read);
  if (s == nullptr) {
    miss = lba;
    return false;
  }
  v = load_le32(s + ((std::size_t{n} * 4) & (ss_ - 1)));
  return true;
}

template <io::block_device D, std::size_t CacheSectors>
bool volume<D, CacheSectors>::fat_poke(std::uint32_t n, std::uint32_t v,
                                       std::uint64_t& miss) noexcept {
  const std::uint64_t lba = l_.fat_sector(n);
  std::byte* s = fast(lba, kind::alloc, access::write);
  if (s == nullptr) {
    miss = lba;
    return false;
  }
  store_le32(s + ((std::size_t{n} * 4) & (ss_ - 1)), v);
  return true;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::fat_put(std::uint32_t n, std::uint32_t v) {
  for (;;) {
    std::uint64_t m = 0;
    if (fat_poke(n, v, m))
      co_return result<void>{};
    if (auto r = co_await load(m, kind::alloc); !r)
      co_return r;
  }
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::bit_locate(std::uint32_t c, std::uint64_t& lba, std::uint32_t& off,
                                         std::uint64_t& miss) noexcept -> step {
  const std::uint64_t byte = (c - 2) / 8;
  std::uint32_t bc = 0;
  if (const step st = cluster_step(bm_, cluster_index(byte), bc, miss); st != step::ok)
    return st;
  const std::uint64_t in = byte & (l_.cluster_bytes - 1);
  lba = l_.cluster_sector(bc) + (in >> l_.sector_shift);
  off = static_cast<std::uint32_t>(in & (ss_ - 1));
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::bit_peek(std::uint32_t c, bool& used, std::uint64_t& miss) noexcept
    -> step {
  std::uint64_t lba = 0;
  std::uint32_t off = 0;
  if (const step st = bit_locate(c, lba, off, miss); st != step::ok)
    return st;
  const std::byte* s = fast(lba, kind::alloc, access::read);
  if (s == nullptr) {
    miss = lba;
    return step::miss;
  }
  used = (std::to_integer<std::uint8_t>(s[off]) >> ((c - 2) % 8)) & 1;
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::bit_poke(std::uint32_t c, bool used, std::uint64_t& miss) noexcept
    -> step {
  std::uint64_t lba = 0;
  std::uint32_t off = 0;
  if (const step st = bit_locate(c, lba, off, miss); st != step::ok)
    return st;
  std::byte* s = fast(lba, kind::alloc, access::write);
  if (s == nullptr) {
    miss = lba;
    return step::miss;
  }
  const auto bit = std::byte{static_cast<std::uint8_t>(1u << ((c - 2) % 8))};
  s[off] = used ? (s[off] | bit) : (s[off] & ~bit);
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::bit_put(std::uint32_t c, bool used) {
  for (;;) {
    std::uint64_t m = 0;
    const step st = bit_poke(c, used, m);
    if (st == step::ok)
      co_return result<void>{};
    if (st != step::miss)
      co_return std::unexpected(error::corrupt);
    if (auto r = co_await load(m, kind::alloc); !r)
      co_return r;
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<bool>> volume<D, CacheSectors>::system_clusters_allocated() {
  for (file f : {bm_, upf_, root_}) {
    for (std::uint32_t i = 0; i < f.clusters; ++i) {
      std::uint32_t c = 0;
      bool used = false;
      for (step st = step::miss; st != step::ok;) {
        std::uint64_t m = 0;
        st = cluster_step(f, i, c, m);
        if (st == step::ok)
          st = bit_peek(c, used, m);
        if (st == step::corrupt)
          co_return std::unexpected(error::corrupt);
        if (st == step::miss)
          if (auto r = co_await load(m, kind::alloc); !r)
            co_return std::unexpected(r.error());
      }
      if (!used)
        co_return false;
    }
  }
  co_return true;
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::take_step(std::uint32_t c, std::uint64_t& miss) noexcept -> step {
  bool used = false;
  if (const step st = bit_peek(c, used, miss); st != step::ok)
    return st;
  if (used)
    return step::taken;
  return bit_poke(c, true, miss);
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::alloc_step(std::uint32_t& out, std::uint64_t& miss) noexcept -> step {
  while (alloc_tried_ < l_.cluster_count) {
    if (!l_.valid_cluster(next_free_))
      next_free_ = 2;
    std::uint64_t lba = 0;
    std::uint32_t off = 0;
    if (const step st = bit_locate(next_free_, lba, off, miss); st != step::ok)
      return st;
    const std::byte* bits = fast(lba, kind::alloc, access::read);
    if (bits == nullptr) {
      miss = lba;
      return step::miss;
    }
    // On through this sector, up to the volume's last cluster or the last one not yet tried (so
    // a search that finds none ends where it began).
    const std::uint32_t from = off * 8 + (next_free_ - 2) % 8;
    std::uint32_t count = std::min(ss_ * 8 - from, l_.cluster_count + 2 - next_free_);
    count = std::min(count, l_.cluster_count - alloc_tried_);
    const std::uint32_t used = detail::first_clear_bit({bits, ss_}, from, from + count) - from;
    next_free_ += used;
    alloc_tried_ += used;
    if (used == count)
      continue;
    if (const step st = bit_poke(next_free_, true, miss); st != step::ok)
      return st;
    out = next_free_++;
    alloc_tried_ = 0;
    return step::ok;
  }
  alloc_tried_ = 0;
  return step::no_space;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::grow(file& f, std::uint32_t need, bool zero) {
  const file before = f;
  auto r = co_await extend(f, need, zero);
  if (!r) {
    const error e = r.error();
    (void)co_await release_tail(f, before.clusters);
    f.first_cluster = before.first_cluster;
    f.contiguous = before.contiguous;
    f.cached_index = f.cached_cluster = 0;
    co_return std::unexpected(e);
  }
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::extend(file& f, std::uint32_t need, bool zero) {
  while (f.clusters < need) {
    std::uint32_t c = 0;
    if (f.clusters > 0 && f.contiguous) {
      const std::uint64_t next = std::uint64_t{f.first_cluster} + f.clusters;
      if (l_.valid_cluster(next)) {
        for (;;) {
          std::uint64_t m = 0;
          const step st = take_step(static_cast<std::uint32_t>(next), m);
          if (st == step::ok)
            c = static_cast<std::uint32_t>(next);
          if (st != step::miss)
            break;
          if (auto r = co_await load(m, kind::alloc); !r)
            co_return r;
        }
      }
    }
    if (c == 0) {
      for (;;) {
        std::uint64_t m = 0;
        const step st = alloc_step(c, m);
        if (st == step::ok)
          break;
        if (st == step::no_space)
          co_return std::unexpected(error::no_space);
        if (st != step::miss) {
          alloc_tried_ = 0;
          co_return std::unexpected(error::corrupt);
        }
        if (auto r = co_await load(m, kind::alloc); !r) {
          alloc_tried_ = 0;
          co_return r;
        }
      }
    }
    result<void> attached;
    if (f.clusters != 0 && f.contiguous && c != f.first_cluster + f.clusters)
      attached = co_await to_chain(f);
    while (attached) {
      std::uint64_t m = 0;
      const step st = attach_step(f, c, m);
      if (st == step::ok)
        break;
      if (st == step::miss)
        attached = co_await load(m, kind::alloc);
      else
        attached = std::unexpected(error::corrupt);
    }
    if (!attached) {
      (void)co_await bit_put(c, false); // not the file's yet: give it back
      co_return attached;
    }
    if (zero)
      for (std::uint32_t i = 0; i < l_.sectors_per_cluster; ++i)
        if (fast(l_.cluster_sector(c) + i, kind::data, access::overwrite) == nullptr)
          if (auto s = co_await sector(l_.cluster_sector(c) + i, kind::data, access::overwrite); !s)
            co_return std::unexpected(s.error());
  }
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::to_chain(file& f) {
  // The entries go out with the bitmap, before the entry set drops NoFatChain.
  ++stats_.conversions;
  const std::uint32_t last = f.first_cluster + f.clusters - 1;
  for (std::uint32_t c = f.first_cluster; c <= last; ++c) {
    const std::uint32_t next = c < last ? c + 1 : fat_eoc;
    std::uint64_t m = 0;
    if (!fat_poke(c, next, m)) // a task for each cluster would nest on the stack at -O0 and -Og
      if (auto r = co_await fat_put(c, next); !r)
        co_return r;
  }
  f.contiguous = false;
  f.cached_index = f.clusters - 1;
  f.cached_cluster = last;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::attach_step(file& f, std::uint32_t c, std::uint64_t& miss) noexcept
    -> step {
  if (f.clusters == 0) {
    f.first_cluster = c;
    f.contiguous = true;
  } else if (!f.contiguous) {
    std::uint32_t last = 0;
    if (const step st = cluster_step(f, f.clusters - 1, last, miss); st != step::ok)
      return st;
    if (!fat_poke(c, fat_eoc, miss) || !fat_poke(last, c, miss))
      return step::miss;
  }
  ++f.clusters;
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<void>> volume<D, CacheSectors>::release_tail(file& f, std::uint32_t keep) {
  if (f.first_cluster == 0 || keep >= f.clusters) {
    if (keep < f.clusters)
      f.clusters = keep;
    co_return result<void>{};
  }
  std::uint32_t prev = 0;
  for (std::uint32_t i = keep == 0 ? 0 : keep - 1; i < f.clusters; ++i) {
    std::uint32_t c = 0;
    for (;;) {
      std::uint64_t m = 0;
      const step st = cluster_step(f, i, c, m);
      if (st == step::ok)
        break;
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return r;
    }
    if (i + 1 == keep) {
      prev = c;
      continue;
    }
    std::uint64_t m = 0;
    if (bit_poke(c, false, m) != step::ok) // as in to_chain()
      if (auto r = co_await bit_put(c, false); !r)
        co_return r;
  }
  if (!f.contiguous && prev != 0)
    if (auto r = co_await fat_put(prev, fat_eoc); !r)
      co_return r;
  f.clusters = keep;
  if (keep == 0) {
    f.first_cluster = 0;
    f.contiguous = false;
  }
  f.cached_index = f.cached_cluster = 0;
  co_return result<void>{};
}

template <io::block_device D, std::size_t CacheSectors>
auto volume<D, CacheSectors>::cluster_step(file& f, std::uint32_t index, std::uint32_t& out,
                                           std::uint64_t& miss) noexcept -> step {
  if (index >= f.clusters || f.first_cluster == 0)
    return step::corrupt;
  if (f.contiguous) {
    const std::uint64_t c = std::uint64_t{f.first_cluster} + index;
    if (!l_.valid_cluster(c))
      return step::corrupt;
    out = static_cast<std::uint32_t>(c);
    return step::ok;
  }
  if (f.cached_cluster == 0 || f.cached_index > index) {
    f.cached_index = 0;
    f.cached_cluster = f.first_cluster;
  }
  while (f.cached_index < index) {
    const std::uint32_t c = f.cached_cluster;
    if (!l_.valid_cluster(c))
      return step::corrupt;
    std::uint32_t n = 0;
    if (!fat_peek(c, n, miss))
      return step::miss;
    if (!l_.valid_cluster(n))
      return step::corrupt; // the chain ends (or breaks) before the size does
    f.cached_cluster = n;
    ++f.cached_index;
  }
  if (!l_.valid_cluster(f.cached_cluster))
    return step::corrupt;
  out = f.cached_cluster;
  return step::ok;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<std::uint64_t>> volume<D, CacheSectors>::free_bytes(std::span<std::byte> memory) {
  if (dev_ == nullptr)
    co_return std::unexpected(error::invalid_argument);
  std::uint64_t free = 0;
  for (std::uint64_t at = 0; at * 8 < l_.cluster_count;) { // the byte of the bitmap
    std::uint32_t cluster = 0;
    std::uint64_t miss = 0;
    if (const step st = cluster_step(bm_, cluster_index(at), cluster, miss); st != step::ok) {
      if (st != step::miss)
        co_return std::unexpected(error::corrupt);
      if (auto r = co_await load(miss, kind::alloc); !r)
        co_return std::unexpected(r.error());
      continue;
    }
    const std::uint64_t lba =
        l_.cluster_sector(cluster) + ((at & (l_.cluster_bytes - 1)) >> l_.sector_shift);
    const std::uint64_t bits = l_.cluster_count - at * 8;
    const std::byte* from = nullptr;
    std::uint64_t sectors = 1;
    if (const std::uint32_t run = run_at(bm_, at, cluster, lba, memory, block::direction::read)) {
      // The bitmap's last cluster can have sectors that say nothing.
      sectors = std::min<std::uint64_t>(run, (bits + ss_ * 8 - 1) / (ss_ * 8));
      const auto bytes = memory.first(static_cast<std::size_t>(sectors) * ss_);
      stats_.sector_reads += sectors;
      const bool filled = co_await block::transfer(*dev_, block::direction::read, lba,
                                                   static_cast<std::uint32_t>(sectors), bytes);
      if (!filled)
        co_return std::unexpected(error::io);
      from = bytes.data();
    } else {
      auto one = co_await sector(lba, kind::alloc, access::read);
      if (!one)
        co_return std::unexpected(one.error());
      from = *one;
    }
    const std::uint64_t length = sectors * ss_;
    free +=
        detail::clear_bits({from, static_cast<std::size_t>(length)}, std::min(bits, length * 8));
    at += length;
  }
  co_return free << l_.cluster_shift;
}

template <io::block_device D, std::size_t CacheSectors>
task<result<std::uint32_t>> volume<D, CacheSectors>::chain_length(std::uint32_t first) {
  std::uint32_t n = 0;
  for (std::uint32_t c = first;;) {
    if (!l_.valid_cluster(c) || n >= l_.cluster_count)
      co_return std::unexpected(error::corrupt);
    ++n;
    std::uint32_t v = 0;
    std::uint64_t m = 0;
    while (!fat_peek(c, v, m))
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return std::unexpected(r.error());
    if (v == fat_eoc)
      co_return n;
    c = v;
  }
}

template <io::block_device D, std::size_t CacheSectors>
task<result<bool>> volume<D, CacheSectors>::chain_is_run(std::uint32_t first, std::uint32_t count) {
  bool run = true;
  std::uint32_t c = first;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (!l_.valid_cluster(c))
      co_return std::unexpected(error::corrupt);
    if (c != first + i)
      run = false;
    if (i + 1 == count)
      break;
    std::uint32_t v = 0;
    std::uint64_t m = 0;
    while (!fat_peek(c, v, m))
      if (auto r = co_await load(m, kind::alloc); !r)
        co_return std::unexpected(r.error());
    c = v;
  }
  co_return run;
}

} // namespace vtr::exfat
