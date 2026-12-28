// fat: a power cut that tears one directory sector, byte by byte. A new entry in a deleted
// one's slot never names the old cluster, a cut during format leaves nothing that mounts, and
// repair() gives back what a torn entry hides. tests/README.md says how many draws of each
// sweep the code without its fix failed; the seeds are fixed, so the same ones fail again.
#include "harness.hpp"

#include <vtr/block/testing/torn_writes.hpp>
#include <vtr/core/endian.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;
using block::tear_shape;
using block::testing::cut_each_write;
using block::testing::tear_writes;

namespace {

constexpr std::array shapes{tear_shape::any, tear_shape::new_prefix};

const char* name_of(tear_shape shape) { return shape == tear_shape::any ? "any" : "new_prefix"; }

constexpr std::size_t small = 128; // blocks of most volumes here: a sweep copies them for each cut

std::vector<std::byte> formatted(std::size_t blocks) {
  disk d(blocks, false);
  REQUIRE(format(d));
  return d.media;
}

// The image after `work` on a volume mounted from `image`, unmounted.
template <class F>
std::vector<std::byte> after(const std::vector<std::byte>& image, F work) {
  disk d(image, false);
  fs f(d);
  REQUIRE(f.mount());
  work(f);
  REQUIRE(f.unmount());
  return d.media;
}

fat::result<fat::check_report> repair(fs<>& f, fat::repair_report* fixed = nullptr) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits), fixed));
}
fat::result<fat::check_report> repair(fs<>& f, fat::repair_options how,
                                      fat::repair_report* fixed = nullptr) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits), how, fixed));
}
bool begins_with(const fat::result<std::vector<std::byte>>& got, std::span<const std::byte> want) {
  return got && got->size() >= want.size() && std::equal(want.begin(), want.end(), got->begin());
}

std::string numbered(std::string_view stem, int i) { return std::string(stem) + std::to_string(i); }

constexpr int slots = 12;
const auto victim_bytes = [](int i) { return pattern(static_cast<std::uint32_t>(700 + i), 400); };

// A root whose first slots are deleted entries, each naming a cluster that a file of /d has
// by now, with a size of as many clusters.
std::vector<std::byte> reused_clusters() {
  auto image = after(formatted(small), [](fs<>& f) {
    REQUIRE(f.mkdir("/d"));
    for (int i = 0; i < slots; ++i)
      REQUIRE(f.put(numbered("/OLD", i), pattern(static_cast<std::uint32_t>(i), 300)));
    for (int i = 0; i < slots; ++i)
      REQUIRE(f.remove(numbered("/OLD", i)));
  });
  return after(image, [](fs<>& f) { // a new mount starts at the first free cluster again
    for (int i = 0; i < slots; ++i)
      REQUIRE(f.put(numbered("/d/V", i), victim_bytes(i)));
  });
}

void expect_victims(fs<>& f) {
  for (int i = 0; i < slots; ++i)
    CHECK(same(f.get(numbered("/d/V", i)), victim_bytes(i)));
}

} // namespace

TEST_CASE("fat: a new entry in a deleted one's slot never names the old cluster") {
  const auto image = reused_clusters();
  for (const tear_shape shape : shapes) {
    int linked = 0, refused = 0;
    const int cuts = cut_each_write<disk>(
        image, shape, shape == tear_shape::any ? 1000u : 100u,
        [](disk& d) {
          fs f(d);
          if (!f.mount())
            return;
          for (int i = 0; i < slots; ++i)
            if (!f.create(numbered("/NEW", i)))
              return;
          (void)f.sync();
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          linked += f.check().cross_links != 0;
          refused += !repair(f);
          expect_victims(f);
        });
    std::printf("reused slots, %s: %d cuts, %d cross-linked, %d refused by repair\n",
                name_of(shape), cuts, linked, refused);
    CHECK_EQ(linked, 0);
    CHECK_EQ(refused, 0);
  }
}

TEST_CASE("fat: only a create in a slot that names a cluster costs a write and a flush more") {
  struct cost {
    std::uint64_t writes, flushes;
    bool operator==(const cost&) const = default;
  };
  disk d(formatted(small));
  fs f(d);
  REQUIRE(f.mount());
  const auto of_create = [&](const char* path) {
    const auto before = d.dev.stats();
    REQUIRE(f.create(path));
    REQUIRE(f.sync());
    const auto now = d.dev.stats();
    return cost{now.writes - before.writes, now.flushes - before.flushes};
  };
  const cost plain = of_create("/A");
  CHECK(plain == cost{1, 1});
  REQUIRE(f.remove("/A")); // it had no cluster
  CHECK(of_create("/B") == plain);
  REQUIRE(f.put("/B", pattern(1, 100)));
  REQUIRE(f.remove("/B")); // the slot names the cluster it had
  REQUIRE(f.sync());
  CHECK(of_create("/C") == cost{2, 2});
  REQUIRE(f.remove("/C"));
  CHECK(of_create("/D") == plain); // cleared once
  REQUIRE(f.create("/E"));
  CHECK(of_create("/F") == plain); // both in one write: a create does not sync by itself
}

TEST_CASE("fat: a file's first bytes and a directory cost a write and a flush more, once") {
  disk d(formatted(small)); // one sector a cluster, two FATs of one sector
  fs f(d);
  REQUIRE(f.mount());
  const auto expect_cost = [&](const char* what, std::uint64_t writes, std::uint64_t flushes,
                               auto work) {
    const auto before = d.dev.stats();
    REQUIRE(work());
    REQUIRE(f.sync());
    const auto now = d.dev.stats();
    std::printf("%s: %llu writes, %llu flushes\n", what,
                static_cast<unsigned long long>(now.writes - before.writes),
                static_cast<unsigned long long>(now.flushes - before.flushes));
    CHECK_EQ(now.writes - before.writes, writes);
    CHECK_EQ(now.flushes - before.flushes, flushes);
  };
  const auto bytes = pattern(1, 100);
  // The data, two FATs, each flushed by itself, and the directory's sector twice.
  expect_cost("a new file", 5, 5, [&] { return f.put("/A", bytes).has_value(); });
  auto log = f.open("/A");
  REQUIRE(log);
  expect_cost("an append", 2, 2, [&] { return f.write(*log, 100, bytes).has_value(); });
  expect_cost("an append into the next cluster", 5, 4,
              [&] { return f.write(*log, 200, pattern(1, 400)).has_value(); });
  expect_cost("eight new files", 12, 5, [&] {
    bool made = true;
    for (int i = 0; i < 8; ++i)
      made = made && f.put(numbered("/B", i), bytes);
    return made;
  });
  expect_cost("a directory, which has its whole name or none", 5, 5,
              [&] { return f.mkdir("/D").has_value(); });
  expect_cost("a file written anew", 6, 6, [&] { return f.put("/B0", bytes).has_value(); });
}

// A cut can write a directory's second sector and lose its first: the entries there stand
// behind the end mark, unseen, until new ones before them move it.
TEST_CASE("fat: an entry behind the directory's end does not come back when the end moves") {
  constexpr int in_first = 14; // with /d's two slots, the root's first sector
  for (const tear_shape shape : shapes) {
    auto image = after(formatted(small), [](fs<>& f) {
      REQUIRE(f.mkdir("/d"));
      REQUIRE(f.put("/d/V", victim_bytes(0)));
    });
    std::uint64_t root = 0;
    std::uint32_t victim = 0;
    {
      disk d(image, false);
      fs f(d);
      REQUIRE(f.mount({.read_only = true}));
      root = f.vol.geometry().root_start;
      victim = f.stat("/d/V")->first_cluster;
    }
    std::byte* stale = image.data() + (root + 1) * 512;
    for (int i = 0; i < 16; ++i, stale += 32) { // each names the victim's cluster
      std::memcpy(stale, "STALE0  BIN", 11);
      stale[5] = static_cast<std::byte>('A' + i);
      stale[11] = std::byte{0x20};
      store_le16(stale + 26, static_cast<std::uint16_t>(victim));
      store_le32(stale + 28, 400);
    }
    const auto fill = [](fs<>& f) { // the last one's four slots are in the second sector
      for (int i = 0; i < in_first; ++i)
        if (!f.create(numbered("/N", i)))
          return;
      if (f.sync() && f.create("/New, with a name of forty-one characters"))
        (void)f.sync();
    };
    const auto expect_none = [](fs<>& f) {
      for (const std::string& name : f.list("/"))
        CHECK(!name.starts_with("STALE"));
      expect_clean(f.check());
      CHECK(same(f.get("/d/V"), victim_bytes(0)));
    };
    {
      disk d(image, false);
      fs f(d);
      REQUIRE(f.mount());
      fill(f);
      CHECK_EQ(f.list("/").size(), in_first + 2uz);
      expect_none(f);
    }
    cut_each_write<disk>(
        image, shape, 200,
        [&](disk& d) {
          fs f(d);
          if (f.mount())
            fill(f);
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          REQUIRE(repair(f));
          expect_none(f);
        });
  }
}

TEST_CASE("fat: a slot whose clearing failed is cleared again before it is used") {
  disk d(reused_clusters());
  fs f(d);
  REQUIRE(f.mount());
  const std::uint64_t root = f.vol.geometry().root_start;
  d.dev.fail_writes(root, 1);
  CHECK(f.create("/NEW0").error() == fat::error::io);
  d.dev.fail_writes(0, 0);
  const auto before = d.dev.stats();
  REQUIRE(f.create("/NEW1"));
  CHECK_EQ(d.dev.stats().writes - before.writes, 1u); // before the entry is written at all
  // /OLD0's slot, after the two of /d (a long name's and its own).
  const std::byte* slot = d.media.data() + root * 512 + 2uz * 32;
  CHECK(slot[0] == std::byte{0xe5});
  CHECK_EQ(load_le16(slot + 26), 0u);
}

namespace {

constexpr int old_files = 40, new_files = 8;
// Half are as long as a new file: with its first cluster too, they make the same claim.
std::vector<std::byte> old_bytes(int i) {
  return pattern(static_cast<std::uint32_t>(i), i % 2 == 0 ? 100u : 90u);
}

// The old files stand on the clusters 3 to 44, and the next one to be had is past 256: its
// number, torn between the two bytes, is that of an old file. /E are empty, /L have a cluster.
const std::vector<std::byte>& past_256() {
  static const auto image = after(formatted(330), [](fs<>& f) {
    REQUIRE(f.mkdir("/d"));
    for (int i = 0; i < old_files; ++i)
      REQUIRE(f.put(numbered("/d/", i), old_bytes(i)));
    REQUIRE(f.put("/FILL", pattern(902, 217uz * 512)));
    for (int i = 0; i < new_files; ++i) {
      REQUIRE(f.create(numbered("/E", i)));
      REQUIRE(f.put(numbered("/L", i), pattern(901, 100)));
    }
    CHECK_EQ(f.stat("/d/39")->first_cluster, 44u);
    CHECK_EQ(f.stat("/L0")->first_cluster, 262u);
  });
  return image;
}

// A sanitizer, an unoptimized build or an emulator (CMakeLists.txt) looks at the same code with
// fewer draws, or the test takes over a minute.
#if defined(__SANITIZE_ADDRESS__) || !defined(__OPTIMIZE__) || defined(FAT_TESTS_EMULATED)
constexpr unsigned draws = 1000;
#elif defined(__has_feature)
constexpr unsigned draws = __has_feature(address_sanitizer) ? 1000 : 5000;
#else
constexpr unsigned draws = 5000;
#endif

// Tears one of the last `of` writes of `work`, done `times` times. The old files must be whole,
// the plain repair must settle every case, and no two entries may ever claim one cluster.
template <class Work>
void expect_no_shared_cluster(const char* what, std::uint64_t of, int times, Work work) {
  for (const tear_shape shape : shapes) {
    int linked = 0, refused = 0, lost = 0;
    const unsigned cuts = tear_writes<disk>(
        past_256(), shape, draws, of,
        [&](disk& d) {
          fs f(d);
          if (!f.mount())
            return;
          for (int i = 0; i < times; ++i)
            if (!work(f, i))
              return;
          (void)f.sync();
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          linked += f.check().cross_links != 0;
          if (!repair(f)) {
            ++refused;
            return;
          }
          expect_clean(f.check());
          for (int i = 0; i < old_files; ++i)
            lost += !same(f.get(numbered("/d/", i)), old_bytes(i));
        });
    std::printf("%s, %s: of %u cuts %d cross-linked, %d refused; %d old files lost\n", what,
                name_of(shape), cuts, linked, refused, lost);
    CHECK_EQ(cuts, draws);
    CHECK_EQ(linked, 0);
    CHECK_EQ(refused, 0);
    CHECK_EQ(lost, 0);
  }
}

} // namespace

TEST_CASE("fat: a power cut never puts a new file on another one's cluster") {
  expect_no_shared_cluster("new files", 2, 8, [](fs<>& f, int i) {
    return f.put(numbered("/NEW", i), pattern(900, 100)).has_value();
  });
}

TEST_CASE("fat: a power cut never puts an empty file's first bytes on another one's cluster") {
  expect_no_shared_cluster("empty files", 2, 8, [](fs<>& f, int i) {
    return f.put(numbered("/E", i), pattern(900, 100)).has_value();
  });
}

TEST_CASE("fat: a power cut never puts a new directory on another entry's cluster") {
  expect_no_shared_cluster("directories", 2, 1,
                           [](fs<>& f, int i) { return f.mkdir(numbered("/DIR", i)).has_value(); });
}

TEST_CASE("fat: a power cut never puts a file written anew on another one's cluster") {
  expect_no_shared_cluster("files made empty", 4, 1,
                           [](fs<>& f, int i) { return f.put(numbered("/L", i), {}).has_value(); });
  expect_no_shared_cluster("files rewritten", 2, 1, [](fs<>& f, int i) {
    return f.put(numbered("/L", i), pattern(900, 100)).has_value();
  });
}

// 240 and 16 more is 256: torn between its two low bytes, the size is 0.
TEST_CASE("fat: repair keeps the synced bytes of a file whose size was torn, when asked") {
  constexpr int logs = 14;
  std::vector<std::vector<std::byte>> lines;
  for (std::uint32_t i = 0; i < logs; ++i)
    lines.push_back(pattern(i, 256));
  const auto synced = [&](int i) {
    return std::span<const std::byte>(lines[static_cast<std::size_t>(i)]).first(240);
  };
  const auto more = [&](int i) {
    return std::span<const std::byte>(lines[static_cast<std::size_t>(i)]).subspan(240);
  };
  const auto image = after(formatted(small), [&](fs<>& f) {
    for (int i = 0; i < logs; ++i)
      REQUIRE(f.put(numbered("/LOG", i), synced(i)));
  });
  for (const tear_shape shape : shapes) {
    int torn = 0;
    const unsigned cuts = tear_writes<disk>(
        image, shape, draws, 1,
        [&](disk& d) {
          fs f(d);
          if (!f.mount())
            return;
          for (int i = 0; i < logs; ++i) {
            auto file = f.open(numbered("/LOG", i));
            if (!file || !f.write(*file, 240, more(i)))
              return;
          }
          (void)f.sync();
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          std::uint32_t shorter = 0;
          for (int i = 0; i < logs; ++i)
            shorter += f.stat(numbered("/LOG", i))->size < 240;
          torn += shorter != 0;
          fat::repair_report fixed;
          REQUIRE(repair(f, {.keep_tails = true}, &fixed));
          CHECK_EQ(fixed.tails, shorter);
          CHECK_EQ(fixed.notes, shorter);
          for (int i = 0; i < logs; ++i)
            CHECK(begins_with(f.get(numbered("/LOG", i)), synced(i)));
        });
    std::printf("torn sizes, %s: %d with a file cut short\n", name_of(shape), torn);
    CHECK_EQ(cuts, draws);
    CHECK(torn >= static_cast<int>(draws / 1000));
  }
}

TEST_CASE("fat: a copy cut short is finished by the next repair") {
  const auto shared = [] {
    auto image = after(formatted(small), [](fs<>& f) {
      REQUIRE(f.put("/A", pattern(1, 1500)));
      REQUIRE(f.put("/B", pattern(2, 1500)));
    });
    disk d(image, false);
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    const auto a = f.stat("/A"), b = f.stat("/B");
    REQUIRE(a && b);
    std::byte* entry = image.data() + b->where().lba * 512 + b->where().offset;
    store_le16(entry + 26, static_cast<std::uint16_t>(a->first_cluster));
    store_le32(entry + 28, 1400);
    return image;
  }();
  constexpr fat::repair_options how{.on_shared = fat::shared_clusters::copy};
  const auto a = pattern(1, 1500);
  const auto b = std::span<const std::byte>(a).first(1400);
  for (const tear_shape shape : shapes) {
    const int cuts = cut_each_write<disk>(
        shared, shape, 100,
        [&](disk& d) {
          fs f(d);
          if (f.mount())
            (void)repair(f, how);
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          REQUIRE(repair(f, how));
          CHECK(same(f.get("/A"), a));
          CHECK(same(f.get("/B"), b));
          expect_clean(f.check());
        });
    CHECK(cuts >= 500);
  }
}

TEST_CASE("fat: a format cut short leaves nothing that mounts") {
  const auto used = after(formatted(small), [](fs<>& f) {
    REQUIRE(f.mkdir("/d"));
    for (int i = 0; i < 10; ++i)
      REQUIRE(f.put(numbered("/d/", i), pattern(5, 2000)));
  });
  // `other`: a first sector with the signature and no volume, as a partition table is.
  std::vector<std::byte> other(used.size(), std::byte{0x55});
  other[511] = std::byte{0xaa};
  const std::vector<std::byte> zeros(used.size());
  const std::vector<std::byte>* const disks[] = {&zeros, &other, &used};
  for (const auto* old : disks)
    for (const tear_shape shape : shapes) {
      int unclean = 0;
      const int cuts = cut_each_write<disk>(
          *old, shape, 300, [](disk& d) { (void)format(d); },
          [&](disk& d) {
            fs f(d);
            if (f.mount({.read_only = true}))
              unclean += !f.check().clean();
          });
      std::printf("format, first byte %02x, %s: %d cuts, %d mount unclean\n",
                  std::to_integer<unsigned>((*old)[0]), name_of(shape), cuts, unclean);
      CHECK_EQ(unclean, 0);
    }
}
