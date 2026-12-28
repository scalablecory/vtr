// drive: what a second copy must never do. The first block of a card cannot be read, and the copy
// of it speaks for a volume that was there before the disk became another system's; or a read
// fails because another card is in the place now. Nobody may lose a file to that, or be given
// another system's bytes as theirs.
#include "worn_kit.hpp"

#include <vector>

using namespace drive_tests;

namespace {

// What another system writes from block `at` on: 1024 bytes that it leaves alone and then an ext4's
// superblock, or the mark of another one. It leaves the old volume's copy where it was.
struct newcomer {
  const char* what;
  std::size_t at;     // of its partition, or 0 for the whole disk
  std::size_t offset; // of its mark, in bytes
  std::string_view mark;
};
constexpr std::string_view ext{"\x53\xef", 2};
constexpr newcomer newcomers[] = {
    {"ext4 on the whole disk", 0, 1080, ext},
    {"ext4 in an old PC's first partition", 63, 1080, ext},
    {"ext4 at 1056", 1056, 1080, ext},
    {"ext4 in a first partition", 2048, 1080, ext},
    {"ext4 behind 4 MiB", 8192, 1080, ext},
    {"ext4 behind 16 MiB", 32768, 1080, ext},
    {"btrfs", 2048, 65536 + 64, {"_BHRfS_M", 8}},
    {"xfs", 2048, 0, {"XFSB", 4}},
    {"swap space", 2048, 4086, {"SWAPSPACE2", 10}},
    {"LVM", 2048, 512, {"LABELONE", 8}},
    {"NTFS", 2048, 0, {}},
};

std::vector<std::byte> taken_over(const newcomer& by) {
  std::vector<std::byte> bytes = made();
  const std::span<std::byte> room = std::span(bytes).subspan(by.at * 512);
  if (by.mark.empty())
    boot_sector(room, 0, "NTFS    ");
  else
    write_text(room, by.offset, by.mark);
  if (by.mark == ext) {
    store_le32(room.data() + 1024 + 24, 2); // blocks of 4 KiB
    store_le32(room.data() + 1024 + 76, 1); // the version
  }
  if (by.at != 0) {
    const pt::mbr_entry entry[] = {{.type = 0x83,
                                    .first = static_cast<std::uint32_t>(by.at),
                                    .count = static_cast<std::uint32_t>(blocks - by.at)}};
    REQUIRE(pt::build_mbr(std::span(bytes).first(512), entry, 7));
  }
  return bytes;
}

// A drive whose reader goes on with the next card when read number `at` fails.
class swapping : public slot {
public:
  std::uint32_t finds = 1;
  card* next = nullptr;
  unsigned at = 0;
  bool swapped = false;
  [[nodiscard]] std::uint32_t medium_finds() const noexcept { return finds; }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    if (!swapped && at != 0 && --at == 0) {
      swapped = true;
      ++finds;
      fail_at = fail_count = 1;
      swap_unnoticed(*next);
    }
    return slot::read_blocks(lba, count, std::move(buffer), stop);
  }
};

} // namespace

TEST_CASE("an old copy does not speak for a disk that is another system's now") {
  for (const newcomer& by : newcomers) {
    worn disk(taken_over(by));
    disk.lose(0);
    const auto before = disk.one.bytes();
    user<slot> r(disk.one);
    CHECK(r.append(ours, "2\n").code == errc::io_failure);
    CHECK(r.load(ours) == "I/O failure");
    CHECK(!run(r.in, r.on.repair()).ok());
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(disk.one.bytes() == before);
  }
}

// At each read of a call: also the last one of a mount, after which nothing was asked of the card
// again before the first write.
TEST_CASE("whichever read fails, no write gets to the card that is there now") {
  const auto one = made(), other = made(0, false);
  for (const bool first_is_lost : {false, true})
    for (const bool repairs : {false, true})
      for (unsigned at = 1; at < 400; at += at < 40 ? 1 : 9) {
        worn mine(one);
        if (first_is_lost)
          mine.lose(0);
        card theirs(other);
        user<swapping> r(mine.one);
        r.in.next = &theirs;
        r.in.at = at;
        const bool ok = (repairs ? run(r.in, r.on.repair()) : r.append(ours, "2\n")).ok();
        if (!r.in.swapped)
          break;
        // A call that has written nothing yet may do all of it on the card that it finds.
        if (theirs.bytes() == other)
          continue;
        CHECK(ok);
        CHECK_EQ(faults_of(theirs), 0u);
        CHECK(user<slot>(theirs).load(large) == long_text());
      }
}

TEST_CASE("a first sector that stays bad does not cost every call a look through the card") {
  card one(made());
  one.dev.fail_reads(0, 1);
  user<slot> r(one);
  for (int i = 0; i < 10; ++i) {
    CHECK(!r.append(ours, "2\n").ok());
    CHECK(r.load(ours) == "1\n");
  }
  const unsigned before = r.in.reads;
  CHECK(!r.append(ours, "2\n").ok());
  const unsigned changes = r.in.changes();
  CHECK(!r.append(ours, "2\n").ok());
  CHECK(r.in.reads - before < 2 * 300);
  CHECK_EQ(r.in.changes(), changes);
}
