// partition: begin_format(), which takes over a disk so that a cut at any byte leaves the disk as
// it was to whoever judges it, or the whole mark of a format that was begun; and what it ends of
// the systems that were there before.
#include "sparse_disk.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/begin_format.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace pt = vtr::partition;
using pt::contents;

namespace {

void sign(std::span<std::byte> block) {
  block[510] = std::byte{0x55};
  block[511] = std::byte{0xaa};
}
// With a start program behind the fields, and messages in it where a table has its entries.
void boot_sector(std::span<std::byte> block, std::string_view name) {
  std::memcpy(block.data(), "\xeb\x58\x90", 3);
  std::memcpy(block.data() + 3, name.data(), 8);
  for (std::size_t at = 11; at < 120; ++at)
    block[at] = static_cast<std::byte>(at);
  if (name == "MSDOS5.0") {
    store_le16(block.data() + 11, 512);
    block[13] = std::byte{8};
    store_le16(block.data() + 14, 32);
    block[16] = std::byte{2};
    block[21] = std::byte{0xf8};
  }
  std::ranges::fill(block.subspan(120, 390), std::byte{0xf4});
  sign(block);
}

struct old_disk {
  std::string name;
  block_bytes first;
};
std::vector<old_disk> old_disks(std::uint32_t size) {
  std::vector<old_disk> all;
  const auto add = [&](std::string name, auto fill) {
    block_bytes block(size);
    fill(std::span(block));
    all.push_back({std::move(name), std::move(block)});
  };
  add("zeros", [](std::span<std::byte>) {});
  add("ones", [](std::span<std::byte> s) { std::ranges::fill(s, std::byte{0xff}); });
  for (const char* const name : {"MSDOS5.0", "EXFAT   ", "NTFS    "})
    add(name, [&](std::span<std::byte> s) { boot_sector(s, name); });
  add("an MBR", [](std::span<std::byte> s) {
    std::ranges::fill(s.first(440), std::byte{0x33});
    const pt::mbr_entry two[] = {{.status = 0x80, .type = 0x0c, .first = 64, .count = 1000},
                                 {.type = 0x83, .first = 2048, .count = 1000}};
    REQUIRE(pt::build_mbr(s, two, 0x12345678, 4096));
  });
  add("a full MBR", [](std::span<std::byte> s) {
    const pt::mbr_entry four[] = {{.type = 0x83, .first = 64, .count = 1000},
                                  {.type = 0x83, .first = 1064, .count = 1000},
                                  {.type = 0x83, .first = 2064, .count = 1000},
                                  {.type = 0x83, .first = 3064, .count = 1032}};
    REQUIRE(pt::build_mbr(s, four, 1, 4096));
  });
  add("GRUB's MBR", [](std::span<std::byte> s) { // begins with a jump, as a volume does
    std::memcpy(s.data(), "\xeb\x63\x90", 3);
    std::ranges::fill(s.subspan(92, 348), std::byte{0xb8});
    const pt::mbr_entry one{.status = 0x80, .type = 0x83, .first = 2048, .count = 2048};
    REQUIRE(pt::build_mbr(s, {&one, 1}, 0x9abcdef0, 4096));
  });
  add("a GPT's MBR", [](std::span<std::byte> s) {
    const pt::mbr_entry one{.type = 0xee, .first = 1, .count = 0xffffffff};
    REQUIRE(pt::build_mbr(s, {&one, 1}, 0));
  });
  add("an MBR without partitions", [](std::span<std::byte> s) {
    s[0] = std::byte{0xfa};
    REQUIRE(pt::build_mbr(s, {}, 7));
  });
  add("something else", [](std::span<std::byte> s) { std::ranges::fill(s, std::byte{0x5a}); });
  return all;
}

contents says(block_bytes block) { return pt::first_block_says(block, 4096); }

task<void> begin(sparse_disk& d, std::span<std::byte> memory, std::string_view name, bool& ok) {
  block_bytes block(512);
  boot_sector(block, name);
  pt::format_head head;
  std::copy_n(block.begin(), head.size(), head.begin());
  auto beginning = pt::begin_format(d, memory, head);
  ok = (co_await std::move(beginning)).has_value();
}
// Begins one on the disk, for a FAT volume or for this one.
void begun(sparse_disk& d, std::string_view name = "MSDOS5.0") {
  block_bytes memory(d.size, std::byte{0x77});
  bool ok = false;
  start_detached(begin(d, memory, name, ok));
  REQUIRE(ok);
}

} // namespace

TEST_CASE(
    "partition: a cut at any byte of begin_format() leaves the mark whole, or what was there") {
  for (const std::uint32_t size : {512u, 4096u})
    for (const char* const to : {"MSDOS5.0", "EXFAT   "})
      for (const old_disk& old : old_disks(size)) {
        sparse_disk disk{.size = size};
        disk.written[0] = old.first;
        begun(disk, to);
        const contents at_first = says(old.first);
        REQUIRE(disk.writes.size() == 2);
        CHECK_EQ(disk.flushes, 2u);
        CHECK_EQ(disk.flushes_before[1], 1u);
        const auto torn = [&](std::size_t number, std::size_t from, std::size_t end) {
          block_bytes block = number == 0 ? old.first : disk.writes[0].second;
          const block_bytes& after = disk.writes[number].second;
          std::copy(after.begin() + static_cast<std::ptrdiff_t>(from),
                    after.begin() + static_cast<std::ptrdiff_t>(end),
                    block.begin() + static_cast<std::ptrdiff_t>(from));
          const contents now = says(block);
          bool fine = pt::has_format_mark(block) == (now == contents::unfinished_format);
          if (number == 1) { // the new volume's fields, in front of the mark
            fine = fine && now == contents::unfinished_format;
          } else if (now != contents::unfinished_format) {
            // All that says which volume it is, and what the mark does not lie on.
            fine = fine && std::equal(block.begin(), block.begin() + 120, old.first.begin()) &&
                   std::equal(block.begin() + 512, block.end(), old.first.begin() + 512);
            // Damaged, or one entry less: no volume is there, and the 55AAh is, without which
            // nobody would know the table.
            if (at_first == contents::table)
              fine = fine && !pt::is_volume(now) && now != contents::nothing_known &&
                     block[510] == std::byte{0x55} && block[511] == std::byte{0xaa};
            else
              fine = fine && now == at_first;
          }
          CHECK(fine);
          if (!fine)
            std::printf("%s, %u, write %zu, %zu to %zu: %s\n", old.name.c_str(), size, number, from,
                        end, pt::describe(now));
        };
        for (const std::size_t number : {0u, 1u})
          for (std::size_t at = 0; at <= size; at += at < 520 ? 1 : 97) {
            torn(number, 0, at);
            torn(number, at, size);
            for (const std::size_t length : {1u, 2u, 7u, 16u, 130u})
              torn(number, at, std::min<std::size_t>(at + length, size));
          }
        CHECK(says(disk.written[0]) == contents::unfinished_format);
      }
}

TEST_CASE("partition: the mark leaves no entry of a table, and stays off a volume's fields") {
  for (const old_disk& old : old_disks(4096)) {
    sparse_disk d{.size = 4096};
    d.written[0] = old.first;
    begun(d);
    const block_bytes& marked = d.writes[0].second;
    CHECK(pt::has_format_mark(marked));
    CHECK(std::equal(marked.begin(), marked.begin() + 120, old.first.begin()));
    CHECK(std::equal(marked.begin() + 512, marked.end(), old.first.begin() + 512));
    block_bytes signed_one = marked;
    sign(signed_one);
    const auto table = pt::parse_mbr(signed_one, 4096);
    REQUIRE(table);
    CHECK(table->empty());
    // A volume cannot be mounted from then on, and a table is an empty one.
    CHECK_EQ(marked[511] == std::byte{0}, pt::is_volume(says(old.first)) || old.name == "zeros");
    const block_bytes& last = d.written[0];
    CHECK(pt::has_format_mark(last));
    CHECK(last[510] == std::byte{0});
    CHECK(std::ranges::all_of(std::span(last).subspan(510),
                              [](std::byte b) { return b == std::byte{}; }));
  }
}

TEST_CASE("partition: the mark is one only whole, and a table that a PC wrote on it is a table") {
  sparse_disk d;
  begun(d);
  const block_bytes marked = d.written[0];
  CHECK(says(marked) == contents::unfinished_format);
  for (std::size_t at = 0; at < 512; ++at) {
    block_bytes other = marked;
    other[at] ^= std::byte{1};
    CHECK_EQ(says(other) == contents::unfinished_format, at < 120 || at >= 510);
  }
  block_bytes divided = marked;
  const pt::mbr_entry one{.type = 0x0c, .first = 2048, .count = 2048};
  REQUIRE(pt::build_mbr(divided, {&one, 1}, 1, 4096)); // it keeps the first 440 bytes
  CHECK(says(divided) == contents::table);
  REQUIRE(pt::build_mbr(divided, {}, 1, 4096)); // and all partitions deleted
  CHECK(says(divided) == contents::empty_table);
}

TEST_CASE("partition: a part of the mark is nothing in a blank block, and something in another") {
  sparse_disk d;
  begun(d);
  const block_bytes marked = d.writes[0].second;
  for (const std::size_t from : {120u, 300u, 460u}) {
    const auto with = [&](std::byte fill) {
      block_bytes block(512, fill);
      std::copy_n(marked.begin() + static_cast<std::ptrdiff_t>(from), 40,
                  block.begin() + static_cast<std::ptrdiff_t>(from));
      return block;
    };
    CHECK(says(with(std::byte{0})) == contents::nothing_known);
    CHECK(says(with(std::byte{0xff})) == contents::nothing_known);
    CHECK(says(with(std::byte{0x33})) == contents::something_else);
    block_bytes and_more = with(std::byte{0});
    and_more[from + 41] = std::byte{1};
    CHECK(says(and_more) == contents::something_else);
  }
}

TEST_CASE("partition: a FAT volume's fields before the entry of a table are no volume") {
  block_bytes block(512);
  boot_sector(block, "MSDOS5.0");
  CHECK(says(block) == contents::fat); // its messages lie where the entries are
  for (const unsigned entry : {0u, 3u})
    for (const std::uint8_t status : {std::uint8_t{0}, std::uint8_t{0x80}}) {
      block_bytes grub = block;
      std::byte* const at = grub.data() + pt::mbr_entry_offset + 16 * std::size_t{entry};
      at[0] = std::byte{status};
      at[4] = std::byte{0x83};
      store_le32(at + 8, 2048);
      store_le32(at + 12, 4096); // ends behind the disk, so the table is not sound
      CHECK(says(grub) == contents::table);
      grub[510] = std::byte{0};
      CHECK(says(grub) == contents::something_else);
      std::memcpy(grub.data() + 3, "EXFAT   ", 8); // and by its name it is one
      CHECK(says(grub) == contents::exfat);
    }
}

TEST_CASE("partition: begin_format() ends the second first block of exFAT and NTFS, and no other") {
  for (const char* const name : {"EXFAT   ", "NTFS    ", "MSDOS5.0"})
    for (const std::uint64_t where : {std::uint64_t{12}, std::uint64_t{4095}}) {
      const bool ends = std::string_view(name) == (where == 12 ? "EXFAT   " : "NTFS    ");
      sparse_disk d;
      boot_sector(d.at(0), name);
      boot_sector(d.at(where), name);
      const block_bytes before = d.written[where];
      begun(d);
      CHECK_EQ(d.written[where] == before, !ends);
      REQUIRE(d.writes.size() == (ends ? 3u : 2u));
      if (ends) { // when a cut before it leaves the old volume, and before the new one's fields
        CHECK_EQ(d.writes[1].first, where);
        CHECK(d.written[where][510] == std::byte{0});
        CHECK(std::equal(before.begin(), before.begin() + 510, d.written[where].begin()));
        CHECK_EQ(d.flushes_before[2], 2u);
      }
    }
}

TEST_CASE("partition: begin_format() takes away what another system would find its data by") {
  for (const std::uint32_t size : {512u, 4096u})
    for (std::size_t kind = 0; kind < pt::detail::mark_kinds.size(); ++kind) {
      sparse_disk d{.blocks = 4096, .size = size};
      const auto place = pt::detail::mark_place(kind, std::uint64_t{4096} * size);
      REQUIRE(place);
      std::ranges::fill(d.at(place->at / size), std::byte{0});
      const auto bytes = pt::detail::mark_kinds[kind].bytes;
      std::ranges::copy(std::as_bytes(std::span(bytes)), d.bytes(place->at, place->size).begin());
      const std::uint64_t lba = place->at / size;
      begun(d);
      if (lba == 0)
        continue; // block 0 is written over anyway
      REQUIRE(d.writes.size() == 3);
      CHECK_EQ(d.writes[1].first, lba);
      CHECK_EQ(d.flushes_before[2], 2u);
      CHECK(std::ranges::all_of(d.written[lba], [](std::byte b) { return b == std::byte{}; }));
    }
}

TEST_CASE("partition: begin_format() reads a block twice, and writes over one it cannot read") {
  for (const unsigned times : {1u, 2u}) {
    sparse_disk d;
    boot_sector(d.at(0), "MSDOS5.0");
    d.bad = 0;
    d.bad_times = times;
    begun(d);
    CHECK_EQ(d.writes.size(), times == 1 ? 2u : 1u);
    CHECK(says(d.written[0]) == contents::unfinished_format);
  }
}
