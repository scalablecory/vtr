// What a volume says and does after a flush that failed (decision 0241), on a disk that loses
// writes in it and goes on showing them until the power goes. Mirrored in
// libraries/storage/exfat/tests/exfat_flush_test.cpp: change both.
#include "harness.hpp"

#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/block/testing/failed_flush.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::fat::testing;
using block::testing::contents;
using fat::error;

// A disk whose requests fail when told to, and one that can also drop a flush's answer.
using failing = block::testing::failing_device<device>;
class dropping : public failing {
public:
  using failing::failing;
  void drop_answers(bool all) noexcept { drop_ = all; }
  auto flush(io::cancel_token stop = {}) { return answer{failing::flush(stop), drop_}; }

private:
  struct answer {
    decltype(std::declval<failing&>().flush()) request;
    bool dropped;
    bool await_ready() noexcept { return request.await_ready(); }
    auto await_suspend(std::coroutine_handle<> h) noexcept { return request.await_suspend(h); }
    auto await_resume() {
      if (dropped)
        raise<io_failure>(errc::io_failure);
      return request.await_resume();
    }
  };
  bool drop_ = false;
};

template <class Device>
using small_on = fs<fat::volume<Device, 4>, disk_of<Device>>; // the smallest cache

struct on_fat {
  using disk = disk_of<failing>;
  using error = fat::error;
  static constexpr bool renames = true;
  struct volume : small_on<failing> {
    using small_on<failing>::small_on;
    bool sound() { return check().clean(); }
    // As a program does it that looks for both names: a repair may have left one of them empty.
    fat::result<void> rename(std::string_view from, std::string_view to) {
      if (const auto moved = stat(to); moved && moved->size != 0)
        return stat(from) ? remove(from) : fat::result<void>{};
      else if (moved)
        if (auto gone = remove(to); !gone)
          return gone;
      return small_on<failing>::rename(from, to);
    }
    fat::result<fat::check_report> repair() {
      std::vector<std::uint64_t> bits(fat::repair_bitmap_words(vol.geometry()));
      return wait(drive.dev, fat::repair(vol, std::span(bits)));
    }
  };
};

// Of one cluster per sector, so that the number of blocks chooses the type.
constexpr std::size_t small_fat12 = 1000, small_fat16 = 4400;
// `below`: what is on the disk before it is formatted.
std::vector<std::byte> image(std::size_t blocks, const std::vector<std::byte>& below = {}) {
  disk d(blocks, false);
  std::ranges::copy(below, d.media.begin());
  REQUIRE(format(d, blocks == fat32_blocks ? fat32_options()
                                           : fat::format_options{.sectors_per_cluster = 1}));
  fs<> f(d);
  REQUIRE(f.mount());
  const auto want = blocks == fat32_blocks  ? fat::fat_type::fat32
                    : blocks == small_fat12 ? fat::fat_type::fat12
                                            : fat::fat_type::fat16;
  REQUIRE(f.vol.geometry().type == want);
  REQUIRE(f.mkdir("/d"));
  REQUIRE(f.put("/d/f", contents(1, 3000)));
  REQUIRE(f.put("/keep", contents(2, 5000)));
  REQUIRE(f.put("/d/x0", contents(3, 700)));
  REQUIRE(f.put("/d/x1", contents(4, 700)));
  REQUIRE(f.unmount());
  return d.media;
}
// A FAT32 volume is large, and most of a run's time is its disk's memory.
constexpr unsigned draws(std::size_t blocks, unsigned of_a_small_one) {
  return blocks == fat32_blocks ? of_a_small_one / 8 : of_a_small_one;
}
std::vector<std::byte> image() { return image(small_fat16); }

// A volume of static storage needs no code to initialize it.
[[maybe_unused]] constinit fat::volume<device> static_volume;

template <class R>
bool says(const R& r, error why) {
  return !r && r.error() == why;
}

// The power goes with every write that no flush made safe; then what is at `path`.
template <class Disk>
std::vector<std::byte> after_a_cut(Disk& d, std::string_view path) {
  d.dev.power_cut(block::lose_every_unflushed_write);
  d.dev.power_on();
  on_fat::volume f(d);
  REQUIRE(f.mount());
  REQUIRE(f.repair());
  const auto got = f.get(path);
  return got ? *got : std::vector<std::byte>{};
}

void report(const char* what, std::size_t blocks, const block::testing::failure_counts& t) {
  std::printf("%s, %zu blocks: %d runs, %d went on, %d by another way\n", what, blocks, t.runs,
              t.by_sync, t.by_mount);
  CHECK_EQ(t.trouble, std::string());
  CHECK(t.runs > 0);
}
} // namespace

TEST_CASE("fat flush: what a sync calls saved is on the disk, whichever request failed before") {
  for (const std::size_t blocks : {small_fat12, small_fat16, fat32_blocks}) {
    const auto t = block::testing::saved_is_on_the_disk<on_fat>(image(blocks), draws(blocks, 8));
    report("each request", blocks, t);
    CHECK(t.by_sync > 0);
    CHECK(t.by_mount > 0);
  }
}

TEST_CASE("fat flush: a power cut in the try after a failure costs no other file") {
  using namespace std::string_view_literals;
  for (const std::size_t blocks : {small_fat12, small_fat16}) {
    const auto used = block::testing::old_directories(image(blocks), "x\0"
                                                                     "1\0"sv);
    REQUIRE(!used.empty());
    report("a cut in the next try", blocks,
           block::testing::power_cut_in_the_next_try<on_fat>(image(blocks, used), 3));
  }
}

TEST_CASE("fat flush: a volume that takes writes after a failed unmount is marked dirty") {
  for (const std::size_t blocks : {small_fat12, small_fat16, fat32_blocks}) {
    const auto t = block::testing::unmount_fails<on_fat>(image(blocks), draws(blocks, 8));
    report("unmount", blocks, t);
    CHECK(t.by_sync > 0);
    CHECK(t.by_mount > 0);
  }
}

TEST_CASE("fat flush: a volume that takes writes after a failed mount is marked dirty") {
  for (const std::size_t blocks : {small_fat12, small_fat16, fat32_blocks}) {
    const auto t = block::testing::mount_fails<on_fat>(image(blocks), draws(blocks, 16));
    report("mount", blocks, t);
    CHECK(t.by_sync > 0);
    CHECK(t.by_mount > 0); // the disk showed the mark that it had lost
  }
}

TEST_CASE("fat flush: the free count on the disk is right after a failure and another sync") {
  const auto start = image(fat32_blocks);
  int runs = 0;
  for (unsigned seed = 0; seed < 4; ++seed)
    for (unsigned n = 1;; ++n) {
      on_fat::disk d(start, {.seed = seed * 97ull + n});
      on_fat::volume f(d);
      REQUIRE(f.mount());
      REQUIRE(f.put("/small", contents(5, 300)));
      d.dev.fail_request(n);
      (void)f.sync();
      if (!d.dev.request_failed())
        break;
      ++runs;
      REQUIRE(f.sync());
      REQUIRE(f.unmount());
      d.dev.power_cut(block::lose_every_unflushed_write);
      d.dev.power_on();
      REQUIRE(f.mount());
      REQUIRE(!f.vol.needs_repair());
      CHECK(!f.check().fsinfo_stale);
    }
  CHECK(runs > 8);
}

TEST_CASE("fat flush: what the cache still has is written again, data first") {
  on_fat::disk d(image());
  on_fat::volume f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/small", contents(5, 300)));
  d.dev.fail_flushes(true);
  for (int i = 0; i < 20; ++i)
    CHECK(says(f.sync(), error::io));
  CHECK(!f.vol.writes_lost());
  d.dev.fail_flushes(false);
  CHECK(f.sync().has_value());
  CHECK(after_a_cut(d, "/small") == contents(5, 300));
}

TEST_CASE("fat flush: file data that left the cache is said to be lost until another mount") {
  on_fat::disk d(image());
  on_fat::volume f(d);
  REQUIRE(f.mount());
  auto old = f.open("/keep");
  REQUIRE(old);
  REQUIRE(f.put("/large", contents(6, 6000)));
  d.dev.fail_flushes(true);
  CHECK(says(f.sync(), error::writes_lost));
  d.dev.fail_flushes(false);
  CHECK(f.vol.writes_lost());
  const auto writes = d.dev.stats().writes;
  for (int i = 0; i < 3; ++i) {
    CHECK(says(f.sync(), error::writes_lost));
    CHECK(says(f.write(*old, 0, contents(7, 100)), error::writes_lost));
    CHECK(says(f.truncate(*old, 10), error::writes_lost));
    CHECK(says(f.create("/new"), error::writes_lost));
    CHECK(says(f.mkdir("/new"), error::writes_lost));
    CHECK(says(f.remove("/keep"), error::writes_lost));
    CHECK(says(f.repair(), error::writes_lost));
    CHECK(says(f.unmount(), error::writes_lost));
  }
  CHECK_EQ(d.dev.stats().writes, writes);
  CHECK(f.vol.mounted());
  const auto read = f.read(*old, 0, 5000);
  CHECK(same(read, contents(2, 5000)) || says(read, error::writes_lost));

  f.vol.abandon();
  CHECK(!f.vol.mounted());
  CHECK_EQ(d.dev.stats().writes, writes);
  REQUIRE(f.mount());
  CHECK(!f.vol.writes_lost());
  CHECK(f.vol.needs_repair());
  REQUIRE(f.repair());
  REQUIRE(f.put("/large", contents(6, 6000)));
  REQUIRE(f.sync());
  CHECK(after_a_cut(d, "/large") == contents(6, 6000));
}

TEST_CASE("fat flush: on a disk that forgets nothing, a failed flush loses nothing") {
  on_fat::disk d(image(), false);
  on_fat::volume f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/large", contents(6, 6000)));
  d.dev.fail_flushes(true);
  CHECK(says(f.sync(), error::io));
  d.dev.fail_flushes(false);
  CHECK(f.sync().has_value());
  CHECK(after_a_cut(d, "/large") == contents(6, 6000));
}

TEST_CASE("fat flush: a volume with the smallest cache goes on when the disk does") {
  on_fat::disk d(image());
  on_fat::volume f(d);
  REQUIRE(f.mount());
  d.dev.fail_flushes(true);
  int refused = 0;
  for (int i = 0; i < 200; ++i) { // names alone: no file data leaves the cache
    const auto r = f.create("/d/name " + std::to_string(i % 40));
    CHECK(r || r.error() == error::io);
    refused += !r;
  }
  CHECK(refused > 100);
  CHECK(!f.vol.writes_lost());
  d.dev.fail_flushes(false);
  REQUIRE(f.put("/small", contents(5, 300)));
  REQUIRE(f.sync());
  auto found = f.check();
  found.lost_clusters = 0; // they cost room alone, and a repair gives it back
  CHECK(found.clean());
  CHECK(f.repair().has_value());
  CHECK(f.check().clean());
  CHECK(after_a_cut(d, "/small") == contents(5, 300));
}

TEST_CASE("fat flush: one whose answer never came counts as failed, one never asked does not") {
  for (const bool large : {false, true}) {
    disk_of<dropping> d(image());
    small_on<dropping> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/new", contents(5, large ? 6000 : 300)));
    for (std::size_t n = 1; n < 4; ++n) { // the frame of sync, and those it asks for
      const refused_frames::refuse_nth refusal(n, refused_frames::refuse_nth::every_later);
      try {
        (void)f.sync();
      } catch (const out_of_space&) {
      }
      if (refusal.refused() == 0)
        break;
    }
    CHECK(!f.vol.writes_lost());
    REQUIRE(f.put("/new", contents(5, large ? 6000 : 300)));
    d.dev.drop_answers(true);
    bool thrown = false;
    try {
      (void)f.sync();
    } catch (const io_failure&) {
      thrown = true;
    }
    CHECK(thrown);
    d.dev.drop_answers(false);
    const auto writes = d.dev.stats().writes;
    const auto next = f.sync();
    if (large) {
      CHECK(says(next, error::writes_lost));
      CHECK_EQ(d.dev.stats().writes, writes);
    } else {
      CHECK(next.has_value());
      CHECK(d.dev.stats().writes > writes);
    }
  }
}

TEST_CASE("fat flush: another volume's failed flush counts as this one's") {
  on_fat::disk d(image());
  on_fat::volume f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/large", contents(6, 6000)));
  REQUIRE(f.sync());
  f.vol.other_flush_failed(); // all of it is safe
  CHECK(!f.vol.writes_lost());
  CHECK(f.sync().has_value());
  REQUIRE(f.put("/large", contents(7, 6000)));
  f.vol.other_flush_failed();
  CHECK(f.vol.writes_lost());
  CHECK(says(f.sync(), error::writes_lost));
}

TEST_CASE("fat flush: a handle or a listing of an earlier mount is refused") {
  on_fat::disk d(image());
  on_fat::volume f(d);
  REQUIRE(f.mount());
  auto file = f.open("/keep");
  auto dir = f.open("/d", {.write = false});
  REQUIRE(file);
  REQUIRE(dir);
  auto listing = f.vol.list(*dir);
  auto listed = wait(d.dev, f.vol.next(listing));
  REQUIRE(listed);
  auto from_list = f.vol.handle(*listed); // a handle as good as open()'s
  REQUIRE(f.read(from_list, 0, 10));
  listed->attributes |= fat::attr::read_only;
  auto marked = f.vol.handle(*listed);
  CHECK(says(f.write(marked, 0, contents(7, 10)), error::read_only));
  const auto refused = [&] {
    CHECK(says(f.read(from_list, 0, 10), error::invalid_argument));
    CHECK(says(f.read(*file, 0, 10), error::invalid_argument));
    CHECK(says(f.write(*file, 0, contents(7, 10)), error::invalid_argument));
    CHECK(says(f.truncate(*file, 10), error::invalid_argument));
    CHECK(says(wait(d.dev, f.vol.next(listing)), error::invalid_argument));
  };
  REQUIRE(f.unmount());
  refused();
  CHECK(says(f.sync(), error::invalid_argument));
  CHECK(says(f.create("/new"), error::invalid_argument));
  REQUIRE(f.mount());
  refused();
  f.vol.abandon();
  refused();
  CHECK(says(f.sync(), error::invalid_argument));
  REQUIRE(f.mount());
  REQUIRE(f.repair());
  refused();
  CHECK(same(f.get("/keep"), contents(2, 5000)));
}

TEST_CASE("fat: every error has a text of its own") {
  std::vector<std::string> texts;
  for (int i = 1; i <= static_cast<int>(error::writes_lost); ++i) {
    const std::string text = fat::describe(static_cast<error>(i));
    CHECK(text != "unknown error");
    for (const std::string& other : texts)
      CHECK(text != other);
    texts.push_back(text);
  }
  CHECK_EQ(std::string(fat::describe(static_cast<error>(0))), std::string("unknown error"));
}

TEST_CASE("fat: an error that is thrown keeps its code and its text") {
  const errc codes[] = {
      errc::io_failure, errc::unsupported,      errc::unsupported,      errc::malformed,
      errc::not_found,  errc::exists,           errc::invalid_argument, errc::invalid_argument,
      errc::not_empty,  errc::no_space,         errc::invalid_argument, errc::out_of_range,
      errc::read_only,  errc::invalid_argument, errc::read_only,        errc::io_failure};
  CHECK_EQ(std::size(codes), static_cast<std::size_t>(error::writes_lost));
  for (std::size_t i = 0; i < std::size(codes); ++i) {
    const auto why = static_cast<error>(i + 1);
    CHECK(to_errc(why) == codes[i]);
    CHECK_EQ(std::string(domain_of(why).describe(static_cast<std::uint16_t>(why))),
             std::string(fat::describe(why)));
  }
}
