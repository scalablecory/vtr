// partition: GPT (both headers, CRCs, LBAs, entries; the backup used when the primary is
// damaged) and MBR (primary and logical partitions, the EBR chain's bounds and loops)
// read through the simulated block device; interop with sgdisk and sfdisk when installed.
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/partition/partition.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

using namespace vtr;
namespace pt = vtr::partition;

namespace {

using device = block::legacy::memory_device<4, 8>; // the old form until 13j's E9

struct disk {
  explicit disk(std::size_t blocks, std::uint32_t block_size = 512)
      : bs(block_size), image(blocks * block_size) {}
  std::uint32_t bs;
  std::vector<std::byte> image;
  std::span<std::byte> block(std::uint64_t lba) { return {image.data() + lba * bs, bs}; }
};

template <std::size_t N = 16>
std::expected<pt::table<N>, pt::error> read(disk& d, std::uint64_t bad_block = ~std::uint64_t{0},
                                            std::uint64_t bad_blocks = 1) {
  std::vector<std::byte> log(8 * d.bs);
  device dev({.block_size = d.bs, .volatile_cache = false}, d.image, {}, log);
  if (bad_block != ~std::uint64_t{0})
    dev.fail_reads(bad_block, bad_blocks);
  alignas(64) static std::byte scratch_mem[4096];
  lease scratch = lease::borrow(scratch_mem);
  std::expected<pt::table<N>, pt::error> out = std::unexpected(pt::error::io);
  struct body {
    static task<void> run(device& dev, lease& s, std::expected<pt::table<N>, pt::error>& out) {
      out = co_await pt::read_table<N>(dev, s);
    }
  };
  bool done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  start_detached(body::run(dev, scratch, out), &hook);
  for (int i = 0; i < 100000 && !done; ++i)
    dev.poll();
  VTR_ASSERT(done);
  return out;
}

const pt::guid disk_id = pt::guid::parse("11111111-2222-3333-4444-555555555555");
const pt::guid part_a = pt::guid::parse("AAAAAAAA-0000-0000-0000-000000000001");
const pt::guid part_b = pt::guid::parse("BBBBBBBB-0000-0000-0000-000000000002");

// A 2048-block disk with an EFI system partition and a Linux one.
disk two_partitions(std::uint32_t bs = 512) {
  disk d(2048, bs);
  const auto l = pt::layout_for(2048, bs);
  const pt::gpt_spec parts[] = {
      {pt::type_guid::efi_system, part_a, l.first_usable, 999, 0, "EFI system"},
      {pt::type_guid::linux_data, part_b, 1000, l.last_usable, 1ull << 60, "data"},
  };
  REQUIRE(pt::build_gpt(d.image, bs, disk_id, parts));
  return d;
}

// Rewrites a GPT header's CRC after a change to it.
void reseal(disk& d, std::uint64_t lba) {
  std::byte* h = d.block(lba).data();
  store_le32(h + 16, 0);
  store_le32(h + 16, pt::crc32(std::span<const std::byte>(h, load_le32(h + 12))));
}

// An MBR entry or an EBR.
void put_entry(std::span<std::byte> s, int slot, std::uint8_t status, std::uint8_t type,
               std::uint32_t first, std::uint32_t count) {
  std::byte* e = s.data() + pt::mbr_entry_offset + 16 * slot;
  e[0] = std::byte{status};
  e[4] = std::byte{type};
  store_le32(e + 8, first);
  store_le32(e + 12, count);
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
}

bool have(const char* tool) {
  const std::string cmd = std::string("command -v ") + tool + " >/dev/null 2>&1";
  return std::system(cmd.c_str()) == 0;
}
std::string run(const std::string& cmd) {
  std::string out;
  FILE* p = ::popen(cmd.c_str(), "r");
  if (!p)
    return out;
  char buf[256];
  while (std::fgets(buf, sizeof buf, p))
    out += buf;
  ::pclose(p);
  return out;
}
struct temp_image {
  explicit temp_image(std::size_t bytes) {
    // A name ending in a letter: sfdisk names partitions "<path>N", but "<path>pN" when the
    // path ends in a digit (a random suffix did a quarter of the time, and the script's
    // named lines then did not match).
    char name[] = "partition_test.XXXXXX.img";
    const int fd = ::mkstemps(name, 4);
    VTR_ASSERT(fd >= 0 && ::ftruncate(fd, static_cast<off_t>(bytes)) == 0);
    ::close(fd);
    path = name;
  }
  ~temp_image() { ::unlink(path.c_str()); }
  std::vector<std::byte> load() const {
    std::vector<std::byte> v;
    FILE* f = std::fopen(path.c_str(), "rb");
    std::byte b[4096];
    std::size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0)
      v.insert(v.end(), b, b + n);
    std::fclose(f);
    return v;
  }
  void store(const std::vector<std::byte>& v) const {
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(v.data(), 1, v.size(), f);
    std::fclose(f);
  }
  std::string path;
};

} // namespace

TEST_CASE("partition: CRC-32 and GUIDs as GPT stores them") {
  const char text[] = "123456789";
  CHECK_EQ(pt::crc32(std::as_bytes(std::span(text, 9))), 0xcbf43926u);
  const std::uint8_t esp[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                                0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
  for (int i = 0; i < 16; ++i)
    CHECK_EQ(pt::type_guid::efi_system.bytes[i], esp[i]);
  CHECK(pt::guid::parse("not a guid").is_zero());
  CHECK(pt::guid::parse("C12A7328-F81F-11D2-BA4B-00A0C93EC93").is_zero()); // 31 digits
}

TEST_CASE("partition: a GPT disk's partitions, both headers valid") {
  for (std::uint32_t bs : {512u, 4096u}) {
    disk d = two_partitions(bs);
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->k == pt::kind::gpt);
    CHECK(t->primary == pt::copy_state::sound);
    CHECK(t->backup == pt::copy_state::sound);
    CHECK_EQ(t->parts[0].number, 1u);
    CHECK_EQ(t->parts[1].number, 2u);
    CHECK(t->disk_guid == disk_id);
    REQUIRE(t->count == 2u);
    const auto l = pt::layout_for(2048, bs);
    CHECK_EQ(t->parts[0].first, l.first_usable);
    CHECK_EQ(t->parts[0].count, 1000 - l.first_usable);
    CHECK(t->parts[0].type == pt::type_guid::efi_system);
    CHECK(t->parts[0].unique == part_a);
    CHECK(t->parts[0].name[0] == u'E');
    CHECK_EQ(t->parts[1].first, 1000u);
    CHECK_EQ(t->parts[1].count, l.last_usable - 999);
    CHECK_EQ(t->parts[1].attributes, 1ull << 60);
  }
}

TEST_CASE("partition: a damaged primary GPT header or array falls back to the backup") {
  {
    disk d = two_partitions();
    d.block(1)[100] ^= std::byte{1}; // inside the header? no: past header_size (92)
    d.block(1)[40] ^= std::byte{1};  // first_usable: the header CRC no longer matches
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->primary == pt::copy_state::damaged);
    CHECK(t->backup == pt::copy_state::sound);
    CHECK_EQ(t->count, 2u);
    CHECK(t->parts[1].unique == part_b);
  }
  {
    disk d = two_partitions();
    d.block(2)[200] ^= std::byte{0x80}; // the primary entry array
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->primary == pt::copy_state::damaged);
    CHECK(t->backup == pt::copy_state::sound);
    CHECK_EQ(t->count, 2u);
  }
  {
    disk d = two_partitions();
    d.block(2047)[30] ^= std::byte{1}; // the backup header
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->primary == pt::copy_state::sound);
    CHECK(t->backup == pt::copy_state::damaged);
    CHECK_EQ(t->count, 2u);
  }
  {
    disk d = two_partitions();
    d.block(1)[40] ^= std::byte{1};
    d.block(2047)[40] ^= std::byte{1};
    CHECK(read(d).error() == pt::error::bad_crc);
  }
}

TEST_CASE("partition: GPT headers with the right CRC but wrong fields are refused") {
  const auto refused = [](auto change, pt::error want) {
    disk d = two_partitions();
    change(d);
    reseal(d, 1);
    // The backup must fail too for the error to show: damage it.
    d.block(2047)[0] = std::byte{0};
    auto t = read(d);
    REQUIRE(!t);
    CHECK(t.error() == want);
  };
  refused([](disk& d) { store_le64(d.block(1).data() + 24, 5); }, pt::error::bad_lba); // MyLBA
  refused([](disk& d) { store_le64(d.block(1).data() + 48, 2048); }, pt::error::bad_lba);
  refused([](disk& d) { store_le64(d.block(1).data() + 32, 1); }, pt::error::bad_lba); // alt = my
  refused([](disk& d) { store_le32(d.block(1).data() + 8, 0x00020000); }, pt::error::bad_revision);
  refused([](disk& d) { store_le32(d.block(1).data() + 12, 91); }, pt::error::bad_size);
  refused([](disk& d) { store_le32(d.block(1).data() + 12, 513); }, pt::error::bad_size);
  refused([](disk& d) { store_le32(d.block(1).data() + 84, 100); }, pt::error::bad_size);
  refused([](disk& d) { store_le32(d.block(1).data() + 80, 0); }, pt::error::bad_size);
  refused([](disk& d) { store_le32(d.block(1).data() + 80, 1u << 20); }, pt::error::bad_size);
  // The entry array inside the usable range.
  refused([](disk& d) { store_le64(d.block(1).data() + 72, 40); }, pt::error::bad_lba);
}

TEST_CASE("partition: GPT entries outside the usable range, reversed or overlapping are "
          "refused") {
  const auto l = pt::layout_for(2048, 512);
  const auto refused = [&](pt::gpt_spec a, pt::gpt_spec b) {
    disk d = two_partitions();
    std::byte* entry = d.block(2).data(); // build_gpt() refuses these: written over good ones
    for (const pt::gpt_spec& part : {a, b}) {
      store_le64(entry + 32, part.first);
      store_le64(entry + 40, part.last);
      entry += 128;
    }
    const std::span<const std::byte> image = d.image;
    store_le32(d.block(1).data() + 88, pt::crc32(image.subspan(2 * 512, 128 * 128)));
    reseal(d, 1);
    d.block(2047)[0] = std::byte{0}; // no backup to turn to
    auto t = read(d);
    CHECK(!t);
    if (!t)
      CHECK(t.error() == pt::error::bad_entry);
  };
  const pt::gpt_spec ok{pt::type_guid::linux_data, part_a, l.first_usable, 100, 0, ""};
  refused(ok, {pt::type_guid::linux_data, part_b, 100, 200, 0, ""});               // overlaps
  refused(ok, {pt::type_guid::linux_data, part_b, 300, 200, 0, ""});               // reversed
  refused(ok, {pt::type_guid::linux_data, part_b, 300, l.last_usable + 1, 0, ""}); // past end
  refused({pt::type_guid::linux_data, part_a, 1, 10, 0, ""}, ok);                  // in the array
}

TEST_CASE("partition: more partitions than the table holds are counted, not kept") {
  disk d(4096);
  const auto l = pt::layout_for(4096, 512);
  std::vector<pt::gpt_spec> parts;
  for (std::uint64_t i = 0; i < 6; ++i)
    parts.push_back({pt::type_guid::basic_data, part_a, l.first_usable + 100 * i,
                     l.first_usable + 100 * i + 99, 0, ""});
  REQUIRE(pt::build_gpt(d.image, 512, disk_id, parts));
  auto t = read<4>(d);
  REQUIRE(t);
  CHECK_EQ(t->count, 4u);
  CHECK_EQ(t->dropped, 2u);

  // Two that are dropped may overlap; one that overlaps a kept one refuses the table.
  const auto first = l.first_usable;
  const auto second_dropped_at = [&](std::uint64_t at) {
    for (const std::uint64_t copy : {std::uint64_t{2}, std::uint64_t{4096 - 33}}) {
      std::byte* const entry = d.block(copy + 1).data() + 128; // the sixth: four to a block
      store_le64(entry + 32, at);
      store_le64(entry + 40, at + 99);
      const auto sum =
          pt::crc32(std::span<const std::byte>(d.image).subspan(copy * 512, 128 * 128));
      const std::uint64_t header = copy == 2 ? 1 : 4095;
      store_le32(d.block(header).data() + 88, sum);
      reseal(d, header);
    }
    return read<4>(d);
  };
  const auto hidden = second_dropped_at(first + 450); // into the fifth
  REQUIRE(hidden);
  CHECK_EQ(hidden->dropped, 2u);
  const auto whole = read<6>(d);
  REQUIRE(!whole);
  CHECK(whole.error() == pt::error::bad_entry);
  const auto over_a_kept_one = second_dropped_at(first + 350);
  REQUIRE(!over_a_kept_one);
  CHECK(over_a_kept_one.error() == pt::error::bad_entry);
}

TEST_CASE("partition: a partition's number is its place in the table, not in the list") {
  disk gpt = two_partitions();
  for (const std::uint64_t copy : {std::uint64_t{2}, std::uint64_t{2048 - 33}}) {
    auto first = std::span(gpt.image).subspan(copy * 512, 128);
    std::ranges::copy(first, first.data() + 128 * 6); // over nothing, as the seventh
    std::ranges::fill(first, std::byte{0});
    const auto sum =
        pt::crc32(std::span<const std::byte>(gpt.image).subspan(copy * 512, 128 * 128));
    const std::uint64_t header = copy == 2 ? 1 : 2047;
    store_le32(gpt.block(header).data() + 88, sum);
    reseal(gpt, header);
  }
  const auto t = read(gpt);
  REQUIRE(t);
  REQUIRE(t->count == 2u);
  CHECK_EQ(t->parts[0].number, 2u);
  CHECK_EQ(t->parts[1].number, 7u);

  disk mbr(4096);
  put_entry(mbr.block(0), 1, 0, 0x0c, 2048, 100);
  put_entry(mbr.block(0), 2, 0, 0x0f, 2200, 1000);
  put_entry(mbr.block(0), 3, 0, 0x0c, 3500, 100);
  put_entry(mbr.block(2200), 0, 0, 0x83, 10, 50);
  put_entry(mbr.block(2200), 1, 0, 0x05, 300, 200);
  put_entry(mbr.block(2500), 0, 0, 0x07, 5, 60);
  const auto old = read(mbr);
  REQUIRE(old);
  REQUIRE(old->count == 4u);
  CHECK_EQ(old->parts[0].number, 2u);
  CHECK_EQ(old->parts[1].number, 4u);
  CHECK_EQ(old->parts[2].number, 5u);
  CHECK_EQ(old->parts[3].number, 6u);
}

TEST_CASE("partition: MBR primary and logical partitions") {
  disk d(4096);
  auto s = d.block(0);
  put_entry(s, 0, 0x80, 0x0c, 2048, 100);  // FAT32 LBA, bootable
  put_entry(s, 1, 0x00, 0x0f, 2200, 1000); // extended
  // EBR 1 at 2200: a logical partition 10 blocks after it, the next EBR at +300.
  put_entry(d.block(2200), 0, 0, 0x83, 10, 50);
  put_entry(d.block(2200), 1, 0, 0x05, 300, 200);
  // EBR 2 at 2500: the last.
  put_entry(d.block(2500), 0, 0, 0x07, 5, 60);
  auto t = read(d);
  REQUIRE(t);
  CHECK(t->k == pt::kind::mbr);
  REQUIRE(t->count == 3u);
  CHECK_EQ(t->parts[0].first, 2048u);
  CHECK(t->parts[0].bootable);
  CHECK_EQ(t->parts[0].mbr_type, 0x0cu);
  CHECK_EQ(t->parts[1].first, 2210u);
  CHECK_EQ(t->parts[1].count, 50u);
  CHECK(t->parts[1].logical);
  CHECK_EQ(t->parts[2].first, 2505u);
  CHECK_EQ(t->parts[2].mbr_type, 0x07u);
}

TEST_CASE("partition: bad MBRs and EBR chains are refused; no signature or no entries is "
          "unpartitioned") {
  {
    disk d(64);
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->k == pt::kind::none);
    d.block(0)[510] = std::byte{0x55};
    d.block(0)[511] = std::byte{0xaa};
    t = read(d);
    REQUIRE(t);
    CHECK(t->k == pt::kind::none); // signature, no entries
  }
  const auto bad = [](auto setup, pt::error want) {
    disk d(4096);
    setup(d);
    auto t = read(d);
    CHECK(!t);
    if (!t)
      CHECK(t.error() == want);
  };
  bad([](disk& d) { put_entry(d.block(0), 0, 0x12, 0x83, 10, 10); }, pt::error::bad_entry);
  bad([](disk& d) { put_entry(d.block(0), 0, 0, 0x83, 4000, 200); }, pt::error::bad_entry);
  bad([](disk& d) { put_entry(d.block(0), 0, 0, 0x83, 0, 10); }, pt::error::bad_entry);
  bad(
      [](disk& d) {
        put_entry(d.block(0), 0, 0, 0x83, 100, 100);
        put_entry(d.block(0), 1, 0, 0x83, 150, 100);
      },
      pt::error::bad_entry);
  // An EBR pointing back at itself, or backwards: refused.
  bad(
      [](disk& d) {
        put_entry(d.block(0), 0, 0, 0x05, 1000, 1000);
        put_entry(d.block(1000), 0, 0, 0x83, 1, 10);
        put_entry(d.block(1000), 1, 0, 0x05, 0, 10);
      },
      pt::error::bad_entry);
  // The same with no logical partition in the EBR (nothing overlaps): still refused at
  // once, not walked until the chain limit.
  bad(
      [](disk& d) {
        put_entry(d.block(0), 0, 0, 0x05, 1000, 1000);
        put_entry(d.block(1000), 1, 0, 0x05, 0, 10);
      },
      pt::error::bad_entry);
  // A logical partition outside the extended one.
  bad(
      [](disk& d) {
        put_entry(d.block(0), 0, 0, 0x05, 1000, 100);
        put_entry(d.block(1000), 0, 0, 0x83, 50, 100);
      },
      pt::error::bad_entry);
  // An EBR without a signature.
  bad([](disk& d) { put_entry(d.block(0), 0, 0, 0x05, 1000, 100); }, pt::error::no_signature);
  // A chain longer than max_logical.
  bad(
      [](disk& d) {
        put_entry(d.block(0), 0, 0, 0x05, 100, 3000);
        for (unsigned k = 0; k <= pt::max_logical; ++k) {
          put_entry(d.block(100 + 10 * k), 0, 0, 0x83, 1, 1);
          put_entry(d.block(100 + 10 * k), 1, 0, 0x05, 10 * (k + 1), 10);
        }
      },
      pt::error::loop);
}

namespace {
// An exFAT boot sector as exfat::format writes it: the jump, the name, and boot code filled
// with 0xF4 (HLT) through byte 509, which puts 0xF4 in every MBR entry field.
void exfat_boot_sector(std::span<std::byte> s) {
  s[0] = std::byte{0xeb};
  s[1] = std::byte{0x76};
  s[2] = std::byte{0x90};
  std::memcpy(s.data() + 3, "EXFAT   ", 8);
  s[108] = std::byte{9}; // BytesPerSectorShift
  for (std::size_t i = 120; i < 510; ++i)
    s[i] = std::byte{0xf4};
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
}
// A FAT32 boot sector with the boot code's error messages where Windows keeps them (from
// 0x1AC, through the MBR entry area): synthetic text, the layout of a Windows-formatted one.
void fat32_boot_sector(std::span<std::byte> s) {
  s[0] = std::byte{0xeb};
  s[1] = std::byte{0x58};
  s[2] = std::byte{0x90};
  std::memcpy(s.data() + 3, "MSDOS5.0", 8);
  store_le16(s.data() + 11, 512);
  s[13] = std::byte{8};
  store_le16(s.data() + 14, 32);
  s[16] = std::byte{2};
  s[21] = std::byte{0xf8};
  const char msg[] = "\r\nRemove disks or other media.\xff\r\nDisk error\xff\r\nPress any key to "
                     "restart\r\n";
  std::memcpy(s.data() + 0x1ac, msg, sizeof msg - 1);
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
}
} // namespace

// P12S-4: a volume boot record at LBA 0 (an unpartitioned FAT or exFAT medium) whose boot
// code reaches into the MBR entry area is an unpartitioned disk, not a bad MBR.
TEST_CASE("partition: an unpartitioned FAT or exFAT volume with boot code is kind::none") {
  for (int which = 0; which < 2; ++which) {
    disk d(4096);
    if (which == 0)
      exfat_boot_sector(d.block(0));
    else
      fat32_boot_sector(d.block(0));
    CHECK(pt::is_volume_boot_record(d.block(0)));
    CHECK(pt::parse_mbr(d.block(0), 4096).error() == pt::error::bad_entry);
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->k == pt::kind::none);
  }
  // Without a jump instruction, or with a BPB out of range, the same bytes are a bad MBR.
  for (int damage = 0; damage < 2; ++damage) {
    disk d(4096);
    fat32_boot_sector(d.block(0));
    if (damage == 0)
      d.block(0)[0] = std::byte{0};
    else
      d.block(0)[13] = std::byte{3}; // sectors per cluster not a power of two
    CHECK(!pt::is_volume_boot_record(d.block(0)));
    auto t = read(d);
    CHECK(!t);
  }
  // A real MBR whose entries are valid stays an MBR, whatever its boot code looks like.
  {
    disk d(4096);
    fat32_boot_sector(d.block(0));
    for (int i = 0; i < 4; ++i)
      put_entry(d.block(0), i, 0, 0, 0, 0);
    put_entry(d.block(0), 0, 0, 0x0c, 2048, 100);
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->k == pt::kind::mbr);
  }
}

// P12S-31: a partition must not cover the table's own blocks, or a file system written into
// it rewrites the table.
TEST_CASE("partition: a logical partition over the next EBR, or GPT over a header, is refused") {
  { // The logical partition at EBR 1000 runs over EBR 1100.
    disk d(4096);
    put_entry(d.block(0), 0, 0, 0x05, 1000, 1000);
    put_entry(d.block(1000), 0, 0, 0x83, 10, 200);
    put_entry(d.block(1000), 1, 0, 0x05, 100, 100);
    put_entry(d.block(1100), 0, 0, 0x83, 150, 10);
    auto t = read(d);
    CHECK(!t);
    if (!t)
      CHECK(t.error() == pt::error::bad_entry);
    // Ending right before it is fine.
    put_entry(d.block(1000), 0, 0, 0x83, 10, 90);
    CHECK(read(d).has_value());
  }
  { // A usable range that takes in the backup header: refused, so no entry can cover it.
    disk d = two_partitions();
    store_le64(d.block(1).data() + 48, 2047); // LastUsableLBA = the backup header
    reseal(d, 1);
    d.block(2047)[0] = std::byte{0};
    auto t = read(d);
    CHECK(!t);
    if (!t)
      CHECK(t.error() == pt::error::bad_lba);
  }
}

TEST_CASE("partition: a device that fails its reads is an I/O error") {
  disk d = two_partitions();
  const auto t = read(d, 0, 2048);
  REQUIRE(!t);
  CHECK(t.error() == pt::error::io);
}

// The last blocks of a disk: the backup entry array and the backup header.
void take_backup_of(disk& d, const disk& from) {
  const std::size_t bytes = 33 * std::size_t{d.bs};
  std::memcpy(d.image.data() + d.image.size() - bytes,
              from.image.data() + from.image.size() - bytes, bytes);
}

TEST_CASE("partition: two sound GPT copies with other partitions are said to differ") {
  disk same = two_partitions();
  CHECK(!read(same)->copies_differ);
  const auto usable = pt::layout_for(2048, 512);
  const pt::gpt_spec moved[] = {
      {pt::type_guid::efi_system, part_a, usable.first_usable, 999, 0, "EFI system"},
      {pt::type_guid::linux_data, part_b, 1001, usable.last_usable, 1ull << 60, "data"},
  };
  disk other(2048);
  for (const pt::guid& id : {disk_id, part_b}) { // the same disk, then another one
    REQUIRE(pt::build_gpt(other.image, 512, id, moved));
    disk d = two_partitions();
    take_backup_of(d, other);
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->copies_differ);
    CHECK(t->primary == pt::copy_state::sound);
    REQUIRE(t->count == 2u); // still read, by the first copy
    CHECK_EQ(t->parts[1].first, 1000u);
    CHECK(t->backup == (id == disk_id ? pt::copy_state::sound : pt::copy_state::foreign));
  }
}

TEST_CASE("partition: a copy that is damaged is not said to differ") {
  for (const std::uint64_t header : {1u, 2047u}) {
    disk d = two_partitions();
    d.block(header)[56] ^= std::byte{1};
    auto t = read(d);
    REQUIRE(t);
    CHECK(!t->copies_differ);
    CHECK((t->primary == pt::copy_state::sound) != (t->backup == pt::copy_state::sound));
  }
}

TEST_CASE("partition: a copy that could not be read is not said to be damaged") {
  using enum pt::copy_state;
  disk d = two_partitions();
  // The header, and a block of its entries.
  for (const std::uint64_t block : {1u, 5u, 2047u, 2030u}) {
    const auto t = read(d, block);
    REQUIRE(t);
    CHECK_EQ(t->count, 2u);
    CHECK(t->primary == (block < 6 ? unreadable : sound));
    CHECK(t->backup == (block < 6 ? sound : unreadable));
    CHECK(!t->copies_differ);
  }
  // With the other one damaged nobody knows whether there is a table: neither is an answer.
  for (const std::uint64_t damaged : {1u, 2047u}) {
    disk both = two_partitions();
    both.block(damaged)[56] ^= std::byte{1};
    const auto t = read(both, damaged == 1 ? 2047 : 1);
    REQUIRE(!t);
    CHECK(t.error() == pt::error::io);
  }
  disk mbr(2048);
  put_entry(mbr.block(0), 0, 0, 0x0c, 64, 100);
  const auto t = read(mbr);
  REQUIRE(t);
  CHECK(t->primary == absent);
  CHECK(t->backup == absent);
}

TEST_CASE("partition: what is with a copy has a text each") {
  using enum pt::copy_state;
  std::vector<std::string> texts;
  for (const pt::copy_state state : {absent, sound, damaged, unreadable, foreign})
    texts.emplace_back(pt::describe(state));
  CHECK_EQ(texts[2], "is damaged");
  CHECK_EQ(texts[3], "could not be read, and may be sound");
  std::ranges::sort(texts);
  CHECK(std::ranges::adjacent_find(texts) == texts.end());
}

TEST_CASE("partition: build_mbr refuses what the reader refuses, and leaves the sector alone") {
  using entries = std::vector<pt::mbr_entry>;
  const pt::mbr_entry good{.type = 0x0c, .first = 64, .count = 1000};
  const auto with = [&](auto change) {
    entries all{good};
    change(all[0]);
    return all;
  };
  const std::vector<entries> bad{
      with([](pt::mbr_entry& e) { e.type = 0; }),
      with([](pt::mbr_entry& e) { e.count = 0; }),
      with([](pt::mbr_entry& e) { e.status = 1; }),
      with([](pt::mbr_entry& e) { e.first = 0; }),
      with([](pt::mbr_entry& e) { e.count = 2048 - 64 + 1; }),
      {good, {.type = 0x83, .first = 1063, .count = 10}},
      {good, {.type = 0x83, .first = 60, .count = 5}},
      {{.type = 1, .first = 1, .count = 1},
       {.type = 1, .first = 2, .count = 1},
       {.type = 1, .first = 3, .count = 1},
       {.type = 1, .first = 4, .count = 1},
       {.type = 1, .first = 5, .count = 1}},
  };
  std::vector<std::byte> sector(512, std::byte{0x5a});
  const auto before = sector;
  for (const entries& parts : bad) {
    CHECK(!pt::build_mbr(sector, parts, 7, 2048));
    CHECK(sector == before);
  }
  CHECK(!pt::build_mbr(std::span(sector).first(511), {&good, 1}, 7, 2048));
  CHECK(sector == before);
  // To the last block, and right behind another; the reader takes them.
  const entries four{good,
                     {.status = 0x80, .type = 0x83, .first = 1064, .count = 100},
                     {.type = 0x0f, .first = 1164, .count = 100},
                     {.type = 0x07, .first = 1264, .count = 2048 - 1264}};
  REQUIRE(pt::build_mbr(sector, four, 7, 2048));
  const auto made = pt::parse_mbr(sector, 2048);
  REQUIRE(made);
  CHECK_EQ(made->entries[3].first, 1264u);
  // Without the size of the disk, up to the last block that an MBR can name.
  const pt::mbr_entry last{.type = 0x07, .first = 0xffffffff, .count = 1};
  const pt::mbr_entry past{.type = 0x07, .first = 0xffffffff, .count = 2};
  CHECK(pt::build_mbr(sector, {&last, 1}, 7));
  CHECK(!pt::build_mbr(sector, {&past, 1}, 7));
  // The one that stands before a GPT is longer than a small disk.
  const pt::mbr_entry all{.type = 0xee, .first = 1, .count = 0xffffffff};
  CHECK(pt::build_mbr(sector, {&all, 1}, 7, 2048));
}

TEST_CASE("partition: build_mbr keeps boot code, and clears the boot sector of a volume") {
  const pt::mbr_entry one[] = {{.type = 0x0c, .first = 64, .count = 1000}};
  for (const bool volume : {false, true}) {
    std::vector<std::byte> sector(512, std::byte{0x5a});
    sector[0] = std::byte{0xeb};
    sector[2] = std::byte{0x90};
    if (volume)
      std::memcpy(sector.data() + 3, "EXFAT   ", 8);
    sector[510] = std::byte{0x55};
    sector[511] = std::byte{0xaa};
    std::vector<std::byte> before = sector;
    REQUIRE(pt::build_mbr(sector, one, 7));
    if (volume)
      std::memset(before.data(), 0, 440);
    CHECK(std::memcmp(sector.data(), before.data(), 440) == 0);
    CHECK(!pt::is_volume_boot_record(sector));
    const auto made = pt::parse_mbr(sector, 2048);
    REQUIRE(made);
    CHECK_EQ(made->entries[0].count, 1000u);
  }
}

TEST_CASE("partition: build_gpt refuses what the reader refuses, and leaves the image alone") {
  const std::uint64_t first = pt::layout_for(2048, 512).first_usable;
  const std::uint64_t last = pt::layout_for(2048, 512).last_usable;
  const pt::guid type = pt::type_guid::linux_data;
  const pt::gpt_spec good{type, part_a, first, last, 0, "all"};
  const std::vector<std::vector<pt::gpt_spec>> bad{
      {{type, part_a, first, last + 1, 0, "past the end"}},
      {{type, part_a, first - 1, 999, 0, "over the table"}},
      {{type, part_a, 1000, 999, 0, "backwards"}},
      {{{}, part_a, 1000, 1999, 0, "of no type"}},
      {{type, part_a, 1000, 1999, 0, "one"}, {type, part_b, 1999, 2000, 0, "over its end"}},
      {{type, part_a, 1000, 1999, 0, "one"}, {type, part_b, 900, 1000, 0, "over its start"}},
  };
  std::vector<std::byte> image(2048 * 512, std::byte{0x5a});
  const std::vector<std::byte> before = image;
  for (const auto& parts : bad) {
    CHECK(!pt::build_gpt(image, 512, disk_id, parts));
    CHECK(image == before);
  }
  CHECK(pt::build_gpt(image, 512, disk_id, std::span(&good, 1)));
  const pt::gpt_spec touching[] = {{type, part_a, first, 999, 0, "one"},
                                   {type, part_b, 1000, last, 0, "right behind"}};
  CHECK(pt::build_gpt(image, 512, disk_id, touching));
}

TEST_CASE("partition: each error has a text of its own, and no other value has one") {
  constexpr unsigned errors = static_cast<unsigned>(pt::error::io) + 1; // io is the last
  for (unsigned i = 0; i < errors; ++i) {
    const std::string text = pt::describe(static_cast<pt::error>(i));
    CHECK(text != "unknown error");
    for (unsigned j = 0; j < i; ++j)
      CHECK(text != pt::describe(static_cast<pt::error>(j)));
  }
  for (unsigned i = errors; i < 256; ++i)
    CHECK_EQ(std::string(pt::describe(static_cast<pt::error>(i))), "unknown error");
}

TEST_CASE("partition: an error that is thrown keeps its code and its text") {
  const errc codes[] = {errc::invalid_argument, errc::malformed, errc::unsupported,
                        errc::malformed,        errc::malformed, errc::malformed,
                        errc::malformed,        errc::malformed, errc::io_failure};
  CHECK_EQ(std::size(codes), static_cast<std::size_t>(pt::error::io) + 1);
  for (std::size_t i = 0; i < std::size(codes); ++i) {
    const auto why = static_cast<pt::error>(i);
    CHECK(to_errc(why) == codes[i]);
    CHECK_EQ(std::string(domain_of(why).describe(static_cast<std::uint16_t>(why))),
             pt::describe(why));
  }
}

TEST_CASE("partition: reads sgdisk's GPT and sfdisk's MBR; sgdisk accepts ours") {
  if (!have("sgdisk") || !have("sfdisk"))
    SKIP("sgdisk and sfdisk (gdisk, fdisk packages) are not installed");
  {
    temp_image img(8 << 20);
    run("sgdisk -o -n 1:2048:+1M -t 1:ef00 -c 1:boot -n 2:0:0 -t 2:8300 " + img.path +
        " >/dev/null 2>&1");
    disk d(0);
    d.image = img.load();
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->k == pt::kind::gpt);
    CHECK(t->primary == pt::copy_state::sound);
    CHECK(t->backup == pt::copy_state::sound);
    REQUIRE(t->count == 2u);
    CHECK_EQ(t->parts[0].first, 2048u);
    CHECK_EQ(t->parts[0].count, 2048u);
    CHECK(t->parts[0].type == pt::type_guid::efi_system);
    CHECK(t->parts[1].type == pt::type_guid::linux_data);
    CHECK_EQ(t->parts[1].first, 4096u);
  }
  {
    temp_image img(8 << 20);
    // Named lines: unnamed ones after the extended partition become primary 3 first.
    const std::string n = img.path;
    run("printf 'label: dos\\n" + n + "1 : start=2048, size=4096, type=c, bootable\\n" + n +
        "2 : start=6144, size=8192, type=5\\n" + n + "5 : size=1024, type=83\\n" + n +
        "6 : size=1024, type=83\\n' | sfdisk " + n + " >/dev/null 2>&1");
    disk d(0);
    d.image = img.load();
    auto t = read(d);
    REQUIRE(t);
    CHECK(t->k == pt::kind::mbr);
    REQUIRE(t->count == 3u);
    CHECK(t->parts[0].bootable);
    CHECK(t->parts[1].logical && t->parts[2].logical);
    CHECK_EQ(t->parts[1].count, 1024u);
    CHECK_EQ(t->parts[1].number, 5u); // as sfdisk was told
    CHECK_EQ(t->parts[2].number, 6u);
  }
  {
    disk d = two_partitions();
    temp_image img(d.image.size());
    img.store(d.image);
    const std::string out = run("sgdisk -v " + img.path + " 2>&1");
    CHECK(out.find("No problems found") != std::string::npos);
    if (out.find("No problems found") == std::string::npos)
      std::fprintf(stderr, "%s", out.c_str());
  }
}
