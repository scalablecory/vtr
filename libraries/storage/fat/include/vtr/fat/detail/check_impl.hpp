// The bodies of fat::checker's walk: erase and set_entry, chain, scan (one directory's
// slots) and run (the tree, the FAT, its copies and FSInfo). Their declarations and
// contracts are in `../check.hpp`, which includes this file at its end; included first,
// it includes check.hpp, which then finishes this file's definitions. The definitions
// say `typename V`: tools/size/size_check.py takes a head with `class` in it for a type.
#pragma once

#include <vtr/fat/check.hpp> // IWYU pragma: keep

namespace vtr::fat {

template <typename V>
inline task<result<void>> checker<V>::erase(std::span<const slot_pos> slots) {
  for (const slot_pos& p : slots) {
    auto s = co_await slot(p);
    if (!s)
      co_return std::unexpected(s.error());
    (*s)[0] = std::byte{0xe5};
  }
  co_return result<void>{};
}

template <typename V>
inline task<result<void>> checker<V>::set_entry(slot_pos p, std::uint32_t first,
                                                std::uint32_t size) {
  auto s = co_await slot(p);
  if (!s)
    co_return std::unexpected(s.error());
  store_le16(*s + 20, static_cast<std::uint16_t>(first >> 16));
  store_le16(*s + 26, static_cast<std::uint16_t>(first));
  store_le32(*s + 28, size);
  co_return result<void>{};
}

template <typename V>
inline auto checker<V>::chain(std::uint32_t first, std::uint32_t limit) -> task<result<walked>> {
  const layout& l = v.l_;
  walked w;
  std::uint32_t prev = 0;
  for (std::uint32_t c = first;;) {
    bool bad = false;
    std::uint32_t next = 0;
    if (!l.valid_cluster(c)) {
      ++r.bad_chains;
      bad = true;
    } else if (marked(c)) {
      ++r.cross_links;
      bad = true;
    } else {
      std::uint64_t m = 0;
      while (!v.fat_peek(c, next, m))
        if (auto x = co_await v.load(m, kind::fat); !x)
          co_return std::unexpected(x.error());
      if (next == 0 || next == l.bad()) { // c itself is free or bad
        ++r.bad_chains;
        bad = true;
      }
    }
    if (bad) {
      w.broken = true;
      if (fix && prev != 0) {
        if (auto x = co_await v.fat_put(prev, l.eoc()); !x)
          co_return std::unexpected(x.error());
        ++fixed.chains_cut;
      }
      co_return w;
    }
    mark(c);
    ++w.n;
    if (l.is_eoc(next))
      co_return w;
    if (fix && limit != 0 && w.n == limit) {
      if (auto x = co_await v.fat_put(c, l.eoc()); !x)
        co_return std::unexpected(x.error());
      ++fixed.chains_cut;
      co_return w;
    }
    prev = c;
    c = next;
  }
}

template <typename V>
inline task<result<void>> checker<V>::scan(const frame& d,
                                           std::array<frame, max_check_depth>& stack,
                                           std::size_t& top, std::size_t depth) {
  const layout& l = v.l_;
  file dir;
  dir.root = d.root;
  dir.first_cluster = d.first;
  dir.attributes = attr::directory;
  dir_cursor c = v.list(dir);
  std::uint8_t expect = 0, checksum = 0;
  bool in_lfn = false, saw_dot = false, saw_dotdot = false, dots_wrong = false;
  // The slots of the long-name sequence being read (deleted when it proves an orphan).
  std::array<slot_pos, 20> run{};
  std::size_t run_n = 0;
  const auto orphan_run = [&]() -> std::span<const slot_pos> {
    ++r.orphan_lfns;
    const std::size_t n = run_n;
    run_n = 0;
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
    for (std::size_t k = 0; k < slot_n; ++k)
      slots[k] = run[k];
    slots[slot_n++] = p;
    in_lfn = false;
    run_n = 0;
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
      bool usable = true;
      if (cl == 0) {
        ++r.bad_chains;
        usable = false;
      } else if (l.valid_cluster(cl) && marked(cl)) { // a loop, a cross-link (else chain())
        ++r.cross_links;
        usable = false;
      }
      walked w;
      if (usable) {
        auto n = co_await chain(cl, 0);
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
    if (cl == 0 || (fix && need == 0)) {
      if ((cl == 0) != (size == 0))
        ++r.size_mismatches;
      if (fix && (cl != 0 || size != 0)) { // a chain with no size, or a size with no chain
        if (auto x = co_await set_entry(p, 0, 0); !x)
          co_return x;
        ++fixed.first_clusters_cleared;
      }
      continue;
    }
    auto n = co_await chain(cl, static_cast<std::uint32_t>(need));
    if (!n)
      co_return std::unexpected(n.error());
    if (!n->broken && n->n != need)
      ++r.size_mismatches;
    if (fix && n->n == 0) { // the first cluster is unusable: an empty file
      if (auto x = co_await set_entry(p, 0, 0); !x)
        co_return x;
      ++fixed.first_clusters_cleared;
    } else if (fix && n->n < need) { // the size, to the chain that is there
      if (auto x = co_await set_entry(p, cl, n->n * l.cluster_bytes); !x)
        co_return x;
      ++fixed.sizes_cut;
    }
  }
  if (in_lfn)
    if (auto x = co_await erase(orphan_run()); !x)
      co_return x;
  if (!d.root && (!saw_dot || !saw_dotdot || dots_wrong))
    ++r.bad_dot_entries;
  co_return result<void>{};
}

template <typename V>
inline task<result<check_report>> checker<V>::run() {
  const layout& l = v.l_;
  if (bits.size() < check_bitmap_words(l))
    co_return std::unexpected(error::invalid_argument);
  if (fix && v.ro_)
    co_return std::unexpected(error::read_only);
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
    auto n = co_await chain(l.root_cluster, 0);
    if (!n)
      co_return std::unexpected(n.error());
    if (fix && n->n == 0)
      co_return std::unexpected(error::corrupt); // no root directory to repair into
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
  if (fix) {
    // Unwalked directories would make their clusters look lost: free nothing.
    if (r.too_deep != 0)
      co_return std::unexpected(error::unsupported);
    // The entries and chain ends first: once durable, nothing names what is freed next.
    if (auto s = co_await v.sync(); !s)
      co_return std::unexpected(s.error());
  }
  // Every cluster the FAT says is in use must have been reached.
  for (std::uint32_t c = 2; c < l.cluster_count + 2; ++c) {
    std::uint32_t f = 0;
    std::uint64_t m = 0;
    while (!v.fat_peek(c, f, m))
      if (auto x = co_await v.load(m, kind::fat); !x)
        co_return std::unexpected(x.error());
    if (f == 0) {
      ++r.free_clusters;
    } else if (f == l.bad()) {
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
  if (l.mirrored)
    for (std::uint32_t i = 0; i < l.fat_sectors; ++i) {
      std::uint64_t h0 = 0;
      for (std::uint8_t k = 0; k < l.num_fats; ++k) {
        const std::uint64_t lba = std::uint64_t{l.reserved} + std::uint64_t{k} * l.fat_sectors + i;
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
          if (fix) { // copy 0 (what the volume reads) is written to every copy
            const std::uint64_t lba0 = std::uint64_t{l.reserved} + i;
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
  if (l.fsinfo_sector != 0) {
    auto s = co_await v.sector(l.fsinfo_sector, kind::boot, access::read);
    if (!s)
      co_return std::unexpected(s.error());
    const std::uint32_t hint = load_le32(*s + 488);
    r.fsinfo_stale = hint != 0xffffffffu && hint != r.free_clusters;
  } else {
    r.fsinfo_stale = v.free_hint() != 0xffffffffu && v.free_hint() != r.free_clusters;
  }
  if (fix) {
    v.free_count_ = r.free_clusters;
    v.fsinfo_dirty_ = true;
    if (auto s = co_await v.sync(); !s)
      co_return std::unexpected(s.error());
    v.repaired();
  }
  co_return r;
}

} // namespace vtr::fat
