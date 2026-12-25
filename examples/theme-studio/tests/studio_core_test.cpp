// What the studio does with a person's choices (design.hpp, link.hpp, notes.hpp), natively.
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/derive.hpp>

#include "../fuzz/check_link.hpp"
#include "../studio/link.hpp"
#include "../studio/names.hpp"
#include "../studio/notes.hpp"

namespace theme = vtr::theme;
using namespace theme::roles;
using studio::where;

namespace {
// Through a copy of exactly its size, so that a read past the end shows under ASan.
std::optional<studio::linked> read(std::string_view text) {
  const auto copy = std::make_unique<char[]>(text.size());
  std::memcpy(copy.get(), text.data(), text.size());
  return studio::read_link({copy.get(), text.size()});
}
studio::design design_of(std::string_view text) {
  const auto out = read(text);
  REQUIRE(out.has_value());
  return out->what;
}
std::string link_of(const studio::design& what) {
  return std::string(studio::write_link(what, 0x1234abcd).view());
}
studio::note_list notes_of(const studio::design& what) {
  const theme::recipe whole = what.built();
  return studio::find_notes(whole, theme::derive(whole));
}
int faults_of(const studio::note_list& notes) {
  int out = 0;
  for (const studio::note& each : notes)
    out += each.matters == studio::weight::fault;
  return out;
}
theme::hex color_of(const studio::design& what, theme::mode shown, const theme::role& who) {
  const auto found = theme::derive(what.built(), shown).find(who);
  REQUIRE(found.has_value());
  return *found;
}
constexpr std::string_view full =
    "seed=6d28d9&harmony=triad&contrast=high&dark.accent=8044f2&both.danger=c2185b"
    "&light.text-soft=555555&series=5&leave=accent.danger&leave=series.info&pin=1&made=1234abcd";
} // namespace

TEST_CASE("a link reads back as the design that it was written from, whatever the order") {
  CHECK_EQ(link_of(design_of(full)), full);
  CHECK_EQ(read(full)->made, 0x1234abcdu);
  CHECK_EQ(link_of(design_of("seed=6d28d9&pin=1&leave=accent.danger&contrast=high")),
           "seed=6d28d9&contrast=high&leave=accent.danger&pin=1&made=1234abcd");
  CHECK_EQ(read("seed=6d28d9")->made, 0u);
  CHECK_EQ(link_of(design_of("seed=6d28d9&second=0ea5e9")),
           "seed=6d28d9&second=0ea5e9&made=1234abcd");
  CHECK(!design_of(full).unrounded);
  CHECK(design_of("seed=6d28d9&css=oklch").unrounded);
  CHECK_EQ(link_of(design_of("seed=6d28d9&css=oklch&pin=1")),
           "seed=6d28d9&pin=1&css=oklch&made=1234abcd");
}

TEST_CASE("a link that the studio did not write is refused whole") {
  for (const std::string_view link : {"",
                                      "seed",
                                      "seed=",
                                      "seed=6d28d",
                                      "seed=6d28d90",
                                      "seed=6D28D9",
                                      "seed=6d28dg",
                                      "seed=#6d28d",
                                      " seed=6d28d9",
                                      "seed=6d28d9 ",
                                      "seed=6d28d9&",
                                      "seed=6d28d9&&pin=1",
                                      "pin=1&seed=6d28d9",
                                      "seed=6d28d9&seed=6d28d9",
                                      "seed=6d28d9&harmony=split",
                                      "seed=6d28d9&harmony=tetrad",
                                      "seed=6d28d9&harmony=triad&harmony=triad",
                                      "seed=6d28d9&harmony=triad&second=0ea5e9",
                                      "seed=6d28d9&second=0ea5e9&harmony=triad",
                                      "seed=6d28d9&second=0ea5e9&second=0ea5e9",
                                      "seed=6d28d9&contrast=standard",
                                      "seed=6d28d9&contrast=high&contrast=high",
                                      "seed=6d28d9&series=1",
                                      "seed=6d28d9&series=9",
                                      "seed=6d28d9&series=03",
                                      "seed=6d28d9&series=3&series=4",
                                      "seed=6d28d9&pin=0",
                                      "seed=6d28d9&pin=1&pin=1",
                                      "seed=6d28d9&css=hex",
                                      "seed=6d28d9&css=oklch&css=oklch",
                                      "seed=6d28d9&made=0",
                                      "seed=6d28d9&made=00000000",
                                      "seed=6d28d9&made=1234abcd&made=1234abcd",
                                      "seed=6d28d9&dusk.accent=8044f2",
                                      "seed=6d28d9&dark.nothing=8044f2",
                                      "seed=6d28d9&dark.=8044f2",
                                      "seed=6d28d9&dark.accent=8044f",
                                      "seed=6d28d9&dark.accent=8044f2&dark.accent=8044f2",
                                      "seed=6d28d9&dark.brand=8044f2",
                                      "seed=6d28d9&leave=accent",
                                      "seed=6d28d9&leave=accent.nothing",
                                      "seed=6d28d9&leave=accent.danger&leave=danger.accent",
                                      "seed=6d28d9&leave=series.danger",
                                      "seed=6d28d9&unknown=1",
                                      "seed=6d28d9&<b>=1"})
    if (read(link))
      CHECK_EQ(link, std::string_view("(refused)"));
}

TEST_CASE("a link has as many given colors as a recipe holds, and none more") {
  std::string link = "seed=6d28d9";
  int given = 0;
  for (const char* form : {"both", "light", "dark"})
    for (const studio::named_role& each : studio::named_roles) {
      if (given == theme::recipe{}.replacements.most)
        break;
      link += std::string("&") + form + "." + std::string(each.who.name) + "=123456";
      ++given;
    }
  REQUIRE(given == theme::recipe{}.replacements.most);
  const studio::design held = design_of(link);
  CHECK(link_of(held).starts_with(link));
  CHECK(!read(link + "&dark.info-text=123456"));
  studio::design more = held;
  CHECK(!studio::give(more, where::dark, info_text, 0x123456));
  CHECK_EQ(link_of(more), link_of(held));
}

TEST_CASE("the check of a link under the fuzzer finds what it is for") {
  CHECK(check_link(full).empty());
  CHECK(check_link("seed=6d28d9&").empty()); // refused, which is right
}

TEST_CASE("a given color stands until it is taken back, in the form that it was given for") {
  studio::design what;
  const theme::hex usual = color_of(what, theme::dark, accent);
  CHECK(studio::give(what, where::dark, accent, 0x8044f2));
  CHECK_EQ(color_of(what, theme::dark, accent).code, 0x8044f2u);
  CHECK(studio::is_given(what, theme::dark, accent));
  CHECK(!studio::is_given(what, theme::light, accent));
  CHECK(studio::give(what, where::dark, accent, 0x7a3cf0));
  CHECK_EQ(what.look.replacements.count, 1);
  CHECK(studio::take_back(what, where::dark, accent));
  CHECK_EQ(color_of(what, theme::dark, accent).code, usual.code);
  CHECK(!studio::take_back(what, where::dark, accent));
}

TEST_CASE("a color for both forms replaces each, and taken back in one it stays in the other") {
  studio::design what;
  CHECK(studio::give(what, where::light, accent, 0x111111));
  CHECK(studio::give(what, where::dark, accent, 0x222222));
  CHECK(studio::give(what, where::both, accent, 0x8044f2));
  CHECK_EQ(what.look.replacements.count, 1);
  CHECK(studio::take_back(what, where::light, accent));
  CHECK(!studio::is_given(what, theme::light, accent));
  CHECK(studio::is_given(what, theme::dark, accent));
  CHECK(studio::give(what, where::both, accent, 0x8044f2));
  CHECK(studio::give(what, where::light, accent, 0x111111));
  CHECK_EQ(color_of(what, theme::light, accent).code, 0x111111u);
  CHECK_EQ(color_of(what, theme::dark, accent).code, 0x8044f2u);
  CHECK(notes_of(what).count == 0 ||
        notes_of(what).items[0].found.what != theme::finding::kind::given_twice);
}

TEST_CASE("one form's color, taken back, leaves the other form's own and no second line for it") {
  studio::design what;
  CHECK(studio::give(what, where::both, accent, 0x8044f2));
  CHECK(studio::give(what, where::dark, accent, 0x7a3cf0));
  CHECK(studio::take_back(what, where::light, accent));
  CHECK_EQ(what.look.replacements.count, 1);
  CHECK(!studio::is_given(what, theme::light, accent));
  CHECK_EQ(color_of(what, theme::dark, accent).code, 0x7a3cf0u);
  CHECK(read(link_of(what)).has_value());
}

TEST_CASE("without its colors a chart leaves no pair behind") {
  studio::design what = design_of("seed=dc2626&series=3&leave=series.danger&leave=accent.danger");
  studio::chart(what, 0);
  CHECK_EQ(link_of(what), "seed=dc2626&leave=accent.danger&made=1234abcd");
  CHECK(read(link_of(what)).has_value());
}

TEST_CASE("a part of a design is taken back by the name that its line has") {
  studio::design what = design_of(full);
  for (const std::string_view part : {"harmony", "contrast", "dark.accent", "both.danger",
                                      "light.text-soft", "leave=accent.danger", "series", "pin"}) {
    CHECK(studio::undo_part(what, part));
    CHECK(!studio::undo_part(what, part));
  }
  CHECK_EQ(link_of(what), "seed=6d28d9&made=1234abcd"); // leave=series.info went with the chart
  for (const std::string_view part : {"", "seed", "made", "leave=", "dusk.accent", "dark.nothing"})
    CHECK(!studio::undo_part(what, part));
}

TEST_CASE("the first design has nothing to mend and nothing to look at") {
  CHECK_EQ(notes_of({}).count, 0);
}

TEST_CASE("the faults come first, and each has a way out that ends it and brings no other") {
  for (const std::string_view link :
       {"seed=6d5dfc&light.text-soft=9a9a9a", "seed=6d5dfc&dark.text=222222",
        "seed=6d5dfc&both.on-accent=ffb0b0", "seed=dc2626&contrast=high&light.text-faint=9a9a9a"}) {
    studio::design what = design_of(link);
    auto notes = notes_of(what);
    REQUIRE(notes.count != 0);
    REQUIRE(notes.items[0].matters == studio::weight::fault);
    for (int i = 1; i < notes.count; ++i)
      CHECK(notes.items[i].matters <= notes.items[i - 1].matters);
    for (int left = faults_of(notes); left != 0;) {
      const auto ways = studio::ways_out(what, what.built(), notes.items[0]);
      REQUIRE(ways.count != 0);
      CHECK(ways.items[0].what != studio::way::kind::leave);
      CHECK(studio::take(what, notes.items[0], ways.items[0]));
      notes = notes_of(what);
      REQUIRE(faults_of(notes) < left);
      left = faults_of(notes);
    }
  }
}

TEST_CASE("a note that is left does not come again, in any of its surfaces") {
  studio::design what = design_of("seed=6d28d9");
  const auto notes = notes_of(what);
  REQUIRE(notes.count != 0);
  REQUIRE(notes.items[0].found.what == theme::finding::kind::blends);
  CHECK(studio::take(what, notes.items[0], {}));
  for (const studio::note& each : notes_of(what))
    CHECK(each.shown != notes.items[0].shown || each.found.first != accent ||
          each.found.what != theme::finding::kind::blends);
}

TEST_CASE("a chart with too many colors is offered the most that everyone can tell apart") {
  studio::design what = design_of("seed=d97706&contrast=high&harmony=triad&series=8");
  bool offered = false;
  for (const studio::note& each : notes_of(what))
    for (const studio::way& out : studio::ways_out(what, what.built(), each))
      if (out.what == studio::way::kind::fewer && !offered) {
        offered = true;
        CHECK_EQ(out.members, 6);
        CHECK_EQ(studio::say(out).view(), "Use 6 chart colors, which everyone can tell apart");
        CHECK(studio::take(what, each, out));
      }
  CHECK(offered);
  for (const studio::note& each : notes_of(what))
    CHECK(each.found.first.name != studio::series.name);
}

TEST_CASE("the picture of a note has the colors that it is about") {
  const studio::design what = design_of("seed=6d28d9&light.text-soft=9a9a9a");
  const auto notes = notes_of(what);
  const auto colors = theme::derive(what.built());
  bool text_seen = false, button_seen = false;
  for (const studio::note& each : notes) {
    const studio::sample shown = studio::show(each, colors[each.shown]);
    CHECK_EQ(shown.front.code, colors[each.shown].find(each.found.first)->code);
    CHECK_EQ(shown.behind.code, colors[each.shown].find(each.found.second)->code);
    text_seen = text_seen || shown.drawn == studio::sample::kind::text;
    if (shown.drawn != studio::sample::kind::button)
      continue;
    button_seen = true;
    CHECK(each.found.first == accent);
    CHECK_EQ(shown.on_front.code, colors[each.shown].find(on_accent)->code);
  }
  CHECK(text_seen);
  CHECK(button_seen);
}

TEST_CASE("notes speak in a person's words") {
  const studio::design what = design_of("seed=6d28d9&light.text-soft=9a9a9a");
  const auto notes = notes_of(what);
  REQUIRE(notes.count != 0);
  CHECK_EQ(studio::say(notes.items[0]).view(), "Quiet text is hard to read on the page.");
  CHECK_EQ(studio::numbers(notes.items[0]).view(), "Contrast 2.59. It needs 4.5.");
  for (const studio::named_role& each : studio::named_roles)
    CHECK(!studio::brief(each).empty());
  CHECK_EQ(studio::brief(*studio::find_role("accent-hover")), "Under the pointer");
  CHECK_EQ(studio::brief(*studio::find_role("on-danger")), "Its text");
}
