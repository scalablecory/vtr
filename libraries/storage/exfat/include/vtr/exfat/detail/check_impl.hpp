// The bodies of check.hpp's functions. Their declarations and contracts are in
// `../check.hpp`, which includes this file at its end; included first, it includes
// check.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/exfat/check.hpp> // IWYU pragma: keep

namespace vtr::exfat {

template <class V, bool Fix>
task<result<bool>> checker<V, Fix>::allocated(std::uint32_t c) {
  for (;;) {
    bool used = false;
    std::uint64_t m = 0;
    const step st = v.bit_peek(c, used, m);
    if (st == step::ok)
      co_return used;
    if (st != step::miss)
      co_return std::unexpected(error::corrupt);
    auto x = co_await v.load(m, kind::alloc);
    if constexpr (fix)
      if (!x && x.error() == error::io && m >= v.l_.heap_offset)
        x = co_await all_used(c, m);
    if (!x)
      co_return std::unexpected(x.error());
  }
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::all_used(std::uint32_t cluster, std::uint64_t lba) {
  const bool may_write = !v.l_.from_backup; // else this is may_restore()'s look
  // Every repair could read sector 0, or has restored it; the look before that, the backup.
  if (auto x = co_await v.answers(may_write ? 0 : 12); !x)
    co_return x;
  auto s = co_await v.sector(lba, kind::alloc, V::access::overwrite);
  if (!s)
    co_return std::unexpected(s.error());
  (may_write ? remade_ : map_lost_) = true;
  if (!may_write) // it stays in the cache, and is never written
    for (auto& entry : v.cache_)
      if (entry.valid && entry.lba == lba)
        entry.dirty = entry.fresh = false;
  const std::uint32_t bits_each = v.ss_ * 8, before = (cluster - 2) / bits_each * bits_each;
  for (std::uint32_t i = 0; i < bits_each && before + i < v.l_.cluster_count; ++i)
    (*s)[i / 8] |= static_cast<std::byte>(1u << (i % 8));
  co_return result<void>{};
}

template <class V, bool Fix>
template <class D>
task<result<check_report>> checker<V, Fix>::mount_and_run(D& dev, std::span<std::byte> cache,
                                                          std::span<std::uint32_t> upcase) {
  if (v.mounted())
    co_return std::unexpected(error::invalid_argument);
  struct unless_done {
    V* of;
    ~unless_done() {
      if (of != nullptr)
        of->abandon();
    }
  } forgets{&v};
  if (auto x = co_await v.mount_with(dev, cache, upcase, {}, V::copy_use::restored); !x)
    co_return std::unexpected(x.error());
  const bool restores = v.l_.from_backup;
  if (restores) {
    if (v.ro_)
      co_return std::unexpected(error::read_only);
    if (bits.size() < repair_bitmap_words(v.l_))
      co_return std::unexpected(error::invalid_argument);
    if (auto x = co_await may_restore(); !x)
      co_return std::unexpected(x.error());
    if (auto x = co_await restore_boot_region(); !x)
      co_return std::unexpected(x.error());
  }
  auto done = co_await run();
  if (done) {
    done->bad_boot_regions += restores;
    forgets.of = nullptr;
  }
  co_return done;
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::may_restore() {
  v.empty_cache();
  const std::uint64_t blocks = v.dev_->geometry().block_count;
  auto now = co_await v.boot_region(0, blocks);
  if (now) // it is not to be written over: a new mount takes it
    co_return std::unexpected(error::reads_copy);
  const bool counts = co_await v.backup_counts(now.error());
  if (!counts)
    co_return std::unexpected(error::reads_copy);
  now = co_await v.boot_region(12, blocks);
  if (!now || !v.same_volume(*now))
    co_return std::unexpected(error::io); // the disk fails, or it is another one
  begin(pass::look);
  if (auto x = co_await walk(); !x)
    co_return std::unexpected(x.error() == error::io ? error::io : error::reads_copy);
  // What no power cut leaves (README, "Crash consistency"): the disk is not the backup's.
  if (r.unallocated_in_use != 0 || r.invalid_directories != 0 || r.too_deep != 0)
    co_return std::unexpected(error::reads_copy);
  // Without a part of the bitmap the first of these was not asked of every cluster, so there may
  // be nothing else either.
  if (map_lost_ && !r.clean())
    co_return std::unexpected(error::reads_copy);
  co_return result<void>{};
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::restore_boot_region() {
  for (std::uint32_t i = 0; i < 12; ++i) {
    // What is right stays: on a disk with sectors of 4096 bytes the end of the main region shares
    // one with the start of the backup, which a cut would take too.
    auto old = co_await v.sector(i, kind::boot, V::access::read);
    if (!old && old.error() != error::io)
      co_return std::unexpected(old.error());
    if (!old)
      if (auto x = co_await v.answers(12 + i); !x)
        co_return x;
    auto good = co_await v.sector(12 + i, kind::boot, V::access::read);
    if (!good)
      co_return std::unexpected(good.error());
    if (i == 0) {
      store_le16(*good + 106, volume_flag::dirty);
      (*good)[112] = std::byte{0xff}; // PercentInUse: not known
    } else if (old && std::memcmp(*old, *good, v.ss_) == 0) {
      continue;
    }
    v.flush_.written();
    if (!co_await block::transfer(*v.dev_, block::direction::write, i, 1, {*good, v.ss_}))
      co_return std::unexpected(error::io);
  }
  if (auto s = co_await v.sync(); !s)
    co_return s;
  v.empty_cache();
  auto main = co_await v.boot_region(0, v.l_.volume_length);
  if (!main) // written, and still it cannot be read
    co_return std::unexpected(error::io);
  v.l_ = *main;
  v.marked_dirty_ = true;
  co_return result<void>{};
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::read_bitmap_back() {
  v.empty_cache();
  for (std::uint32_t c = 2; c - 2 < v.l_.cluster_count;) {
    bool used = false;
    std::uint64_t m = 0;
    if (const step st = v.bit_peek(c, used, m); st == step::ok)
      c += v.ss_ * 8;
    else if (st != step::miss)
      co_return std::unexpected(error::corrupt);
    else if (auto x = co_await v.load(m, kind::alloc); !x)
      co_return x;
  }
  co_return result<void>{};
}

template <class V, bool Fix>
bool checker<V, Fix>::take(std::uint32_t c, std::uint64_t index) noexcept {
  if (!v.l_.valid_cluster(c)) {
    ++r.bad_chains;
    return false;
  }
  if (marked(c)) {
    ++r.cross_links;
    if (fix && at == pass::look && index == 0)
      note_shared(c);
    // Two sets that prove it (a system file's cluster is not contested any more).
    if (fix && at == pass::judge && index < proof_ && (contested(c) || unseen_))
      ++fixed.undecided;
    return false;
  }
  if (!looking() && contested(c)) {
    if (index >= proof_) {
      ++r.cross_links;
      return false;
    }
    if (system_)
      contest(c, false);
  }
  mark(c);
  return true;
}

template <class V, bool Fix>
task<result<std::uint32_t>> checker<V, Fix>::clusters(std::uint32_t first, std::uint64_t n,
                                                      bool contiguous) {
  const layout& geo = v.l_;
  if (n == 0)
    co_return 0u;
  if (n > geo.cluster_count) {
    ++r.size_mismatches;
    co_return 0u;
  }
  std::uint32_t cluster = first, prev = 0, done = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    if (contiguous)
      cluster = static_cast<std::uint32_t>(first + i);
    if (!take(cluster, i)) {
      if (acting() && !contiguous && prev != 0) {
        if (auto x = co_await v.fat_put(prev, fat_eoc); !x)
          co_return std::unexpected(x.error());
        ++fixed.chains_cut;
      }
      co_return done;
    }
    bool is_used = false;
    if (!knows(cluster, is_used)) {
      auto used = co_await allocated(cluster);
      if (!used)
        co_return std::unexpected(used.error());
      is_used = *used;
    }
    if (!is_used)
      ++r.unallocated_in_use; // repair sets the bit once every set was looked at (run())
    ++done;
    if (contiguous)
      continue;
    std::uint32_t next = 0;
    if (!knows_next(cluster, next)) {
      auto link = co_await fat_next(cluster);
      if (!link)
        co_return std::unexpected(link.error());
      next = *link;
    }
    if (i + 1 == n) {
      if (next != fat_eoc) {
        if (geo.valid_cluster(next))
          ++r.size_mismatches; // the chain is longer than the data length
        else
          ++r.bad_chains;
        if (acting()) {
          if (auto x = co_await v.fat_put(cluster, fat_eoc); !x)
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
    prev = cluster;
    cluster = next;
  }
  co_return done;
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::erase(const set_places& slots, std::uint8_t n) {
  for (std::uint8_t i = 0; i < n; ++i) {
    auto s = co_await v.sector(slots[i].lba, kind::dir, V::access::write);
    if (!s)
      co_return std::unexpected(s.error());
    std::byte& type = (*s)[slots[i].offset];
    type &= std::byte{0x7f};
    if (type == std::byte{entry_type::end})
      type = std::byte{1};
  }
  co_return result<void>{};
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::rewrite(const entry_record& e, std::uint64_t size,
                                            std::uint64_t valid) {
  set_bytes buf;
  if (auto x = co_await v.gather(e.slots, e.slot_count, buf); !x)
    co_return x;
  std::byte* st = buf.data() + 32;
  store_le64(st + 8, valid);
  store_le64(st + 24, size);
  if (size == 0) { // no allocation: no first cluster, and NoFatChain clear
    store_le32(st + 20, 0);
    st[1] &= ~std::byte{2};
  }
  store_le16(st + 4, v.hash_of(buf));
  store_le16(buf.data() + 2, set_checksum({buf.data(), std::size_t{e.slot_count} * 32}));
  if (auto x = co_await v.put_entries(e.slots, 0, 2, buf); !x)
    co_return x;
  ++fixed.sets_rewritten;
  co_return result<void>{};
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::walk() {
  system_ = true;
  proof_ = ~std::uint64_t{0};
  // Not cut by a repair (corrupt instead).
  for (const file* f : {&v.bm_, &v.upf_, &v.root_}) {
    if (mending()) // they have theirs
      break;
    auto got = co_await clusters(f->first_cluster, f->clusters, f->contiguous && !f->root);
    if (!got)
      co_return std::unexpected(got.error());
    if (fix && *got != f->clusters)
      co_return std::unexpected(error::corrupt);
  }
  system_ = false;
  // Depth first; `depths` holds each frame's depth.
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
  if (at == pass::survey) // it also walks what a set only claims to be a directory
    unseen_ = unseen_ || r.too_deep != 0;
  else if (fix && r.too_deep != 0) // unwalked directories make their clusters look lost
    co_return std::unexpected(error::unsupported);
  co_return result<void>{};
}

template <class V, bool Fix>
task<result<void>> checker<V, Fix>::decide_and_act() {
  check_report found{}; // of the first act pass: what check() would have counted
  bool again = false;
  for (pass next = pass::survey; next != pass::none;) {
    begin(next);
    if (auto x = co_await walk(); !x)
      co_return x;
    switch (next) {
    case pass::look:
      next = pass::survey;
      break;
    case pass::survey:
      next = pass::judge;
      break;
    case pass::judge:
      fixed.undecided += unclaimed();
      if (fixed.undecided != 0)
        co_return std::unexpected(error::corrupt);
      next = pass::act;
      break;
    case pass::act:
      if (!again)
        found = r;
      dirs_ = torn_[1] != 0;
      next = torn_[0] + torn_[1] != 0 ? pass::start : pass::none;
      break;
    case pass::start:
      next = pass::mend;
      break;
    case pass::mend: // a directory is back: no pass has seen the sets in it
      next = dirs_ ? pass::look : pass::none;
      again = true;
      break;
    case pass::none:
      break;
    }
  }
  r = found;
  // The entry sets first: once durable, nothing names what is freed next.
  co_return co_await v.sync();
}

template <class V, bool Fix>
task<result<check_report>> checker<V, Fix>::run() {
  const layout& geo = v.l_;
  if (!v.mounted() || bits.size() < (fix ? repair_bitmap_words(geo) : check_bitmap_words(geo)))
    co_return std::unexpected(error::invalid_argument);
  if (fix && (v.ro_ || v.closing_))
    co_return std::unexpected(error::read_only);
  if (fix)
    v.require_repair();
  if (auto s = co_await v.sync(); !s)
    co_return std::unexpected(s.error());
  if constexpr (fix) // the disk still has the volume that was mounted
    if (auto s = co_await v.answers(0); !s)
      co_return std::unexpected(s.error());
  // What the mount read as dirty may be in the device's cache only, after a flush that failed.
  if (fix && !v.marked_dirty_) {
    const auto flags = static_cast<std::uint16_t>(geo.flags | volume_flag::dirty);
    if (auto s = co_await v.write_flags(flags); !s)
      co_return std::unexpected(s.error());
    v.marked_dirty_ = true;
  }
  begin(pass::look);
  r.bad_boot_regions = 0;
  for (std::uint64_t base : {std::uint64_t{0}, std::uint64_t{12}}) {
    auto b = co_await v.boot_region(base, geo.volume_length);
    r.bad_boot_regions += !b; // one that cannot be read too
    if (!b && b.error() == error::io) {
      if (fix && base == 0) // a moment ago it could
        co_return std::unexpected(error::io);
      if (auto x = co_await v.answers(12 - base); !x) // the other one
        co_return std::unexpected(x.error());
    }
  }
  if (auto x = co_await walk(); !x)
    co_return std::unexpected(x.error());
  if (fix)
    if (auto x = co_await decide_and_act(); !x)
      co_return std::unexpected(x.error());
  // The bitmap marks what was reached, and nothing else.
  for (std::uint32_t c = 2; c < geo.cluster_count + 2; ++c) {
    bool is_used = false;
    if (!knows(c, is_used)) {
      auto a = co_await allocated(c);
      if (!a)
        co_return std::unexpected(a.error());
      is_used = *a;
    }
    const bool reached = marked(c);
    if (fix && is_used != reached) {
      std::uint64_t m = 0;
      if (v.bit_poke(c, reached, m) != step::ok)
        if (auto x = co_await v.bit_put(c, reached); !x)
          co_return std::unexpected(x.error());
      ++(reached ? fixed.bits_set : fixed.clusters_freed);
    }
    if (reached && (is_used || fix)) {
      ++r.used_clusters;
    } else if (!is_used) {
      ++r.free_clusters;
    } else {
      ++r.lost_clusters;
      r.free_clusters += fix; // given back
    }
  }
  r.dirty = v.was_dirty();
  if (fix) {
    if (auto s = co_await v.sync(); !s)
      co_return std::unexpected(s.error());
    if constexpr (fix)
      if (remade_)
        if (auto s = co_await read_bitmap_back(); !s)
          co_return std::unexpected(s.error());
    v.repaired();
  }
  co_return r;
}

} // namespace vtr::exfat
