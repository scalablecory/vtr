// drive: every call once, in one program: drive_frames looks at the coroutine frames in it.
#include "kit.hpp"

#include <array>

using namespace drive_tests;

namespace {

constexpr std::string_view ours = "/station-7.csv", settings = "/station-7.txt";

task<void> erase_its_partition(test_drive& on) {
  auto asking = on.partition_to_erase();
  const auto there = co_await std::move(asking);
  auto erasing = on.erase_partition(there);
  co_await std::move(erasing);
}

} // namespace

TEST_CASE("every call works on a card with a volume of its own") {
  card one(4096);
  slot in;
  in.put(one);
  test_drive on(in, {.ours = ours});
  std::array<char, 64> memory{};
  REQUIRE(run(in, on.erase_and_format()).ok());
  CHECK(run(in, on.open()).ok());
  CHECK(run(in, on.append(ours, "one\n")).ok());
  CHECK(run(in, on.keep(settings, "20 degrees\n")).ok());
  CHECK_EQ(text_of(*run(in, on.load(settings, memory)).value), "20 degrees\n");
  CHECK_EQ(run(in, on.holds(ours)).value, true);
  CHECK(run(in, on.read(ours, 1, memory)).ok());
  CHECK(run(in, on.make_directory("/logs/new")).ok());
  CHECK(run(in, on.list("/")).ok());
  CHECK(run(in, on.free_bytes()).ok());
  CHECK_EQ(run(in, on.remove(settings)).value, true);
  CHECK(run(in, on.repair()).ok());
  CHECK(run(in, on.close()).ok());
  CHECK_EQ(loaded(one, ours), "one\n");
  CHECK(run(in, on.erase_whole_disk()).ok());
  CHECK_EQ(loaded(one, ours), "");
}

TEST_CASE("a partition that holds a volume is found and erased, and not what lies beside it") {
  constexpr std::size_t first = 64 * 512, after = 16 * 512;
  std::vector<std::byte> start(first + 4096 * 512 + after, std::byte{0x5a});
  const std::array<partition::mbr_entry, 1> entry{{{.type = 0x07, .first = 64, .count = 4096}}};
  REQUIRE(partition::build_mbr(std::span(start).first(512), entry, 7));
  {
    card volume(4096);
    slot in;
    in.put(volume);
    test_drive on(in, {.ours = ours});
    REQUIRE(run(in, on.erase_and_format()).ok());
    REQUIRE(run(in, on.append(ours, "one\n")).ok());
    std::ranges::copy(volume.bytes(), start.begin() + first);
  }
  card one(start);
  slot in;
  in.put(one);
  test_drive on(in, {.ours = ours});
  REQUIRE(run(in, erase_its_partition(on)).ok());
  const auto now = one.bytes();
  CHECK(std::equal(now.begin(), now.begin() + first, start.begin()));
  CHECK(std::equal(now.end() - after, now.end(), start.end() - after));
  CHECK_EQ(loaded(one, ours), "");
}
