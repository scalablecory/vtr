// exfat: a power cut that tears one sector, byte by byte. What a torn directory sector does to
// the file being changed and to the others, sets behind a directory's end, and a format cut
// short. tests/README.md says how often the code without each fix failed.
#include "harness.hpp"

#include <vtr/block/testing/torn_writes.hpp>
#include <vtr/core/endian.hpp>

#include <array>
#include <cstdio>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::exfat::testing;
using block::tear_shape;
using block::testing::cut_each_write;
using block::testing::tear_writes;

namespace {

constexpr std::array shapes{tear_shape::any, tear_shape::new_prefix};

const char* name_of(tear_shape shape) { return shape == tear_shape::any ? "any" : "new_prefix"; }

// A sanitizer or an unoptimized build looks at the same code with fewer draws, or the test takes
// over a minute.
#if defined(__SANITIZE_ADDRESS__) || !defined(__OPTIMIZE__)
constexpr unsigned draws = 500;
#elif defined(__has_feature)
constexpr unsigned draws = __has_feature(address_sanitizer) ? 500 : 2000;
#else
constexpr unsigned draws = 2000;
#endif

constexpr std::size_t small = 2048; // blocks of the volumes here, the fewest that exFAT allows

std::vector<std::byte> formatted() {
  disk d(small, false);
  REQUIRE(format(d, tiny_clusters()));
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

std::string numbered(std::string_view stem, int i) { return std::string(stem) + std::to_string(i); }

bool begins_with(const exfat::result<std::vector<std::byte>>& got,
                 std::span<const std::byte> want) {
  return got && got->size() >= want.size() && std::equal(want.begin(), want.end(), got->begin());
}

constexpr int victims = 12;
const auto victim_bytes = [](int i) { return pattern(static_cast<std::uint32_t>(700 + i), 400); };

// A root whose first free entries are deleted sets, each naming a cluster that a file of /d has
// by now.
std::vector<std::byte> reused_clusters() {
  auto image = after(formatted(), [](fs<>& f) {
    REQUIRE(f.mkdir("/d"));
    for (int i = 0; i < victims; ++i)
      REQUIRE(f.put(numbered("/OLD", i), pattern(static_cast<std::uint32_t>(i), 300)));
    for (int i = 0; i < victims; ++i)
      REQUIRE(f.remove(numbered("/OLD", i)));
  });
  return after(image, [](fs<>& f) { // a new mount starts at the first free cluster again
    for (int i = 0; i < victims; ++i)
      REQUIRE(f.put(numbered("/d/V", i), victim_bytes(i)));
  });
}

int lost_victims(fs<>& f) {
  int lost = 0;
  for (int i = 0; i < victims; ++i)
    lost += !same(f.get(numbered("/d/V", i)), victim_bytes(i));
  return lost;
}

// Tears a write of `work`, done until it returns false, `draws` times. The files that it does
// not touch must be whole, and the plain repair must settle every case.
template <class Work>
void expect_victims_kept(const char* what, Work work) {
  static const auto image = reused_clusters();
  for (const tear_shape shape : shapes) {
    int linked = 0, refused = 0, lost = 0;
    const unsigned cuts = tear_writes<disk>(
        image, shape, draws, 0,
        [&](disk& d) {
          fs f(d);
          if (!f.mount())
            return;
          for (int i = 0; work(f, i); ++i) {
          }
          (void)f.sync();
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          linked += f.check().cross_links != 0;
          if (!f.repair()) {
            ++refused;
            return;
          }
          expect_clean(f.check());
          lost += lost_victims(f);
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

TEST_CASE("exfat: a torn sector never gives a new file another one's cluster") {
  expect_victims_kept("new files", [](fs<>& f, int i) {
    return i < 12 && f.put(numbered("/NEW", i), pattern(900, 100)) && f.sync();
  });
}

TEST_CASE("exfat: a torn sector never gives a new directory another one's cluster") {
  expect_victims_kept("directories", [](fs<>& f, int i) {
    return i < 8 && f.mkdir(numbered("/DIR", i)) && f.sync();
  });
}

TEST_CASE("exfat: a torn sector never gives a file written anew another one's cluster") {
  expect_victims_kept("written anew", [](fs<>& f, int i) {
    return i < 8 && f.put(numbered("/NEW", i % 2), pattern(900, 100)) && f.sync();
  });
}

TEST_CASE("exfat: a file whose entry set is torn keeps the bytes an earlier sync made durable") {
  constexpr int logs = 4;
  // Within a cluster; into the next one, which another log has (it gets a chain); with a low
  // byte of the length that falls; into free clusters.
  constexpr std::array<std::size_t, logs> synced{240, 500, 1000, 3000}, grown{300, 530, 1100, 5000};
  std::array<std::vector<std::byte>, logs> bytes;
  for (std::size_t i = 0; i < logs; ++i)
    bytes[i] = pattern(static_cast<std::uint32_t>(40 + i), grown[i]);
  const auto lines = [&](int i) {
    return std::span<const std::byte>(bytes[static_cast<std::size_t>(i)]);
  };
  const auto kept = [&](int i) { return lines(i).first(synced[static_cast<std::size_t>(i)]); };
  const auto image = after(formatted(), [&](fs<>& f) {
    for (int i = 0; i < logs; ++i)
      REQUIRE(f.put(numbered("/LOG", i), kept(i)));
  });
  for (const tear_shape shape : shapes) {
    int torn = 0, gone = 0, cut = 0;
    const unsigned cuts = tear_writes<disk>(
        image, shape, draws, 1, // the directory's sector
        [&](disk& d) {
          fs f(d);
          if (!f.mount({.time = exfat::timestamp(2026, 12, 24, 11, 22, 44)}))
            return;
          for (int i = 0; i < logs; ++i) {
            auto file = f.open(numbered("/LOG", i));
            if (!file || !f.write(*file, kept(i).size(), lines(i).subspan(kept(i).size())))
              return;
          }
          (void)f.sync();
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          const std::uint32_t bad = f.check().bad_sets;
          torn += bad != 0;
          std::uint32_t unread = 0; // a lookup says that the log is there, and damaged
          for (int i = 0; i < logs; ++i)
            unread += f.stat(numbered("/LOG", i)).error_or(exfat::error{}) == exfat::error::corrupt;
          CHECK_EQ(unread, bad);
          exfat::repair_report fixed;
          REQUIRE(f.repair(&fixed));
          CHECK_EQ(fixed.recovered, bad);
          CHECK_EQ(fixed.notes, bad);
          expect_clean(f.check());
          for (int i = 0; i < logs; ++i) {
            const auto got = f.get(numbered("/LOG", i));
            gone += !got;
            cut += got && !begins_with(got, kept(i));
          }
        });
    std::printf("appends, %s: of %u cuts %d with a torn set; %d files gone, %d cut short\n",
                name_of(shape), cuts, torn, gone, cut);
    CHECK_EQ(cuts, draws);
    CHECK(torn >= 20);
    CHECK_EQ(gone, 0);
    CHECK_EQ(cut, 0);
  }
}

// A directory whose parent has no room for a copy of its set gets its new length in place.
TEST_CASE("exfat: a directory whose entry set is torn keeps the files in it") {
  constexpr int old_files = 5; // they fill the directory's one cluster but for an entry
  const auto image = after(formatted(), [](fs<>& f) {
    REQUIRE(f.mkdir("/p"));
    REQUIRE(f.mkdir("/p/q"));
    for (int i = 0; i < 4; ++i) // with /p/q's, all of /p's one cluster but for an entry
      REQUIRE(f.create(numbered("/p/", i)));
    for (int i = 0; i < old_files; ++i)
      REQUIRE(f.put(numbered("/p/q/V", i), victim_bytes(i)));
  });
  for (const tear_shape shape : shapes) {
    int torn = 0, lost = 0;
    const unsigned cuts = tear_writes<disk>(
        image, shape, draws, 2, // the last two have the set
        [](disk& d) {
          fs f(d);
          if (f.mount() && f.put("/p/q/NEW", victim_bytes(99)))
            (void)f.sync();
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          torn += f.stat("/p/q").error_or(exfat::error{}) == exfat::error::corrupt;
          REQUIRE(f.repair());
          expect_clean(f.check());
          for (int i = 0; i < old_files; ++i)
            lost += !same(f.get(numbered("/p/q/V", i)), victim_bytes(i));
        });
    std::printf("directory, %s: of %u cuts %d with its set torn; %d files lost\n", name_of(shape),
                cuts, torn, lost);
    CHECK(torn >= 10);
    CHECK_EQ(lost, 0);
  }
}

// A cut can write a directory's second sector and lose its first: the sets there stand behind
// the end mark, unseen, until new ones before them move it.
TEST_CASE("exfat: a set behind the directory's end does not come back when the end moves") {
  constexpr int in_first = 5; // sets of three entries that a sector holds, one entry left over
  std::uint64_t sector = 0;   // the first of /n's two
  auto image = [&] {
    disk d(small, false);
    REQUIRE(format(d, {.sectors_per_cluster = 2}));
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/n"));
    for (int i = 0; i < 2 * in_first; ++i)
      REQUIRE(f.put(numbered("/n/S", i), victim_bytes(i)));
    sector = f.vol.geometry().cluster_sector(f.stat("/n")->first_cluster);
    REQUIRE(f.unmount());
    return d.media;
  }();
  std::fill_n(image.begin() + static_cast<std::ptrdiff_t>(sector * 512), 512, std::byte{0});
  image = after(image, [](fs<>& f) { // the files of /d take the clusters that the sets name
    CHECK(f.list("/n").empty());
    REQUIRE(f.repair());
    REQUIRE(f.mkdir("/d"));
    for (int i = 0; i < victims; ++i)
      REQUIRE(f.put(numbered("/d/V", i), victim_bytes(i)));
    expect_clean(f.check());
  });
  const auto expect_none = [](fs<>& f, std::size_t most) {
    CHECK(f.list("/n").size() <= most);
    expect_clean(f.check());
    CHECK_EQ(lost_victims(f), 0);
  };
  // With a first name of two entries the fifth set ends with the sector, and the new end mark
  // is the first entry of the next one.
  const auto fill = [](fs<>& f, int files, bool two_entries = false) {
    for (int i = 0; i < files; ++i)
      if (!f.create(numbered(two_entries && i == 0 ? "/n/more than fifteen" : "/n/N", i)))
        return;
    (void)f.sync();
  };
  for (const int files : {1, in_first, in_first + 1, in_first + 3}) {
    disk d(image, false);
    fs f(d);
    REQUIRE(f.mount());
    fill(f, files);
    CHECK_EQ(f.list("/n").size(), static_cast<std::size_t>(files));
    expect_none(f, static_cast<std::size_t>(files));
  }
  for (const bool two_entries : {false, true}) {
    const int files = two_entries ? in_first : in_first + 1;
    for (const tear_shape shape : shapes)
      cut_each_write<disk>(
          image, shape, draws / 50,
          [&](disk& d) {
            fs f(d);
            if (f.mount())
              fill(f, files, two_entries);
          },
          [&](disk& d) {
            fs f(d);
            REQUIRE(f.mount());
            CHECK(f.list("/n").size() <= static_cast<std::size_t>(files)); // a repair deletes them
            REQUIRE(f.repair());
            expect_none(f, static_cast<std::size_t>(files));
          });
  }
}

TEST_CASE("exfat: a format cut short leaves nothing that mounts and is not clean") {
  const auto used = after(formatted(), [](fs<>& f) {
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
      int unclean = 0, mounted = 0;
      const int cuts = cut_each_write<disk>(
          *old, shape, draws / 50, [](disk& d) { (void)format(d, tiny_clusters()); },
          [&](disk& d) {
            fs f(d);
            if (!f.mount({.read_only = true}))
              return;
            ++mounted;
            auto r = f.check();
            r.bad_boot_regions = 0; // the other region is good, and the volume whole
            unclean += !r.clean();
          });
      std::printf("format, first byte %02x, %s: %d cuts, %d mount, %d of them unclean\n",
                  std::to_integer<unsigned>((*old)[0]), name_of(shape), cuts, mounted, unclean);
      CHECK_EQ(unclean, 0);
    }
}

// A FAT16 volume has its FAT in sector 12, where exFAT has a boot sector: a cut leaves its
// boot sector without a signature, or every byte of the volume as it was. Only its start program
// can have lost some, for a part of the format's mark lies there (partition/begin_format.hpp).
TEST_CASE("exfat: a format cut short leaves an old FAT volume whole or without a boot sector") {
  const auto has_all = [](const std::vector<std::byte>& now, const std::vector<std::byte>& old) {
    constexpr std::ptrdiff_t program = 120, signature = 510;
    return std::equal(now.begin(), now.begin() + program, old.begin()) &&
           std::equal(now.begin() + signature, now.end(), old.begin() + signature, old.end());
  };
  std::vector<std::byte> fat = pattern(77, small * 512); // every sector says something
  std::memcpy(fat.data(), "\xeb\x3c\x90vtr     ", 11);
  fat[510] = std::byte{0x55};
  fat[511] = std::byte{0xaa};
  for (const tear_shape shape : shapes) {
    int whole = 0, damaged = 0, unclean = 0;
    cut_each_write<disk>(
        fat, shape, draws / 50, [](disk& d) { (void)format(d, tiny_clusters()); },
        [&](disk& d) {
          if (d.media[0] == std::byte{0xeb} && d.media[1] == std::byte{0x3c} &&
              d.media[510] == std::byte{0x55} && d.media[511] == std::byte{0xaa})
            ++(has_all(d.media, fat) ? whole : damaged);
          fs f(d);
          if (!f.mount({.read_only = true}))
            return;
          auto r = f.check();
          r.bad_boot_regions = 0;
          unclean += !r.clean();
        });
    std::printf("format over FAT, %s: %d whole, %d damaged; %d unclean as exFAT\n", name_of(shape),
                whole, damaged, unclean);
    CHECK(whole > 0);
    CHECK_EQ(damaged, 0);
    CHECK_EQ(unclean, 0);
  }
}

// All 24 sectors of the two boot regions have to be written before one of them mounts, which
// no sweep meets by chance: so the state before their first write is looked at.
TEST_CASE("exfat: a format writes its boot regions when all they describe is durable") {
  constexpr std::size_t regions = 24;
  const std::vector<std::byte> other(small * 512, std::byte{0x55});
  disk whole(other);
  REQUIRE(format(whole, tiny_clusters()));
  const auto same_behind = [&](const disk& d) {
    return std::equal(d.media.begin() + regions * 512, d.media.end(),
                      whole.media.begin() + regions * 512);
  };
  const unsigned cuts = tear_writes<disk>(
      other, tear_shape::any, 2 * regions, regions,
      [](disk& d) { (void)format(d, tiny_clusters()); }, [&](disk& d) { CHECK(same_behind(d)); });
  CHECK_EQ(cuts, 2 * regions);
}
