// exfat_repair_fuzz's oracle (`fuzz/repair_damage.hpp`) on damage made by hand: which files
// it takes as untouched, and that it sees one that is gone, shorter or changed.
#include "../fuzz/repair_damage.hpp"
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::exfat::fuzzing;

namespace {

const sample& sound() {
  static const sample one = make_sample();
  return one;
}
const kept_file& named(std::string_view path) {
  const auto at = std::ranges::find(sound().files, path, &kept_file::path);
  REQUIRE(at != sound().files.end());
  return *at;
}
// The paths of the files that are touched when the damaged volume is `image`.
std::vector<std::string> touched_in(const image_bytes& image) {
  std::vector<std::string> out;
  for (const kept_file& file : sound().files)
    if (block::testing::touched(file, sound().image, image))
      out.push_back(file.path);
  return out;
}
const kept_file* lost_in(image_bytes& image) {
  const auto on = std::make_unique<mounted>(image);
  REQUIRE(on->mount());
  return block::testing::lost_file(sound().files, sound().image, sound().image,
                                   list_files(*on, sound().image));
}
using paths = std::vector<std::string>;

} // namespace

TEST_CASE("exfat repair check: the sample has its files, chains and rows, and is sound") {
  const sample& s = sound();
  CHECK_EQ(s.files.size(), 20u);
  CHECK(!named("/even").claim.contiguous);
  CHECK(!named("/dir/odd").claim.contiguous);
  CHECK(named("/A longer name than one entry holds").claim.contiguous);
  CHECK_EQ(named("/tail").claim.size, 4000u);
  CHECK_EQ(named("/tail").bytes.size(), 700u);
  image_bytes image = s.image;
  CHECK(lost_by_repair(s, image) == nullptr);
  CHECK(lost_in(image) == nullptr);
}

TEST_CASE("exfat repair check: a file is touched through its set, chain, bits and directories") {
  const sample& s = sound();
  const auto after = [&](std::size_t at, std::byte flip) {
    image_bytes image = s.image;
    image[at] ^= flip;
    return touched_in(image);
  };
  const kept_file &even = named("/even"), &odd = named("/dir/odd");
  CHECK(after(even.entry + 40, std::byte{1}) == paths{"/even"});
  CHECK(after(s.fat + odd.claim.first * 4, std::byte{1}) == paths{"/dir/odd"});
  const std::uint64_t bit = odd.claim.first - 2;
  CHECK(after(s.bitmap + bit / 8, std::byte{1} << (bit % 8)) == paths{"/dir/odd"});
  // The data is not the damage's to touch: a repair that changes it is caught.
  CHECK(after(s.geo.cluster_sector(static_cast<std::uint32_t>(odd.claim.first)) * 512, std::byte{1})
            .empty());
  // A directory's set takes everything below it with it.
  const auto dir = std::ranges::find_if(s.sets, [&](const sample::set_place& set) {
    return std::to_integer<int>(s.image[set.at + 4]) & 0x10;
  });
  REQUIRE(dir != s.sets.end());
  CHECK(after(dir->at + 40, std::byte{1}) == (paths{"/dir/odd", "/dir/deeper/last"}));
  // An end mark hides what follows it in its directory; another mark hides nothing.
  image_bytes image = s.image;
  image[odd.entry] = std::byte{0};
  CHECK(touched_in(image) == (paths{"/dir/odd", "/dir/deeper/last"}));
  image[odd.entry] = std::byte{0x05};
  CHECK(touched_in(image) == paths{"/dir/odd"});
}

TEST_CASE("exfat repair check: a file gone, cut or changed is lost") {
  const sample& s = sound();
  const kept_file& first = named("/first");
  image_bytes image = s.image;
  image[first.entry] = std::byte{0x05}; // deleted
  CHECK(lost_in(image) == &first);
  image = s.image;
  image[s.geo.cluster_sector(static_cast<std::uint32_t>(first.claim.first)) * 512 + 99] ^=
      std::byte{1};
  CHECK(lost_in(image) == &first);
  image = s.image;
  store_le64(&image[first.entry + 32 + 8], 99);
  store_le64(&image[first.entry + 32 + 24], 99);
  seal(image, first.entry);
  CHECK(lost_in(image) == &first);
}

TEST_CASE("exfat repair check: what was never written may be cut, not what was") {
  const sample& s = sound();
  const kept_file& tail = named("/tail");
  const auto cut_to = [&](std::uint64_t size) {
    image_bytes image = s.image;
    store_le64(&image[tail.entry + 32 + 8], std::min<std::uint64_t>(size, 700));
    store_le64(&image[tail.entry + 32 + 24], size);
    seal(image, tail.entry);
    return lost_in(image);
  };
  CHECK(cut_to(1024) == nullptr);
  CHECK(cut_to(699) == &tail);
}

TEST_CASE("exfat repair check: a file under another's entry counts when that made its claim") {
  const sample& s = sound();
  const kept_file &first = named("/first"), &other = named("/none");
  image_bytes damaged = s.image;
  damaged[other.entry + 33] = damaged[first.entry + 33];
  std::memcpy(&damaged[other.entry + 40], &damaged[first.entry + 40], 24);
  seal(damaged, other.entry);
  image_bytes repaired = damaged;
  repaired[first.entry] = std::byte{0x05};
  const auto lost = [&](const image_bytes& before) {
    const auto on = std::make_unique<mounted>(repaired);
    REQUIRE(on->mount());
    return block::testing::lost_file(s.files, s.image, before, list_files(*on, before));
  };
  CHECK(lost(damaged) == nullptr);
  store_le64(&damaged[other.entry + 32 + 24], 101); // another length: not the same file
  CHECK(lost(damaged) == &first);
}
