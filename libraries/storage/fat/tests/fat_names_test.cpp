// Which names of a volume are one name: `all_letters` and `ascii_letters`, over lookups, renames
// and new files; and the parts in which a name is read and written.
#include "harness.hpp"

#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

using every_letter = fat::volume<device, 4, fat::all_letters>;

} // namespace

TEST_CASE("fat names: with all letters, a name in another spelling is the same file") {
  disk d(fat16_blocks);
  REQUIRE(format(d));
  fs<every_letter> f(d);
  REQUIRE(f.mount());
  struct pair {
    const char *made, *asked;
  };
  const pair pairs[] = {
      {"/Été.txt", "/éTÉ.TXT"}, {"/ПРИВЕТ мир", "/привет МИР"}, {"/Ωμέγα", "/ωΜΈΓΑ"}, {"/ÿ", "/Ÿ"}};
  for (const auto& [made, asked] : pairs) {
    REQUIRE(f.put(made, pattern(1, 10)));
    CHECK(same(f.get(asked), pattern(1, 10)));
    CHECK(f.open(asked, {.create = true, .exclusive = true}).error() == fat::error::exists);
    CHECK(f.mkdir(asked).error() == fat::error::exists);
  }
  CHECK(!f.stat("/Ete.txt"));  // no letter loses its accent
  CHECK(!f.stat("/Été.tx"));   // nor is a part of a name the name
  CHECK(!f.stat("/Été.txt2")); // nor more of it
  CHECK_EQ(f.list("/").size(), std::size_t{4});
  REQUIRE(f.remove("/éTÉ.TXT"));
  CHECK_EQ(f.list("/").size(), std::size_t{3});
  REQUIRE(f.unmount());
}

TEST_CASE("fat names: with a to z alone, other letters in another case are another file") {
  disk d(fat16_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/Été.txt", pattern(1, 10)));
  CHECK(f.stat("/Été.TXT"));
  CHECK(!f.stat("/éTÉ.txt"));
  REQUIRE(f.unmount());
}

TEST_CASE("fat names: a rename to another spelling of the name changes the name alone") {
  disk d(fat16_blocks);
  REQUIRE(format(d));
  fs<every_letter> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/Été.txt", pattern(1, 10)));
  REQUIRE(f.sync());
  const auto writes = d.dev.stats().writes;
  REQUIRE(f.rename("/Été.txt", "/Été.txt"));
  CHECK_EQ(d.dev.stats().writes, writes); // it has that name
  REQUIRE(f.rename("/Été.txt", "/éTÉ.txt"));
  CHECK(f.list("/") == std::vector<std::string>{"éTÉ.txt"});
  // By its short name, which is not the name it has.
  REQUIRE(f.rename("/éTÉ.txt", "/a long name.txt"));
  const auto entry = f.stat("/a long name.txt");
  REQUIRE(entry);
  char text[13];
  const std::string short_one(text, fat::short_name_text(entry->sname, 0, text));
  REQUIRE(f.rename("/a long name.txt", "/" + short_one));
  CHECK(f.list("/") == std::vector<std::string>{short_one});
  REQUIRE(f.unmount());
}

TEST_CASE("fat names: names of every length and of characters of every size come back whole") {
  disk d(fat32_blocks);
  REQUIRE(format(d, fat32_options()));
  fs f(d);
  REQUIRE(f.mount());
  std::vector<std::string> made;
  for (const char* unit : {"a", "é", "€", "𝄞"}) {
    const std::size_t units = std::string_view(unit).size() == 4 ? 2 : 1;
    for (const std::size_t count : {1, 6, 12, 13, 14, 26, 27, 126, 127, 255}) {
      std::string name;
      for (std::size_t i = 0; i < count; ++i)
        name += unit;
      const auto put = f.put("/" + name, {});
      CHECK_EQ(put.has_value(), count * units <= fat::max_name_units);
      if (put)
        made.push_back(name);
    }
  }
  CHECK_EQ(made.size(), std::size_t{39});
  CHECK(f.list("/") == made);
  for (const std::string& name : made) {
    const auto entry = f.stat("/" + name);
    REQUIRE(entry);
    CHECK(entry->name_view() == name);
  }
  expect_clean(f.check());
  REQUIRE(f.unmount());
  // Our reader ends at either; the specification wants a 0 and then 0xFFFF (section 7).
  const auto part = fat::detail::name_part("0123456789abcdef", 1);
  CHECK(part[2] == u'f' && part[3] == 0 && part[4] == 0xffff && part[12] == 0xffff);
}
