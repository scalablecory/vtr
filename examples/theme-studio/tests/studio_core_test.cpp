// What the studio does with a person's choices (design.hpp, link.hpp, notes.hpp), natively.
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/derive.hpp>

#include "../fuzz/check_link.hpp"
#include "../studio/field.hpp"
#include "../studio/link.hpp"
#include "../studio/names.hpp"
#include "../studio/notes.hpp"
#include "../studio/screens.hpp"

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
  return studio::find_notes(whole, theme::derive_wide(whole));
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
                                      "seed=6d28d9&pixel=yes",
                                      "seed=6d28d9&pixel=no&pixel=no",
                                      "seed=6d28d9&hdr=p3",
                                      "seed=6d28d9&hdr=rec2020&hdr=rec2020",
                                      "seed=6d28d9&third=",
                                      "seed=6d28d9&third=none",
                                      "seed=6d28d9&third=Found",
                                      "seed=6d28d9&third=00c26",
                                      "seed=6d28d9&third=found&third=found",
                                      "seed=6d28d9&third=found&third=00c26e",
                                      "seed=6d28d9&harmony=opposite&third=found",
                                      "seed=6d28d9&third=found&harmony=opposite",
                                      "seed=6d28d9&both.third=00c26e",
                                      "seed=6d28d9&leave=accent.on-third",
                                      "seed=6d28d9&leave=other-partner.accent",
                                      "seed=6d28d9&third=found&dark.other-partner=00c26e",
                                      "seed=6d28d9&unknown=1",
                                      "seed=6d28d9&<b>=1"})
    if (read(link))
      CHECK_EQ(link, std::string_view("(refused)"));
}

TEST_CASE("a link has as many given colors as a recipe holds, and none more") {
  std::string link = "seed=6d28d9&third=found";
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
  for (const std::string_view typed :
       {"#62d", "rec2020 20c04a", "color(display-p3 0 .76 .43)", "oklch(99.9999% 0.00004 -30)",
        "theme::oklch(0.70165, 0.22602, 158.12)", "color(rec2020 1 1 1)", "oklch(0.9 0.4 90)"})
    CHECK_EQ(check_color(typed), std::string_view{});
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

TEST_CASE("the first design has three colors, nothing to mend and nothing to look at") {
  const studio::design first = studio::opening();
  CHECK_EQ(link_of(first), "seed=6d5dfc&third=found&made=1234abcd");
  CHECK_EQ(notes_of(first).count, 0);
}

TEST_CASE("a link from before there were third colors opens with the two that it had") {
  for (const std::string_view link :
       {std::string_view("seed=6d28d9"), std::string_view("seed=6d28d9&harmony=triad"),
        std::string_view("seed=6d28d9&second=0ea5e9"), full}) {
    const studio::design what = design_of(link);
    CHECK(!what.look.has_third());
    CHECK_EQ(theme::derive(what.look, theme::light).count, 42);
    CHECK(link_of(what).starts_with(link.substr(0, link.find("&made"))));
  }
  // The number that its writer had for its colors is still theirs.
  CHECK_EQ(theme::fingerprint(design_of("seed=6d28d9").look), 0x7d9e8796u);
}

TEST_CASE("a harmony of two partners brings both, and the complement takes the other away") {
  studio::design what = design_of("seed=6d28d9");
  for (const auto which : {theme::harmony::analogous, theme::harmony::triad,
                           theme::harmony::complement, theme::harmony::split_complement}) {
    studio::set_harmony(what, which);
    const bool two = which != theme::harmony::complement;
    CHECK_EQ(what.look.has_third(), two);
    CHECK_EQ(studio::can_find_third(what), two);
    CHECK(read(link_of(what)).has_value());
  }
  // Taken away it stays away, until the harmony is chosen again, the same one or another.
  CHECK(studio::drop_third(what));
  CHECK(!studio::drop_third(what));
  CHECK_EQ(link_of(what), "seed=6d28d9&made=1234abcd");
  studio::set_harmony(what, theme::harmony::split_complement);
  CHECK_EQ(link_of(what), "seed=6d28d9&third=found&made=1234abcd");
  CHECK(studio::drop_third(what));
  CHECK(studio::find_third(what));
  CHECK_EQ(link_of(what), "seed=6d28d9&third=found&made=1234abcd");
}

TEST_CASE("a third color of a person's own stays, whatever harmony they choose") {
  studio::design what = studio::opening();
  studio::set_third(what, 0x00c26e);
  for (const auto which : {theme::harmony::complement, theme::harmony::triad,
                           theme::harmony::analogous, theme::harmony::complement}) {
    studio::set_harmony(what, which);
    CHECK_EQ(color_of(what, theme::light, other_partner).code, 0x00c26eu);
  }
  // Beside the complement there is none to find: this one stays.
  CHECK(!studio::find_third(what));
  CHECK_EQ(link_of(what), "seed=6d5dfc&harmony=opposite&third=00c26e&made=1234abcd");
}

TEST_CASE("what was given to the third color goes with it, and nothing can be given without it") {
  studio::design what = design_of("seed=6d28d9&third=found&both.third=00c26e&dark.accent=8044f2"
                                  "&light.on-third=000000&leave=third.accent&leave=accent.danger");
  studio::set_harmony(what, theme::harmony::complement);
  CHECK_EQ(link_of(what),
           "seed=6d28d9&harmony=opposite&dark.accent=8044f2&leave=accent.danger&made=1234abcd");
  CHECK(!studio::give(what, where::both, third, 0x00c26e));
  CHECK(!studio::give(what, where::dark, third_text, 0x00c26e));
  CHECK(read(link_of(what)).has_value());
  studio::set_harmony(what, theme::harmony::triad);
  CHECK(studio::give(what, where::both, third, 0x00c26e));
  CHECK(studio::undo_part(what, "third"));
  CHECK(!studio::undo_part(what, "third"));
  CHECK_EQ(what.look.replacements.count, 1);
}

TEST_CASE("a second color that is made one's own leaves both colors where they were") {
  for (const std::string_view link :
       {"seed=6d28d9&third=found", "seed=1e88e5&harmony=triad&third=found",
        "seed=0f766e&harmony=analogous&third=found", "seed=6d28d9",
        "seed=oklch-0.70165-0.22602-158.12&third=found"}) {
    studio::design what = design_of(link);
    const auto before = theme::derive_wide(what.look);
    studio::keep_second(what);
    CHECK(what.look.has_second);
    const auto after = theme::derive_wide(what.look);
    for (const theme::mode shown : {theme::light, theme::dark}) {
      REQUIRE(after[shown].srgb.count == before[shown].srgb.count);
      REQUIRE(after[shown].widest == before[shown].widest);
      // On the screens that show all of it. A narrower one had a partner of a color that it can
      // show, and has the nearest to the wide one now. A color that sRGB has is rounded to its hex.
      const auto same = [&](const auto& now, const auto& then) {
        CHECK(theme::difference(*now.find(second), *then.find(second)) < 0.002);
        if (what.look.has_third())
          CHECK(theme::difference(*now.find(other_partner), *then.find(other_partner)) < 0.002);
      };
      if (after[shown].widest == theme::gamut::srgb)
        same(after[shown].srgb, before[shown].srgb);
      else if (after[shown].widest == theme::gamut::p3)
        same(after[shown].p3, before[shown].p3);
      else
        same(after[shown].rec2020, before[shown].rec2020);
    }
  }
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
  const auto wide = theme::derive_wide(what.built());
  const auto colors = theme::derive(what.built());
  bool text_seen = false, button_seen = false;
  for (const studio::note& each : notes) {
    const studio::sample shown = studio::show(each, wide[each.shown], theme::gamut::rec2020);
    CHECK_EQ(shown.front.value.code, colors[each.shown].find(each.found.first)->code);
    CHECK_EQ(shown.behind.value.code, colors[each.shown].find(each.found.second)->code);
    text_seen = text_seen || shown.drawn == studio::sample::kind::text;
    if (shown.drawn != studio::sample::kind::button)
      continue;
    button_seen = true;
    CHECK(each.found.first == accent);
    CHECK_EQ(shown.on_front.value.code, colors[each.shown].find(on_accent)->code);
  }
  CHECK(text_seen);
  CHECK(button_seen);
}

TEST_CASE("a design takes colors beyond sRGB from a link, and gives the same link again") {
  constexpr std::string_view link =
      "seed=oklch-0.70165-0.22602-158.12&second=oklch-0.71474-0.23756-43.517"
      "&dark.accent=oklch-0.69989-0.31889-158.136&css=oklch&pixel=no&hdr=rec2020&made=1234abcd";
  CHECK_EQ(link_of(design_of(link)), link);
  const studio::design what = design_of(link);
  CHECK(what.look.seed.widest == theme::gamut::p3);
  CHECK(what.no_pixel);
  CHECK(what.rec2020_on_hdr);
  for (const std::string_view other :
       {"seed=oklch-0.70-0.2-158", "seed=oklch-0.4-0.2-30", "seed=oklch-0.70165-0.22602",
        "seed=oklch-0.70165-0.92602-158.12", "seed=6d28d9&pixel=yes", "seed=6d28d9&hdr=p3",
        "seed=6d28d9&pixel=no&pixel=no", "seed=oklch-0.70165-0.22602-458.12"})
    if (read(other))
      CHECK_EQ(other, std::string_view("(refused)"));
}

TEST_CASE("each kind of screen has the colors of its own theme, and the widest of a narrow one") {
  const studio::design what = design_of("seed=oklch-0.70165-0.22602-158.12");
  const auto wide = theme::derive_wide(what.built(), theme::light);
  REQUIRE(wide.widest == theme::gamut::p3);
  const auto on = [&](theme::gamut screen, const theme::role& who) {
    const auto found = studio::color_on(wide, screen, who);
    REQUIRE(found.has_value());
    return found->css();
  };
  CHECK_EQ(on(theme::gamut::p3, accent).view(), "oklch(0.70165 0.22602 158.12)");
  CHECK_EQ(on(theme::gamut::rec2020, accent).view(), on(theme::gamut::p3, accent).view());
  CHECK_EQ(on(theme::gamut::srgb, accent).view(), wide.srgb.find(accent)->css().view());
  CHECK_EQ(on(theme::gamut::p3, on_accent).view(), wide.srgb.find(on_accent)->css().view());
  CHECK(!studio::color_on(wide, theme::gamut::p3, theme::role{"nothing"}));
}

TEST_CASE("a note says on which screens it is so, and is one for several kinds of screen") {
  const studio::design both = design_of("seed=oklch-0.70165-0.22602-158.12&light.text-soft=9a9a9a");
  const auto notes = notes_of(both);
  REQUIRE(faults_of(notes) != 0);
  CHECK(notes.items[0].on[0]);
  CHECK(notes.items[0].on[1]);
  CHECK_EQ(studio::numbers(notes.items[0]).view(), "Contrast 2.60. It needs 4.5.");
  for (int i = 0; i < notes.count; ++i)
    for (int j = 0; j < i; ++j)
      CHECK(notes.items[i].shown != notes.items[j].shown ||
            notes.items[i].found.first != notes.items[j].found.first ||
            notes.items[i].found.second != notes.items[j].found.second ||
            notes.items[i].found.what != notes.items[j].found.what ||
            notes.items[i].found.who != notes.items[j].found.who);
  studio::note one = notes.items[0];
  one.on[1] = false;
  CHECK_EQ(studio::numbers(one).view(), "Contrast 2.60. It needs 4.5. Only on sRGB screens.");
  one.widest = theme::gamut::rec2020;
  one.on[0] = false;
  one.on[1] = one.on[2] = true;
  CHECK_EQ(studio::numbers(one).view(),
           "Contrast 2.60. It needs 4.5. Only on P3 and Rec. 2020 screens.");
}

TEST_CASE("the faults of a theme beyond sRGB have ways out for every kind of screen") {
  for (const std::string_view link :
       {"seed=oklch-0.70165-0.22602-158.12&both.accent=oklch-0.70165-0.22602-158.12"
        "&both.on-accent=ffffff",
        "seed=oklch-0.70165-0.22602-158.12&light.text-soft=oklch-0.70165-0.22602-158.12",
        "seed=oklch-0.82978-0.46833-152.595&contrast=high&dark.text-soft=oklch-0.4-0.15-30"}) {
    studio::design what = design_of(link);
    auto notes = notes_of(what);
    REQUIRE(faults_of(notes) != 0);
    for (int left = faults_of(notes); left != 0;) {
      const auto ways = studio::ways_out(what, what.built(), notes.items[0]);
      REQUIRE(ways.count != 0);
      CHECK(studio::take(what, notes.items[0], ways.items[0]));
      notes = notes_of(what);
      REQUIRE(faults_of(notes) < left);
      left = faults_of(notes);
    }
  }
}

TEST_CASE("the very color is no way out where it would fail on P3 screens alone") {
  using kind = theme::finding::kind;
  // As the main button this one passes in the themes of sRGB and Rec. 2020, not in that of P3.
  const studio::design what = design_of("seed=oklch-0.53249-0.22741-169.921");
  const theme::recipe whole = what.built();
  int seen = 0;
  for (const studio::note& each : notes_of(what)) {
    if (each.found.what != kind::faint && each.found.what != kind::wordless)
      continue;
    ++seen;
    const auto wide = theme::derive_wide(whole, each.shown);
    const auto exact = studio::color_on(wide, theme::gamut::rec2020, each.found.second);
    const auto next = whole.instead(each.shown, each.found.first, *exact);
    const auto then = theme::derive_wide(next, each.shown);
    CHECK(theme::check(next, then.srgb).ok());
    CHECK(!theme::check(next, then.p3).ok());
    CHECK(theme::check(next, then.rec2020).ok());
    for (const studio::way& out : studio::ways_out(what, whole, each))
      CHECK(out.what != studio::way::kind::exact);
  }
  CHECK_EQ(seen, 2);
}

TEST_CASE("a color is written for the screen that shows it") {
  using theme::gamut;
  using theme::vision;
  const theme::tone green = theme::p3(0x00ff00).exact.exact();
  const theme::tone far = theme::rec2020(0x00ff00).exact.exact();
  const auto css = [](const theme::tone& wanted, gamut on, vision who = vision::normal) {
    return std::string(studio::as_shown(wanted, on, who).view());
  };
  const theme::tone violet = theme::tone_of(theme::hex(0x6d28d9));
  CHECK_EQ(css(violet, gamut::p3), "#6d28d9");
  CHECK_EQ(css(green, gamut::srgb), studio::color_field::nearest(green).css().view());
  CHECK_EQ(css(green, gamut::p3), "color(display-p3 0.0001 0.9999 0.0001)");
  CHECK(css(far, gamut::p3).starts_with("color(display-p3 0"));
  CHECK(css(far, gamut::rec2020).starts_with("color(display-p3 -"));
  CHECK_EQ(css(violet, gamut::srgb, vision::deutan),
           theme::seen_by(theme::hex(0x6d28d9), vision::deutan).css().view());
  CHECK(css(violet, gamut::p3, vision::deutan).starts_with("color("));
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
  // Of a third color: the pair by their words, and a given one that had to move.
  const auto near = notes_of(design_of("seed=6d28d9&third=6d30d9"));
  REQUIRE(near.count != 0);
  CHECK_EQ(studio::say(near.items[0]).view(),
           "The third button and the main button have nearly the same color.");
  studio::note of_seeds = near.items[0]; // the colors that the person chose have words too
  of_seeds.found.first = other_partner;
  of_seeds.found.second = theme::roles::partner;
  CHECK_EQ(studio::say(of_seeds).view(),
           "Your third color and your second color have nearly the same color.");
  bool moved = false;
  for (const studio::note& each : notes_of(design_of("seed=6d28d9&third=f4f4ff")))
    if (each.found.first == third && each.matters == studio::weight::worth_knowing) {
      CHECK_EQ(studio::say(each).view(),
               "The third button is a shade of your color, which would get lost here.");
      moved = true;
    }
  CHECK(moved);
}
