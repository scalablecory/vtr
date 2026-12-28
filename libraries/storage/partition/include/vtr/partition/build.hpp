// Writing partition tables into a disk image in memory: a GPT (protective MBR, primary
// header and entry array, backup entry array and header, CRCs) or an MBR. For tests,
// image tools and installers that hold the disk's first and last blocks in memory.
//
// Onto a disk that holds something, in this order: zeros over block 0, then a flush, so that
// a power cut leaves no part of the old and the new in one; a GPT's blocks at the end of the
// disk; those from block 1 on; a flush; block 0; a flush.
#pragma once

#include <cstring>
#include <span>
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

struct gpt_spec {
  guid type{}, unique{};
  std::uint64_t first = 0, last = 0, attributes = 0;
  const char* name = ""; // ASCII, up to 36 characters
};

// The usable range a GPT with `entry_count` 128-byte entries leaves on a disk of `blocks`
// blocks of `block_size` bytes.
struct gpt_layout {
  std::uint64_t array_blocks, first_usable, last_usable;
};
constexpr gpt_layout layout_for(std::uint64_t blocks, std::uint32_t block_size,
                                std::uint32_t entry_count = 128) noexcept {
  const std::uint64_t array_blocks =
      (std::uint64_t{entry_count} * 128 + block_size - 1) / block_size;
  return {array_blocks, 2 + array_blocks, blocks - 2 - array_blocks};
}

namespace detail {
inline void put_guid(std::byte* p, const guid& g) noexcept {
  for (int i = 0; i < 16; ++i)
    p[i] = std::byte{g.bytes[i]};
}
inline void put_header(std::byte* p, std::uint64_t my, std::uint64_t alt, const gpt_layout& l,
                       const guid& disk, std::uint64_t entries_lba, std::uint32_t count,
                       std::uint32_t array_crc) noexcept {
  std::memcpy(p, "EFI PART", 8);
  store_le32(p + 8, 0x00010000);
  store_le32(p + 12, 92);
  store_le32(p + 16, 0);
  store_le32(p + 20, 0);
  store_le64(p + 24, my);
  store_le64(p + 32, alt);
  store_le64(p + 40, l.first_usable);
  store_le64(p + 48, l.last_usable);
  put_guid(p + 56, disk);
  store_le64(p + 72, entries_lba);
  store_le32(p + 80, count);
  store_le32(p + 84, 128);
  store_le32(p + 88, array_crc);
  store_le32(p + 16, crc32(std::span<const std::byte>(p, 92)));
}
// Whether each partition has a type and lies in the usable range, and no two share a block.
inline bool parts_fit(std::span<const gpt_spec> parts, const gpt_layout& layout) noexcept {
  for (std::size_t i = 0; i < parts.size(); ++i) {
    const gpt_spec& part = parts[i];
    if (part.type.is_zero() || part.first > part.last || part.first < layout.first_usable ||
        part.last > layout.last_usable)
      return false;
    for (const gpt_spec& other : parts.first(i))
      if (part.first <= other.last && other.first <= part.last)
        return false;
  }
  return true;
}
// The same for the entries of an MBR, by parse_mbr()'s rules.
inline bool entries_fit(std::span<const mbr_entry> entries, std::uint64_t disk_blocks) noexcept {
  if (entries.size() > 4)
    return false;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const mbr_entry& entry = entries[i];
    if (!entry.used() || (entry.status != 0 && entry.status != 0x80) || entry.first == 0 ||
        (entry.type != 0xee && std::uint64_t{entry.first} + entry.count > disk_blocks))
      return false;
    for (const mbr_entry& other : entries.first(i))
      if (overlap(entry.first, entry.count, other.first, other.count))
        return false;
  }
  return true;
}
} // namespace detail

// Writes a whole GPT into `image` (image.size() / block_size blocks). False, with nothing
// written, if the image is too small, there are more partitions than entries, or a partition
// has a type of zeros (a reader takes it for an unused entry), ends before it starts, leaves
// the usable range (layout_for) or overlaps another.
[[nodiscard]] inline bool build_gpt(std::span<std::byte> image, std::uint32_t block_size,
                                    const guid& disk, std::span<const gpt_spec> parts,
                                    std::uint32_t entry_count = 128) noexcept {
  const std::uint64_t blocks = image.size() / block_size;
  const gpt_layout l = layout_for(blocks, block_size, entry_count);
  if (blocks < 2 * l.array_blocks + 4 || parts.size() > entry_count || !detail::parts_fit(parts, l))
    return false;
  const std::size_t array_bytes = std::size_t{entry_count} * 128;
  // The entry array, primary copy.
  std::byte* primary = image.data() + 2 * std::size_t{block_size};
  const auto whole_blocks = static_cast<std::size_t>(l.array_blocks * block_size); // of `image`
  std::memset(primary, 0, whole_blocks);
  for (std::size_t i = 0; i < parts.size(); ++i) {
    std::byte* e = primary + 128 * i;
    detail::put_guid(e, parts[i].type);
    detail::put_guid(e + 16, parts[i].unique);
    store_le64(e + 32, parts[i].first);
    store_le64(e + 40, parts[i].last);
    store_le64(e + 48, parts[i].attributes);
    for (int k = 0; k < 36 && parts[i].name[k]; ++k)
      store_le16(e + 56 + 2 * k, static_cast<std::uint16_t>(parts[i].name[k]));
  }
  const std::uint32_t array_crc = crc32(std::span<const std::byte>(primary, array_bytes));
  // The backup array just before the backup header (the disk's last block).
  const std::uint64_t backup_array = blocks - 1 - l.array_blocks;
  std::memcpy(image.data() + static_cast<std::size_t>(backup_array * block_size), primary,
              whole_blocks);
  // Protective MBR.
  std::byte* m = image.data();
  std::memset(m, 0, block_size);
  m[mbr_entry_offset + 4] = std::byte{0xee};
  store_le32(m + mbr_entry_offset + 8, 1);
  store_le32(m + mbr_entry_offset + 12,
             blocks - 1 > 0xffffffffu ? 0xffffffffu : static_cast<std::uint32_t>(blocks - 1));
  m[510] = std::byte{0x55};
  m[511] = std::byte{0xaa};
  std::byte* h1 = image.data() + block_size;
  std::byte* h2 = image.data() + static_cast<std::size_t>((blocks - 1) * block_size);
  std::memset(h1, 0, block_size);
  std::memset(h2, 0, block_size);
  detail::put_header(h1, 1, blocks - 1, l, disk, 2, entry_count, array_crc);
  detail::put_header(h2, blocks - 1, 1, l, disk, backup_array, entry_count, array_crc);
  return true;
}

// Writes an MBR with up to four entries into `sector` (512 bytes), keeping its first 440
// bytes (boot code), unless it is the boot sector of a FAT, exFAT or NTFS volume: those bytes
// then describe the volume, which would go on being found beside the table, and are cleared.
//
// False, with nothing written, for what parse_mbr() would refuse or not see: more than four
// entries, a sector of under 512 bytes, or an entry without a type or a length, with a status that
// is neither 0 nor 0x80, that begins in block 0, ends outside the disk, or overlaps another. The
// table does not say how large the disk is: without `disk_blocks` only the 2^32 blocks count that
// an MBR can name. An entry of type 0xEE makes the disk one with a GPT, and may be longer.
[[nodiscard]] inline bool build_mbr(std::span<std::byte> sector, std::span<const mbr_entry> entries,
                                    std::uint32_t disk_signature,
                                    std::uint64_t disk_blocks = std::uint64_t{1} << 32) noexcept {
  if (sector.size() < 512 || !detail::entries_fit(entries, disk_blocks))
    return false;
  if (is_volume_boot_record(sector))
    std::memset(sector.data(), 0, 440);
  store_le32(sector.data() + 440, disk_signature);
  std::memset(sector.data() + 444, 0, 66);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    std::byte* e = sector.data() + mbr_entry_offset + 16 * i;
    e[0] = std::byte{entries[i].status};
    e[4] = std::byte{entries[i].type};
    store_le32(e + 8, entries[i].first);
    store_le32(e + 12, entries[i].count);
  }
  sector[510] = std::byte{0x55};
  sector[511] = std::byte{0xaa};
  return true;
}

} // namespace vtr::partition
