// partition: what identify() calls a disk, for each kind and for what a formatter, a copy or an
// erase leaves behind, and what it reads for that.
#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace pt = vtr::partition;
using pt::contents;

namespace {

using device = block::legacy::memory_device<4, 8>; // the old form until 13j's E9

struct disk {
  explicit disk(std::size_t blocks, std::uint32_t block_size = 512)
      : bs(block_size), image(blocks * block_size) {}
  std::span<std::byte> block(std::uint64_t lba) { return std::span(image).subspan(lba * bs, bs); }
  std::uint64_t last() const { return image.size() / bs - 1; }

  std::uint32_t bs;
  std::vector<std::byte> image;
  std::uint32_t scratch_blocks = 1, most_at_once = 256;
  std::uint64_t fail_at = ~0ull; // this block cannot be read
  std::uint64_t reads = 0;       // requests of the last identify()
};

std::expected<contents, pt::error> identify(disk& d) {
  std::vector<std::byte> log(8 * d.bs);
  device dev({.block_size = d.bs, .max_transfer_blocks = d.most_at_once, .volatile_cache = false},
             d.image, {}, log);
  if (d.fail_at != ~0ull)
    dev.fail_reads(d.fail_at, 1);
  std::vector<std::byte> memory(std::size_t{d.scratch_blocks} * d.bs + d.bs / 2);
  lease scratch = lease::borrow(memory);
  std::expected<contents, pt::error> out = std::unexpected(pt::error::loop);
  struct body {
    static task<void> run(device& dev, lease& s, std::expected<contents, pt::error>& out) {
      out = co_await pt::identify(dev, s);
    }
  };
  start_detached(body::run(dev, scratch, out));
  for (int i = 0; i < 200; ++i)
    dev.poll();
  CHECK_EQ(scratch.capacity(), memory.size()); // it is back, and empty
  CHECK_EQ(scratch.size(), 0u);
  d.reads = dev.stats().reads;
  return out;
}

void boot_sector(std::span<std::byte> s, std::string_view name) {
  const unsigned char start[] = {0xeb, 0x58, 0x90};
  std::memcpy(s.data(), start, sizeof start);
  std::memcpy(s.data() + 3, name.data(), 8);
  if (name == "MSDOS5.0") { // the fields that make it a FAT volume
    store_le16(s.data() + 11, 512);
    s[13] = std::byte{8};
    store_le16(s.data() + 14, 32);
    s[16] = std::byte{2};
    s[21] = std::byte{0xf8};
  }
  std::ranges::fill(s.subspan(120, 390), std::byte{0xf4}); // boot code, where an MBR's entries are
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
}

disk with_gpt(std::uint32_t bs = 512, std::size_t blocks = 4096) {
  disk d(blocks, bs);
  const auto room = pt::layout_for(blocks, bs);
  const pt::gpt_spec parts[] = {{pt::type_guid::basic_data,
                                 pt::guid::parse("AAAAAAAA-0000-0000-0000-000000000001"),
                                 room.first_usable, room.last_usable, 0, "data"}};
  REQUIRE(
      pt::build_gpt(d.image, bs, pt::guid::parse("11111111-2222-3333-4444-555555555555"), parts));
  return d;
}

} // namespace

TEST_CASE("partition: identify() finds a table, sound or damaged") {
  disk gpt = with_gpt();
  CHECK(identify(gpt) == contents::table);
  CHECK_EQ(gpt.reads, 1u);                       // block 0 says it
  std::ranges::fill(gpt.block(1), std::byte{0}); // read_table() will take the second copy
  CHECK(identify(gpt) == contents::table);

  disk mbr(4096);
  const pt::mbr_entry data{.status = 0, .type = 0x0c, .first = 2048, .count = 2048};
  REQUIRE(pt::build_mbr(mbr.block(0), std::span(&data, 1), 1));
  CHECK(identify(mbr) == contents::table);
  store_le32(mbr.block(0).data() + pt::mbr_entry_offset + 12, 2049); // ends outside the disk
  CHECK(identify(mbr) == contents::table);
}

TEST_CASE("partition: an entry before a GPT without a length is a table, as read_table() says") {
  disk d(4096);
  d.block(0)[pt::mbr_entry_offset + 4] = std::byte{0xee};
  d.block(0)[510] = std::byte{0x55};
  d.block(0)[511] = std::byte{0xaa};
  CHECK(identify(d) == contents::table); // with a damaged GPT
}

TEST_CASE("partition: identify() finds an MBR without partitions, and no boot program for one") {
  disk d(4096);
  REQUIRE(pt::build_mbr(d.block(0), {}, 0x12345678));
  CHECK(identify(d) == contents::empty_table);
  for (const std::size_t at : {0u, 439u}) { // a program that starts from a disk without a table
    d.block(0)[at] = std::byte{0xfa};
    CHECK(identify(d) == contents::something_else);
    d.block(0)[at] = std::byte{0};
  }
  disk old = with_gpt();
  REQUIRE(pt::build_mbr(old.block(0), {}, 1));
  CHECK(identify(old) == contents::lost_table);
}

TEST_CASE("partition: first_block_says() tells what a block was that has lost its mark") {
  const auto says = [](disk& d) { return pt::first_block_says(d.block(0), 4096); };
  const auto lose_mark = [](disk& d) { d.block(0)[510] = d.block(0)[511] = std::byte{0}; };
  for (const std::uint32_t bs : {512u, 4096u}) {
    const pt::mbr_entry data{.type = 0x83, .first = 2048, .count = 2048};
    disk sound(2, bs);
    REQUIRE(pt::build_mbr(sound.block(0), std::span(&data, 1), 1));
    CHECK(says(sound) == contents::table);
    lose_mark(sound);
    CHECK(says(sound) == contents::lost_table);
    disk half(2, bs); // of the mark
    REQUIRE(pt::build_mbr(half.block(0), std::span(&data, 1), 1));
    half.block(0)[510] = std::byte{0};
    CHECK(says(half) == contents::lost_table);
    REQUIRE(pt::build_mbr(half.block(0), std::span(&data, 1), 1));
    half.block(0)[511] = std::byte{0};
    CHECK(says(half) == contents::lost_table);

    disk protective(2, bs);
    protective.block(0)[pt::mbr_entry_offset + 4] = std::byte{0xee};
    CHECK(says(protective) == contents::lost_table);
    CHECK(says(protective) == contents::table); // it got the mark

    // An entry that ends outside the disk: with the mark a damaged table, without it anything.
    disk outside(2, bs);
    const pt::mbr_entry far{.type = 0x83, .first = 2048, .count = 2049};
    REQUIRE(pt::build_mbr(outside.block(0), std::span(&far, 1), 1));
    CHECK(says(outside) == contents::table);
    lose_mark(outside);
    CHECK(says(outside) == contents::something_else);

    disk program(2, bs);
    REQUIRE(pt::build_mbr(program.block(0), {}, 1));
    CHECK(says(program) == contents::empty_table);
    program.block(0)[0] = std::byte{0xfa};
    CHECK(says(program) == contents::empty_table);
    lose_mark(program);
    CHECK(says(program) == contents::something_else);

    for (const std::byte fill : {std::byte{0}, std::byte{0xff}, std::byte{0x55}}) {
      disk one_byte(2, bs);
      const bool blank = fill != std::byte{0x55};
      for (const std::size_t other : {std::size_t{bs}, std::size_t{0}, std::size_t{bs} - 1}) {
        std::ranges::fill(one_byte.block(0), fill);
        if (other < bs)
          one_byte.block(0)[other] = std::byte{0x11};
        CHECK_EQ(says(one_byte) == contents::nothing_known, blank && other == bs);
      }
    }
    const std::pair<std::string_view, contents> volumes[] = {
        {"MSDOS5.0", contents::fat}, {"EXFAT   ", contents::exfat}, {"NTFS    ", contents::ntfs}};
    for (const auto& [name, what] : volumes) {
      disk volume(2, bs);
      boot_sector(volume.block(0).first(512), name);
      CHECK(says(volume) == what);
      lose_mark(volume);
      CHECK(says(volume) == what);
    }
  }
}

TEST_CASE("partition: identify() finds a volume without a table by its boot sector") {
  const struct {
    std::string_view name;
    contents what;
  } volumes[] = {
      {"MSDOS5.0", contents::fat}, {"EXFAT   ", contents::exfat}, {"NTFS    ", contents::ntfs}};
  for (const auto& [name, what] : volumes) {
    disk d(4096);
    boot_sector(d.block(0), name);
    CHECK(identify(d) == what);
    // Also with an MBR's four entries empty, and on a disk whose old GPT is left at the end.
    disk old = with_gpt();
    boot_sector(old.block(0), name);
    std::ranges::fill(old.block(0).subspan(pt::mbr_entry_offset, 64), std::byte{0});
    CHECK(identify(old) == what);
  }
}

TEST_CASE("partition: a GPT whose block 0 or first copy is gone is a lost table, not nothing") {
  for (const std::uint32_t bs : {512u, 4096u})
    for (const std::uint32_t at_once : {1u, 5u, 64u})
      for (const bool first_copy_too : {false, true})
        for (const std::byte left : {std::byte{0}, std::byte{0x5a}}) {
          disk d = with_gpt(bs);
          d.scratch_blocks = at_once;
          std::ranges::fill(d.block(0), left);
          if (first_copy_too)
            std::ranges::fill(std::span(d.image).subspan(bs, 40 * std::size_t{bs}), left);
          CHECK(identify(d) == contents::lost_table);
        }
  disk larger = with_gpt(); // copied there, the second copy is not in the last block
  std::ranges::fill(larger.block(0), std::byte{0});
  larger.image.resize(8192 * 512);
  CHECK(identify(larger) == contents::lost_table);
}

TEST_CASE("partition: nothing known is only zeros or only ones in every block that is read") {
  for (const std::byte fill : {std::byte{0}, std::byte{0xff}}) {
    disk d(4096);
    std::ranges::fill(d.image, fill);
    CHECK(identify(d) == contents::nothing_known);
    CHECK_EQ(d.reads, 34u + 1 + 33);
    // One bit in the first block and the last block of each of the three places.
    for (const std::uint64_t lba : {0ull, 33ull, 2048ull, 4096ull - 33, 4095ull}) {
      d.block(lba)[511] ^= std::byte{1};
      CHECK(identify(d) == contents::something_else);
      d.block(lba)[511] = fill;
    }
    // Between them nobody looks.
    for (const std::uint64_t lba : {34ull, 2047ull, 2049ull, 4096ull - 34}) {
      d.block(lba)[0] ^= std::byte{1};
      CHECK(identify(d) == contents::nothing_known);
      d.block(lba)[0] = fill;
    }
    // Zeros in one place and ones in another are not nothing.
    std::ranges::fill(d.block(2048), ~fill);
    CHECK(identify(d) == contents::something_else);
  }
  disk same(4096);
  std::ranges::fill(same.image, std::byte{0x20});
  CHECK(identify(same) == contents::something_else);
}

TEST_CASE("partition: identify() reads no block twice, and none that the disk has not") {
  for (const std::size_t blocks :
       {1u, 2u, 3u, 33u, 34u, 35u, 60u, 67u, 68u, 2048u, 2049u, 2070u, 2081u, 2082u}) {
    disk d(blocks);
    std::ranges::fill(d.image, std::byte{0xff});
    CHECK(identify(d) == contents::nothing_known);
    const std::size_t middle = blocks > 2048 && blocks - 33 > 2048 ? 1 : 0;
    CHECK_EQ(d.reads, (blocks <= 67 ? blocks : 67 + middle));
    d.block(d.last())[511] = std::byte{0};
    CHECK(identify(d) == contents::something_else);
  }
}

TEST_CASE("partition: identify() reads as much at once as the memory and the disk allow") {
  disk d(4096);
  d.scratch_blocks = 34;
  CHECK(identify(d) == contents::nothing_known);
  CHECK_EQ(d.reads, 3u);
  d.most_at_once = 8;
  CHECK(identify(d) == contents::nothing_known);
  CHECK_EQ(d.reads, 5u + 1 + 5);
  d.scratch_blocks = 0; // and a half
  CHECK(identify(d) == std::unexpected(pt::error::too_short));
  CHECK_EQ(d.reads, 0u);
}

TEST_CASE("partition: identify() says when the disk fails a read or has no blocks") {
  for (const std::uint64_t lba : {0ull, 33ull, 2048ull, 4095ull}) {
    disk d(4096);
    d.fail_at = lba;
    CHECK(identify(d) == std::unexpected(pt::error::io));
  }
  struct without_blocks : device { // a drive that is not open
    using device::device;
    io::block_geometry geometry() const noexcept {
      io::block_geometry g = device::geometry();
      g.block_count = 0;
      return g;
    }
  };
  disk d(1);
  std::vector<std::byte> log(8 * 512), memory(512);
  without_blocks none({.block_size = 512, .volatile_cache = false}, d.image, {}, log);
  lease scratch = lease::borrow(memory);
  std::expected<contents, pt::error> out = contents::table;
  struct body {
    static task<void> run(without_blocks& dev, lease& s, std::expected<contents, pt::error>& out) {
      out = co_await pt::identify(dev, s);
    }
  };
  start_detached(body::run(none, scratch, out));
  CHECK(out == std::unexpected(pt::error::io));
}

TEST_CASE("partition: what identify() found has a text each") {
  constexpr unsigned kinds = static_cast<unsigned>(contents::unfinished_format) + 1;
  for (unsigned i = 0; i < kinds; ++i) {
    const std::string text = pt::describe(static_cast<contents>(i));
    CHECK(text != "unknown contents");
    for (unsigned j = 0; j < i; ++j)
      CHECK(text != pt::describe(static_cast<contents>(j)));
  }
  CHECK_EQ(std::string(pt::describe(static_cast<contents>(kinds))), "unknown contents");
}
