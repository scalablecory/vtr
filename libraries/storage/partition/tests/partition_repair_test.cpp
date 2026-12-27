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

TEST_CASE("repair: two copies that differ, and one that cannot be read, are for a person") {
  const image one = made();
  const places at{one.size(), 512};
  simulated_disk again(blank());
  REQUIRE(make(again, door, 77).good()); // the same partitions, other numbers
  image differ = one;
  std::ranges::copy(again.visible().last(array_bytes + 512),
                    differ.end() - static_cast<std::ptrdiff_t>(array_bytes + 512));
  CHECK(refuses(differ, disk_error::copies_differ));

  for (const std::uint64_t bad : {std::uint64_t{1}, std::uint64_t{20}, one.size() / 512 - 1}) {
    simulated_disk disk(one);
    disk.fail_reads(bad, 1);
    CHECK(run(disk, partition::repair(disk)).threw(disk_error::copy_unreadable));
    CHECK_EQ(disk.stats().writes, 0u);
  }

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
        {.tries = 20});
    CHECK(tried.ok());
    CHECK(tried.writes >= 33);
  }
}
