// Making a FAT file system on a block device (spec sections 3 to 5): the boot sector, for
// FAT32 FSInfo and the backup boot sector, zeroed FATs with their reserved entries, and an
// empty root directory (with a volume label entry when one is given). A power cut at any time
// leaves the old volume as it was, no volume (mount() fails with not_fat), or the new one: the
// old boot sector's signature goes first and the new one's comes last, each in a write that
// changes only it, and the device is flushed around them. Between the two the first sector is a
// FAT boot sector without its signature, by which a format that was cut short can be told from
// another disk's first sector. An old exFAT volume's backup boot sector loses its signature too,
// so that nothing mounts that volume over the new one.
//
// The type, unless asked for, follows the size: FAT12 below 16 MiB, FAT16 below 512 MiB,
// FAT32 above. The cluster size, unless asked for, is the one that the specification's tables
// give for the size (detail::usual_cluster_bytes), or the nearest that puts the cluster count
// in the type's range (spec 3.5: FAT12 < 4085 <= FAT16 < 65525 <= FAT32), at most 32 KiB.
#pragma once

#include <cstring>
#include <span>
#include <string_view>
#include <vtr/fat/fat.hpp>

namespace vtr::fat {

struct format_options {
  enum class type_choice : std::uint8_t { automatic, fat12, fat16, fat32 };
  type_choice type = type_choice::automatic;
  std::uint32_t sectors_per_cluster = 0; // 0: chosen by size
  std::uint8_t num_fats = 2;
  std::uint16_t root_entries = 512; // FAT12/16
  std::uint32_t volume_id = 0x12345678;
  const char* label = "NO NAME"; // up to 11 characters; "NO NAME" writes no label entry
  std::uint8_t media = 0xf8;
};

namespace detail {
struct plan {
  layout l;
  bool ok = false;
};

// The layout for a type and cluster size, or !ok when the count misses the type's range.
constexpr plan plan_for(fat_type t, std::uint64_t total, std::uint32_t bps, std::uint32_t spc,
                        const format_options& o) noexcept {
  plan p;
  layout& l = p.l;
  l.type = t;
  l.sector_size = bps;
  l.sectors_per_cluster = spc;
  l.cluster_bytes = bps * spc;
  l.total_sectors = total;
  l.num_fats = o.num_fats;
  l.reserved = t == fat_type::fat32 ? 32 : 1;
  l.root_entries = t == fat_type::fat32 ? 0 : o.root_entries;
  l.root_sectors = (l.root_entries * 32 + bps - 1) / bps;
  l.media = o.media;
  if (l.cluster_bytes > 32768 || total <= l.reserved + l.root_sectors + 2)
    return p;
  // The FAT size and the cluster count depend on each other: grow the FAT until it holds
  // an entry for each cluster the rest of the volume makes.
  std::uint64_t fat = 1;
  std::uint64_t clusters = 0;
  for (int i = 0; i < 64; ++i) {
    const std::uint64_t meta = l.reserved + std::uint64_t{l.num_fats} * fat + l.root_sectors;
    if (meta >= total)
      return p;
    clusters = (total - meta) / spc;
    const std::uint64_t bytes = t == fat_type::fat12   ? (clusters + 2) * 3 / 2 + 1
                                : t == fat_type::fat16 ? (clusters + 2) * 2
                                                       : (clusters + 2) * 4;
    const std::uint64_t need = (bytes + bps - 1) / bps;
    if (need <= fat)
      break;
    fat = need;
  }
  if (clusters == 0 || clusters > 0x0ffffff5 || type_for(static_cast<std::uint32_t>(clusters)) != t)
    return p;
  l.fat_sectors = static_cast<std::uint32_t>(fat);
  l.root_start = l.reserved + std::uint64_t{l.num_fats} * l.fat_sectors;
  l.data_start = l.root_start + l.root_sectors;
  l.cluster_count = static_cast<std::uint32_t>(clusters);
  l.root_cluster = t == fat_type::fat32 ? 2 : 0;
  l.fsinfo_sector = t == fat_type::fat32 ? 1 : 0;
  p.ok = true;
  return p;
}

// The cluster size for a volume of `bytes`: the specification's tables DskTableFAT16 and
// DskTableFAT32, which other systems follow. It has none for FAT12: the smallest that fits.
constexpr std::uint32_t usual_cluster_bytes(fat_type type, std::uint64_t bytes) noexcept {
  constexpr std::uint64_t mib = 1u << 20, gib = 1u << 30;
  if (type == fat_type::fat12)
    return 512;
  if (type == fat_type::fat16)
    return bytes <= 16 * mib    ? 1024
           : bytes <= 128 * mib ? 2048
           : bytes <= 256 * mib ? 4096
           : bytes <= 512 * mib ? 8192
           : bytes <= 1 * gib   ? 16384
                                : 32768;
  return bytes <= 260 * mib  ? 512
         : bytes <= 8 * gib  ? 4096
         : bytes <= 16 * gib ? 8192
         : bytes <= 32 * gib ? 16384
                             : 32768;
}

constexpr plan choose(std::uint64_t total, std::uint32_t bps, const format_options& o) noexcept {
  fat_type order[3] = {fat_type::fat12, fat_type::fat16, fat_type::fat32};
  int first = 0, last = 2;
  const std::uint64_t bytes = total * bps;
  switch (o.type) {
  case format_options::type_choice::fat12:
    first = last = 0;
    break;
  case format_options::type_choice::fat16:
    first = last = 1;
    break;
  case format_options::type_choice::fat32:
    first = last = 2;
    break;
  default:
    first = bytes < (16u << 20) ? 0 : bytes < (512u << 20) ? 1 : 2;
    break;
  }
  for (int t = first; t <= last; ++t) {
    if (o.sectors_per_cluster != 0) {
      if (plan p = plan_for(order[t], total, bps, o.sectors_per_cluster, o); p.ok)
        return p;
      continue;
    }
    const std::uint32_t usual = usual_cluster_bytes(order[t], bytes);
    const std::uint32_t start = usual > bps ? usual / bps : 1;
    // The usual size, else the next one that gives a cluster count in the type's range.
    for (std::uint32_t spc = start; spc <= 128; spc *= 2)
      if (plan p = plan_for(order[t], total, bps, spc, o); p.ok)
        return p;
    for (std::uint32_t spc = start / 2; spc != 0; spc /= 2)
      if (plan p = plan_for(order[t], total, bps, spc, o); p.ok)
        return p;
  }
  return {};
}

inline void boot_sector(std::byte* s, const layout& l, const format_options& o) noexcept {
  std::memset(s, 0, l.sector_size);
  const bool f32 = l.type == fat_type::fat32;
  s[0] = std::byte{0xeb};
  s[1] = std::byte{static_cast<std::uint8_t>(f32 ? 0x58 : 0x3c)};
  s[2] = std::byte{0x90};
  std::memcpy(s + 3, "VTR     ", 8);
  store_le16(s + 11, static_cast<std::uint16_t>(l.sector_size));
  s[13] = std::byte{static_cast<std::uint8_t>(l.sectors_per_cluster)};
  store_le16(s + 14, static_cast<std::uint16_t>(l.reserved));
  s[16] = std::byte{l.num_fats};
  store_le16(s + 17, static_cast<std::uint16_t>(l.root_entries));
  if (l.total_sectors < 0x10000 && !f32)
    store_le16(s + 19, static_cast<std::uint16_t>(l.total_sectors));
  else
    store_le32(s + 32, static_cast<std::uint32_t>(l.total_sectors));
  s[21] = std::byte{l.media};
  if (!f32)
    store_le16(s + 22, static_cast<std::uint16_t>(l.fat_sectors));
  store_le16(s + 24, 63); // sectors per track, heads: not used, the conventional values
  store_le16(s + 26, 255);
  char label[11];
  std::memset(label, ' ', 11);
  for (int i = 0; i < 11 && o.label[i]; ++i)
    label[i] = o.label[i];
  std::size_t ext = 36; // the extended boot record
  if (f32) {
    store_le32(s + 36, l.fat_sectors);
    store_le16(s + 40, 0); // mirrored, FAT 0 active
    store_le16(s + 42, 0);
    store_le32(s + 44, l.root_cluster);
    store_le16(s + 48, 1); // FSInfo
    store_le16(s + 50, 6); // backup boot sector
    ext = 64;
  }
  s[ext] = std::byte{0x80};     // drive number
  s[ext + 2] = std::byte{0x29}; // extended boot signature
  store_le32(s + ext + 3, o.volume_id);
  std::memcpy(s + ext + 7, label, 11);
  std::memcpy(s + ext + 18,
              f32                         ? "FAT32   "
              : l.type == fat_type::fat16 ? "FAT16   "
                                          : "FAT12   ",
              8);
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
}

// Writes one block and flushes the device, so that every write until now is durable.
template <io::block_device D>
task<result<void>> write_flushed(D& dev, std::uint64_t lba, std::span<std::byte> block) {
  vtr::lease w = vtr::lease::borrow(block);
  w.commit(static_cast<std::uint32_t>(block.size()));
  auto r = co_await dev.write_blocks(lba, std::move(w));
  if (!r.status)
    co_return std::unexpected(error::io);
  if (auto f = co_await dev.flush(); !f)
    co_return std::unexpected(error::io);
  co_return result<void>{};
}

// Makes what is on the device no volume before anything of it is erased: its boot sector loses
// its signature, and nothing else, so a torn write leaves the old volume or none. An exFAT
// volume has a second boot sector in sector 12, which alone makes it a volume. A FAT volume has
// tables or data there: so that one goes second, when no FAT volume is left to be damaged.
// A first sector without a volume's jump, a partition table for one, stays: without its
// signature nobody would know it, and format() writes over it next.
// Mirrored in libraries/storage/exfat/include/vtr/exfat/format.hpp: change both.
template <io::block_device D>
task<result<void>> retire(D& dev, std::span<std::byte> block) {
  for (const std::uint64_t boot : {std::uint64_t{0}, std::uint64_t{12}}) {
    auto old = co_await dev.read_blocks(boot, 1, vtr::lease::borrow(block));
    // One that cannot be read, or is past the device's end, is no boot sector either.
    if (!old.status || (block[510] == std::byte{0} && block[511] == std::byte{0}))
      continue;
    if (boot == 0 && block[0] != std::byte{0xeb} && block[0] != std::byte{0xe9})
      continue;
    block[510] = block[511] = std::byte{0};
    if (auto done = co_await write_flushed(dev, boot, block); !done)
      co_return done;
  }
  co_return result<void>{};
}

// What format() writes first: no volume, by retire(), and then a first sector that says that a
// FAT volume begins here and is not finished. It has no signature, and no size, so that also torn
// over an old sector it is no volume. `made` and `options` live until it returns. A coroutine of
// its own, since format()'s frame holds room for each of its awaits.
template <io::block_device D>
[[gnu::noinline]] task<result<void>> begin(D& dev, std::span<std::byte> block, const layout& made,
                                           const format_options& options) {
  if (auto done = co_await retire(dev, block); !done)
    co_return done;
  std::byte* s = block.data();
  boot_sector(s, made, options);
  store_le16(s + 19, 0);
  store_le32(s + 32, 0);
  s[510] = s[511] = std::byte{0};
  co_return co_await write_flushed(dev, 0, block);
}
} // namespace detail

// Formats `dev` (all of it: pass a block::slice for a partition). `scratch`: memory of at
// least one block, aligned to the device's buffer_alignment; a larger one writes the
// zeroed areas in fewer requests.
template <io::block_device D>
task<result<layout>> format(D& dev, std::span<std::byte> scratch, format_options o = {}) {
  const io::block_geometry shape = dev.geometry();
  if (shape.read_only)
    co_return std::unexpected(error::read_only);
  const std::uint32_t bps = shape.block_size;
  // The options as parse_boot_sector will check them: a cluster size that is a power of two
  // up to 128 sectors (0: chosen), a media byte of 0xF0 or 0xF8 to 0xFF, a label.
  const std::uint32_t spc = o.sectors_per_cluster;
  if (bps > 4096 || scratch.size() < bps ||
      reinterpret_cast<std::uintptr_t>(scratch.data()) % shape.buffer_alignment ||
      o.num_fats == 0 || o.num_fats > 4 || (o.root_entries * 32) % bps || (spc & (spc - 1)) != 0 ||
      spc > 128 || (o.media != 0xf0 && o.media < 0xf8) || o.label == nullptr)
    co_return std::unexpected(error::invalid_argument);
  const std::uint64_t total = shape.block_count > 0xffffffffu ? 0xffffffffu : shape.block_count;
  const detail::plan p = detail::choose(total, bps, o);
  if (!p.ok)
    co_return std::unexpected(error::unsupported); // no cluster size fits the size
  const layout& l = p.l;
  if (l.type != fat_type::fat32 && l.root_entries == 0) // FAT12/16 need a root directory
    co_return std::unexpected(error::invalid_argument);
  std::byte* s = scratch.data();
  if (auto done = co_await detail::begin(dev, scratch.first(bps), l, o); !done)
    co_return std::unexpected(done.error());
  // Zero the rest of the reserved region, the FATs and the root directory (or root cluster).
  const std::uint64_t zero_end =
      l.data_start + (l.type == fat_type::fat32 ? l.sectors_per_cluster : 0);
  std::size_t chunk = scratch.size() / bps;
  if (chunk > shape.max_transfer_blocks)
    chunk = shape.max_transfer_blocks;
  std::memset(scratch.data(), 0, chunk * bps);
  for (std::uint64_t at = 1; at < zero_end;) {
    const std::size_t n = zero_end - at < chunk ? static_cast<std::size_t>(zero_end - at) : chunk;
    vtr::lease w = vtr::lease::borrow(scratch.first(n * bps));
    w.commit(static_cast<std::uint32_t>(n * bps));
    auto r = co_await dev.write_blocks(at, std::move(w));
    if (!r.status)
      co_return std::unexpected(error::io);
    at += n;
  }
  // The FATs' first sector: the reserved entries (and FAT32's root cluster).
  std::memset(s, 0, bps);
  if (l.type == fat_type::fat12) {
    s[0] = std::byte{l.media};
    s[1] = std::byte{0xff};
    s[2] = std::byte{0xff};
  } else if (l.type == fat_type::fat16) {
    store_le16(s, static_cast<std::uint16_t>(0xff00 | l.media));
    store_le16(s + 2, 0xffff); // end of chain, clean, no hard error
  } else {
    store_le32(s, 0x0fffff00u | l.media);
    store_le32(s + 4, 0x0fffffffu);
    store_le32(s + 8, 0x0fffffffu); // the root directory's one cluster
  }
  for (std::uint8_t k = 0; k < l.num_fats; ++k) {
    vtr::lease w = vtr::lease::borrow(scratch.first(bps));
    w.commit(bps);
    auto r = co_await dev.write_blocks(l.reserved + std::uint64_t{k} * l.fat_sectors, std::move(w));
    if (!r.status)
      co_return std::unexpected(error::io);
  }
  // A volume label entry in the root directory.
  // No strncmp: the freestanding runtimes do not provide it.
  const bool no_name = std::string_view(o.label).substr(0, 8) == std::string_view("NO NAME");
  if (!no_name && o.label[0] != 0) {
    std::memset(s, 0, bps);
    std::memset(s, ' ', 11);
    for (int i = 0; i < 11 && o.label[i]; ++i)
      s[i] = std::byte{static_cast<std::uint8_t>(o.label[i])};
    s[11] = std::byte{attr::volume_id};
    vtr::lease w = vtr::lease::borrow(scratch.first(bps));
    w.commit(bps);
    auto r = co_await dev.write_blocks(
        l.type == fat_type::fat32 ? l.cluster_sector(2) : l.root_start, std::move(w));
    if (!r.status)
      co_return std::unexpected(error::io);
  }
  if (l.type == fat_type::fat32) {
    // FSInfo at 1 and its backup at 7: every cluster but the root's free, the next after it.
    std::memset(s, 0, bps);
    store_le32(s, 0x41615252);
    store_le32(s + 484, 0x61417272);
    store_le32(s + 488, l.cluster_count - 1);
    store_le32(s + 492, 3);
    store_le32(s + 508, 0xaa550000);
    for (std::uint64_t lba : {std::uint64_t{1}, std::uint64_t{7}}) {
      vtr::lease w = vtr::lease::borrow(scratch.first(bps));
      w.commit(bps);
      auto r = co_await dev.write_blocks(lba, std::move(w));
      if (!r.status)
        co_return std::unexpected(error::io);
    }
  }
  detail::boot_sector(s, l, o);
  if (l.type == fat_type::fat32) { // its backup
    vtr::lease w = vtr::lease::borrow(scratch.first(bps));
    w.commit(bps);
    auto r = co_await dev.write_blocks(6, std::move(w));
    if (!r.status)
      co_return std::unexpected(error::io);
  }
  // The boot sector last, and its signature after everything else is durable: a torn write of
  // it changes only those two bytes, so a format cut short leaves no volume that looks valid.
  s[510] = s[511] = std::byte{0};
  if (auto done = co_await detail::write_flushed(dev, 0, scratch.first(bps)); !done)
    co_return std::unexpected(done.error());
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
  if (auto done = co_await detail::write_flushed(dev, 0, scratch.first(bps)); !done)
    co_return std::unexpected(done.error());
  co_return l;
}

} // namespace vtr::fat
