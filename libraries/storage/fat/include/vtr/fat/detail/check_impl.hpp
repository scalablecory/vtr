// The bodies of fat::checker's walk: erase and set_entry, chain, scan (one directory's
// slots), run (the tree, the FAT, its copies and FSInfo) and run_all. Their declarations and
// contracts are in `../check.hpp`, which includes this file at its end; included first,
// it includes check.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/fat/check.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <class V, check_job Job>
task<result<void>> checker<V, Job>::erase(std::span<const slot_pos> slots) {
  for (const slot_pos& p : slots) {
    auto s = co_await slot(p);
    if (!s)
      co_return std::unexpected(s.error());
    (*s)[0] = std::byte{0xe5};
  }
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::set_entry(slot_pos p, std::uint32_t first, std::uint32_t size) {
  auto s = co_await slot(p);
  if (!s)
    co_return std::unexpected(s.error());
  store_le16(*s + 20, static_cast<std::uint16_t>(first >> 16));
  store_le16(*s + 26, static_cast<std::uint16_t>(first));
  store_le32(*s + 28, size);
  co_return result<void>{};
}

template <class V, check_job Job>
auto checker<V, Job>::chain(std::uint32_t first, std::uint32_t limit, bool sound)
    -> task<result<walked>> {
  const layout& geo = v.l_;
  walked w;
  std::uint32_t prev = 0;
  for (std::uint32_t c = first;;) {
    bool bad = false;
    std::uint32_t next = 0;
    if (!geo.valid_cluster(c)) {
      ++r.bad_chains;
      bad = true;
    } else if (marked(c) || (!sound && reserved(c))) {
      ++r.cross_links;
      bad = true;
    } else {
      std::uint64_t m = 0;
      while (!v.fat_peek(c, next, m))
        if (auto x = co_await v.load(m, kind::fat); !x)
          co_return std::unexpected(x.error());
      if (next == 0 || next == geo.bad()) { // c itself is free or bad
        ++r.bad_chains;
        bad = true;
      }
    }
    if (bad) {
      w.broken = true;
      if (fix && prev != 0) {
        if (auto x = co_await v.fat_put(prev, geo.eoc()); !x)
          co_return std::unexpected(x.error());
        ++fixed.chains_cut;
      }
      co_return w;
    }
    mark(c);
    ++w.n;
    if (geo.is_eoc(next))
      co_return w;
    if constexpr (fix)
      if (limit != 0 && w.n == limit) {
        auto rest = co_await length(next);
        if (!rest)
          co_return std::unexpected(rest.error());
        w.tail = *rest;
        if (auto x = co_await v.fat_put(c, geo.eoc()); !x)
          co_return std::unexpected(x.error());
        ++fixed.chains_cut;
        co_return w;
      }
    prev = c;
    c = next;
  }
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::scan(const frame& d, pending& stack) {
  const layout& geo = v.l_;
  dir_cursor c = slots_of(d);
  std::uint8_t expect = 0, checksum = 0;
  bool in_lfn = false;
  dot_entries dots;
  // The slots of the long-name sequence being read (deleted when it proves an orphan).
  std::array<slot_pos, 20> run{};
  std::size_t run_n = 0;
  const auto orphan_run = [&]() -> std::span<const slot_pos> {
    ++r.orphan_lfns;
    const std::size_t n = std::exchange(run_n, 0);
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
    std::copy_n(run.begin(), slot_n, slots.begin());
    slots[slot_n++] = p;
    in_lfn = false;
    run_n = 0;
    if (a & attr::volume_id)
      continue;
    const std::uint32_t cl = first_cluster(e.data());
    if (is_dot(e.data())) {
      if (d.root) // the root has none
        ++r.bad_dot_entries;
      dots.see(d, sn[1] == ' ', index, cl);
      continue;
    }
    const claim what = claim_of(d, e.data());
    bool sound = false; // its clusters were reserved for it
    if (fix) {
      const auto kept = co_await keeps(d, what);
      if (!kept)
        co_return std::unexpected(kept.error());
      sound = *kept;
    }
    if (a & attr::directory) {
      ++r.directories;
      bool usable = true;
      if (cl == 0) {
        ++r.bad_chains;
        usable = false;
      } else if (geo.valid_cluster(cl) && marked(cl)) { // a loop, a cross-link (else chain())
        ++r.cross_links;
        usable = false;
      }
      walked w;
      if (usable) {
        auto n = co_await chain(cl, 0, sound);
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
      if (!stack.push({.first = cl, .parent = what.parent, .sound = sound, .depth = d.depth + 1}))
        ++r.too_deep;
      continue;
    }
    ++r.files;
    if constexpr (fix) {
      if (auto x = co_await settle({p, sn, what}, sound); !x)
        co_return x;
    } else if (cl != 0 && what.size != 0) { // what settle() counts, without its repairs
      auto n = co_await chain(cl, 0, sound);
      if (!n)
        co_return std::unexpected(n.error());
      r.size_mismatches += !n->broken && n->n != clusters_for(what.size);
    } else {
      r.size_mismatches += cl != 0 || what.size != 0; // without a size it claims no cluster
    }
  }
  if (in_lfn)
    if (auto x = co_await erase(orphan_run()); !x)
      co_return x;
  if (!d.root && !dots.good())
    ++r.bad_dot_entries;
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::walk(const frame& root, bool surveying) {
  pending stack;
  (void)stack.push(root); // an empty stack has room
  while (stack.count > 0) {
    const frame next = stack.frames[--stack.count];
    result<void> done;
    if (fix && surveying)
      done = co_await survey_dir(next, stack);
    else
      done = co_await scan(next, stack);
    if (!done)
      co_return done;
  }
  co_return result<void>{};
}

template <class V, check_job Job>
task<result<check_report>> checker<V, Job>::run_all()
  requires settles
{
  for (;;) {
    auto done = co_await run();
    if (done && extra.empty_left) { // it stopped before it freed anything
      extra.empty_left = false;
      extra.yield_count = shared_count_ = 0;
      shared_ = {};
      r.files = r.directories = r.bad_dot_entries = 0; // counted again
      continue;
    }
    if (!done || extra.waiting_count == 0)
      co_return done;
    for (std::size_t i = 0; i < extra.waiting_count; ++i) // it stopped after its survey
      if (auto x = co_await give_way(extra.waiting[i]); !x)
        co_return std::unexpected(x.error());
    r.cross_links += static_cast<std::uint32_t>(extra.waiting_count);
    extra.waiting_count = extra.yield_count = shared_count_ = 0;
    shared_ = {}; // the clusters those files had alone are lost ones now
  }
}

template <class V, check_job Job>
task<result<check_report>> checker<V, Job>::run() {
  const layout& geo = v.l_;
  if (bits.size() < (fix ? repair_bitmap_words(geo) : check_bitmap_words(geo)))
    co_return std::unexpected(error::invalid_argument);
  if (fix && (v.ro_ || v.closing_))
    co_return std::unexpected(error::read_only);
  if (fix)
    v.require_repair();
  if (auto s = co_await v.sync(); !s)
    co_return std::unexpected(s.error());
  // What the mount read as dirty may be in the device's cache only, after a flush that failed.
  if (fix && !v.marked_dirty_) {
    if (auto s = co_await v.set_dirty_flag(true); !s)
      co_return std::unexpected(s.error());
    v.marked_dirty_ = true;
  }
  if (v.from_copy_) {
    r.unreadable = true;
    if (fix) // read again now that the disk says dirty, such a sector is also written again
      v.empty_cache();
  }
  for (auto& w : bits)
    w = 0;
  if (fix)
    if (auto s = co_await survey(); !s)
      co_return std::unexpected(s.error());
  if constexpr (settles)
    if (extra.waiting_count != 0)
      co_return r;
  frame root{.root = true, .sound = true};
  if (geo.type == fat_type::fat32) {
    root.first = geo.root_cluster;
    auto n = co_await chain(geo.root_cluster, 0, true);
    if (!n)
      co_return std::unexpected(n.error());
    if (fix && n->n == 0)
      co_return std::unexpected(error::corrupt); // no root directory to repair into
  }
  if (auto s = co_await walk(root, false); !s)
    co_return std::unexpected(s.error());
  if (fix) {
    // Unwalked directories would make their clusters look lost: free nothing.
    if (r.too_deep != 0)
      co_return std::unexpected(error::unsupported);
    if constexpr (settles) {
      extra.last = true;
      for (std::size_t i = 0; i < extra.empty_count; ++i)
        if (auto x = co_await settle(extra.empty[i], false); !x)
          co_return std::unexpected(x.error());
      extra.last = false;
      extra.empty_count = 0;
      if (extra.empty_left)
        co_return r;
    }
    // The entries and chain ends first: once durable, nothing names what is freed next.
    if (auto s = co_await v.sync(); !s)
      co_return std::unexpected(s.error());
  }
  // Every cluster the FAT says is in use must have been reached.
  for (std::uint32_t c = 2; c < geo.cluster_count + 2; ++c) {
    std::uint32_t f = 0;
    std::uint64_t m = 0;
    while (!v.fat_peek(c, f, m))
      if (auto x = co_await v.load(m, kind::fat); !x)
        co_return std::unexpected(x.error());
    if (f == 0) {
      ++r.free_clusters;
    } else if (f == geo.bad()) {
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
  if (geo.mirrored)
    for (std::uint32_t i = 0; i < geo.fat_sectors; ++i) {
      std::uint64_t h0 = 0;
      for (std::uint8_t k = 0; k < geo.num_fats; ++k) {
        const std::uint64_t lba =
            std::uint64_t{geo.reserved} + std::uint64_t{k} * geo.fat_sectors + i;
        const std::byte* s = v.fast(lba, kind::fat, access::read);
        if (s == nullptr) {
          auto x = co_await v.sector(lba, kind::fat, access::read);
          if (x)
            s = *x;
          else if (k == 0 || x.error() != error::io) // another copy only differs
            co_return std::unexpected(x.error());
          else if (auto y = co_await v.answers(std::uint64_t{geo.reserved} + i); !y)
            co_return std::unexpected(y.error());
        }
        const std::uint64_t h = s != nullptr ? hash({s, geo.sector_size}) : ~h0;
        if (k == 0) {
          h0 = h;
        } else if (h != h0) {
          ++r.fat_copy_mismatches;
          if (fix) { // copy 0 (what the volume reads) is written to every copy
            const std::uint64_t lba0 = std::uint64_t{geo.reserved} + i;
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
  if (geo.fsinfo_sector != 0) {
    auto s = co_await v.sector(geo.fsinfo_sector, kind::boot, access::read);
    if (!s && s.error() != error::io)
      co_return std::unexpected(s.error());
    const std::uint32_t hint = s ? load_le32(*s + 488) : 0xffffffffu;
    r.fsinfo_stale = !s || (hint != 0xffffffffu && hint != r.free_clusters);
    if (!s)
      if (auto x = co_await v.answers(geo.from_backup ? detail::backup_boot_sector : 0); !x)
        co_return std::unexpected(x.error());
  } else {
    r.fsinfo_stale = v.free_hint() != 0xffffffffu && v.free_hint() != r.free_clusters;
  }
  r.unreadable = r.unreadable || v.from_copy_;
  if (fix) {
    v.free_count_ = r.free_clusters;
    v.fsinfo_dirty_ = true;
    if (auto s = co_await v.sync(); !s)
      co_return std::unexpected(s.error());
    if constexpr (fix)
      if (v.from_copy_)
        if (auto s = co_await read_back(); !s)
          co_return std::unexpected(s.error());
    v.repaired();
  }
  co_return r;
}

template <class V, check_job Job>
task<result<void>> checker<V, Job>::read_back()
  requires fix
{
  layout& geo = v.l_;
  if (geo.from_backup) {
    auto s = co_await v.sector(detail::backup_boot_sector, kind::boot, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    v.flush_.written();
    if (!co_await block::transfer(*v.dev_, block::direction::write, 0, 1, {*s, v.ss_}))
      co_return std::unexpected(error::io);
    if (auto x = co_await v.sync(); !x)
      co_return x;
  }
  v.empty_cache();
  v.from_copy_ = false;
  if (geo.from_backup) {
    if (auto x = co_await v.load(0, kind::boot); !x) {
      v.from_copy_ = true;
      co_return x;
    }
    geo.from_backup = false;
  }
  for (std::uint32_t i = 0; i < geo.fat_sectors; ++i) {
    if (auto x = co_await v.load(geo.reserved + i, kind::fat); !x)
      co_return x;
    if (v.from_copy_) // written, and still it cannot be read
      co_return std::unexpected(error::io);
  }
  co_return result<void>{};
}

} // namespace vtr::fat
