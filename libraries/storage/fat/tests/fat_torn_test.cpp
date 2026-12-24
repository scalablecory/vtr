// fat: a power cut that tears one directory sector, byte by byte. A new entry in a deleted
// one's slot never names the old cluster, a cut during format leaves nothing that mounts, and
// repair() gives back what a torn entry hides. Each sweep has enough draws that the code
// without its fix failed at least 20 of them (tests/README.md has the counts).
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;
using block::tear_shape;

namespace {

constexpr std::array shapes{tear_shape::any, tear_shape::new_prefix};

const char* name_of(tear_shape shape) { return shape == tear_shape::any ? "any" : "new_prefix"; }

std::vector<std::byte> formatted(std::size_t blocks, fat::format_options how = {}) {
  disk d(blocks, false);
  REQUIRE(format(d, how));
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

// Cuts the power during each write of `work`, `draws` times for each, and gives the disk to
// `judge` with the power on again; returns the number of cuts.
template <class Work, class Judge>
int cut_each_write(const std::vector<std::byte>& image, tear_shape shape, unsigned draws, Work work,
                   Judge judge) {
  for (unsigned write = 1, cuts = 0;; ++write)
    for (unsigned draw = 0; draw < draws; ++draw, ++cuts) {
      disk d(image);
      d.dev.cut_power_after_writes(write, {.seed = draw * 1000ull + write, .shape = shape});
      work(d);
      if (d.dev.powered())
        return static_cast<int>(cuts); // it has fewer writes than that
      d.dev.power_on();
      judge(d);
    }
}

fat::result<fat::check_report> repair(fs<>& f, fat::repair_report* fixed = nullptr) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits), fixed));
}

std::string numbered(std::string_view stem, int i) { return std::string(stem) + std::to_string(i); }

constexpr int slots = 12;
const auto victim_bytes = [](int i) { return pattern(static_cast<std::uint32_t>(700 + i), 400); };

// A root whose first slots are deleted entries, each naming a cluster that a file of /d has
// by now, with a size of as many clusters.
std::vector<std::byte> reused_clusters(std::size_t blocks, fat::format_options how) {
  auto image = after(formatted(blocks, how), [](fs<>& f) {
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
  const auto image = reused_clusters(1024, {});
  for (const tear_shape shape : shapes) {
    int linked = 0, refused = 0;
    const int cuts = cut_each_write(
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
  disk d(formatted(1024));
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
}

TEST_CASE("fat: a slot whose clearing failed is cleared again before it is used") {
  disk d(reused_clusters(1024, {}));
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

TEST_CASE("fat: a format cut short leaves nothing that mounts") {
  const auto used = after(formatted(1024), [](fs<>& f) {
    REQUIRE(f.mkdir("/d"));
    for (int i = 0; i < 30; ++i)
      REQUIRE(f.put(numbered("/d/", i), pattern(5, 2000)));
  });
  const std::vector<std::byte> zeros(used.size()), other(used.size(), std::byte{0x55});
  for (const auto* old : {&zeros, &other, &used})
    for (const tear_shape shape : shapes) {
      int unclean = 0;
      const int cuts = cut_each_write(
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
