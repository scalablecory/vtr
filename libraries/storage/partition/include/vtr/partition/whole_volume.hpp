// Whether the FAT, exFAT or NTFS volume that seems to begin in block 0 is really there (decision
// 0267). A disk that was given to another system can keep the old first block for years, so that
// block alone proves nothing: it has to agree with what the volume keeps elsewhere.
//
//   FAT    its parts fit into the disk, and its tables begin with the medium's byte, both of them
//   exFAT  the checksum of one of its two boot regions, its size fits into the disk, and its FAT
//          begins with the medium's entry and the one behind it
//   NTFS   its size fits into the disk, and the first record of $MFT is where block 0 says
//
// A table of partitions that was written into block 0 leaves the volume's fields in front of it and
// all that is behind it. So with an entry of a table there (detail::has_entry()) exFAT's first boot
// region has to be sound, whose checksum covers block 0, and NTFS, which has no such sum, is not
// taken when the partition would begin on the disk. FAT is a table then for first_block_says().
//
// So it says nothing about the files: a volume can be whole here and still need a repair, and one
// that a repair would bring back may not be whole here. It reads three blocks at most for FAT and
// NTFS, and 26 sectors at most for exFAT. It writes nothing.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

namespace detail {

// Bytes that have to be at one place of a volume, or at two, outside of its first block's fields.
struct volume_proof {
  std::uint64_t at = 0;   // in bytes
  std::uint64_t also = 0; // the same as `at` when there is no second place
  std::array<std::byte, 8> bytes{};
  std::uint32_t size = 0;
};

// What has to be where on a disk of so many bytes, by a FAT volume's block 0; nothing when its
// parts do not fit.
constexpr std::optional<volume_proof> fat_proof(std::span<const std::byte> s,
                                                std::uint64_t disk_bytes) noexcept {
  const std::uint64_t sector = load_le16(s.data() + 11); // is_volume_boot_record() has seen it
  const std::uint64_t reserved = load_le16(s.data() + 14);
  const std::uint64_t fats = std::to_integer<std::uint8_t>(s[16]);
  const std::uint64_t root = (load_le16(s.data() + 17) * std::uint64_t{32} + sector - 1) / sector;
  const std::uint32_t total_16 = load_le16(s.data() + 19), fat_16 = load_le16(s.data() + 22);
  const std::uint64_t total = total_16 != 0 ? total_16 : load_le32(s.data() + 32);
  const std::uint64_t each = fat_16 != 0 ? fat_16 : load_le32(s.data() + 36);
  if (each == 0 || total * sector > disk_bytes || reserved + fats * each + root >= total)
    return std::nullopt;
  return volume_proof{.at = reserved * sector,
                      .also = (reserved + (fats > 1 ? each : 0)) * sector,
                      .bytes = {s[21], std::byte{0xff}},
                      .size = 2};
}

// The same by an NTFS volume's.
constexpr std::optional<volume_proof> ntfs_proof(std::span<const std::byte> s,
                                                 std::uint64_t disk_bytes) noexcept {
  const std::uint64_t sector = load_le16(s.data() + 11);
  const unsigned code = std::to_integer<unsigned>(s[13]); // over 80h: a power of two, negated
  const std::uint64_t each = code <= 0x80   ? code
                             : code >= 0xf4 ? std::uint64_t{1} << (256 - code)
                                            : 0;
  const std::uint64_t total = load_le64(s.data() + 40), mft = load_le64(s.data() + 48);
  if (sector < 256 || sector > 4096 || !std::has_single_bit(sector) || !std::has_single_bit(each) ||
      total > disk_bytes / sector || mft == 0 || mft >= total / each || has_entry(s, disk_bytes))
    return std::nullopt;
  const std::uint64_t at = mft * each * sector;
  return volume_proof{.at = at,
                      .also = at,
                      .bytes = {std::byte{'F'}, std::byte{'I'}, std::byte{'L'}, std::byte{'E'}},
                      .size = 4};
}

// The first two entries of an exFAT volume's FAT (its specification, section 4.1): FFFFFFF8h for
// the medium, and FFFFFFFFh.
constexpr volume_proof exfat_proof(std::uint64_t fat) noexcept {
  volume_proof proof{.at = fat, .also = fat, .size = 8};
  proof.bytes.fill(std::byte{0xff});
  proof.bytes[0] = std::byte{0xf8};
  return proof;
}

// The sum over an exFAT volume's boot region (its specification, section 3.4), byte by byte. Two
// fields that change while it is used are left out, and 55AAh counts as there: begin_format() takes
// it away first.
constexpr std::uint32_t add_boot_bytes(std::uint32_t sum, std::span<const std::byte> bytes,
                                       std::uint64_t from) noexcept {
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    const std::uint64_t at = from + i;
    if (at == 106 || at == 107 || at == 112)
      continue;
    const std::uint32_t value = at == 510   ? 0x55
                                : at == 511 ? 0xaa
                                            : std::to_integer<std::uint32_t>(bytes[i]);
    sum = std::rotr(sum, 1) + value;
  }
  return sum;
}

// Whether the first 512 bytes of a boot region name an exFAT volume of such sectors that fits.
constexpr bool names_exfat_volume(std::span<const std::byte> s, std::uint64_t sector,
                                  std::uint64_t disk_bytes) noexcept {
  std::array<std::byte, 512> whole{};
  std::ranges::copy(s.first(512), whole.begin());
  whole[510] = std::byte{0x55};
  whole[511] = std::byte{0xaa};
  return volume_in(whole) == contents::exfat &&
         std::to_integer<unsigned>(s[108]) == static_cast<unsigned>(std::countr_zero(sector)) &&
         load_le64(s.data() + 72) <= disk_bytes / sector;
}

// The byte where the volume's FAT begins, by the boot region of 12 sectors that begins at the byte
// `begin`; 0 when that region is not whole, or when the FAT would lie in the boot regions or behind
// the disk.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<std::uint64_t, error>>
fat_by_region(D& disk, vtr::lease& scratch, std::uint64_t begin, std::uint64_t sector) {
  const io::block_geometry shape = disk.geometry();
  const std::uint64_t size = shape.block_size, bytes = shape.block_count * size;
  const std::uint64_t summed = 11 * sector;
  if (bytes < begin + 12 * sector)
    co_return 0;
  std::uint64_t fat = 0;
  std::uint32_t sum = 0;
  for (std::uint64_t at = 0;;) { // in the region
    scratch.clear();
    auto got = co_await disk.read_blocks((begin + at) / size, 1, std::move(scratch));
    scratch = std::move(got.buffer);
    if (!got.status || scratch.bytes().size() != size)
      co_return std::unexpected(error::io);
    const auto here = scratch.bytes().subspan(static_cast<std::size_t>((begin + at) % size));
    if (at == 0) {
      fat = load_le32(here.data() + 80) * sector;
      if (!names_exfat_volume(here, sector, bytes) || fat < 24 * sector || fat >= bytes)
        co_return 0;
    }
    const std::uint64_t left = summed - at;
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left, here.size()));
    sum = add_boot_bytes(sum, here.first(count), at);
    if (left < here.size())
      co_return load_le32(here.data() + left) == sum ? fat : 0;
    at += here.size();
  }
}

} // namespace detail

// See the top of this file. `what`: what first_block_says() (identify.hpp) has said of block 0;
// false when that is no volume. `scratch`: a lease whose capacity holds at least one block; it
// comes back through the reference, emptied.
//
// An error::io when a read failed, and then nothing is known. error::too_short when `scratch` holds
// no block. A disk whose failed reads throw throws here too.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<bool, error>> is_whole_volume(D& disk, vtr::lease& scratch,
                                                                   contents what) {
  const io::block_geometry shape = disk.geometry();
  if (scratch.capacity() < shape.block_size)
    co_return std::unexpected(error::too_short);
  if (!is_volume(what))
    co_return false;
  const std::uint64_t bytes = shape.block_count * shape.block_size;
  detail::volume_proof proof{}; // until its size is known, the block 0 that says where it is
  for (bool looked = false;; looked = true) {
    scratch.clear();
    auto got = co_await disk.read_blocks(proof.at / shape.block_size, 1, std::move(scratch));
    scratch = std::move(got.buffer);
    if (!got.status || scratch.bytes().size() != shape.block_size) {
      scratch.clear();
      co_return std::unexpected(error::io);
    }
    const std::span<const std::byte> block = scratch.bytes();
    if (looked) {
      const auto there = block.subspan(static_cast<std::size_t>(proof.at % shape.block_size));
      const bool is_there =
          std::ranges::equal(there.first(proof.size), std::span(proof.bytes).first(proof.size));
      if (is_there && std::exchange(proof.at, proof.also) != proof.also)
        continue;
      scratch.clear();
      co_return is_there;
    }
    std::optional<detail::volume_proof> wanted;
    if (what == contents::exfat) {
      // A format that was cut off can have left only the name there, and its sectors are blocks.
      const auto shift = std::to_integer<unsigned>(block[108]);
      const std::uint64_t sector = shift >= 9 && shift <= 12 ? 1u << shift : shape.block_size;
      // The second region says nothing of a table that was written into block 0 since.
      const std::uint64_t end = detail::has_entry(block) ? sector : 24 * sector;
      for (std::uint64_t begin = 0; begin < end && !wanted; begin += 12 * sector) {
        const auto fat = co_await detail::fat_by_region(disk, scratch, begin, sector);
        if (!fat) {
          scratch.clear();
          co_return std::unexpected(fat.error());
        }
        if (*fat != 0)
          wanted = detail::exfat_proof(*fat);
      }
    } else {
      wanted = what == contents::fat ? detail::fat_proof(block, bytes)
                                     : detail::ntfs_proof(block, bytes);
    }
    if (!wanted) {
      scratch.clear();
      co_return false;
    }
    proof = *wanted;
  }
}

} // namespace vtr::partition
