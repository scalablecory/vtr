// partition: is_whole_volume(), whether the volume of which block 0 speaks is really there, and
// find_foreign_mark(), whether another system has written its mark. The places are typed here from
// each system's own description, and not taken from the library's list.
#include "sparse_disk.hpp"

#include <algorithm>
#include <bit>
#include <string>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/foreign_marks.hpp>
#include <vtr/partition/whole_volume.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace std::string_view_literals;
namespace pt = vtr::partition;
using pt::contents;

namespace {

template <class T>
task<void> keep(task<T> work, T& out) {
  out = co_await std::move(work);
}

using wholeness = std::expected<bool, pt::error>;
wholeness is_whole(sparse_disk& d, contents what, std::size_t memory = 4096) {
  block_bytes bytes(memory);
  lease scratch = lease::borrow(bytes);
  wholeness out = std::unexpected(pt::error::loop);
  d.reads.clear();
  start_detached(keep(pt::is_whole_volume(d, scratch, what), out));
  CHECK_EQ(scratch.capacity(), memory); // it is back, and empty
  CHECK_EQ(scratch.size(), 0u);
  return out;
}
using marks = std::expected<std::optional<pt::foreign_mark>, pt::error>;
marks find_mark(sparse_disk& d, std::size_t memory = 4096) {
  block_bytes bytes(memory);
  lease scratch = lease::borrow(bytes);
  marks out = std::unexpected(pt::error::loop);
  d.reads.clear();
  start_detached(keep(pt::find_foreign_mark(d, scratch), out));
  CHECK_EQ(scratch.capacity(), memory);
  CHECK_EQ(scratch.size(), 0u);
  return out;
}

void put(sparse_disk& d, std::uint64_t at, std::string_view text) {
  for (const char c : text)
    d.bytes(at++, 1)[0] = static_cast<std::byte>(c);
}

// The fields of a FAT volume of `total` sectors, and the beginning of its two tables.
struct fat_fields {
  std::uint16_t sector = 512, reserved = 8, root = 512, total_16 = 0, each_16 = 64;
  std::uint32_t total_32 = 40000, each_32 = 0;
  std::uint8_t fats = 2, media = 0xf8;
};
void put_fat(sparse_disk& d, const fat_fields& f) {
  const std::span<std::byte> s = d.at(0);
  put(d, 0, "\xeb\x3c\x90MSDOS5.0");
  store_le16(s.data() + 11, f.sector);
  s[13] = std::byte{4};
  store_le16(s.data() + 14, f.reserved);
  s[16] = std::byte{f.fats};
  store_le16(s.data() + 17, f.root);
  store_le16(s.data() + 19, f.total_16);
  s[21] = std::byte{f.media};
  store_le16(s.data() + 22, f.each_16);
  store_le32(s.data() + 32, f.total_32);
  store_le32(s.data() + 36, f.each_32);
  put(d, 510, "\x55\xaa");
  const std::uint64_t each = f.each_16 != 0 ? f.each_16 : f.each_32;
  for (std::uint64_t i = 0; i < f.fats; ++i) {
    d.bytes((f.reserved + i * each) * f.sector, 1)[0] = std::byte{f.media};
    d.bytes((f.reserved + i * each) * f.sector + 1, 1)[0] = std::byte{0xff};
  }
}

void put_ntfs(sparse_disk& d, std::uint8_t cluster_code, std::uint64_t cluster, std::uint64_t total,
              std::uint64_t mft) {
  const std::span<std::byte> s = d.at(0);
  put(d, 0, "\xeb\x52\x90NTFS    ");
  store_le16(s.data() + 11, 512);
  s[13] = std::byte{cluster_code};
  store_le64(s.data() + 40, total);
  store_le64(s.data() + 48, mft);
  put(d, 510, "\x55\xaa");
  put(d, mft * cluster * 512, "FILE");
}

// One of the two boot regions, as the specification makes it (3.1, 3.4), by a sum of its own, and
// the first two entries of the FAT (4.1), in sector 100.
void put_exfat_region(sparse_disk& d, std::uint64_t begin, std::uint32_t sector,
                      std::uint64_t length, std::uint32_t fat = 100) {
  const std::uint64_t at = begin * sector;
  put(d, at,
      "\xeb\x76\x90"
      "EXFAT   ");
  store_le64(d.bytes(at + 72, 8).data(), length);
  store_le32(d.bytes(at + 80, 4).data(), fat);
  // Also in the last sector of the second region, which the sum of the first says nothing of.
  if (fat >= 23 && (std::uint64_t{fat} + 1) * sector <= d.blocks * d.size)
    put(d, std::uint64_t{fat} * sector, "\xf8\xff\xff\xff\xff\xff\xff\xff");
  d.bytes(at + 108, 1)[0] = static_cast<std::byte>(std::countr_zero(sector));
  for (std::uint64_t i = 120; i < 510; ++i)
    d.bytes(at + i, 1)[0] = std::byte{0xf4};
  put(d, at + 510, "\x55\xaa");
  std::uint32_t sum = 0;
  for (std::uint64_t i = 0; i < 11 * std::uint64_t{sector}; ++i)
    if (i != 106 && i != 107 && i != 112)
      sum = ((sum & 1) != 0 ? 0x80000000u : 0u) + (sum >> 1) +
            std::to_integer<std::uint32_t>(d.bytes(at + i, 1)[0]);
  for (std::uint64_t i = 0; i < sector; i += 4)
    store_le32(d.bytes(at + 11 * std::uint64_t{sector} + i, 4).data(), sum);
}

} // namespace

TEST_CASE("partition: a FAT volume is there when both of its tables are where its fields say") {
  for (const std::uint32_t size : {512u, 4096u}) {
    const std::uint64_t blocks = std::uint64_t{40000} * 512 / size;
    const auto disk = [&](const fat_fields& fields) {
      sparse_disk d{.blocks = blocks, .size = size};
      put_fat(d, fields);
      return d;
    };
    const fat_fields fat16, fat32{.root = 0, .each_16 = 0, .each_32 = 300},
        small{.total_16 = 30000, .total_32 = 0}, one{.fats = 1};
    for (const fat_fields& fields : {fat16, fat32, small, one}) {
      sparse_disk d = disk(fields);
      CHECK(is_whole(d, contents::fat) == true);
      const std::uint64_t each = fields.each_16 != 0 ? fields.each_16 : fields.each_32;
      for (std::uint64_t i = 0; i < fields.fats; ++i)
        for (const std::uint64_t byte : {0u, 1u}) {
          std::byte& entry = d.bytes((fields.reserved + i * each) * 512 + byte, 1)[0];
          entry ^= std::byte{1};
          CHECK(is_whole(d, contents::fat) == false);
          entry ^= std::byte{1};
        }
    }
    // Of a larger disk, by one sector; and parts that leave no room for files.
    sparse_disk larger = disk({.total_32 = 40001});
    CHECK(is_whole(larger, contents::fat) == false);
    sparse_disk full = disk({.total_32 = 8 + 2 * 64 + 32}),
                room = disk({.total_32 = 8 + 2 * 64 + 33});
    CHECK(is_whole(full, contents::fat) == false);
    CHECK(is_whole(room, contents::fat) == true);
    sparse_disk none = disk({.each_16 = 0, .each_32 = 0});
    CHECK(is_whole(none, contents::fat) == false);
  }
}

TEST_CASE("partition: an NTFS volume is there when $MFT begins where its fields say") {
  sparse_disk d{.blocks = 1 << 20};
  put_ntfs(d, 8, 8, (1 << 20) - 1, 100);
  CHECK(is_whole(d, contents::ntfs) == true);
  for (std::uint64_t i = 0; i < 4; ++i) {
    d.bytes(100 * 8 * 512 + i, 1)[0] ^= std::byte{0x20};
    CHECK(is_whole(d, contents::ntfs) == false);
    d.bytes(100 * 8 * 512 + i, 1)[0] ^= std::byte{0x20};
  }
  // Clusters of 2 MB are written as a negative power, F4h.
  sparse_disk large{.blocks = 1 << 20};
  put_ntfs(large, 0xf4, 4096, 1 << 20, 3);
  CHECK(is_whole(large, contents::ntfs) == true);
  struct wrong {
    std::uint8_t code;
    std::uint64_t cluster, total, mft;
  };
  for (const wrong& w :
       {wrong{8, 8, (1 << 20) + 1, 100}, wrong{8, 8, 1 << 20, 0}, wrong{8, 8, 808, 101},
        wrong{3, 3, 1 << 20, 100}, wrong{0, 1, 1 << 20, 9}, wrong{0x90, 1, 1 << 20, 9}}) {
    sparse_disk bad{.blocks = 1 << 20};
    put_ntfs(bad, w.code, w.cluster, w.total, w.mft);
    CHECK(is_whole(bad, contents::ntfs) == false);
  }
  // Fields that would overflow what is counted in bytes.
  store_le64(d.at(0).data() + 48, ~std::uint64_t{0});
  CHECK(is_whole(d, contents::ntfs) == false);
  store_le64(d.at(0).data() + 40, ~std::uint64_t{0});
  CHECK(is_whole(d, contents::ntfs) == false);
}

TEST_CASE("partition: an exFAT volume is there when the sum of a boot region is right") {
  for (const std::uint32_t size : {512u, 4096u})
    for (const std::uint32_t sector : {512u, 4096u}) {
      const std::uint64_t length = (std::uint64_t{32} << 20) / sector;
      const auto disk = [&](std::uint64_t claimed) {
        sparse_disk d{.blocks = (std::uint64_t{32} << 20) / size, .size = size};
        put_exfat_region(d, 0, sector, claimed);
        put_exfat_region(d, 12, sector, claimed);
        return d;
      };
      sparse_disk d = disk(length);
      CHECK(is_whole(d, contents::exfat) == true);
      const std::uint64_t second = 12 * std::uint64_t{sector};
      // Any byte that is changed in both: at the ends of what is summed, and in the sum.
      for (const std::uint64_t at : {std::uint64_t{120}, std::uint64_t{509}, std::uint64_t{sector},
                                     11 * std::uint64_t{sector} - 1, 11 * std::uint64_t{sector}}) {
        d.bytes(at, 1)[0] ^= std::byte{1};
        CHECK(is_whole(d, contents::exfat) == true); // by the second one
        d.bytes(second + at, 1)[0] ^= std::byte{1};
        CHECK(is_whole(d, contents::exfat) == false);
        d.bytes(at, 1)[0] ^= std::byte{1};
        CHECK(is_whole(d, contents::exfat) == true); // by the first one
        d.bytes(second + at, 1)[0] ^= std::byte{1};
      }
      // The two fields that change in use, and the 55AAh that a format takes away first.
      for (const std::uint64_t at : {106u, 107u, 112u, 510u, 511u})
        for (const std::uint64_t region : {std::uint64_t{0}, second})
          d.bytes(region + at, 1)[0] = std::byte{0};
      CHECK(is_whole(d, contents::exfat) == true);
      sparse_disk larger = disk(length + 1);
      CHECK(is_whole(larger, contents::exfat) == false);
    }
  // A format was cut off when the first block had only the name.
  sparse_disk cut{.blocks = 65536};
  put_exfat_region(cut, 12, 512, 65536);
  put(cut, 0,
      "\xeb\x76\x90"
      "EXFAT   ");
  CHECK(is_whole(cut, contents::exfat) == true);
  sparse_disk tiny{.blocks = 23};
  put_exfat_region(tiny, 0, 512, 20);
  tiny.at(0)[200] = std::byte{0};
  CHECK(is_whole(tiny, contents::exfat) == false);
}

TEST_CASE("partition: an exFAT volume is there only with the beginning of its FAT") {
  for (const std::uint32_t size : {512u, 4096u}) {
    sparse_disk d{.blocks = (std::uint64_t{32} << 20) / size, .size = size};
    put_exfat_region(d, 0, 512, 65536);
    put_exfat_region(d, 12, 512, 65536);
    CHECK(is_whole(d, contents::exfat) == true);
    for (std::uint64_t i = 0; i < 8; ++i) {
      d.bytes(100 * 512 + i, 1)[0] ^= std::byte{1};
      CHECK(is_whole(d, contents::exfat) == false);
      d.bytes(100 * 512 + i, 1)[0] ^= std::byte{1};
    }
    d.bad = std::uint64_t{100} * 512 / size;
    CHECK(is_whole(d, contents::exfat) == std::unexpected(pt::error::io));
  }
  // A FAT that would lie in the boot regions, and the first one that does not; and at the end of
  // the disk, and behind it.
  for (const auto& [fat, is_there] :
       {std::pair{23u, false}, std::pair{24u, true}, std::pair{65535u, true},
        std::pair{65536u, false}, std::pair{0xffffffffu, false}}) {
    sparse_disk d{.blocks = 65536};
    put_exfat_region(d, 0, 512, 65536, fat);
    CHECK(is_whole(d, contents::exfat) == is_there);
  }
}

TEST_CASE("partition: a table that was written into a volume's block 0 is not the volume") {
  // The volume's name and fields stay in front of the table, and what lies behind them too.
  struct entry {
    std::uint8_t status, type;
    std::uint32_t first, count;
  };
  const auto write = [](sparse_disk& d, unsigned place, const entry& e) {
    const std::span<std::byte> at = d.at(0).subspan(446 + 16 * std::size_t{place}, 16);
    at[0] = std::byte{e.status};
    at[4] = std::byte{e.type};
    store_le32(at.data() + 8, e.first);
    store_le32(at.data() + 12, e.count);
  };
  constexpr std::uint32_t blocks = 65536;
  for (const unsigned place : {0u, 3u})
    for (const std::uint8_t status : {std::uint8_t{0}, std::uint8_t{0x80}}) {
      // Eight blocks too long for the disk, so that the table is not sound.
      const entry linux_part{status, 0x83, 2048, blocks - 2048 + 8};
      sparse_disk exfat{.blocks = blocks}, ntfs{.blocks = blocks};
      put_exfat_region(exfat, 0, 512, blocks);
      put_exfat_region(exfat, 12, 512, blocks);
      put_ntfs(ntfs, 8, 8, blocks - 1, 100);
      write(exfat, place, linux_part);
      write(ntfs, place, linux_part);
      CHECK(is_whole(exfat, contents::exfat) == false);
      CHECK(is_whole(ntfs, contents::ntfs) == false);
    }
  // A start program's bytes there are none: another status, no type, no length, or a place that is
  // not on the disk.
  for (const entry& e : {entry{0x20, 0x83, 2048, 4096}, entry{0, 0, 2048, 4096},
                         entry{0, 0x83, 2048, 0}, entry{0, 0x83, blocks, 4096}}) {
    sparse_disk ntfs{.blocks = blocks};
    put_ntfs(ntfs, 8, 8, blocks - 1, 100);
    write(ntfs, 1, e);
    CHECK(is_whole(ntfs, contents::ntfs) == true);
  }
  // With a sound first region the bytes of an entry belong to exFAT's start program.
  sparse_disk program{.blocks = blocks};
  put_exfat_region(program, 0, 512, blocks);
  write(program, 0, {0, 0x83, 2048, 4096});
  std::uint32_t sum = 0;
  for (std::uint64_t i = 0; i < 11 * std::uint64_t{512}; ++i)
    if (i != 106 && i != 107 && i != 112)
      sum = ((sum & 1) != 0 ? 0x80000000u : 0u) + (sum >> 1) +
            std::to_integer<std::uint32_t>(program.bytes(i, 1)[0]);
  store_le32(program.bytes(11 * std::uint64_t{512}, 4).data(), sum);
  CHECK(is_whole(program, contents::exfat) == true);
}

TEST_CASE("partition: nothing but a volume is whole, and a read that fails says so") {
  sparse_disk d{.blocks = 40000};
  put_fat(d, {});
  for (const contents what : {contents::table, contents::nothing_known, contents::something_else,
                              contents::unfinished_format})
    CHECK(is_whole(d, what) == false);
  CHECK_EQ(d.reads.size(), 0u);
  sparse_disk zeros{.blocks = 40000}; // came in place of a volume's
  for (const contents what : {contents::fat, contents::exfat, contents::ntfs})
    CHECK(is_whole(zeros, what) == false);
  CHECK(is_whole(d, contents::fat, 511) == std::unexpected(pt::error::too_short));
  for (const std::uint64_t bad : {0u, 8u, 72u}) {
    d.bad = bad;
    CHECK(is_whole(d, contents::fat) == std::unexpected(pt::error::io));
  }
  sparse_disk exfat{.blocks = 40000};
  put_exfat_region(exfat, 0, 512, 40000);
  exfat.bad = 5;
  CHECK(is_whole(exfat, contents::exfat) == std::unexpected(pt::error::io));
}

TEST_CASE("partition: a FAT volume of sectors that no volume has is not looked for") {
  // The first two put the end of block 0 or 1 between the two bytes that would be compared.
  for (const fat_fields& fields : {fat_fields{.sector = 1, .reserved = 511},
                                   {.sector = 3, .reserved = 341},
                                   {.sector = 256},
                                   {.sector = 1536},
                                   {.sector = 8192, .reserved = 1, .total_32 = 2000}}) {
    sparse_disk d{.blocks = 40000};
    put_fat(d, fields);
    CHECK(is_whole(d, contents::fat, 512) == false); // no byte behind the block that is read
    CHECK_EQ(d.reads.size(), 1u);
  }
}

TEST_CASE("partition: a block that no longer begins a volume is judged as such when it is read") {
  // Another card's: it has the fields of a FAT volume but for one, and what they lead to.
  fat_fields no_fats{.fats = 0};
  sparse_disk none{.blocks = 40000};
  put_fat(none, no_fats);
  none.bytes(8 * 512, 2)[0] = std::byte{0xf8};
  none.bytes(8 * 512, 2)[1] = std::byte{0xff};
  CHECK(is_whole(none, contents::fat) == false);
  CHECK_EQ(none.reads.size(), 1u);
  sparse_disk nothing_reserved{.blocks = 40000}; // so that the first table lies in block 0
  put_fat(nothing_reserved, {.reserved = 0});
  CHECK(is_whole(nothing_reserved, contents::fat) == false);
  CHECK_EQ(nothing_reserved.reads.size(), 1u);
  sparse_disk no_jump{.blocks = 40000};
  put_fat(no_jump, {});
  CHECK(is_whole(no_jump, contents::fat) == true);
  no_jump.at(0)[0] = std::byte{0};
  CHECK(is_whole(no_jump, contents::fat) == false);
  // One of another kind than the caller has judged.
  sparse_disk ntfs{.blocks = 1 << 20};
  put_ntfs(ntfs, 8, 8, (1 << 20) - 1, 100);
  CHECK(is_whole(ntfs, contents::fat) == false);
  ntfs.at(0)[3] = std::byte{'M'};
  CHECK(is_whole(ntfs, contents::ntfs) == false);
  // The 55AAh is no part of it: a format takes that away first.
  sparse_disk begun{.blocks = 40000};
  put_fat(begun, {});
  put(begun, 510, "\0\0"sv);
  CHECK(is_whole(begun, contents::fat) == true);
}

TEST_CASE(
    "partition: a disk that has another size after a look was exchanged, and nothing is known") {
  for (const std::uint64_t blocks : {39999u, 80000u})
    for (const std::size_t number : {1u, 2u, 3u}) {
      sparse_disk d{.blocks = 40000};
      put_fat(d, {.total_32 = 30000}); // it fits on all of them
      d.resized_at = number;
      d.blocks_then = blocks;
      CHECK(is_whole(d, contents::fat) == std::unexpected(pt::error::io));
      CHECK(is_whole(d, contents::fat) == true); // of the disk that is there now
      sparse_disk other{.blocks = 40000};
      other.resized_at = number;
      other.blocks_then = blocks;
      CHECK(find_mark(other) == std::unexpected(pt::error::io));
      const marks again = find_mark(other);
      REQUIRE(again.has_value());
      CHECK(!again->has_value());
    }
}

TEST_CASE("partition: another system's mark is found where that system writes it") {
  constexpr std::uint64_t disk = (std::uint64_t{64} << 20) + 5 * 4096; // no round size
  constexpr std::uint64_t labels = std::uint64_t{64} << 20;            // of whole 256 KiB
  struct mark {
    const char* what;
    std::uint64_t at;
    std::string_view bytes;
  };
  const mark all[] = {
      // Linux, md(4) and Documentation/admin-guide/md: 1.1 at the start, 1.2 at 4 KiB, 1.0 "between
      // 8K and 12K from the end" at a multiple of 4 KiB; 0.90 in the last 64 KiB block that is
      // "at least 64K and less than 128K" from the end, in the machine's byte order.
      {"md 1.1", 0, "\xfc\x4e\x2b\xa9"sv},
      {"md 1.2", 4096, "\xfc\x4e\x2b\xa9"sv},
      {"md 1.0", disk - 8192, "\xfc\x4e\x2b\xa9"sv},
      {"md 0.90", labels - 65536, "\xfc\x4e\x2b\xa9"sv},
      {"md 0.90 of a big-endian machine", labels - 65536, "\xa9\x2b\x4e\xfc"sv},
      // OpenZFS, "ZFS On-Disk Specification", 1.2 and 1.3: labels of 256 KiB, two at the front and
      // two at the end of the size rounded down; the list of names is at 16 KiB, 112 KiB long, and
      // ends with a checksum block whose first word is 0210DA7AB10C7A11h.
      {"ZFS, label 0", 131032, "\x11\x7a\x0c\xb1\x7a\xda\x10\x02"sv},
      {"ZFS, label 1", 262144 + 131032, "\x11\x7a\x0c\xb1\x7a\xda\x10\x02"sv},
      {"ZFS, label 2", labels - 524288 + 131032, "\x11\x7a\x0c\xb1\x7a\xda\x10\x02"sv},
      {"ZFS, label 3", labels - 262144 + 131032, "\x11\x7a\x0c\xb1\x7a\xda\x10\x02"sv},
      {"ZFS of a big-endian machine", labels - 262144 + 131032,
       "\x02\x10\xda\x7a\xb1\x0c\x7a\x11"sv},
      // LVM2, format_text/layout.h: the label is in one of the first four sectors.
      {"LVM2", 512, "LABELONE"},
      {"LVM2 in sector 0", 0, "LABELONE"},
      {"LVM2 in sector 2", 1024, "LABELONE"},
      {"LVM2 in sector 3", 1536, "LABELONE"},
      // Linux, include/linux/swap.h: the last ten bytes of the first page.
      {"swap space", 4096 - 10, "SWAPSPACE2"},
      {"swap space of 16 KiB pages", 16384 - 10, "SWAPSPACE2"},
      {"swap space of 64 KiB pages", 65536 - 10, "SWAPSPACE2"},
      {"a computer that sleeps", 4096 - 10, "S1SUSPEND"},
      // Each file system's superblock.
      {"btrfs", 65536 + 64, "_BHRfS_M"},
      {"F2FS", 1024, "\x10\x20\xf5\xf2"sv},
      {"HFS+", 1024, "H+\0\4"sv},
      {"HFSX", 1024, "HX\0\5"sv},
      {"bcache", 4096 + 24, "\xc6\x85\x73\xf6\x4e\x1a\x45\xca\x82\x65\xf5\x7f\x48\xba\x6d\x81"sv},
      {"bcachefs", 4096 + 24, "\xc6\x85\x73\xf6\x66\xce\x90\xa9\xd9\x6a\x60\xcf\x80\x3d\xf7\xef"sv},
      {"UFS1", 8192 + 1372, "\x54\x19\x01\0"sv},
      {"UFS2", 65536 + 1372, "\x19\x01\x54\x19"sv},
      {"JFS", 32768, "JFS1"},
      {"ReiserFS", 65536 + 52, "ReIsEr2Fs"},
      {"a CD", 32769, "CD001"},
      {"UDF", 32769, "BEA01"},
      // The GUID 4967D63B-2E29-4AD8-8399-F6A339E3D001 in the small FAT volume that stands first.
      {"BitLocker To Go", 424,
       "\x3b\xd6\x67\x49\x29\x2e\xd8\x4a\x83\x99\xf6\xa3\x39\xe3\xd0\x01"sv},
      // SNIA's "Common RAID Disk Data Format": the anchor is the last sector. Intel's: the last but
      // one (mdadm, super-intel.c).
      {"a DDF RAID", disk - 512, "\xde\x11\xde\x11"sv},
      // FreeBSD, sys/geom/raid/md_ddf.c, ddf_meta_read(): in either byte order.
      {"a DDF RAID in the other byte order", disk - 512, "\x11\xde\x11\xde"sv},
      // FreeBSD, sys/geom/eli/g_eli.h and sys/geom/mirror/g_mirror.h: 16 bytes of name begin the
      // disk's last sector (g_eli.c, g_mirror.c: mediasize - sectorsize).
      {"GELI", disk - 512, "GEOM::ELI\0\0\0\0\0\0\0"sv},
      {"GELI in sectors of 4096 bytes", disk - 4096, "GEOM::ELI\0\0\0\0\0\0\0"sv},
      {"a GEOM mirror", disk - 512, "GEOM::MIRROR\0\0\0\0"sv},
      {"a GEOM mirror in sectors of 4096 bytes", disk - 4096, "GEOM::MIRROR\0\0\0\0"sv},
      // Linux, drivers/block/drbd: drbd_md_ss() is the last whole 4 KiB, struct meta_data_on_disk
      // has the magic at 60; 83740267h plus 4, 5 and 6 (libblkid, superblocks/drbd.c).
      {"DRBD 8", disk - 4096 + 60, "\x83\x74\x02\x6b"sv},
      {"DRBD 8.4 in use", disk - 4096 + 60, "\x83\x74\x02\x6c"sv},
      {"DRBD 9", disk - 4096 + 60, "\x83\x74\x02\x6d"sv},
      // include/uapi/linux/gfs2_ondisk.h: GFS2_SB_ADDR is 128 sectors, and GFS2_MAGIC begins it.
      {"GFS2", 65536, "\x01\x16\x19\x70"sv},
      {"Reiser4", 65536, "ReIsEr4"}, // libblkid, superblocks/reiserfs.c: at 64 KiB
      // Linux, fs/ocfs2/ocfs2_fs.h: OCFS2_SUPER_BLOCK_BLKNO is 2, of blocks of 512 to 4096 bytes.
      {"OCFS2 in blocks of 512 bytes", 1024, "OCFSV2"},
      {"OCFS2 in blocks of 1 KiB", 2048, "OCFSV2"},
      {"OCFS2 in blocks of 2 KiB", 4096, "OCFSV2"},
      {"OCFS2 in blocks of 4 KiB", 8192, "OCFSV2"},
      // "Stratis Software Design", the static header: in sectors 1 and 9, behind a sum of 4 bytes.
      {"Stratis", 512 + 4, "!Stra0tis\x86\xff\x02^\x41rh"sv},
      {"Stratis, the second copy", 9 * 512 + 4, "!Stra0tis\x86\xff\x02^\x41rh"sv},
      // include/uapi/linux/nilfs2_ondisk.h: revision 2.0 and 3434h, at 1 KiB and at
      // NILFS_SB2_OFFSET_BYTES, the last whole 4 KiB.
      {"nilfs2", 1024, "\2\0\0\0\0\0\x34\x34"sv},
      {"nilfs2, the second superblock", disk - 4096, "\2\0\0\0\0\0\x34\x34"sv},
      {"an Intel RAID", disk - 1024, "Intel Raid ISM Cfg Sig. "},
  };
  for (const std::uint32_t size : {512u, 4096u}) {
    sparse_disk d{.blocks = disk / size, .size = size};
    const marks none = find_mark(d);
    REQUIRE(none);
    CHECK(!none->has_value());
    CHECK(d.reads.size() <= 28u);
    for (const auto& [first, end] : d.reads)
      CHECK_EQ(end - first, 1u);
    for (const auto& [what, at, bytes] : all) {
      d.written.clear();
      put(d, at, bytes);
      const marks found = find_mark(d);
      REQUIRE(found);
      REQUIRE(found->has_value());
      CHECK_EQ((*found)->at, at);
      // One byte less is none. DRBD's marks differ in the lowest three bits.
      d.bytes(at + (*found)->size - 1, 1)[0] ^= std::byte{0x10};
      const marks less = find_mark(d);
      REQUIRE(less);
      CHECK(!less->has_value());
    }
  }
}

TEST_CASE("partition: the places near the end are counted in the units of each system") {
  // Three blocks of 512 bytes more than a whole number of 4 KiB, which is no whole 64 or 256 KiB.
  constexpr std::uint64_t whole = std::uint64_t{64} << 20, pages = whole + 5 * 4096;
  const struct {
    std::uint64_t at;
    std::string_view bytes;
  } all[] = {
      {pages - 4096, "\2\0\0\0\0\0\x34\x34"sv},
      {pages - 4096, "GEOM::ELI"},
      {pages - 4096 + 60, "\x83\x74\x02\x6b"sv},
      {pages - 8192, "\xfc\x4e\x2b\xa9"sv}, // md 1.0: 8 KiB before the end, and down to 4 KiB
      {whole - 65536, "\xfc\x4e\x2b\xa9"sv},
      {whole - 128 * 1024 - 40, "\x11\x7a\x0c\xb1\x7a\xda\x10\x02"sv},
  };
  for (const auto& [at, bytes] : all) {
    sparse_disk d{.blocks = pages / 512 + 3};
    put(d, at, bytes);
    const marks found = find_mark(d);
    REQUIRE(found);
    REQUIRE(found->has_value());
    CHECK_EQ((*found)->at, at);
  }
}

TEST_CASE("partition: ext's two bytes count with a block size and a version that it can have") {
  // Its superblock is at 1024: the size of its blocks at 24, the magic at 56, the version at 76.
  sparse_disk d;
  put(d, 1024 + 56, "\x53\xef");
  for (const std::uint32_t version : {0u, 1u, 2u})
    for (const std::uint32_t log : {0u, 6u, 7u}) {
      store_le32(d.bytes(1024 + 24, 4).data(), log);
      store_le32(d.bytes(1024 + 76, 4).data(), version);
      const marks found = find_mark(d);
      REQUIRE(found);
      CHECK_EQ(found->has_value(), version <= 1 && log <= 6);
    }
}

TEST_CASE("partition: a search for marks fits any disk, and a read that fails says so") {
  for (std::uint64_t blocks = 1; blocks < 2100; blocks += blocks < 40 ? 1 : 101) {
    sparse_disk d{.blocks = blocks};
    const marks found = find_mark(d);
    REQUIRE(found);
    CHECK(!found->has_value());
    for (const auto& [first, end] : d.reads)
      CHECK(end <= blocks);
  }
  sparse_disk d;
  CHECK(find_mark(d, 511) == std::unexpected(pt::error::too_short));
  for (const std::uint64_t bad : {0u, 8u, 4095u}) {
    d.bad = bad;
    CHECK(find_mark(d) == std::unexpected(pt::error::io));
  }
}
