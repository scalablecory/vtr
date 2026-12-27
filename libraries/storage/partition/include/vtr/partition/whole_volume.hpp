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
#include <vtr/partition/look.hpp>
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

// The volume that seems to begin with this block, as volume_in() says it. It gets the 55AAh if it
// has none, as in first_block_says().
constexpr std::optional<contents> volume_named_by(std::span<std::byte> block) noexcept {
  block[510] = std::byte{0x55};
  block[511] = std::byte{0xaa};
  return volume_in(block);
}

// What has to be where on a disk of so many bytes, by a FAT volume's block 0 (volume_named_by());
// nothing when its parts do not fit.
constexpr std::optional<volume_proof> fat_proof(std::span<const std::byte> s,
                                                std::uint64_t disk_bytes) noexcept {
  const std::uint64_t sector = load_le16(s.data() + 11);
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
constexpr bool names_exfat_volume(std::span<std::byte> s, std::uint64_t sector,
                                  std::uint64_t disk_bytes) noexcept {
  return volume_named_by(s) == contents::exfat &&
         std::to_integer<unsigned>(s[108]) == static_cast<unsigned>(std::countr_zero(sector)) &&
         load_le64(s.data() + 72) <= disk_bytes / sector;
}

} // namespace detail

// The question of is_whole_volume(), for look(). `what`: what first_block_says() (identify.hpp) has
// said of block 0 of a disk of that shape.
class search_for_volume final : public search {
public:
  search_for_volume(const io::block_geometry& shape, contents what) noexcept
      : size_(shape.block_size), bytes_(shape.block_count * shape.block_size), what_(what) {}

  // Whether it is there. False until the whole of the look has ended well.
  [[nodiscard]] bool is_whole() const noexcept { return is_whole_; }

  wanted_blocks next(std::span<std::byte> read) noexcept override {
    if (read.empty())
      return is_volume(what_) ? block_at(0) : wanted_blocks{};
    if (is_proving_)
      return judge_proof(read);
    if (sector_ != 0)
      return judge_region(read);
    // Another card's block 0 than the one that was judged can be here, with any fields.
    if (what_ != contents::exfat && detail::volume_named_by(read) != what_)
      return {};
    if (what_ != contents::exfat)
      return prove(what_ == contents::fat ? detail::fat_proof(read, bytes_)
                                          : detail::ntfs_proof(read, bytes_));
    // A format that was cut off can have left only the name there, and its sectors are blocks.
    const auto shift = std::to_integer<unsigned>(read[108]);
    sector_ = shift >= 9 && shift <= 12 ? 1u << shift : size_;
    // The second region says nothing of a table that was written into block 0 since.
    regions_end_ = detail::has_entry(read) ? sector_ : 24 * sector_;
    return begin_region(0);
  }

private:
  wanted_blocks block_at(std::uint64_t at) const noexcept {
    return {.first = at / size_, .count = 1};
  }

  // Begins the exFAT volume's boot region, of 12 sectors, that lies at the byte `region`. When no
  // region may begin there, or it would not fit on the disk, there is no volume.
  wanted_blocks begin_region(std::uint64_t region) noexcept {
    if (region >= regions_end_ || bytes_ < region + 12 * sector_)
      return {};
    region_ = region;
    at_ = 0;
    sum_ = 0;
    return block_at(region);
  }

  // Takes the next block of a boot region. The region is not whole when its sum is wrong, or when
  // the FAT would lie in the boot regions or behind the disk: then the next one is tried.
  wanted_blocks judge_region(std::span<std::byte> read) noexcept {
    const auto here = read.subspan(static_cast<std::size_t>((region_ + at_) % size_));
    const std::uint64_t left = 11 * sector_ - at_; // of what the sum is over
    bool is_sound = true;
    if (at_ == 0) {
      fat_ = load_le32(here.data() + 80) * sector_;
      is_sound = detail::names_exfat_volume(here, sector_, bytes_) && fat_ >= 24 * sector_ &&
                 fat_ < bytes_;
    }
    if (is_sound) {
      const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left, here.size()));
      sum_ = detail::add_boot_bytes(sum_, here.first(count), at_);
      at_ += here.size();
      if (left >= here.size())
        return block_at(region_ + at_);
      if (load_le32(here.data() + left) == sum_)
        return prove(detail::exfat_proof(fat_));
    }
    return begin_region(region_ + 12 * sector_);
  }

  wanted_blocks prove(const std::optional<detail::volume_proof>& wanted) noexcept {
    if (!wanted)
      return {};
    is_proving_ = true;
    proof_ = *wanted;
    return block_at(proof_.at);
  }

  wanted_blocks judge_proof(std::span<const std::byte> read) noexcept {
    const auto there = read.subspan(static_cast<std::size_t>(proof_.at % size_));
    if (!std::ranges::equal(there.first(proof_.size), std::span(proof_.bytes).first(proof_.size)))
      return {};
    if (std::exchange(proof_.at, proof_.also) != proof_.also)
      return block_at(proof_.at);
    is_whole_ = true;
    return {};
  }

  std::uint64_t size_, bytes_; // of a block, and of the disk
  // Once block 0 has named an exFAT volume: the size of its sectors, the end of the places where a
  // boot region may begin, the region that is read, how much of it was, its FAT, and its sum.
  std::uint64_t sector_ = 0, regions_end_ = 0, region_ = 0, at_ = 0, fat_ = 0;
  std::uint32_t sum_ = 0;
  contents what_;
  bool is_proving_ = false; // proof_ is known, and one of its places is read
  bool is_whole_ = false;
  detail::volume_proof proof_{};
};

// See the top of this file. `what`: what first_block_says() (identify.hpp) has said of block 0;
// false when that is no volume. `scratch`: a lease whose capacity holds at least one block; it
// comes back through the reference, emptied.
//
// An error::io when a read failed, and then nothing is known. error::too_short when `scratch` holds
// no block. A disk whose failed reads throw throws here too.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<bool, error>> is_whole_volume(D& disk, vtr::lease& scratch,
                                                                   contents what) {
  search_for_volume volume(disk.geometry(), what);
  const auto looked = co_await look(disk, scratch, volume);
  if (!looked)
    co_return std::unexpected(looked.error());
  co_return volume.is_whole();
}

} // namespace vtr::partition
