// Making an exFAT file system on a block device (specification sections 3, 4, 7.1 to 7.3):
// the FAT with the chains of the allocation bitmap, the up-case table and the root
// directory; the bitmap with their clusters marked; a compressed up-case table; the root
// directory with the label, bitmap and up-case entries; then the backup boot region and
// the main one last.
//
// A format cut short leaves the old volume whole, no volume, or the new one: first both old
// boot sectors lose their signature, and the new regions follow when everything they
// describe is durable. Between the two the first sector has the name of an exFAT volume and no
// signature, by which such a format can be told from another disk's first sector. The device is
// flushed three times, and once for each old boot sector.
//
// The cluster size, unless asked for, follows the specification's guidance (4 KiB up to
// 256 MiB, 32 KiB up to 32 GiB, 128 KiB above); one FAT; the FAT starts at sector 24
// rounded up to the alignment and the cluster heap at a cluster multiple after it.
//
// The up-case table is the one that the specification recommends, and other systems write: names
// in any alphabet compare without regard to case.
#pragma once

#include <bit>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/core/upcase.hpp>
#include <vtr/exfat/exfat.hpp>

namespace vtr::exfat {

struct format_options {
  std::uint32_t sectors_per_cluster = 0; // 0: chosen by size
  std::uint32_t align_sectors = 0;       // FAT and heap alignment; 0: the cluster size
  std::uint32_t serial = 0x12345678;
  const char* label = ""; // up to 11 UTF-16 units of UTF-8; "" writes an empty label entry
};

namespace detail {

// The recommended up-case table, compressed (7.2.5.1): its size, and its checksum as the
// specification gives it.
inline constexpr std::uint32_t format_upcase_bytes = 5836, format_upcase_checksum = 0xe619d30d;

// The jump and the name with which a boot sector begins (3.1.1, 3.1.2).
inline constexpr std::uint8_t boot_name[11] = {0xeb, 0x76, 0x90, 'E', 'X', 'F',
                                               'A',  'T',  ' ',  ' ', ' '};

// That table's 16-bit values one after the other: the capital of each unit, but for the four
// stretches of units that have none, which are 0xFFFF and their length.
class upcase_writer {
public:
  constexpr std::uint16_t next() noexcept {
    if (skipped_ != 0) {
      unit_ += skipped_;
      return std::exchange(skipped_, std::uint16_t{0});
    }
    for (const stretch& alone : {stretch{0x0587, 6134}, stretch{0x2185, 843}, stretch{0x24ea, 1862},
                                 stretch{0x2d26, 53787}})
      if (unit_ == alone.from) {
        skipped_ = alone.length;
        return 0xffff;
      }
    return upcase(static_cast<char16_t>(unit_++));
  }

private:
  struct stretch {
    std::uint32_t from;
    std::uint16_t length;
  };
  std::uint32_t unit_ = 0;    // the next one
  std::uint16_t skipped_ = 0; // the length of the stretch it begins, still to be given
};

// The layout for a device and options, or not ok.
constexpr result<layout> plan(std::uint32_t bps, std::uint64_t total,
                              const format_options& o) noexcept {
  layout l;
  if (bps < 512 || bps > 4096 || (bps & (bps - 1)))
    return std::unexpected(error::unsupported);
  l.sector_size = bps;
  l.sector_shift = static_cast<std::uint32_t>(std::countr_zero(bps));
  if (total < (std::uint64_t{1} << (20 - l.sector_shift)))
    return std::unexpected(error::invalid_argument); // under 1 MiB (3.1.6)
  const std::uint64_t bytes = total << l.sector_shift;
  std::uint32_t cb = o.sectors_per_cluster != 0            ? o.sectors_per_cluster * bps
                     : bytes <= (std::uint64_t{256} << 20) ? 4096
                     : bytes <= (std::uint64_t{32} << 30)  ? 32768
                                                           : 131072;
  if (cb < bps)
    cb = bps;
  if ((cb & (cb - 1)) || cb > (32u << 20))
    return std::unexpected(error::invalid_argument);
  l.cluster_bytes = cb;
  l.cluster_shift = static_cast<std::uint32_t>(std::countr_zero(cb));
  l.sectors_per_cluster = cb / bps;
  const std::uint64_t align = o.align_sectors != 0 ? o.align_sectors : l.sectors_per_cluster;
  const auto up = [](std::uint64_t v, std::uint64_t a) { return (v + a - 1) / a * a; };
  l.num_fats = 1;
  l.fat_offset = static_cast<std::uint32_t>(up(24, align));
  std::uint64_t fat = 1, clusters = 0, heap = 0;
  for (int i = 0; i < 64; ++i) {
    heap = up(l.fat_offset + fat, align);
    if (heap >= total)
      return std::unexpected(error::invalid_argument);
    clusters = (total - heap) / l.sectors_per_cluster;
    if (clusters > 0xfffffff5u)
      clusters = 0xfffffff5u;
    const std::uint64_t need = ((clusters + 2) * 4 + bps - 1) / bps;
    if (need <= fat)
      break;
    fat = need;
  }
  if (clusters < 8 || heap > 0xffffffffu)
    return std::unexpected(error::invalid_argument);
  l.fat_length = static_cast<std::uint32_t>(fat);
  l.heap_offset = static_cast<std::uint32_t>(heap);
  l.cluster_count = static_cast<std::uint32_t>(clusters);
  l.volume_length = total;
  l.revision = 0x0100;
  l.serial = o.serial;
  return l;
}

// `noinline`, here and below: format() awaits it at many places (see volume::sector()).
template <class D>
[[gnu::noinline]] task<result<void>> put(D& dev, std::uint64_t lba, std::span<std::byte> s) {
  vtr::lease w = vtr::lease::borrow(s);
  w.commit(static_cast<std::uint32_t>(s.size()));
  auto r = co_await dev.write_blocks(lba, std::move(w));
  if (!r.status)
    co_return std::unexpected(error::io);
  co_return result<void>{};
}

template <class D>
task<result<void>> flush(D& dev) {
  if (auto r = co_await dev.flush(); !r)
    co_return std::unexpected(error::io);
  co_return result<void>{};
}

// Makes what is on the device no volume: the main boot sector and the backup's (sector 12) lose
// their signature, and nothing else, so a torn write leaves the old volume or none. `one`: a
// sector. A FAT volume has tables or data in sector 12: so that one goes second, when no FAT
// volume is left to be damaged.
// A first sector without a volume's jump, a partition table for one, stays: without its
// signature nobody would know it, and format() writes over it next.
// Mirrored in libraries/storage/fat/include/vtr/fat/format.hpp: change both.
template <class D>
task<result<void>> retire(D& dev, std::span<std::byte> one) {
  for (const std::uint64_t boot : {std::uint64_t{0}, std::uint64_t{12}}) {
    auto old = co_await dev.read_blocks(boot, 1, vtr::lease::borrow(one));
    // One that cannot be read is no boot sector either, and is written later.
    if (!old.status || (one[510] == std::byte{0} && one[511] == std::byte{0}))
      continue;
    if (boot == 0 && one[0] != std::byte{0xeb} && one[0] != std::byte{0xe9})
      continue;
    one[510] = one[511] = std::byte{0};
    if (auto r = co_await put(dev, boot, one); !r)
      co_return r;
    if (auto r = co_await flush(dev); !r)
      co_return r;
  }
  co_return result<void>{};
}

// What format() writes first: no volume, by retire(), and then a first sector that says that an
// exFAT volume begins here and is not finished. It has the name, and else zeros, with which a torn
// write of the new one, which has the signature, may mix; with another file system's bytes it
// must not. `one`: a sector. A coroutine of its own for format()'s frame.
template <class D>
[[gnu::noinline]] task<result<void>> begin(D& dev, std::span<std::byte> one) {
  if (auto r = co_await retire(dev, one); !r)
    co_return r;
  std::memset(one.data(), 0, one.size());
  std::memcpy(one.data(), boot_name, sizeof boot_name);
  if (auto r = co_await put(dev, 0, one); !r)
    co_return r;
  co_return co_await flush(dev);
}

// Writes `count` zero sectors from `lba`, as many a request as the scratch and the
// device allow.
template <class D>
[[gnu::noinline]] task<result<void>> zero(D& dev, std::span<std::byte> scratch, std::uint64_t lba,
                                          std::uint64_t count, std::uint32_t bps) {
  const io::block_geometry g = dev.geometry();
  std::uint64_t per = scratch.size() / bps;
  if (per > g.max_transfer_blocks)
    per = g.max_transfer_blocks;
  std::memset(scratch.data(), 0, static_cast<std::size_t>(per) * bps);
  while (count > 0) {
    const std::uint64_t n = count < per ? count : per;
    if (auto r = co_await put(dev, lba, scratch.first(static_cast<std::size_t>(n) * bps)); !r)
      co_return r;
    lba += n;
    count -= n;
  }
  co_return result<void>{};
}

} // namespace detail

// Formats `dev`. `scratch`: at least one sector, aligned to the device's buffer_alignment
// (more makes the zeroing faster).
template <io::block_device D>
task<result<layout>> format(D& dev, std::span<std::byte> scratch, format_options o = {}) {
  const io::block_geometry g = dev.geometry();
  const std::uint32_t bps = g.block_size;
  if (scratch.size() < bps || g.read_only)
    co_return std::unexpected(g.read_only ? error::read_only : error::invalid_argument);
  auto planned = detail::plan(bps, g.block_count, o);
  if (!planned)
    co_return std::unexpected(planned.error());
  const layout l = *planned;
  name16 label;
  if (!to_utf16(o.label, label) || label.size > 11)
    co_return std::unexpected(error::invalid_name);
  std::byte* s = scratch.data();
  const std::span<std::byte> one = scratch.first(bps);
  // The system files: the bitmap from cluster 2, then the up-case table, then the root.
  const std::uint64_t bitmap_bytes = (std::uint64_t{l.cluster_count} + 7) / 8;
  const auto bitmap_clusters =
      static_cast<std::uint32_t>((bitmap_bytes + l.cluster_bytes - 1) >> l.cluster_shift);
  const std::uint32_t up_first = 2 + bitmap_clusters;
  const std::uint32_t up_clusters =
      (detail::format_upcase_bytes + l.cluster_bytes - 1) >> l.cluster_shift;
  const std::uint32_t root = up_first + up_clusters;
  if (root + 1 > l.cluster_count + 1)
    co_return std::unexpected(error::invalid_argument);
  if (auto r = co_await detail::begin(dev, one); !r)
    co_return std::unexpected(r.error());
  // The FAT: zeroed, then its first sectors with the media entries and the three chains.
  if (auto r = co_await detail::zero(dev, scratch, l.fat_offset, l.fat_length, bps); !r)
    co_return std::unexpected(r.error());
  const std::uint32_t used = root - 1; // clusters 2 .. root
  for (std::uint32_t n = 0; n < used + 2;) {
    const std::uint64_t lba = l.fat_offset + (std::uint64_t{n} * 4 >> l.sector_shift);
    std::memset(s, 0, bps);
    for (; n < used + 2 && (std::uint64_t{n} * 4 >> l.sector_shift) + l.fat_offset == lba; ++n) {
      std::uint32_t v = 0;
      if (n == 0)
        v = 0xfffffff8u;
      else if (n == 1)
        v = fat_eoc;
      else if (n + 1 == up_first || n + 1 == root || n == root)
        v = fat_eoc;
      else
        v = n + 1;
      store_le32(s + (std::size_t{n} * 4 & (bps - 1)), v);
    }
    if (auto r = co_await detail::put(dev, lba, one); !r)
      co_return std::unexpected(r.error());
  }
  // The bitmap: zeroed, then its first sectors with the used clusters' bits.
  const std::uint64_t bitmap_lba = l.cluster_sector(2);
  if (auto r = co_await detail::zero(dev, scratch, bitmap_lba,
                                     std::uint64_t{bitmap_clusters} * l.sectors_per_cluster, bps);
      !r)
    co_return std::unexpected(r.error());
  for (std::uint32_t c = 0; c < used;) {
    const std::uint64_t lba = bitmap_lba + (c / 8 >> l.sector_shift);
    std::memset(s, 0, bps);
    for (; c < used && bitmap_lba + (c / 8 >> l.sector_shift) == lba; ++c)
      s[(c / 8) & (bps - 1)] |= std::byte{static_cast<std::uint8_t>(1u << (c % 8))};
    if (auto r = co_await detail::put(dev, lba, one); !r)
      co_return std::unexpected(r.error());
  }
  // The up-case table.
  if (auto r = co_await detail::zero(dev, scratch, l.cluster_sector(up_first),
                                     std::uint64_t{up_clusters} * l.sectors_per_cluster, bps);
      !r)
    co_return std::unexpected(r.error());
  detail::upcase_writer letters;
  for (std::uint32_t at = 0; at < detail::format_upcase_bytes; at += bps) {
    std::memset(s, 0, bps);
    for (std::uint32_t i = 0; i < bps && at + i < detail::format_upcase_bytes; i += 2)
      store_le16(s + i, letters.next());
    if (auto r =
            co_await detail::put(dev, l.cluster_sector(up_first) + (at >> l.sector_shift), one);
        !r)
      co_return std::unexpected(r.error());
  }
  // The root directory: label, bitmap and up-case entries.
  if (auto r =
          co_await detail::zero(dev, scratch, l.cluster_sector(root), l.sectors_per_cluster, bps);
      !r)
    co_return std::unexpected(r.error());
  std::memset(s, 0, bps);
  s[0] = std::byte{entry_type::label};
  s[1] = std::byte{static_cast<std::uint8_t>(label.size)};
  for (std::size_t i = 0; i < label.size; ++i)
    store_le16(s + 2 + 2 * i, label.units[i]);
  s[32] = std::byte{entry_type::bitmap};
  store_le32(s + 32 + 20, 2);
  store_le64(s + 32 + 24, bitmap_bytes);
  s[64] = std::byte{entry_type::upcase};
  store_le32(s + 64 + 4, detail::format_upcase_checksum);
  store_le32(s + 64 + 20, up_first);
  store_le64(s + 64 + 24, detail::format_upcase_bytes);
  if (auto r = co_await detail::put(dev, l.cluster_sector(root), one); !r)
    co_return std::unexpected(r.error());
  if (auto r = co_await detail::flush(dev); !r)
    co_return std::unexpected(r.error());
  // The boot regions, the backup first: 0 the boot sector, 1 to 8 extended boot sectors,
  // 9 OEM parameters, 10 reserved, 11 the checksum.
  for (std::uint64_t base : {std::uint64_t{12}, std::uint64_t{0}}) {
    std::uint32_t sum = 0;
    for (std::uint32_t i = 0; i < 12; ++i) {
      std::memset(s, 0, bps);
      if (i == 0) {
        std::memcpy(s, detail::boot_name, sizeof detail::boot_name);
        store_le64(s + 72, l.volume_length);
        store_le32(s + 80, l.fat_offset);
        store_le32(s + 84, l.fat_length);
        store_le32(s + 88, l.heap_offset);
        store_le32(s + 92, l.cluster_count);
        store_le32(s + 96, root);
        store_le32(s + 100, l.serial);
        store_le16(s + 104, 0x0100);
        s[108] = std::byte{static_cast<std::uint8_t>(l.sector_shift)};
        s[109] = std::byte{static_cast<std::uint8_t>(l.cluster_shift - l.sector_shift)};
        s[110] = std::byte{1};
        s[111] = std::byte{0x80};
        s[112] = std::byte{0xff}; // PercentInUse: not available
        std::memset(s + 120, 0xf4, 390);
        s[510] = std::byte{0x55};
        s[511] = std::byte{0xaa};
      } else if (i <= 8) {
        store_le32(s + bps - 4, 0xaa550000u);
      } else if (i == 11) {
        for (std::uint32_t k = 0; k < bps; k += 4)
          store_le32(s + k, sum);
      }
      if (i < 11)
        sum = boot_checksum(sum, {s, bps}, i);
      if (auto r = co_await detail::put(dev, base + i, one); !r)
        co_return std::unexpected(r.error());
    }
  }
  if (auto r = co_await detail::flush(dev); !r)
    co_return std::unexpected(r.error());
  layout out = l;
  out.root_cluster = root;
  out.percent_in_use = 0xff;
  co_return out;
}

} // namespace vtr::exfat
