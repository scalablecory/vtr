// Disks for the tests of what a drive may erase: volumes of FAT, exFAT and NTFS as far as a drive
// looks at them, and what other systems write, at the places that their own descriptions give.
#pragma once

#include "kit.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/partition/build.hpp>

namespace drive_tests {

namespace pt = vtr::partition;
using drive_error = vtr::drive::error;
using disk_bytes = std::vector<std::byte>;

inline constexpr std::string_view ours = "/log.csv";
inline constexpr std::size_t mib = 2048; // blocks of 512 bytes
inline constexpr auto files = drive_error::may_hold_files;

struct rig {
  explicit rig(card& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  slot in;
  test_drive on;
};

inline void write_text(std::span<std::byte> disk, std::size_t at, std::string_view text) {
  std::ranges::copy(std::as_bytes(std::span(text)), disk.begin() + static_cast<std::ptrdiff_t>(at));
}

// The first block of a volume of Windows or of a camera, and nothing else of it.
inline void boot_sector(std::span<std::byte> disk, std::size_t lba, std::string_view name) {
  const std::span<std::byte> s = disk.subspan(lba * 512, 512);
  write_text(s, 0, "\xeb\x58\x90");
  write_text(s, 3, name);
  if (name == "MSDOS5.0") {
    store_le16(s.data() + 11, 512);
    s[13] = std::byte{8};
    store_le16(s.data() + 14, 32);
    s[16] = std::byte{2};
    s[21] = std::byte{0xf8};
  }
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
}

inline constexpr const char* volume_names[] = {"MSDOS5.0", "EXFAT   ", "NTFS    "};

// Such a volume over all of `room`, with what shows that it is there: FAT's two tables, the sum of
// exFAT's boot regions and the first entries of its FAT, or the first record of NTFS's $MFT. It has
// no files.
inline void whole_volume(std::span<std::byte> room, std::string_view name) {
  const std::uint64_t blocks = room.size() / 512;
  boot_sector(room, 0, name);
  std::byte* const s = room.data();
  if (name == "MSDOS5.0") {
    store_le16(s + 17, 512);
    store_le16(s + 22, 64);
    store_le32(s + 32, static_cast<std::uint32_t>(blocks));
    for (const std::size_t lba : {32u, 96u})
      write_text(room, lba * 512, "\xf8\xff\xff\xff");
  } else if (name == "NTFS    ") {
    store_le16(s + 11, 512);
    s[13] = std::byte{8};
    store_le64(s + 40, blocks - 1);
    store_le64(s + 48, 4);
    write_text(room, 4 * 8 * std::size_t{512}, "FILE0");
  } else {
    store_le64(s + 72, blocks);
    store_le32(s + 80, 100);
    s[108] = std::byte{9};
    write_text(room, std::size_t{100} * 512, "\xf8\xff\xff\xff\xff\xff\xff\xff");
    std::uint32_t sum = 0;
    for (std::size_t at = 0; at < 11 * 512; ++at)
      if (at != 106 && at != 107 && at != 112)
        sum = ((sum & 1) != 0 ? 0x80000000u : 0u) + (sum >> 1) +
              std::to_integer<std::uint32_t>(room[at]);
    for (std::size_t at = 11 * 512; at < 12 * 512; at += 4)
      store_le32(s + at, sum);
    std::ranges::copy(room.first(12 * 512), room.begin() + 12 * 512);
  }
}

// What another system writes on `room`, a disk or a partition.
struct medium {
  std::string what;
  std::function<void(std::span<std::byte> room)> write;
  // It leaves the first block as it was, so an old volume's stays there, and has a mark that says
  // which system it is.
  bool keeps_first_block = false;
};

inline std::vector<medium> media() {
  using namespace std::string_literals;
  std::vector<medium> all;
  const auto at = [&](std::string what, std::size_t byte, std::string text, bool keeps = true) {
    all.push_back({std::move(what),
                   [byte, text](std::span<std::byte> r) { write_text(r, byte, text); }, keeps});
  };
  const auto at_end = [&](std::string what, std::size_t before_end, std::string text) {
    all.push_back(
        {std::move(what),
         [before_end, text](std::span<std::byte> r) { write_text(r, r.size() - before_end, text); },
         true});
  };
  // ext2, ext3 and ext4 (Linux, Documentation/filesystems/ext4): 1024 bytes that they leave alone,
  // then the superblock, with its magic at 56.
  at("ext4", 1080, "\x53\xef"s);
  for (const std::size_t lba : {std::size_t{63}, 1 * mib, 4 * mib, 16 * mib, 32 * mib})
    at("ext4 at block " + std::to_string(lba), lba * 512 + 1080, "\x53\xef"s, false);
  // LUKS (cryptsetup, "LUKS2 On-Disk Format Specification", 2): the first header is at 0, the
  // second one behind 16 KiB at least.
  at("LUKS", 0, "LUKS\xba\xbe"s, false);
  at("LUKS2, the second header alone", 16384, "SKUL\xba\xbe"s, false);
  at("LVM", 512, "LABELONE"s);                              // lib/format_text/layout.h
  at("swap space", 4086, "SWAPSPACE2"s);                    // the last ten bytes of the first page
  at("btrfs", 65536 + 64, "_BHRfS_M"s);                     // "On-disk Format", the superblock
  at("xfs", 0, "XFSB"s, false);                             // "XFS Algorithms & Data Structures"
  at("f2fs", 1024, "\x10\x20\xf5\xf2"s);                    // include/linux/f2fs_fs.h
  at("HFS+", 1024, "H+\0\4"s);                              // Apple's TN1150, the volume header
  at("APFS", 32, "NXSB"s, false);                           // "Apple File System Reference"
  at("a CD's file system", 32769, "CD001"s);                // ECMA-119, sector 16
  at("a RAID's member, md 1.2", 4096, "\xfc\x4e\x2b\xa9"s); // md(4): 4 KiB from the start
  // md(4): 1.0 is 8 KiB before the end, at least; 0.90 in the last whole 64 KiB but one.
  at_end("a RAID's member, md 1.0", 8192, "\xfc\x4e\x2b\xa9"s);
  at_end("a RAID's member, md 0.90", 65536, "\xfc\x4e\x2b\xa9"s);
  at_end("a RAID of a controller", 512, "\xde\x11\xde\x11"s); // SNIA's DDF, the anchor header
  // "ZFS On-Disk Specification", 1.2 and 1.3: four labels of 256 KiB; the list of names ends with a
  // checksum at 128 KiB less 40 bytes.
  at("ZFS, the first label", 131032, "\x11\x7a\x0c\xb1\x7a\xda\x10\x02"s);
  at_end("ZFS, the last label", 262144 - 131032, "\x11\x7a\x0c\xb1\x7a\xda\x10\x02"s);
  for (const std::size_t lba : {std::size_t{1}, std::size_t{2048}, std::size_t{8192},
                                std::size_t{32768}, std::size_t{65536}})
    for (const char* const name : volume_names)
      all.push_back({std::string(name) + " at block " + std::to_string(lba),
                     [lba, name](std::span<std::byte> r) { boot_sector(r, lba, name); }});
  const auto with_gpt = [&](std::string what, std::size_t blank_blocks) {
    all.push_back({std::move(what), [blank_blocks](std::span<std::byte> r) {
                     const pt::gpt_spec one{
                         .type = pt::type_guid::linux_data, .first = 2048, .last = 9000};
                     REQUIRE(pt::build_gpt(r, 512, {.bytes = {9}}, {&one, 1}));
                     write_text(r, 2048 * 512 + 1080, "\x53\xef");
                     std::ranges::fill(r.first(blank_blocks * 512), std::byte{0});
                   }});
  };
  with_gpt("a GPT and its partition behind a blank block 0", 1);
  with_gpt("a GPT's second copy alone", 34);
  return all;
}

// One partition of a type for files, and another one of Linux's behind it.
inline constexpr std::size_t part_first = 2048, part_count = 40 * mib;
inline disk_bytes with_partition(std::uint8_t type = kit::is_exfat ? 0x07 : 0x0c) {
  disk_bytes disk((part_first + part_count + 2 * mib) * 512, std::byte{0x5a});
  const pt::mbr_entry two[] = {{.type = type, .first = part_first, .count = part_count},
                               {.type = 0x83, .first = part_first + part_count, .count = 2 * mib}};
  REQUIRE(pt::build_mbr(std::span(disk).first(512), two, 7));
  std::ranges::fill(std::span(disk).subspan(part_first * 512, part_count * 512), std::byte{0});
  return disk;
}
inline std::span<std::byte> room_in(disk_bytes& disk) {
  return std::span(disk).subspan(part_first * 512, part_count * 512);
}
inline bool same_outside(const disk_bytes& a, const disk_bytes& b, std::size_t first,
                         std::size_t count) {
  const auto from = static_cast<std::ptrdiff_t>(first * 512);
  const auto to = static_cast<std::ptrdiff_t>((first + count) * 512);
  return a.size() == b.size() && std::equal(a.begin(), a.begin() + from, b.begin()) &&
         std::equal(a.begin() + to, a.end(), b.begin() + to);
}

// A reader that goes on by itself with whatever card is there, and only counts that it did.
class counting_slot : public slot {
public:
  std::uint32_t finds = 1;
  unsigned swap_at = 0; // the read of this number finds `next`; 0: none
  card* next = nullptr;
  bool swapped = false;
  unsigned writes_at_swap = 0; // before it
  // Reads of this block fail until it is written, as a disk's do that has lost it.
  std::uint64_t lost = ~std::uint64_t{0};
  bool swaps_at_lost = false; // `swap_at` counts only those reads

  [[nodiscard]] std::uint32_t medium_finds() const noexcept { return finds; }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    const bool fails = lost >= lba && lost - lba < count;
    if ((fails || !swaps_at_lost) && swap_at != 0 && --swap_at == 0) {
      swap_unnoticed(*next);
      ++finds;
      swapped = true;
      writes_at_swap = writes;
    }
    if (fails)
      fail_at = fail_count = 1;
    return slot::read_blocks(lba, count, std::move(buffer), stop);
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, io::cancel_token stop = {},
                        io::block_write how = io::block_write::none) {
    if (lost >= lba && lost - lba < data.size() / 512)
      lost = ~std::uint64_t{0};
    return slot::write_blocks(lba, std::move(data), stop, how);
  }
};

// Requests the stop at the read of this number.
class stopping : public slot {
public:
  std::size_t at = 0;
  io::cancel_source stop;
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token token = {}) {
    if (at != 0 && --at == 0)
      stop.request_cancel();
    return slot::read_blocks(lba, count, std::move(buffer), token);
  }
};

} // namespace drive_tests
