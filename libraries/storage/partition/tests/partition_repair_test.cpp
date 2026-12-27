// repair(): a damaged copy of a table is written anew from the sound one, bit for bit; the sound
// one is never written to; and what is no damaged copy is refused.
#include "disk_kit.hpp"

#include <vtr/block/at_every_cut.hpp>
#include <vtr/testing/testing.hpp>

using namespace disk_tests;
using partition::disk_error;
using partition::repaired;

namespace {

constexpr std::size_t array_bytes = 128 * 128;

// Where the four pieces of a table lie on a disk of `all` bytes in blocks of `size`.
struct places {
  std::size_t all, size;
  [[nodiscard]] std::size_t header(bool first) const { return first ? size : all - size; }
  [[nodiscard]] std::size_t array(bool first) const {
    return first ? 2 * size : all - size - array_bytes;
  }
};

// repair() makes `sound` of `hurt`, and says which copy it wrote.
bool mends(const image& hurt, const image& sound, repaired which, std::uint32_t size = 512) {
  simulated_disk disk(hurt, {.block_size = size});
  const auto ended = run(disk, partition::repair(disk));
  return ended.good() && *ended.value == which && bytes_of(disk) == sound;
}
bool refuses(const image& on, disk_error why) {
  simulated_disk disk(on);
  const auto ended = run(disk, partition::repair(disk));
  return ended.threw(why) && disk.stats().writes == 0 && bytes_of(disk) == on;
}

} // namespace

TEST_CASE("repair: a table that is whole is not written to") {
  simulated_disk disk(made());
  const auto ended = run(disk, partition::repair(disk));
  REQUIRE(ended.good());
  CHECK(*ended.value == repaired::nothing);
  CHECK_EQ(disk.stats().writes, 0u);
}

TEST_CASE("repair: a copy with a changed bit, or gone, is again what it was, bit for bit") {
  for (const std::uint32_t size : {512u, 4096u}) {
    const image sound = made(size);
    const places at{sound.size(), size};
    for (const bool first : {true, false}) {
      const repaired which = first ? repaired::first_copy : repaired::second_copy;
      for (const std::size_t byte :
           {at.header(first), at.header(first) + 17, at.header(first) + 24, at.header(first) + 60,
            at.header(first) + 91, at.array(first), at.array(first) + 130, at.array(first) + 9000,
            at.array(first) + array_bytes - 1}) {
        image hurt = sound;
        hurt[byte] ^= std::byte{0x10};
        CHECK(mends(hurt, sound, which, size));
      }
      for (const std::byte fill : {std::byte{0}, std::byte{0xff}}) {
        image gone = sound;
        std::ranges::fill(std::span(gone).subspan(at.header(first), size), fill);
        std::ranges::fill(std::span(gone).subspan(at.array(first), array_bytes), fill);
        CHECK(mends(gone, sound, which, size));
      }
    }
  }
}

TEST_CASE("repair: what lies in the place of a damaged copy and is not its own stays") {
  const image sound = made();
  const places at{sound.size(), 512};
  // A start program of a small board, at 8 KiB in the first array.
  image with_loader = sound;
  put(with_loader, 8192, "a start program");
  CHECK(refuses(with_loader, disk_error::place_in_use));
  // At the limit: eight bytes that are neither blank nor the copy's, and nine.
  image eight = sound;
  put(eight, at.array(false) + 5000, "12345678");
  CHECK(mends(eight, sound, repaired::second_copy));
  put(eight, at.array(false) + 5000, "123456789");
  CHECK(refuses(eight, disk_error::place_in_use));
  // The copy of a table that a tool has changed since, stopped before the second one.
  constexpr partition::new_partition other[] = {{.name = "photos"}};
  simulated_disk changed(blank());
  REQUIRE(make(changed, other, 2).good());
  image mixed = sound;
  std::ranges::copy(changed.visible().subspan(at.array(false), array_bytes),
                    mixed.begin() + static_cast<std::ptrdiff_t>(at.array(false)));
  CHECK(refuses(mixed, disk_error::place_in_use));
}

TEST_CASE("repair: a block that cannot be read is written anew, with the copy that it is in") {
  const image sound = made();
  const std::uint64_t blocks = sound.size() / 512;
  for (const std::uint64_t bad : {std::uint64_t{1}, std::uint64_t{2}, std::uint64_t{20},
                                  std::uint64_t{33}, blocks - 33, blocks - 2, blocks - 1}) {
    image hurt = sound; // what the disk has there is not what it had
    std::ranges::fill(std::span(hurt).subspan(static_cast<std::size_t>(bad) * 512, 512),
                      std::byte{0x5a});
    simulated_disk disk(hurt);
    disk.fail_reads(bad, 1);
    const auto ended = run(disk, partition::repair(disk));
    REQUIRE(ended.good());
    CHECK(*ended.value == (bad < 40 ? repaired::first_copy : repaired::second_copy));
    CHECK(bytes_of(disk) == sound);
  }
}

TEST_CASE("repair: a disk that is gone, or fails within the copy, is not taken for a bad block") {
  // Each request from the n-th on fails: a copy that cannot be read as a whole is left alone.
  for (std::uint32_t good = 0; good < 40; ++good) {
    image hurt = made();
    hurt[512 + 60] ^= std::byte{1};
    simulated_disk disk(hurt);
    ending<repaired> out;
    start_detached(watched(partition::repair(disk), out));
    for (std::uint32_t done = 0; done < good; ++done)
      REQUIRE(disk.poll());
    disk.fail_reads(0, ~std::uint64_t{0});
    while (disk.poll()) {
    }
    CHECK(!out.good());
    CHECK_EQ(disk.stats().writes, 0u);
  }
  // One that does not answer for a block, and for the others does.
  image hurt = made();
  hurt[512 + 60] ^= std::byte{1};
  silent_disk disk(hurt);
  disk.first = 20;
  disk.end = 21;
  const auto ended = run(disk, partition::repair(disk));
  CHECK(ended.kind == thrown::io_failure && ended.code == errc::timed_out);
  CHECK_EQ(disk.stats().writes, 0u);
}

TEST_CASE("repair: a sound copy that is another one when it is read again is not written") {
  const image other(512, std::byte{0x21});
  unsigned stopped = 0;
  for (std::uint32_t good = 0;; ++good) {
    image hurt = made();
    hurt[512 + 60] ^= std::byte{1};
    simulated_disk disk(hurt);
    ending<repaired> out;
    start_detached(watched(partition::repair(disk), out));
    std::uint32_t done = 0;
    while (done < good && disk.poll())
      ++done;
    if (done < good)
      break;
    ending<> written; // over a block of the second copy's list that has no entry
    start_detached(watched(block::write(disk, hurt.size() / 512 - 23, other), written));
    while (disk.poll()) {
    }
    REQUIRE(written.good());
    stopped += !out.good();
    if (out.good()) {
      const auto after = run(disk, partition::read_table(disk));
      CHECK(after.good() && after.value->primary == partition::copy_state::sound);
    }
  }
  CHECK(stopped > 1);
}

TEST_CASE("repair: two copies that differ are for a person, also when a part cannot be read") {
  const image one = made();
  const places at{one.size(), 512};
  simulated_disk again(blank());
  REQUIRE(make(again, door, 77).good()); // the same partitions, other numbers
  image differ = one;
  std::ranges::copy(again.visible().last(array_bytes + 512),
                    differ.end() - static_cast<std::ptrdiff_t>(array_bytes + 512));
  CHECK(refuses(differ, disk_error::copies_differ));
  // Its array cannot be read; its header can, and is another table's.
  simulated_disk half(differ);
  half.fail_reads(at.array(false) / 512, 32);
  CHECK(run(half, partition::repair(half)).threw(disk_error::copies_differ));
  CHECK_EQ(half.stats().writes, 0u);

  CHECK(refuses(blank(), disk_error::no_table));
  image none = one;
  none[at.header(true) + 60] ^= std::byte{1};
  none[at.header(false) + 60] ^= std::byte{1};
  simulated_disk neither(none);
  const auto lost = run(neither, partition::repair(neither));
  CHECK(lost.kind == thrown::malformed_data && lost.table == partition::error::bad_crc);
  CHECK_EQ(neither.stats().writes, 0u);
}

TEST_CASE("repair: a table by another tool keeps its size of an entry and its number of them") {
  for (const std::uint32_t entries : {4u, 128u, 256u}) {
    image sound = blank();
    const partition::gpt_spec parts[] = {{.type = partition::type_guid::linux_data,
                                          .unique = partition::type_guid::basic_data,
                                          .first = 2048,
                                          .last = 4095,
                                          .attributes = 4,
                                          .name = "root"}};
    REQUIRE(partition::build_gpt(sound, 512, partition::type_guid::efi_system, parts, entries));
    for (const bool first : {true, false}) {
      image hurt = sound;
      hurt[first ? 512 + 70 : hurt.size() - 512 + 70] ^= std::byte{4};
      CHECK(mends(hurt, sound, first ? repaired::first_copy : repaired::second_copy));
    }
  }
}

TEST_CASE("repair: a header whose place would lie over its partitions is not written") {
  // Sound by itself, with a second copy whose array has no room behind the last usable block.
  image tight = made();
  std::byte* const header = tight.data() + 512;
  store_le64(header + 48, tight.size() / 512 - 2);
  store_le32(header + 16, 0);
  store_le32(header + 16, partition::crc32(std::span<const std::byte>(header, 92)));
  tight[tight.size() - 512] ^= std::byte{1};
  CHECK(refuses(tight, disk_error::place_in_use));
}

namespace {
// Gives the header at block `at` other bytes in one field, with a sum that is right again.
void change_header(image& on, std::uint64_t at, std::size_t field, std::uint64_t value) {
  std::byte* const header = on.data() + at * 512;
  store_le64(header + field, value);
  store_le32(header + 16, 0);
  store_le32(header + 16, partition::crc32(std::span<const std::byte>(header, 92)));
}
} // namespace

TEST_CASE("repair: a first copy that would lie over the usable blocks is not written") {
  image tight = made();
  change_header(tight, tight.size() / 512 - 1, 40, 10); // the first usable block
  tight[512 + 60] ^= std::byte{1};
  CHECK(refuses(tight, disk_error::place_in_use));
}

TEST_CASE("repair: a sound copy whose array lies in the other one's place is not written over") {
  constexpr std::size_t entries = 72, last_usable = 48;
  for (const bool first : {true, false}) {
    // The sound copy's array, one block off from where the other copy's belongs.
    image on = made();
    const places at{on.size(), 512};
    const std::uint64_t blocks = on.size() / 512;
    const std::uint64_t header = first ? 1 : blocks - 1;
    const std::uint64_t array = first ? blocks - 34 : 3;
    std::copy_n(on.begin() + static_cast<std::ptrdiff_t>(at.array(first)), array_bytes,
                on.begin() + static_cast<std::ptrdiff_t>(array * 512));
    if (first)
      change_header(on, header, last_usable, blocks - 40);
    else
      change_header(on, header, 40, 40); // the first usable block
    change_header(on, header, entries, array);
    std::ranges::fill(std::span(on).subspan(at.header(!first), 512), std::byte{0});
    const image before = on;
    simulated_disk disk(on);
    const auto found = run(disk, partition::read_table(disk));
    REQUIRE(found.good() && found.value->count == 2);
    CHECK(refuses(before, disk_error::place_in_use));
  }
}

TEST_CASE("repair: what open() calls unsound is not called sound") {
  // Two partitions behind the first lie over each other, in both copies.
  image on = made();
  const places at{on.size(), 512};
  constexpr partition::new_partition three[] = {
      {.name = "a", .bytes = mib}, {.name = "b", .bytes = mib}, {.name = "c", .bytes = mib}};
  simulated_disk whole(blank());
  REQUIRE(make(whole, three).good());
  on = bytes_of(whole);
  for (const bool first : {true, false}) {
    store_le64(on.data() + at.array(first) + 256 + 32, 2 * mib / 512 + 1);
    const std::uint32_t sum =
        partition::crc32(std::span<const std::byte>(on.data() + at.array(first), array_bytes));
    std::byte* const header = on.data() + at.header(first);
    store_le32(header + 88, sum);
    store_le32(header + 16, 0);
    store_le32(header + 16, partition::crc32(std::span<const std::byte>(header, 92)));
  }
  simulated_disk disk(on);
  const auto mended = run(disk, partition::repair(disk));
  const auto opened = run(disk, partition::open(disk, "a"));
  CHECK(mended.table == partition::error::bad_entry);
  CHECK(opened.table == partition::error::bad_entry);
}

namespace {
// The copy that was sound (the first one?) is as it was, and the next call makes the disk `sound`.
task<bool> can_mend_again(simulated_disk& disk, bool was_done, const image& sound,
                          bool first_was_sound) {
  const image left = bytes_of(disk);
  const places at{sound.size(), 512};
  const auto same = [&](std::size_t from, std::size_t count) {
    return std::ranges::equal(std::span(left).subspan(from, count),
                              std::span(sound).subspan(from, count));
  };
  if (!same(at.header(first_was_sound), 512) || !same(at.array(first_was_sound), array_bytes))
    co_return false;
  const auto then = co_await partition::repair(disk);
  co_return (!was_done || then == repaired::nothing) && bytes_of(disk) == sound;
}
} // namespace

TEST_CASE("repair: a power cut at any write leaves the sound copy, and the next call finishes") {
  image sound(256 << 10); // hardly more than the two copies
  const partition::gpt_spec part{.type = partition::type_guid::linux_data,
                                 .unique = partition::type_guid::basic_data,
                                 .first = 64,
                                 .last = 127,
                                 .name = "settings"};
  REQUIRE(partition::build_gpt(sound, 512, partition::type_guid::efi_system, {&part, 1}));
  const places at{sound.size(), 512};
  for (const bool first : {true, false}) {
    image hurt = sound;
    hurt[at.header(first) + 60] ^= std::byte{0x10};
    hurt[at.array(first) + 40] ^= std::byte{0x10};
    const auto tried = block::at_every_cut(
        hurt, [](simulated_disk& disk) -> task<void> { (void)co_await partition::repair(disk); },
        [&](auto& disk, bool was_done) { return can_mend_again(disk, was_done, sound, !first); },
        {.tries = 60});
    CHECK(tried.ok());
    CHECK_EQ(tried.writes, 2u); // the array, and the header
    // The same on a drive that cannot read what was torn.
    const auto unread = block::at_every_cut(
        hurt, [](simulated_disk& disk) -> task<void> { (void)co_await partition::repair(disk); },
        [&](auto& disk, bool was_done) { return can_mend_again(disk, was_done, sound, !first); },
        {.tries = 60, .unreadable_sector = 1});
    CHECK(unread.ok());
  }
}
