// The marks of systems that this project has no file system for (decision 0267): Linux's, BSD's
// and Apple's file systems, the members of a RAID, LVM, ZFS, swap space, an encrypted stick of
// Windows. Several of them leave the first block of a disk as it was, so an old volume can still
// seem to begin there, and would be taken for what the disk holds.
//
//   const auto mark = co_await partition::find_foreign_mark(disk, scratch);
//   if (mark && *mark)
//     // somebody else's, whatever the first block says
//
// No mark is no proof: this is a list of common systems, and who is not in it is not found. The
// controllers' own RAIDs, but for Intel's and DDF, and the systems of the nineties are left out.
// find_data.hpp is for a disk that is said to be blank, and needs no list.
//
// The places are those of each system's own description of its format, and the ones that Linux's
// libblkid looks at.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/partition/look.hpp>
#include <vtr/partition/partition.hpp>

namespace vtr::partition {

// Where one is, in bytes from the beginning of the disk or the partition.
struct foreign_mark {
  std::uint64_t at = 0;
  std::uint32_t size = 0;
};

namespace detail {

// What a place is counted from.
enum class mark_base : std::uint8_t {
  begin,
  end,       // so many bytes before the end
  raid_1_0,  // md's superblock 1.0: 8 KiB before the end, at a multiple of 4 KiB
  raid_0_90, // md's superblock 0.90: the last 64 KiB that begin at a multiple of 64 KiB
  zfs,       // the last multiple of 256 KiB, and so many bytes before it
  pages,     // the last multiple of 4 KiB, and so many bytes before it
};
struct mark_kind {
  mark_base base;
  std::uint32_t offset;
  std::string_view bytes;
};

// The end of a ZFS label's list of names: the checksum's magic, 40 bytes before 128 KiB of each of
// the four labels of 256 KiB (OpenZFS, vdev_impl.h and zio_checksum.h).
inline constexpr std::uint32_t zfs_label = 256 * 1024, zfs_magic = 128 * 1024 - 40;
inline constexpr std::string_view zfs_little{"\x11\x7a\x0c\xb1\x7a\xda\x10\x02", 8},
    zfs_big{"\x02\x10\xda\x7a\xb1\x0c\x7a\x11", 8};
// Linux's md, linux/raid/md_p.h; version 0.90 is in the machine's own byte order.
inline constexpr std::string_view raid_little{"\xfc\x4e\x2b\xa9", 4},
    raid_big{"\xa9\x2b\x4e\xfc", 4};
inline constexpr std::uint32_t ext_magic = 1024 + 56;
// nilfs2's two superblocks (linux/nilfs2_ondisk.h): the revision 2.0, and then 3434h. The magic
// alone would be two letters of a text.
inline constexpr std::string_view nilfs{"\2\0\0\0\0\0\x34\x34", 8};
// "Stratis Software Design", the static header: in the sectors 1 and 9, behind a sum of 4 bytes.
inline constexpr std::string_view stratis{"!Stra0tis\x86\xff\x02^\x41rh", 16};

// In the order of their places, so that most blocks are read once.
inline constexpr auto mark_kinds = std::to_array<mark_kind>({
    {mark_base::begin, 0, raid_little}, // md 1.1
    {mark_base::begin, 0, {"LABELONE", 8}},
    // BitLocker To Go: a small FAT volume for other systems stands before the encrypted one.
    {mark_base::begin,
     424,
     {"\x3b\xd6\x67\x49\x29\x2e\xd8\x4a\x83\x99\xf6\xa3\x39\xe3\xd0\x01", 16}},
    {mark_base::begin, 512, {"LABELONE", 8}}, // LVM2 looks at the first four sectors
    {mark_base::begin, 512 + 4, stratis},
    {mark_base::begin, 1024, {"LABELONE", 8}},
    {mark_base::begin, 1024, {"\x10\x20\xf5\xf2", 4}}, // F2FS
    {mark_base::begin, 1024, {"H+\0\4", 4}},           // HFS+
    {mark_base::begin, 1024, {"HX\0\5", 4}},
    {mark_base::begin, 1024, nilfs},
    {mark_base::begin, 1024, {"OCFSV2", 6}},        // block 2, of 512 to 4096 bytes (ocfs2_fs.h)
    {mark_base::begin, ext_magic, {"\x53\xef", 2}}, // ext2, ext3 and ext4: see has_mark()
    {mark_base::begin, 1536, {"LABELONE", 8}},
    {mark_base::begin, 2048, {"OCFSV2", 6}},
    {mark_base::begin, 4096 - 10, {"SWAPSPACE2", 10}},
    {mark_base::begin, 4096 - 10, {"S1SUSPEND", 9}},
    {mark_base::begin, 4096, raid_little}, // md 1.2
    {mark_base::begin, 4096, {"OCFSV2", 6}},
    {mark_base::begin, 4096 + 24, {"\xc6\x85\x73\xf6\x4e\x1a\x45\xca", 8}}, // bcache
    {mark_base::begin, 4096 + 24, {"\xc6\x85\x73\xf6\x66\xce\x90\xa9", 8}}, // bcachefs
    {mark_base::begin, 9 * 512 + 4, stratis},
    {mark_base::begin, 8192, {"OCFSV2", 6}},
    {mark_base::begin, 8192 + 1372, {"\x54\x19\x01\x00", 4}}, // UFS1
    {mark_base::begin, 16384 - 10, {"SWAPSPACE2", 10}},       // with pages of 16 KiB
    {mark_base::begin, 32768, {"JFS1", 4}},
    {mark_base::begin, 32769, {"CD001", 5}}, // ISO 9660
    {mark_base::begin, 32769, {"BEA01", 5}}, // UDF
    {mark_base::begin, 65536 - 10, {"SWAPSPACE2", 10}},
    {mark_base::begin, 65536, {"\x01\x16\x19\x70", 4}}, // GFS2 (gfs2_ondisk.h, GFS2_SB_ADDR)
    {mark_base::begin, 65536, {"ReIsEr4", 7}},
    {mark_base::begin, 65536 + 52, {"ReIsEr", 6}},
    {mark_base::begin, 65536 + 64, {"_BHRfS_M", 8}},           // btrfs
    {mark_base::begin, 65536 + 1372, {"\x19\x01\x54\x19", 4}}, // UFS2
    {mark_base::begin, zfs_magic, zfs_little},
    {mark_base::begin, zfs_magic, zfs_big},
    {mark_base::begin, zfs_label + zfs_magic, zfs_little},
    {mark_base::begin, zfs_label + zfs_magic, zfs_big},
    {mark_base::zfs, 2 * zfs_label - zfs_magic, zfs_little},
    {mark_base::zfs, 2 * zfs_label - zfs_magic, zfs_big},
    {mark_base::zfs, zfs_label - zfs_magic, zfs_little},
    {mark_base::zfs, zfs_label - zfs_magic, zfs_big},
    {mark_base::raid_0_90, 0, raid_little},
    {mark_base::raid_0_90, 0, raid_big},
    {mark_base::raid_1_0, 0, raid_little},
    {mark_base::pages, 4096, nilfs},
    // GELI, mirrors and the others of FreeBSD's GEOM have their name at the start of the disk's
    // last sector (sys/geom/eli/g_eli.h, sys/geom/mirror/g_mirror.h), here one of 4096 bytes.
    {mark_base::pages, 4096, {"GEOM::", 6}},
    {mark_base::pages, 4096 - 60, {"\x83\x74\x02\x6b", 4}},   // DRBD 8, inside the disk
    {mark_base::pages, 4096 - 60, {"\x83\x74\x02\x6c", 4}},   // 8.4 in use
    {mark_base::pages, 4096 - 60, {"\x83\x74\x02\x6d", 4}},   // 9
    {mark_base::end, 1024, {"Intel Raid ISM Cfg Sig. ", 24}}, // Intel's RAID
    {mark_base::end, 512, {"\xde\x11\xde\x11", 4}},           // SNIA's DDF, of many controllers
    {mark_base::end, 512, {"\x11\xde\x11\xde", 4}},           // in the other byte order
    {mark_base::end, 512, {"GEOM::", 6}},
});

// Where the mark of this number would be on a disk of so many bytes, or nothing.
constexpr std::optional<foreign_mark> mark_place(std::size_t number, std::uint64_t bytes) noexcept {
  const mark_kind& kind = mark_kinds[number];
  const auto size = static_cast<std::uint32_t>(kind.bytes.size());
  std::uint64_t base = 0, at = kind.offset;
  switch (kind.base) {
  case mark_base::begin:
    break;
  case mark_base::end:
    base = bytes;
    break;
  case mark_base::zfs:
    base = bytes / zfs_label * zfs_label;
    break;
  case mark_base::pages:
    base = bytes / 4096 * 4096;
    break;
  case mark_base::raid_1_0:
    base = bytes / 512 * 512;
    at = 8192;
    break;
  case mark_base::raid_0_90:
    base = bytes / 65536 * 65536;
    at = 65536;
    break;
  }
  if (kind.base != mark_base::begin) {
    if (base < at)
      return std::nullopt;
    at = base - at;
    if (kind.base == mark_base::raid_1_0)
      at = at / 4096 * 4096;
  }
  if (at > bytes || size > bytes - at)
    return std::nullopt;
  return foreign_mark{.at = at, .size = size};
}

// Whether it is there. `block` holds the place, at `offset`; no mark lies across a multiple of 512.
constexpr bool has_mark(std::size_t number, std::span<const std::byte> block,
                        std::size_t offset) noexcept {
  const mark_kind& kind = mark_kinds[number];
  if (!std::ranges::equal(block.subspan(offset, kind.bytes.size()), kind.bytes, {}, {},
                          [](char c) { return static_cast<std::byte>(c); }))
    return false;
  // Two bytes are few, and in a small FAT16 volume the table of its files lies there: also the size
  // of ext's blocks and its version have to be possible.
  return kind.offset != ext_magic ||
         (load_le32(block.data() + offset - 32) <= 6 && load_le32(block.data() + offset + 20) <= 1);
}

} // namespace detail

// The question of find_foreign_mark(), for look(), on a disk of that shape.
class search_for_mark final : public search {
public:
  explicit search_for_mark(const io::block_geometry& shape) noexcept
      : size_(shape.block_size), bytes_(shape.block_count * shape.block_size) {}

  // The first mark that is there. That there is none is known only when the look has ended well.
  [[nodiscard]] const std::optional<foreign_mark>& found() const noexcept { return found_; }

  wanted_blocks next(std::span<std::byte> read) noexcept override {
    for (; number_ < detail::mark_kinds.size(); ++number_) {
      const auto place = detail::mark_place(number_, bytes_);
      if (!place)
        continue;
      const std::uint64_t block = place->at / size_;
      if (read.empty() || block != held_) {
        held_ = block;
        return {.first = block, .count = 1};
      }
      if (detail::has_mark(number_, read, static_cast<std::size_t>(place->at % size_))) {
        found_ = place;
        break;
      }
    }
    return {};
  }

private:
  std::uint64_t size_, bytes_; // of a block, and of the disk
  std::uint64_t held_ = 0;     // the block that was asked for last
  std::size_t number_ = 0;     // of the mark that is looked for
  std::optional<foreign_mark> found_;
};

// The first of these marks that is on the disk; nothing when it has none. It reads one block at
// each place, 28 at most. `scratch`: a lease whose capacity holds at least one block; it
// comes back through the reference, emptied.
//
// An error::io when a read failed, and then nothing is known. error::too_short when `scratch` holds
// no block. A disk whose failed reads throw throws here too.
template <io::block_device D>
[[gnu::noinline]] task<std::expected<std::optional<foreign_mark>, error>>
find_foreign_mark(D& disk, vtr::lease& scratch) {
  search_for_mark marks(disk.geometry());
  const auto looked = co_await look(disk, scratch, marks);
  if (!looked)
    co_return std::unexpected(looked.error());
  co_return marks.found();
}

} // namespace vtr::partition
