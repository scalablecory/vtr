// fat: rename() and create(): what they change, what they refuse, what a rename costs, and what a
// power cut at each of their writes leaves, with the sector torn byte by byte. What a refused frame
// or a failed request leaves is in fat_step_test and fat_flush_test.
#include "harness.hpp"

#include <vtr/block/testing/torn_writes.hpp>

#include <cstdio>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;
using block::tear_shape;
using block::testing::cut_each_write;

namespace {

const auto body = pattern(5, 1700), other = pattern(6, 900);
constexpr const char* long_name = "/settings of the station.txt";

bool repair(fs<>& f) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits))).has_value();
}

// `from` with body's bytes, /keep, and /to, whose one cluster has room for a short name and no
// more, so that a long one makes it grow. The root's first slots are deleted long names.
std::vector<std::byte> image(std::size_t blocks, const char* from, bool full_directory) {
  disk d(blocks, false);
  REQUIRE(format(d, blocks == fat32_blocks ? fat32_options()
                                           : fat::format_options{.sectors_per_cluster = 1}));
  fs f(d);
  REQUIRE(f.mount({.date = (40 << 9) | (3 << 5) | 2, .time = 0x5a21}));
  REQUIRE(f.put("/a deleted name of three slots.txt", other));
  REQUIRE(f.mkdir("/to"));
  for (int i = 0; full_directory && i < 13; ++i) // with "." and "..", 15 of 16 slots
    REQUIRE(f.create("/to/E" + std::to_string(i)));
  REQUIRE(f.put("/keep", other));
  REQUIRE(f.put(from, body));
  REQUIRE(f.remove("/a deleted name of three slots.txt"));
  REQUIRE(f.unmount());
  return d.media;
}

constexpr std::size_t small = 128;

template <class R>
bool says(const R& r, fat::error why) {
  return !r && r.error() == why;
}
} // namespace

TEST_CASE("fat: rename gives a file another name, here or in another directory") {
  for (const std::size_t blocks : {small, fat32_blocks}) {
    disk d(image(blocks, long_name, true));
    fs f(d);
    REQUIRE(f.mount());
    const auto before = f.stat(long_name);
    REQUIRE(before);
    const char* names[] = {"/SHORT.TXT", "/to/B.TXT", "/to/a long name in a full directory.txt",
                           "/Short.txt", long_name};
    const char* now = long_name;
    f.vol.set_time((45 << 9) | (12 << 5) | 24, 0x6000); // a rename changes no time
    for (const char* next : names) {
      REQUIRE(f.rename(now, next));
      CHECK(says(f.stat(now), fat::error::not_found));
      CHECK(same(f.get(next), body));
      const auto entry = f.stat(next);
      REQUIRE(entry);
      CHECK_EQ(entry->first_cluster, before->first_cluster);
      CHECK_EQ(entry->write_time, before->write_time);
      CHECK_EQ(entry->write_date, before->write_date);
      CHECK_EQ(entry->attributes, before->attributes);
      CHECK_EQ(std::string(entry->name_view()),
               std::string(next).substr(std::string(next).rfind('/') + 1));
      expect_clean(f.check());
      now = next;
    }
    // The file is the same one: it grows, and what is removed is its clusters.
    auto h = f.open(long_name);
    REQUIRE(h);
    REQUIRE(f.write(*h, h->size, other));
    REQUIRE(f.remove(long_name));
    REQUIRE(f.sync());
    expect_clean(f.check());
    CHECK(same(f.get("/keep"), other));
  }
}

TEST_CASE("fat: a rename that returned is on the disk, with bytes that no sync had saved") {
  disk d(image(small, "/A.TXT", false));
  {
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/B.TXT", other));
    REQUIRE(f.rename("/B.TXT", "/to/b.txt"));
    d.dev.power_cut(block::lose_every_unflushed_write);
  }
  d.dev.power_on();
  fs f(d);
  REQUIRE(f.mount());
  CHECK(same(f.get("/to/b.txt"), other));
  CHECK(!f.stat("/B.TXT"));
}

TEST_CASE("fat: rename changes the spelling of a name, and nothing for the same one") {
  disk d(image(small, "/A.TXT", false));
  fs f(d);
  REQUIRE(f.mount());
  for (const char* next : {"/a.txt", "/A.txt", "/A.TXT"}) {
    REQUIRE(f.rename("/A.TXT", next)); // the lookup does not see the case
    CHECK(same(f.get("/A.TXT"), body));
    CHECK_EQ(std::string(f.stat("/A.TXT")->name_view()), std::string(next + 1));
    CHECK_EQ(f.list("/").size(), 3u);
    REQUIRE(f.sync());
    expect_clean(f.check());
  }
  const auto writes = d.dev.stats().writes;
  CHECK(f.rename("/A.TXT", "/A.TXT").has_value());
  CHECK_EQ(d.dev.stats().writes, writes);
}

TEST_CASE("fat: rename moves a directory's name, not the directory to another one") {
  disk d(image(small, "/A.TXT", false));
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.rename("/A.TXT", "/to/A.TXT"));
  REQUIRE(f.mkdir("/to/below"));
  REQUIRE(f.rename("/to", "/another name for it"));
  CHECK(same(f.get("/another name for it/A.TXT"), body));
  REQUIRE(f.rename("/another name for it/below", "/another name for it/B"));
  expect_clean(f.check());
  // Its ".." would have to change, and into itself it cannot go at all.
  REQUIRE(f.mkdir("/d"));
  CHECK(says(f.rename("/d", "/another name for it/d"), fat::error::unsupported));
  CHECK(says(f.rename("/another name for it/B", "/B"), fat::error::unsupported));
  CHECK(says(f.rename("/d", "/d/d"), fat::error::unsupported));
  expect_clean(f.check());
}

TEST_CASE("fat: rename refuses a name that is taken, wrong or not there, and changes nothing") {
  disk d(image(small, long_name, false));
  fs f(d);
  REQUIRE(f.mount());
  const auto before = d.dev.stats().writes;
  CHECK(says(f.rename(long_name, "/keep"), fat::error::exists));
  CHECK(says(f.rename(long_name, "/to"), fat::error::exists));
  CHECK(says(f.rename(long_name, "/KEEP"), fat::error::exists));
  CHECK(says(f.rename("/none", "/x"), fat::error::not_found));
  CHECK(says(f.rename(long_name, "/none/x"), fat::error::not_found));
  CHECK(says(f.rename(long_name, "/keep/x"), fat::error::not_dir));
  CHECK(says(f.rename("/", "/x"), fat::error::invalid_argument));
  CHECK(says(f.rename(long_name, "/"), fat::error::invalid_argument));
  CHECK(says(f.rename(long_name, "/a?b"), fat::error::invalid_name));
  CHECK_EQ(d.dev.stats().writes, before);
  CHECK(!f.vol.needs_repair());
  CHECK(same(f.get(long_name), body));
  REQUIRE(f.unmount());
  REQUIRE(f.mount({.read_only = true}));
  CHECK(says(f.rename(long_name, "/x"), fat::error::read_only));
}

TEST_CASE("fat: a rename into a root directory without room leaves the old name") {
  disk d(small, false);
  REQUIRE(format(d, {.sectors_per_cluster = 1, .root_entries = 16}));
  fs f(d);
  REQUIRE(f.mount());
  for (int i = 0; i < 14; ++i)
    REQUIRE(f.create("/E" + std::to_string(i)));
  REQUIRE(f.put("/A.TXT", body));
  CHECK(says(f.rename("/A.TXT", "/a name of two slots"), fat::error::no_space));
  CHECK(!f.vol.needs_repair());
  CHECK(same(f.get("/A.TXT"), body));
  REQUIRE(f.rename("/A.TXT", "/B.TXT")); // the last slot
  CHECK(same(f.get("/B.TXT"), body));
  REQUIRE(f.sync());
  expect_clean(f.check());
}

TEST_CASE("fat: a rename makes three flushes, and one more to prepare the slots it takes") {
  disk d(image(small, "/A.TXT", false));
  fs f(d);
  REQUIRE(f.mount());
  const auto flushes = [&](const char* from, const char* to) {
    const auto before = d.dev.stats().flushes;
    REQUIRE(f.rename(from, to));
    return d.dev.stats().flushes - before;
  };
  CHECK_EQ(flushes("/A.TXT", "/B.TXT"), 3u);
  CHECK_EQ(flushes("/B.TXT", "/to/B.TXT"), 3u);
  CHECK_EQ(flushes("/to/B.TXT", "/C.TXT"), 4u);            // B.TXT's slot names its cluster
  CHECK_EQ(flushes("/C.TXT", "/to/in two slots.txt"), 4u); // the first had no part of a name yet
  REQUIRE(f.create("/an empty file.txt"));
  REQUIRE(f.sync());
  CHECK_EQ(flushes("/an empty file.txt", "/other slots.txt"), 4u);
  CHECK_EQ(flushes("/other slots.txt", "/and back again.txt"), 3u); // they have been such parts
}

// remove() leaves the parts of the long name for the next sync. Until then the disk has them, and
// a torn write of /NEW.TXT over the first of them would be a file CtW.TXT.
TEST_CASE("fat: create() saves the removal of a long name before it uses the name's slots") {
  disk d(image(small, "/A.TXT", false));
  fs f(d);
  REQUIRE(f.mount());
  const auto flushes_of_create = [&](bool saved) {
    REQUIRE(f.create("/a name of three slots.txt"));
    REQUIRE(f.sync());
    REQUIRE(f.remove("/a name of three slots.txt"));
    if (saved)
      REQUIRE(f.sync());
    const auto before = d.dev.stats().flushes;
    REQUIRE(wait(d.dev, f.vol.create("/NEW.TXT")));
    const auto after = d.dev.stats().flushes;
    REQUIRE(f.remove("/NEW.TXT"));
    REQUIRE(f.sync());
    return after - before;
  };
  CHECK_EQ(flushes_of_create(true), 1u);
  CHECK_EQ(flushes_of_create(false), 2u);
}

// A file is found by its long name or not at all, and never as SETTIN~1.TXT.
TEST_CASE("fat: a remove cut by power loss leaves the file under its whole name, or none") {
  const auto start = image(small, long_name, false);
  int there = 0, gone = 0, renamed = 0;
  const int cuts = cut_each_write<disk>(
      start, tear_shape::any, 300u,
      [&](disk& d) {
        fs f(d);
        if (f.mount())
          (void)f.remove(long_name);
      },
      [&](disk& d) {
        fs f(d);
        REQUIRE(f.mount());
        for (const std::string& name : f.list("/"))
          renamed += name != "to" && name != "keep" && "/" + name != long_name;
        const auto found = f.get(long_name);
        CHECK(!found || same(found, body));
        ++(found ? there : gone);
      });
  std::printf("%d cuts in a remove: %d with the file, %d without\n", cuts, there, gone);
  CHECK_EQ(renamed, 0);
  CHECK(there > 0 && gone > 0);
}

TEST_CASE("fat: create() makes an empty file, and refuses a name that is taken or wrong") {
  disk d(image(small, long_name, false));
  fs f(d);
  REQUIRE(f.mount());
  const auto create = [&](const char* path) { return wait(d.dev, f.vol.create(path)); };
  REQUIRE(create("/to/a new name of three slots.txt"));
  const auto made = f.get("/to/a new name of three slots.txt");
  CHECK(made && made->empty());
  CHECK(says(create(long_name), fat::error::exists));
  CHECK(says(create("/to"), fat::error::exists));
  CHECK(says(create("/none/x"), fat::error::not_found));
  CHECK(says(create("/"), fat::error::invalid_argument));
  CHECK(says(create("/a?b"), fat::error::invalid_name));
  REQUIRE(f.unmount());
  REQUIRE(f.mount({.read_only = true}));
  CHECK(says(create("/x"), fat::error::read_only));
  expect_clean(f.check());
}

// open() can leave the short part of its entry alone, a file called ANEWNA~1.TXT, or a torn part
// of the long name that is read as a short one. The longest name has 21 slots for that.
static void expect_whole_names(bool directories) {
  const auto start = image(small, "/A.TXT", false);
  const std::string longest = "/" + std::string(255, 'n');
  for (const std::string& name :
       {std::string("/a new name of three slots.txt"), longest, std::string("/NEW.TXT")}) {
    int there = 0, gone = 0, renamed = 0;
    const int cuts = cut_each_write<disk>(
        start, tear_shape::any, 300u,
        [&](disk& d) {
          fs f(d);
          if (!f.mount())
            return;
          if (directories)
            (void)(f.mkdir(name) && f.sync());
          else if (wait(d.dev, f.vol.create(name)))
            if (auto h = f.open(name))
              (void)(f.write(*h, 0, body) && f.sync());
        },
        [&](disk& d) {
          fs f(d);
          REQUIRE(f.mount());
          bool found = false;
          for (const std::string& each : f.list("/")) {
            found = found || "/" + each == name;
            renamed += each != "to" && each != "keep" && each != "A.TXT" && "/" + each != name;
          }
          ++(found ? there : gone);
        });
    std::printf("%.30s: %d cuts: %d with it, %d without\n", name.c_str(), cuts, there, gone);
    CHECK_EQ(renamed, 0);
    CHECK(there > 0 && gone > 0);
  }
}

TEST_CASE("fat: a file that create() makes has its whole name after a power cut, or is not there") {
  expect_whole_names(false);
}

TEST_CASE("fat: a new directory has its whole name after a power cut, or is not there") {
  expect_whole_names(true);
}

// A cut at every write: the file has its bytes under the old name, the new one or both, and
// after a repair under one of them alone. The program then goes on with whichever it is.
TEST_CASE("fat: a rename cut by power loss leaves one name or both, never neither") {
  struct move {
    const char *from, *to;
    std::size_t blocks;
    bool full = false, one_place = false; // one_place: a lookup finds one of the two for both
  };
  const std::string longest = "/" + std::string(255, 'n');
  const move moves[] = {{long_name, "/settings.txt", small},
                        {"/A.TXT", long_name, small},
                        {long_name, "/to/another long name for it.txt", small, true},
                        {long_name, "/SETTINGS of the station.txt", small, false, true},
                        {"/A.TXT", longest.c_str(), small},
                        {long_name, "/to/B.TXT", fat32_blocks}};
  for (const move& m : moves) {
    const auto start = image(m.blocks, m.from, m.full);
    for (const tear_shape shape : {tear_shape::any, tear_shape::new_prefix}) {
      int both = 0, only_new = 0, emptied = 0;
      std::string trouble;
      const auto wrong = [&](const char* what) {
        if (trouble.size() < 200)
          trouble += std::string(what) + "; ";
      };
      const int cuts = cut_each_write<disk>(
          start, shape, m.blocks == fat32_blocks ? 12u : 300u,
          [&](disk& d) {
            fs f(d);
            if (f.mount())
              (void)f.rename(m.from, m.to);
          },
          [&](disk& d) {
            fs f(d);
            REQUIRE(f.mount());
            const auto was = f.get(m.from), is = f.get(m.to);
            if ((was && !same(was, body)) || (is && !same(is, body)) || (!was && !is))
              wrong("not the file's bytes");
            for (const char* directory : {"/", "/to"})
              for (const std::string& each : f.list(directory)) // SETTIN~1.TXT, or no name at all
                if (std::ranges::any_of(each, [](char c) { return c == '~' || c < ' '; }))
                  wrong("a part of a name");
            both += was && is;
            only_new += !was;
            const auto found = f.check();
            // A directory that grows may end in a free cluster, as whenever one does.
            if (found.cross_links > 1 || found.bad_chains > m.full || found.size_mismatches != 0)
              wrong("more than a second name");
            if (!f.vol.needs_repair())
              return; // the cut was in the mount
            if (!repair(f) || !f.check().clean())
              wrong("not repaired");
            auto old_name = f.get(m.from), new_name = f.get(m.to);
            const bool old_whole = same(old_name, body), new_whole = same(new_name, body);
            if (m.one_place ? !old_whole : old_whole == new_whole)
              wrong("not one whole file");
            if (!m.one_place && ((!old_whole && old_name && !old_name->empty()) ||
                                 (!new_whole && new_name && !new_name->empty())))
              wrong("a name with other bytes");
            emptied += old_name && new_name && old_whole != new_whole;
            // The empty name goes, and a new file takes clusters that no other has.
            if (!m.one_place && (old_whole ? new_name : old_name))
              if (!f.remove(old_whole ? m.to : m.from))
                wrong("the empty name stays");
            if (!f.put("/new", other) || !f.sync() || !f.check().clean() ||
                !same(f.get(old_whole ? m.from : m.to), body) || !same(f.get("/keep"), other))
              wrong("the next file costs one");
          });
      std::printf("%s to %s, %s: %d cuts, %d with both names, %d with the new one, %d emptied\n",
                  m.from, m.to, shape == tear_shape::any ? "any" : "new_prefix", cuts, both,
                  only_new, emptied);
      CHECK_EQ(trouble, std::string());
      CHECK(both > 0);
    }
  }
}
