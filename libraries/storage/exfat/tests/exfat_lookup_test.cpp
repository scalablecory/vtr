// exFAT's two searches: a name in a directory and a free cluster in the bitmap. Each skips
// most of what it passes, so each is compared with one that skips nothing: a lookup with a
// listing (next() checks and decodes every set) over damaged directories, the bitmap search
// with one that tests a bit at a time.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace vtr;
using namespace vtr::exfat::testing;

namespace {
// `name` as a lookup compares it.
std::u16string folded(const exfat::upcase_map& map, std::string_view name) {
  exfat::name16 units;
  REQUIRE(exfat::to_utf16(name, units));
  std::u16string out(units.view());
  for (char16_t& unit : out)
    unit = map.up(unit);
  return out;
}

// The first set of the directory `path` that a listing gives with this name.
std::optional<exfat::entry_info> listed(fs<>& vol, std::string_view path, std::string_view name) {
  const auto dir = vol.open(path, {.write = false});
  REQUIRE(dir);
  exfat::dir_cursor cursor = vol.vol.list(*dir);
  const std::u16string wanted = folded(vol.vol.upcase(), name);
  for (;;) {
    const auto entry = wait(vol.drive.dev, vol.vol.next(cursor));
    if (!entry) {
      CHECK(entry.error() == exfat::error::not_found);
      return std::nullopt;
    }
    if (folded(vol.vol.upcase(), entry->name_view()) == wanted)
      return *entry;
  }
}

// A disk with a directory of files, whose entries a case edits in the media.
struct edited {
  edited() : drive(small_blocks, false) { REQUIRE(format(drive, tiny_clusters())); }

  void make(const std::vector<std::string>& files) {
    fs f(drive);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/dir"));
    for (const std::string& name : files) {
      REQUIRE(f.create("/dir/" + name));
      const auto entry = f.stat("/dir/" + name);
      REQUIRE(entry);
      sets.push_back(*entry);
    }
    REQUIRE(f.unmount());
  }
  std::byte* at(const exfat::entry_info& set, std::size_t entry) {
    return drive.media.data() + entry_offset(set, entry);
  }
  // Makes the checksum right again after an edit.
  void reseal(const exfat::entry_info& set) {
    std::vector<std::byte> bytes(std::size_t{set.slot_count} * 32);
    for (std::uint8_t k = 0; k < set.slot_count; ++k)
      std::memcpy(bytes.data() + 32 * k, at(set, k), 32);
    store_le16(at(set, 0) + 2, exfat::set_checksum(bytes));
  }
  // Writes `from`'s entries over those of `to`, which has as many.
  void copy(const exfat::entry_info& from, const exfat::entry_info& to) {
    REQUIRE(from.slot_count == to.slot_count);
    for (std::uint8_t k = 0; k < from.slot_count; ++k)
      std::memcpy(at(to, k), at(from, k), 32);
  }
  disk drive;                          // the medium, without a cache of its own
  std::vector<exfat::entry_info> sets; // each file's, in the order made
};

bool same_place(const exfat::entry_info& a, const exfat::entry_info& b) {
  return a.slots[0].lba == b.slots[0].lba && a.slots[0].offset == b.slots[0].offset;
}
} // namespace

TEST_CASE("exfat: a lookup finds the set a listing finds, whatever the entries hold") {
  std::vector<std::string> names;
  for (int i = 0; i < 12; ++i) {
    names.push_back("one length, late difference " + std::to_string(100 + i));
    names.push_back(std::string(1 + 7 * static_cast<std::size_t>(i), 'n') + ".Txt");
  }
  names.push_back("a name, and more of it");
  names.push_back("a name");          // which begins the one before it
  names.push_back("exactly 15 long"); // the last characters of a name entry
  names.push_back("exactly sixteen!");
  edited sound;
  sound.make(names);
  std::mt19937 random(20261223);
  const auto below = [&random](std::size_t n) { return static_cast<std::size_t>(random()) % n; };
  unsigned found = 0, missing = 0, broken = 0, wrong_hash = 0, moved = 0;
  for (int round = 0; round < 300; ++round) {
    edited copy;
    copy.drive.media = sound.drive.media;
    copy.sets = sound.sets;
    for (std::size_t edits = 1 + below(6); edits != 0; --edits) {
      const exfat::entry_info& set = copy.sets[below(copy.sets.size())];
      const exfat::entry_info& other = copy.sets[below(copy.sets.size())];
      switch (below(5)) {
      case 0: // a byte, which the checksum shows
        copy.at(set, below(set.slot_count))[below(32)] ^= static_cast<std::byte>(1 + below(255));
        break;
      case 1: // a byte that it does not
        copy.at(set, below(set.slot_count))[below(32)] ^= static_cast<std::byte>(1 + below(255));
        copy.reseal(set);
        break;
      case 2: { // another type of entry
        constexpr std::uint8_t types[] = {0x05, 0x40, 0x41, 0x85, 0xa0, 0xc0, 0xc1, 0xe0};
        copy.at(set, below(set.slot_count))[0] = std::byte{types[below(std::size(types))]};
        if (below(2) != 0)
          copy.reseal(set);
        break;
      }
      case 3: // a NameHash that is not the name's
        copy.at(set, 1)[4 + below(2)] ^= static_cast<std::byte>(1 + below(255));
        copy.reseal(set);
        break;
      default: // one name twice, or only where another file was
        if (set.slot_count == other.slot_count) {
          copy.copy(set, other);
          if (below(2) != 0)
            copy.at(set, 0)[2] ^= std::byte{1};
        }
      }
    }
    fs f(copy.drive);
    REQUIRE(f.mount({.read_only = true}));
    for (std::size_t i = 0; i < names.size(); ++i) {
      std::string name = names[i];
      for (char& c : name) // in the other case
        c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
      const auto want = listed(f, "/dir", name);
      const auto got = f.stat("/dir/" + name);
      REQUIRE(got.has_value() == want.has_value());
      if (!want) {
        const bool damaged = got.error() == exfat::error::corrupt; // a set of that name is there
        CHECK(damaged ? f.check().bad_sets != 0 : got.error() == exfat::error::not_found);
        ++missing;
        broken += damaged;
        continue;
      }
      CHECK(same_place(*got, *want));
      CHECK_EQ(got->name_view(), want->name_view());
      CHECK_EQ(got->hash_ok, want->hash_ok);
      CHECK_EQ(got->slot_count, want->slot_count);
      ++found;
      wrong_hash += !want->hash_ok;
      moved += !same_place(*want, copy.sets[i]);
    }
  }
  CHECK(found > 5000); // the edits left something to find, and each kind did something
  CHECK(missing > 100);
  CHECK(broken > 50);
  CHECK(missing - broken > 50);
  CHECK(wrong_hash > 100);
  CHECK(moved > 20);
}

TEST_CASE("exfat: on a volume made here, a name in another spelling is the same file in any "
          "alphabet") {
  disk d(small_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  struct pair {
    const char *made, *asked;
  };
  const pair pairs[] = {
      {"/Été.txt", "/éTÉ.TXT"},
      {"/ПРИВЕТ мир, a name of two entries", "/привет МИР, A NAME of two entries"},
      {"/Ωμέγα", "/ωΜΈΓΑ"},
      {"/😀 ÿ", "/😀 Ÿ"}};
  for (const auto& [made, asked] : pairs) {
    REQUIRE(f.put(made, pattern(1, 10)));
    CHECK(same(f.get(asked), pattern(1, 10)));
    CHECK(f.open(asked, {.create = true, .exclusive = true}).error() == exfat::error::exists);
    CHECK(f.stat(asked)->name_view() == std::string_view(made).substr(1));
  }
  CHECK(!f.stat("/Ete.txt"));  // no letter loses its accent
  CHECK(!f.stat("/Été.tx"));   // nor is a part of a name the name
  CHECK(!f.stat("/Été.txt2")); // nor more of it
  CHECK(f.stat("/\xe2\x82").error() == exfat::error::invalid_name);
  CHECK_EQ(f.list("/").size(), std::size_t{4});
  expect_clean(f.check());
  REQUIRE(f.unmount());
}

TEST_CASE("exfat: names whose entries lie in two sectors are made, written, renamed and removed") {
  disk d(small_blocks);
  REQUIRE(format(d));
  const auto name = [](int number) { return "/" + std::to_string(number) + std::string(239, 'n'); };
  {
    fs f(d);
    REQUIRE(f.mount());
    for (int i = 0; i < 6; ++i) {
      REQUIRE(f.put(name(i), pattern(static_cast<std::uint32_t>(i), 700)));
      const auto entry = f.stat(name(i));
      REQUIRE(entry);
      CHECK(entry->slot_count * 32u > 512); // more than a sector: it is in two or three
    }
    CHECK(f.remove(name(1)).has_value());
    CHECK(f.remove(name(3)).has_value());
    CHECK(f.rename(name(4), name(9)).has_value());
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  for (const int i : {0, 2, 5})
    CHECK(same(f.get(name(i)), pattern(static_cast<std::uint32_t>(i), 700)));
  CHECK(same(f.get(name(9)), pattern(4, 700)));
  CHECK_EQ(f.list("/").size(), std::size_t{4});
  expect_clean(f.check());
  REQUIRE(f.unmount());
}

TEST_CASE("exfat: a lookup passes a set with a wrong checksum and finds the next of its name") {
  edited e;
  e.make({"first name", "other name", "after them"});
  e.copy(e.sets[0], e.sets[1]); // the same name twice
  e.at(e.sets[0], 1)[8] ^= std::byte{1};
  fs f(e.drive);
  REQUIRE(f.mount({.read_only = true}));
  const auto entry = f.stat("/dir/first name");
  REQUIRE(entry);
  CHECK(same_place(*entry, e.sets[1]));
  CHECK(f.stat("/dir/after them").has_value());
}

TEST_CASE("exfat: a file whose stored name hash is wrong is still found") {
  edited e;
  e.make({"some name"});
  e.at(e.sets[0], 1)[4] ^= std::byte{1};
  e.reseal(e.sets[0]);
  fs f(e.drive);
  REQUIRE(f.mount({.read_only = true}));
  const auto entry = f.stat("/dir/SOME name");
  REQUIRE(entry);
  CHECK(!entry->hash_ok);
}

TEST_CASE("exfat: the up-case map gives each character what the table says") {
  const auto agrees = [](std::span<const std::uint32_t> pairs) {
    std::array<std::uint32_t, 64> room{};
    exfat::upcase_map map(room);
    for (const std::uint32_t pair : pairs)
      REQUIRE(map.add(static_cast<char16_t>(pair >> 16), static_cast<char16_t>(pair & 0xffff)));
    std::size_t next = 0;
    bool all = true;
    for (std::uint32_t c = 0; c <= 0xffff; ++c) {
      std::uint32_t want = c;
      if (next < pairs.size() && pairs[next] >> 16 == c)
        want = pairs[next++] & 0xffff;
      all = all && map.up(static_cast<char16_t>(c)) == want;
    }
    return all && next == pairs.size();
  };
  CHECK(agrees({}));
  std::vector<std::uint32_t> letters;
  for (std::uint32_t c = 'a'; c <= 'z'; ++c)
    letters.push_back(c << 16 | (c - 32));
  CHECK(agrees(letters));
  letters.erase(letters.begin() + 4); // a gap: the letters after it are not where a guess looks
  letters.push_back(0xe0u << 16 | 0xc0);
  letters.push_back(0xffffu << 16 | 1);
  CHECK(agrees(letters));
  const std::uint32_t first_and_last[] = {5, 0xffff0000u};
  CHECK(agrees(first_and_last));
}

TEST_CASE("exfat: the bitmap search gives the first clear bit of any range") {
  std::mt19937 engine(7);
  const auto random = [&engine] { return static_cast<std::uint32_t>(engine()); };
  std::array<std::byte, 64> bits{};
  bool all = true;
  unsigned none = 0, past_the_range = 0;
  for (int round = 0; round < 400; ++round) {
    // From half the bits clear to one in 128 or so, and none.
    const int density = round % 8;
    for (std::byte& b : bits) {
      b = std::byte{0xff};
      if (density != 7 && random() % (1u << density) == 0)
        b = static_cast<std::byte>(random());
    }
    const auto clear = [&bits](std::uint32_t bit) {
      return (std::to_integer<unsigned>(bits[bit / 8]) >> (bit % 8) & 1) == 0;
    };
    for (std::uint32_t from = 0; from <= 512; from += 1 + random() % 9)
      for (std::uint32_t to = from; to <= 512; to += 1 + random() % 40) {
        std::uint32_t want = from;
        while (want < to && !clear(want))
          ++want;
        all = all && exfat::detail::first_clear_bit(bits, from, to) == want;
        none += want == to;
        past_the_range += want == to && to < 512 && clear(to);
      }
  }
  CHECK(all);
  CHECK(none > 1000);
  CHECK(past_the_range > 1000); // a clear bit that is not in the range
}

// The bitmap of a volume whose cluster count is no multiple of 64 (nor of 8), with one-cluster
// files: what each new file is given, against a search of the bitmap a bit at a time.
TEST_CASE("exfat: a new file takes the first free cluster after the last taken, round the end") {
  disk drive(small_blocks + 13, false);
  REQUIRE(format(drive, tiny_clusters()));
  fs f(drive);
  REQUIRE(f.mount());
  const std::uint32_t count = f.vol.geometry().cluster_count;
  REQUIRE(count % 8 != 0);
  std::vector<exfat::file> files;
  std::set<std::uint32_t> free;
  const auto fill = [&](exfat::file& one) { return f.write(one, 0, pattern(1, 512)); };
  REQUIRE(f.mkdir("/dir"));
  // Room for the entry sets first, so that the directory takes no cluster later.
  for (std::uint32_t i = 0; i < count; ++i) {
    auto made = f.create("/dir/" + std::to_string(i));
    if (!made)
      break;
    files.push_back(*made);
  }
  std::uint32_t last = 0;
  std::size_t taken = 0;
  for (; taken < files.size() && fill(files[taken]); ++taken)
    last = files[taken].first_cluster;
  REQUIRE(taken > 1000);
  REQUIRE(taken < files.size()); // the volume is full
  files.resize(taken);
  const auto one_more = [&](std::uint32_t after) { // the bit-at-a-time search
    for (std::uint32_t tried = 0, c = after; tried < count; ++tried) {
      c = c + 1 < count + 2 ? c + 1 : 2;
      if (free.contains(c))
        return c;
    }
    return 0u;
  };
  std::mt19937 random(3);
  unsigned wrapped = 0, at_the_end = 0;
  for (int round = 0; round < 60; ++round) {
    std::vector<exfat::file*> empty;
    const std::size_t gives = 1 + random() % 40;
    for (std::size_t i = 0; i < gives; ++i) {
      exfat::file& one = files[random() % files.size()];
      if (one.size == 0)
        continue;
      free.insert(one.first_cluster);
      REQUIRE(f.truncate(one, 0));
      empty.push_back(&one);
    }
    for (exfat::file& one : files) // the volume's last cluster is free in half the rounds
      if (one.first_cluster == count + 1 && round % 2 == 0) {
        free.insert(one.first_cluster);
        REQUIRE(f.truncate(one, 0));
        empty.push_back(&one);
      }
    for (exfat::file* one : empty) {
      const std::uint32_t want = one_more(last);
      REQUIRE(want != 0);
      REQUIRE(fill(*one));
      CHECK_EQ(one->first_cluster, want);
      wrapped += want < last;
      at_the_end += want == count + 1;
      free.erase(want);
      last = want;
    }
    auto refused = f.open("/dir/" + std::to_string(files.size()));
    REQUIRE(refused);
    const auto full = f.write(*refused, 0, pattern(1, 512));
    REQUIRE(!full);
    CHECK(full.error() == exfat::error::no_space);
  }
  CHECK(wrapped > 10);
  CHECK(at_the_end > 10);
  expect_clean(f.check());
}
