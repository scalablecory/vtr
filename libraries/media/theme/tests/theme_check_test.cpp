// What is said about a theme (check.hpp, finding.hpp, repair.hpp): each kind of finding and
// remark, the words for it, exemptions, and the way out of a finding.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/repair.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;
using theme::dark, theme::light;
using theme::hex;
using kind = theme::finding::kind;

namespace {
constexpr theme::role track{"track"}, badge{"badge"}, stranger{"stranger"};
constexpr theme::role_set lane{"lane", 6};

const theme::recipe plain = theme::from(0x6d28d9);

theme::report found(const theme::recipe& look, theme::mode shown = light) {
  return theme::check(look, theme::derive(look, shown));
}
theme::report remarked(const theme::recipe& look, theme::mode shown = light) {
  return theme::remarks(look, theme::derive(look, shown));
}
int count(const theme::report& in, kind what) {
  int out = 0;
  for (const theme::finding& each : in)
    out += each.what == what;
  return out;
}
// The one finding of a theme: any other number fails the test.
theme::finding only(const theme::report& in) {
  REQUIRE(in.count == 1);
  return in.items[0];
}
bool says(const theme::finding& each, std::string_view words) {
  return theme::describe(each).view().find(words) != std::string_view::npos;
}
} // namespace

TEST_CASE("text without enough contrast is reported on each surface, with both colors") {
  const auto all = found(plain.with(text_soft, 0x767676));
  // 4.54 on white, less on the other two surfaces.
  REQUIRE(all.count == 2);
  for (const theme::finding& each : all) {
    CHECK(each.what == kind::contrast);
    CHECK(each.first == text_soft);
    CHECK_EQ(each.first_color.code, 0x767676u);
    CHECK_EQ(each.needed, 4.5);
    CHECK(each.got < 4.5 && each.got > 4);
    CHECK_EQ(each.got, theme::contrast(each.first_color, each.second_color));
  }
  CHECK(all.items[0].second == ground);
  CHECK(all.items[1].second == surface);
}

TEST_CASE("the suggestion of a finding settles it, and none is made up when no shade can") {
  const auto soft = found(plain.with(text_soft, 0x9a9a9a)).items[0];
  REQUIRE(soft.has_suggestion);
  CHECK(theme::contrast(soft.suggestion, soft.second_color) >= 4.5);
  CHECK(says(soft, soft.suggestion.css().view()));
  // Nothing has 9 on a middling grey.
  const auto never = only(found(plain.add(track, theme::fixed(0x808080))
                                    .add(badge, theme::fixed(0x202020))
                                    .require(theme::contrast(badge, track, 9.0))));
  CHECK(!never.has_suggestion);
}

TEST_CASE("a contrast finding is one line with the roles, the colors and both numbers") {
  const auto soft = found(plain.with(text_soft, 0x9a9a9a)).items[2];
  CHECK_EQ(theme::describe(soft).view(),
           "text-soft #9a9a9a on raised #ffffff: contrast 2.81, needs 4.5; #767676 has it");
}

TEST_CASE("a ratio just below what is needed does not read as if it had it") {
  theme::finding near_miss{
      .what = kind::contrast, .first = text, .second = ground, .got = 4.4999, .needed = 4.5};
  CHECK(says(near_miss, "contrast 4.49, needs 4.5"));
}

TEST_CASE("status colors that color blindness brings together are reported with the vision") {
  // A red and a green of one lightness.
  const auto all = found(plain.with(danger, 0xb14a3a).with(success, 0x77752b));
  REQUIRE(count(all, kind::apart) == 1);
  for (const theme::finding& each : all) {
    if (each.what != kind::apart)
      continue;
    CHECK(each.first == success);
    CHECK(each.second == danger);
    CHECK(each.who != theme::vision::normal);
    CHECK(each.got < each.needed);
    CHECK(theme::difference(each.first_color, each.second_color) > 0.05);
    CHECK(says(each, "look alike to"));
  }
}

TEST_CASE("two given surfaces out of order are reported, with both and the ways out") {
  const auto dim = plain.with(light, ground, 0xffffff).with(light, surface, 0xf0f0f0);
  const auto wrong = only(found(dim));
  CHECK(wrong.what == kind::order);
  CHECK_EQ(theme::describe(wrong).view(),
           "surface #f0f0f0 breaks the order of lightness after ground #ffffff; change one, or "
           ".exempt(ground, surface)");
  CHECK(found(dim.exempt(surface, ground)).ok());
  CHECK_EQ(count(found(dim.with(light, raised, 0xe0e0e0)), kind::order), 3);
  // A page and a card of one color are told apart by the card's border.
  CHECK(found(plain.with(light, ground, 0xffffff).with(light, surface, 0xffffff)).ok());
  // Of one that was given nobody can say that it is out of order.
  for (const theme::role& one : {ground, surface, raised})
    CHECK(found(plain.with(light, one, 0xe0e0e0)).ok());
}

TEST_CASE("a page, a card or a menu of any color that text can be read on is a theme") {
  // The backgrounds of editors and style sheets, then what nobody should choose.
  for (const unsigned page :
       {0xffffff, 0xfdf6e3, 0xfaf4ed, 0xf0f0f0, 0xe5e7eb, 0x000000, 0x0d1117, 0x111827, 0x121212,
        0x1e1e1e, 0x1e1e2e, 0x1e293b, 0x282a36, 0x2e3440, 0x808080, 0x2563eb, 0xef4444, 0x6b7280})
    for (const unsigned seed : {0x6d28d9, 0x1e88e5, 0xe11d2e, 0xffeb3b, 0x2b1700, 0x808080})
      for (const theme::mode now : {light, dark})
        for (const theme::role& one : {ground, surface, raised}) {
          const auto all = found(theme::from(hex(seed)).with(now, one, page), now);
          if (!all.ok())
            std::printf("  %06x on %.*s %06x: %s\n", seed, static_cast<int>(one.name.size()),
                        one.name.data(), page, theme::describe(all.items[0]).data());
          CHECK(all.ok());
        }
}

TEST_CASE("a status color of the program's own has the others make room") {
  // Tailwind's and Dracula's greens, reds, yellows and blues.
  const struct {
    theme::role who;
    unsigned color;
  } given[] = {{success, 0x22c55e}, {success, 0x50fa7b}, {warning, 0xfacc15}, {warning, 0xf59e0b},
               {danger, 0xef4444},  {danger, 0xff5555},  {info, 0x3b82f6},    {info, 0x8be9fd}};
  for (const auto& each : given)
    for (const unsigned seed : {0x6d28d9, 0x1e88e5, 0xe11d2e, 0xffeb3b, 0x808080})
      CHECK(found(theme::from(hex(seed)).with(dark, each.who, each.color), dark).ok());
  CHECK(found(plain.with(success, 0x22c55e)).ok());
  CHECK(found(plain.with(danger, 0xff5555)).ok());
}

TEST_CASE("a finding names a color that the program gave, and offers a shade of that one") {
  // The hover of a white button is lost on a white page as well, which says nothing more.
  const auto lost = found(plain.with(accent, 0xffffff));
  CHECK_EQ(lost.count, 3);
  for (const theme::finding& each : lost)
    CHECK(each.first == accent);
  // The tints keep such a text readable, at the cost of the text in their own hue.
  const auto grey = found(plain.with(text, 0x808080));
  CHECK_EQ(grey.count, 3);
  for (const theme::finding& each : grey)
    CHECK(each.first == text);
  // The text for a tint keeps its contrast on the page when the tint leaves it none.
  const auto tinted = only(found(plain.with(accent_tint, 0x000000)));
  CHECK(tinted.first == accent_text);
  CHECK(tinted.second == accent_tint);
  CHECK(tinted.for_second);
  CHECK(theme::contrast(tinted.first_color, tinted.suggestion) >= 4.5);
  CHECK(says(tinted, "; accent-tint #cecece has it"));
  CHECK(found(plain.with(accent_tint, tinted.suggestion)).ok());
  // The step from a black button is as faint on a dark page as the button, which a remark says.
  const auto faint = plain.with(dark, accent, 0x000000);
  CHECK(found(faint, dark).ok());
  CHECK_EQ(count(remarked(faint, dark), kind::blends), 1);
}

TEST_CASE("a color that no screen has is refused, with the nearest") {
  const auto wide = vtr::color::color<vtr::color::rec2020>{-0.2f, 0.9f, 0.1f};
  const auto seed = only(found(theme::from(wide)));
  CHECK(seed.what == kind::outside);
  CHECK(seed.first == brand);
  CHECK(says(seed, seed.suggestion.css().view()));
  CHECK_EQ(count(found(plain.partner(wide)), kind::outside), 1);
  CHECK_EQ(count(found(plain.with(accent, wide)), kind::outside), 1);
}

TEST_CASE("a name that is no role is reported wherever a recipe names it") {
  for (const auto& look :
       {plain.with(stranger, 0x112233), plain.exempt(stranger, text), plain.exempt(text, stranger),
        plain.require(theme::contrast(stranger, surface)),
        plain.require(theme::contrast(text, stranger)),
        plain.require(theme::in_order({text, stranger})), plain.add(badge, theme::like(stranger)),
        plain.add(badge, theme::mix(text, stranger, 0.5)),
        plain.add(badge, theme::like(text).readable_on(stranger)),
        plain.add(badge, theme::like(text).apart_from(stranger, 0.1)),
        plain.add(lane, theme::categories().clear_of(stranger)),
        plain.add(badge, theme::like(stranger)).add(lane, theme::like(text).readable_on(stranger)),
        plain.with(stranger, 0x112233).exempt(stranger, text)}) {
    const auto all = found(look);
    CHECK_EQ(count(all, kind::unknown_role), 1);
    CHECK(says(all.items[0], "no role \"stranger\""));
  }
}

TEST_CASE("a rule may name only roles that come before it") {
  const auto late = plain.add(badge, theme::like(track)).add(track, theme::like(surface));
  CHECK_EQ(count(found(late), kind::unknown_role), 1);
  CHECK(found(plain.add(track, theme::like(surface)).add(badge, theme::like(track))).ok());
}

TEST_CASE("a role given twice is reported") {
  CHECK_EQ(count(found(plain.with(danger, 0x7a0019).with(danger, 0x7a0019)), kind::given_twice), 1);
  // One for both modes and one for this mode are no contradiction.
  CHECK(found(plain.with(danger, 0x7a0019).with(light, danger, 0x7a0019)).ok());
  CHECK(count(found(plain.add(track, theme::like(surface)).add(track, theme::like(raised))),
              kind::given_twice) >= 1);
  CHECK_EQ(count(found(plain.add(accent, theme::like(surface))), kind::given_twice), 1);
}

TEST_CASE("a name that a style sheet could not hold is reported") {
  for (const char* const name :
       {"", "Track", "my track", "a;}body{", "a}b", "1st", "-x", "tra\x63k_a"})
    CHECK_EQ(count(found(plain.add(theme::role{name}, theme::like(surface))), kind::bad_name), 1);
  CHECK(found(plain.add(theme::role{"a-1b"}, theme::like(surface))).ok());
}

TEST_CASE("a recipe with more than fits is reported and not cut in silence") {
  auto additions = plain, replacements = plain, requirements = plain, exemptions = plain;
  for (int i = 0; i < theme::recipe{}.additions.most + 1; ++i)
    additions = additions.add(theme::role{std::string_view("abcdefghijklmnopqrstuvwxyzabcdefghij")
                                              .substr(static_cast<std::size_t>(i % 26),
                                                      static_cast<std::size_t>(i / 26 + 1))},
                              theme::like(surface));
  for (int i = 0; i < theme::recipe{}.replacements.most + 1; ++i)
    replacements = replacements.with(danger, 0x7a0019);
  for (int i = 0; i < theme::recipe{}.requirements.most + 1; ++i)
    requirements = requirements.require(theme::contrast(text, surface));
  for (int i = 0; i < theme::recipe{}.exemptions.most + 1; ++i)
    exemptions = exemptions.exempt(text, surface);
  for (const auto& look :
       {additions, replacements, requirements, exemptions,
        plain.add(theme::role_set{"many", 300}, theme::like(surface)),
        plain.require(theme::contrast(text, {ground, surface, raised, accent_tint, border,
                                             danger_tint, info_tint, success_tint, warning_tint})),
        plain.add(badge, theme::like(text)
                             .readable_on({ground, surface, raised, accent_tint})
                             .readable_on({danger_tint, info_tint, success_tint, warning_tint})
                             .readable_on(second_tint)),
        plain.add(lane, theme::categories()
                            .clear_of({danger, success, warning, info, accent, second, brand})
                            .clear_of({partner, focus}))})
    CHECK_EQ(count(found(look), kind::too_long), 1);
  // The words have the limits.
  char limits[160]{};
  const theme::recipe any{};
  std::snprintf(limits, sizeof limits,
                "%d roles or sets, %d overrides, %d requirements, %d exemptions and %d colors",
                any.additions.most, any.replacements.most, any.requirements.most,
                any.exemptions.most, theme::palette::most);
  CHECK(says(only(found(additions)), limits));
  CHECK_EQ(theme::few_roles::most, 8);
  CHECK_EQ(theme::rule{}.needs.most, 8);
  CHECK(says({.what = kind::too_long, .first = badge}, "badge: a list names at most 8 roles"));
  const auto full = theme::categories().readable_on(surface, theme::for_marks);
  CHECK(found(plain.add(lane, full.clear_of({danger, success, warning, info, accent, second, brand,
                                             partner})))
            .ok());
}

TEST_CASE("a report keeps the first findings and counts the rest") {
  theme::report out;
  for (int i = 0; i < theme::report::most + 5; ++i)
    out.add({.first = text});
  CHECK_EQ(out.count, theme::report::most);
  CHECK_EQ(out.more, 5);
}

TEST_CASE("seeds that give other colors than when the recipe was saved are reported") {
  const std::uint32_t now = theme::fingerprint(plain);
  CHECK(found(plain.expect(now).with(text_soft, 0x404040)).ok());
  const auto old = only(found(plain.expect(now ^ 1)));
  CHECK(old.what == kind::changed);
  CHECK_EQ(old.fingerprint, now);
  CHECK(says(old, ".expect(0x"));
}

TEST_CASE("an exempted pair is not checked, in either order, and the others are") {
  const auto look = plain.with(text_soft, 0x767676);
  CHECK_EQ(found(look.exempt(text_soft, ground)).count, 1);
  CHECK_EQ(found(look.exempt(surface, text_soft)).count, 1);
  CHECK(found(look.exempt(text_soft, ground).exempt(text_soft, surface)).ok());
}

TEST_CASE("a set in an exemption stands for its members and a member for itself") {
  const auto bright = plain.add(track, theme::fixed(0xffffff))
                          .add(lane, theme::fixed(0xffee88))
                          .require(theme::contrast(lane, track, 3.0));
  CHECK_EQ(count(found(bright), kind::contrast), 6);
  CHECK_EQ(count(found(bright.exempt(lane[2], track)), kind::contrast), 5);
  CHECK_EQ(count(found(bright.exempt(lane, track)), kind::contrast), 0);
}

TEST_CASE("what a rule promised is checked of the override that takes its place") {
  const auto look = plain.add(track, theme::mix(surface, text, 0.08))
                        .add(badge, theme::like(accent).readable_on(track))
                        .add(lane, theme::categories().readable_on(track, theme::for_marks));
  CHECK(found(look).ok());
  const auto pale = only(found(look.with(badge, 0xccaaff)));
  CHECK(pale.what == kind::contrast);
  CHECK(pale.first == badge);
  CHECK(pale.second == track);
  const auto same = found(look.with(lane[1], 0x816dc3).with(lane[0], 0x816dc3));
  CHECK_EQ(count(same, kind::apart), 1);
  CHECK(says(same.items[0], "lane-1 #816dc3 and lane-0 #816dc3 look alike"));
}

TEST_CASE("text on a fill of the program's own is checked after an override of either") {
  const theme::role on_badge{"on-badge"}, pressed{"pressed"};
  const auto look = plain.add(badge, theme::fixed(0x0b6b4f).seen_on(raised))
                        .add(on_badge, theme::ink_on(badge))
                        .add(pressed, theme::step(badge, on_badge, 0.05));
  CHECK(found(look).ok());
  const auto pale = found(look.with(on_badge, 0x4a8a70));
  CHECK_EQ(count(pale, kind::contrast), 2);
  CHECK(pale.items[0].first == on_badge);
  CHECK(pale.items[0].second == badge);
  CHECK(pale.items[1].first == on_badge);
  CHECK(pale.items[1].second == pressed);
  CHECK_EQ(only(found(look.with(pressed, 0xe0e0e0))).needed, 4.5);
}

TEST_CASE("a fill of the program's own that was to stand out is checked after an override") {
  const auto look = plain.add(badge, theme::fixed(0x0b6b4f).seen_on({surface, raised}, 0.2));
  CHECK(found(look).ok());
  const auto lost = found(look.with(badge, 0xe0f0e8));
  CHECK_EQ(count(lost, kind::unseen), 2);
  CHECK(lost.items[0].first == badge);
  CHECK(lost.items[0].second == surface);
  CHECK_EQ(lost.items[0].got,
           theme::difference(lost.items[0].first_color, lost.items[0].second_color));
  CHECK_EQ(lost.items[0].needed, 0.2);
}

TEST_CASE("a button in the color of what it lies on is reported, for each role that is one") {
  for (const theme::role& fill : {accent, second, success, warning, danger, info}) {
    int named = 0;
    for (const theme::finding& each : found(plain.with(fill, 0xfefefe)))
      if (each.what == kind::unseen && each.first == fill) {
        ++named;
        CHECK(says(each, " #fefefe is lost on "));
      }
    CHECK_EQ(named, 3);
  }
}

TEST_CASE("a button that vanishes under the pointer, or pressed, is reported") {
  for (const theme::role& step :
       {accent_hover, accent_active, second_hover, second_active, danger_hover, danger_active}) {
    const auto lost = found(plain.with(step, 0xfefefe));
    int named = 0;
    for (const theme::finding& each : lost)
      named += each.what == kind::unseen && each.first == step;
    CHECK_EQ(named, 3);
  }
}

TEST_CASE("a step that nobody sees is a remark, of the library's buttons and of the program's") {
  CHECK_EQ(count(remarked(theme::from(0x000000)), kind::still), 0); // black turns lighter
  CHECK_EQ(count(remarked(theme::from(0x000000), dark), kind::still), 0);
  const auto look = plain.with(accent, 0x2a6f97).with(accent_hover, 0x2b7098);
  const auto said = only(remarked(look));
  CHECK(said.what == kind::still);
  CHECK(said.first == accent_hover);
  CHECK(said.second == accent);
  CHECK(says(said, "accent-hover #2b7098 looks like accent #2a6f97, so nobody sees the change"));
  CHECK(remarked(look.exempt(accent, accent_hover)).ok());
  // Black text on this grey is just readable and white is not, so it cannot move at all.
  const theme::role pressed{"pressed"}, note{"note"};
  const auto stuck = plain.add(badge, theme::fixed(0x757575).carries({}))
                         .add(note, theme::ink_on(badge))
                         .add(pressed, theme::step(badge, note, 0.01));
  const auto still = only(remarked(stuck));
  CHECK(still.what == kind::still);
  CHECK(still.first == pressed);
  CHECK(still.second == badge);
}

TEST_CASE("a brand that only a color-blind reader takes for danger has a remark") {
  // A dark green: nobody else would mix it up.
  const auto green = theme::from(0x466713);
  const auto colors = theme::derive(green, light);
  const hex fill = colors.find(accent).value_or(hex(0)), red = colors.find(danger).value_or(hex(0));
  CHECK(theme::difference(fill, red) > 0.1);
  const auto said = theme::remarks(green, colors);
  REQUIRE(count(said, kind::alike) == 1);
  for (const theme::finding& each : said)
    if (each.what == kind::alike) {
      CHECK(each.first == accent);
      CHECK(each.second == danger);
      CHECK(each.who != theme::vision::normal);
      CHECK_EQ(each.got, theme::least_difference(fill, red));
      CHECK(says(each, "look alike to deutan vision"));
    }
  CHECK_EQ(count(remarked(green.exempt(accent, danger)), kind::alike), 0);
  CHECK_EQ(count(remarked(theme::from(0x1e88e5)), kind::alike), 0);
}

TEST_CASE("a set with more colors than there is room for is refused, and one that fits is not") {
  const theme::few_roles others{danger, success, warning, info, accent, second, brand, partner};
  const auto with = [&](int size, const theme::rule& how) {
    return theme::from(0x103b3a)
        .contrast(theme::level::high)
        .add(track, theme::mix(surface, text, 0.1).carries(text))
        .add(theme::role_set{"many", size}, how.clear_of(others).readable_on(track));
  };
  // Eight that keep clear of eight, as text at the high level, and twice as many.
  for (const int size : {8, 16})
    for (const auto& how : {theme::categories(), theme::distinct()})
      CHECK(found(with(size, how)).ok());
  // Three times as many fit when they come nearer to the hues they avoid, and take some hues
  // twice, at two lightnesses.
  CHECK(found(with(24, theme::distinct())).ok());
  for (const auto& how : {theme::categories(), theme::distinct()}) {
    const auto look = with(60, how);
    const auto full = only(found(look));
    CHECK(full.what == kind::crowded);
    CHECK(full.got < full.needed);
    CHECK(full.first.name == "many" && full.second.name == "many");
    CHECK(says(full, "are one color: there is no room for so many; ask for fewer"));
    CHECK(found(look.exempt(theme::role{"many"}, theme::role{"many"})).ok());
  }
}

TEST_CASE("six lanes of a display keep clear of the statuses, for a color-blind reader too") {
  // What a display drew by hand had two lanes 0.0125 apart, and one that was its warning.
  for (const unsigned seed : {0x6d28d9, 0x3b82f6, 0x0f766e, 0x1e88e5})
    for (const theme::mode now : {light, dark}) {
      const auto look = theme::from(hex(seed))
                            .add(track, theme::mix(surface, text, 0.08).carries(text_soft))
                            .add(lane, theme::distinct()
                                           .clear_of({success, warning, danger})
                                           .readable_on(track, theme::for_marks));
      const auto colors = theme::derive(look, now);
      CHECK(theme::check(look, colors).ok());
      const auto lanes = colors.all(lane);
      for (std::size_t i = 0; i < lanes.size(); ++i) {
        for (std::size_t k = 0; k < i; ++k)
          CHECK(theme::least_difference(lanes[i], lanes[k]) >= 0.036);
        for (const theme::role& status : {success, warning, danger})
          CHECK(theme::least_difference(lanes[i], colors.find(status).value_or(lanes[i])) >= 0.05);
      }
    }
}

TEST_CASE("no vision takes one of two to six chart colors for a status, whatever the brand") {
  // With lightnesses close together no set of five has that, and of three not each. Five have
  // it at the high level, too.
  constexpr int full_turn = 360;
  int alike = 0, wrong = 0;
  for (const theme::level wanted : {theme::level::standard, theme::level::high})
    for (int hue = 0; hue < full_turn; hue += 20)
      for (const double lightness : {0.3, 0.6, 0.9})
        for (int size = 2; size <= (wanted == theme::level::high ? 5 : 6); ++size) {
          const auto look = theme::from(theme::fitted({lightness, 0.1, static_cast<double>(hue)}))
                                .contrast(wanted)
                                .add(theme::role_set{lane.name, size},
                                     theme::distinct()
                                         .clear_of({success, warning, danger, info})
                                         .readable_on(surface, theme::for_marks));
          const auto colors = theme::derive(look);
          for (const theme::mode now : {light, dark}) {
            wrong += !theme::check(look, colors[now]).ok();
            for (const theme::finding& each : theme::remarks(look, colors[now]))
              alike += each.what == kind::alike && each.first.name == lane.name;
          }
        }
  CHECK_EQ(wrong, 0);
  CHECK_EQ(alike, 0);
}

TEST_CASE("a stagger that was asked for is kept beside several colors") {
  const auto lightest_from_darkest = [](const theme::rule& how) {
    const auto look = plain.add(lane, how.clear_of({success, warning, danger, info}));
    const auto colors = theme::derive(look, light);
    double least = 1, most = 0;
    for (const hex each : colors.all(lane)) {
      least = std::fmin(least, theme::tone_of(each)[0]);
      most = std::fmax(most, theme::tone_of(each)[0]);
    }
    return most - least;
  };
  CHECK(lightest_from_darkest(theme::distinct()) > 0.2);
  CHECK(lightest_from_darkest(theme::distinct({.stagger = 0.05})) < 0.11);
  CHECK(lightest_from_darkest(theme::categories()) < 0.01);
  // The colors, too, are those of a set that is not tried any wider.
  const theme::role_set four{"four", 4};
  const auto kept = theme::distinct({.stagger = 0.05}).clear_of({success, warning, danger, info});
  const auto colors = theme::derive(plain.add(four, kept), light);
  int others = 0, i = 0;
  for (const unsigned code : {0x8976cdu, 0xab9520u, 0x00ae8du, 0xaf537fu})
    others += colors.all(four)[i++].code != code;
  CHECK_EQ(others, 0);
}

TEST_CASE("info is checked against the other status colors") {
  const auto same = found(plain.with(success, 0x1c8742).with(info, 0x00825a));
  CHECK(count(same, kind::apart) >= 1);
  CHECK(same.items[same.count - 1].first == info || same.items[0].first == info);
}

TEST_CASE("a set that keeps clear of a color is checked against it") {
  const auto look = plain.add(lane, theme::distinct().clear_of(danger));
  CHECK(found(look).ok());
  const auto close = only(found(look.with(light, lane[2], 0xae2024)));
  CHECK(close.what == kind::apart);
  CHECK(close.first == lane[2]);
  CHECK(close.second == danger);
  // A green that only normal vision tells from the red: one color is kept clear of for all.
  int alike = 0;
  for (const theme::finding& each : found(look.with(light, lane[2], 0x008200)))
    if (each.second == danger) {
      ++alike;
      CHECK(each.who != theme::vision::normal);
    }
  CHECK_EQ(alike, 1);
}

TEST_CASE("a requirement of the program's own is checked between roles and within a set") {
  const auto look = plain.add(lane, theme::categories());
  CHECK_EQ(count(found(look.require(theme::apart(accent, {second, brand}, 0.05))), kind::apart), 1);
  CHECK(count(found(look.require(theme::apart(lane, 0.05))), kind::apart) >= 1);
  CHECK(found(look.require(theme::apart(lane, 0.0001))).ok());
  CHECK(found(look.require(theme::in_order({text, text_soft, border, ground}))).ok());
  CHECK_EQ(count(found(look.require(theme::in_order({text, border, text_soft}))), kind::order), 1);
}

TEST_CASE("a large set that color blindness brings together is a remark and not a finding") {
  constexpr theme::role_set eight{"eight", 8};
  const auto look = plain.add(eight, theme::categories());
  CHECK(found(look).ok());
  const auto all = remarked(look);
  REQUIRE(count(all, kind::alike) == 1);
  const auto said = all.items[0];
  CHECK(said.what == kind::alike);
  CHECK(said.who != theme::vision::normal);
  CHECK(theme::difference(said.first_color, said.second_color, said.who) < 0.03);
  CHECK(says(said, " apart, 0.030 is better; fewer colors, distinct() or a label helps"));
  CHECK_EQ(count(remarked(look.exempt(eight, eight)), kind::alike), 0);
  CHECK_EQ(count(remarked(plain.add(theme::role_set{"six", 6}, theme::distinct())), kind::alike),
           0);
  CHECK_EQ(count(remarked(plain.add(theme::role_set{"four", 4}, theme::categories())), kind::alike),
           0);
}

TEST_CASE("a set told to keep clear of several colors says which some vision takes for one") {
  constexpr theme::role_set eight{"eight", 8};
  const auto look = plain
                        .add(eight, theme::categories()
                                        .clear_of({danger, warning, success, info})
                                        .readable_on(surface, theme::for_marks))
                        .exempt(eight, eight);
  CHECK(found(look).ok());
  const auto said = only(remarked(look));
  CHECK(said.what == kind::alike);
  CHECK(says(said, " apart, 0.050 is better; a label or a shape helps"));
  CHECK(said.second == danger || said.second == warning || said.second == success ||
        said.second == info);
  CHECK(said.who != theme::vision::normal);
}

TEST_CASE("a member close to a status that the set was not told of is a remark for each status") {
  constexpr theme::role_set eight{"eight", 8};
  const auto look = plain.add(eight, theme::categories().clear_of(danger));
  int statuses = 0;
  for (const theme::finding& each : remarked(look, dark))
    if (each.what == kind::meaning) {
      ++statuses;
      CHECK(each.first.name == eight.name);
      CHECK(each.second != danger);
      CHECK(theme::difference(each.first_color, each.second_color) < 0.07);
      CHECK(says(each, "means something; .clear_of("));
      CHECK_EQ(count(remarked(look.exempt(eight, each.second), dark), kind::meaning),
               count(remarked(look, dark), kind::meaning) - 1);
    }
  CHECK(statuses >= 1);
  CHECK_EQ(count(remarked(plain.add(eight,
                                    theme::categories().clear_of({danger, warning, success, info})),
                          dark),
                 kind::meaning),
           0);
  // Nor is a status that the set was told of, when a member has its color: that is a finding.
  const auto same = look.with(dark, eight[0], *theme::derive(look, dark).find(danger));
  CHECK(!found(same, dark).ok());
  for (const theme::finding& each : remarked(same, dark))
    CHECK(each.what != kind::meaning || each.second != danger);
}

TEST_CASE("a role is a remark until something says which text it carries or what it lies on") {
  const auto rule = theme::mix(surface, text, 0.1);
  const auto look = plain.add(track, rule);
  const auto said = only(remarked(look));
  CHECK(said.what == kind::unchecked);
  CHECK(said.first == track);
  CHECK(says(said, "nothing says what track is for: .carries({text}) for a background"));
  const auto unsettled = [](const theme::recipe& each) {
    const auto all = remarked(each);
    return count(all, kind::unchecked) + count(all, kind::bare);
  };
  for (const auto& open :
       {plain.add(badge, theme::fixed(0x112233)), plain.add(badge, theme::like(text)),
        plain.add(badge, theme::fixed(0x112233).clear_of(danger)), plain.add(lane, rule),
        plain.add(lane, theme::categories()), look.require(theme::apart(track, danger, 0.05)),
        plain.add(track, rule.apart_from(danger, 0.05)),
        // The step promises the text on itself, not on the fill it starts from.
        look.add(badge, theme::step(track, text, 0.02))})
    CHECK_EQ(unsettled(open), 1);
  for (const auto& settled :
       {plain.add(track, rule.decorative()), plain.add(track, rule.readable_on(text)),
        plain.add(track, rule.carries({text, text_soft})), plain.add(track, rule.carries({})),
        plain.add(track, rule.seen_on(danger, 0.01)), look.require(theme::contrast(text, track)),
        look.require(theme::contrast(track, text, 3.0)),
        look.require(theme::seen(track, danger, 0.05)),
        look.add(badge, theme::like(text).readable_on(track)),
        look.add(badge, theme::fixed(0xffffff).carries(track)),
        look.add(badge, theme::ink_on(track)),
        plain.add(badge, theme::fixed(0x112233)).add(track, theme::step(surface, badge, 0.02))})
    CHECK_EQ(unsettled(settled), 0);
}

TEST_CASE("marks on a background do not say which text lies on it") {
  const auto look = plain.add(track, theme::mix(surface, text, 0.45));
  const auto bars = theme::categories().readable_on(track, theme::for_marks);
  for (const auto& marked : {look.add(lane, bars),
                             // A set readable as text may still be one of marks.
                             look.add(lane, theme::categories().readable_on(track)),
                             look.add(badge, theme::like(accent).readable_on(track, 3.0)),
                             look.add(badge, theme::like(danger).seen_on(track, 0.05)),
                             look.require(theme::seen(accent, track, 0.01))}) {
    const auto all = remarked(marked);
    REQUIRE(count(all, kind::bare) == 1);
    for (const theme::finding& each : all)
      if (each.what == kind::bare) {
        CHECK(each.first == track);
        CHECK(says(each, "nothing says which text does: .carries({text}), or .carries({}) for"));
      }
  }
  CHECK_EQ(
      count(
          remarked(plain.add(track, theme::mix(surface, text, 0.45).carries(text)).add(lane, bars)),
          kind::bare),
      0);
}

TEST_CASE("a text that a background was to carry is checked after an override of the latter") {
  const auto look = plain.add(track, theme::mix(surface, text, 0.45).carries({text, text_soft}));
  CHECK(found(look).ok());
  CHECK(found(look.with(light, text_soft, 0x707070)).ok()); // the background follows its text
  const auto dull = only(found(look.with(track, 0xa0a0a0)));
  CHECK(dull.what == kind::contrast);
  CHECK(dull.first == text_soft);
  CHECK(dull.second == track);
}

TEST_CASE("a set that a rule names stands for each of its colors") {
  const auto look = plain.add(lane, theme::distinct().readable_on(surface, theme::for_marks));
  // Of another set, a member meets the one of its own number.
  const theme::role_set word{"word", 6}, few{"few", 2};
  const auto words = look.add(word, theme::ink_on(lane)).add(few, theme::fixed(0x101010));
  CHECK(found(words).ok());
  const auto paired = look.add(word, theme::like(lane).readable_on(lane, 1.0));
  CHECK(found(paired).ok());
  CHECK_EQ(
      count(found(look.add(few, theme::fixed(0x808080).readable_on(lane, 20.0))), kind::contrast),
      12);
  CHECK_EQ(
      count(found(look.add(word, theme::fixed(0x808080).readable_on(lane, 20.0))), kind::contrast),
      6);
  // One role, and a set of categories, meet them all.
  CHECK_EQ(
      count(found(look.add(badge, theme::fixed(0x808080).readable_on(lane, 20.0))), kind::contrast),
      6);
  CHECK_EQ(count(found(look.add(badge, theme::fixed(0x808080).clear_of(lane))
                           .with(badge, 0x0)
                           .with(lane[3], 0x000001)),
                 kind::apart),
           1);
  const auto second_set =
      look.add(few, theme::categories().clear_of(lane)).with(few[1], 0x0).with(lane[3], 0x000001);
  int against = 0;
  for (const theme::finding& each : found(second_set))
    against += each.what == kind::apart && each.first == few[1] && each.second == lane[3];
  CHECK_EQ(against, 1);
}

TEST_CASE("a role that keeps clear of a color is checked against it, whatever its rule") {
  for (const auto& rule : {theme::fixed(0x0b6b4f), theme::like(accent), theme::like(danger),
                           theme::mix(surface, danger, 0.9)}) {
    const auto look = plain.add(badge, rule.clear_of(danger));
    CHECK(found(look).ok());
    const auto same = only(found(look.with(badge, 0xae0718)));
    CHECK(same.what == kind::apart);
    CHECK(same.first == badge);
    CHECK(same.second == danger);
    CHECK_EQ(same.needed, 0.05);
    CHECK(says(same, "; change one, or .exempt(badge, danger)"));
  }
}

TEST_CASE("what the library chose for a set is a remark; what the program gave is a finding") {
  // Text at the high level on a background of the program's own leaves a set little room. With
  // the first brand, four of one lightness are closer than they should be; with the second,
  // eight of three.
  const auto crowded = [](hex brand_color) {
    return theme::from(brand_color)
        .contrast(theme::level::high)
        .add(track, theme::mix(surface, text, 0.1).carries(text));
  };
  const theme::role_set four{"four", 4}, eight{"eight", 8};
  const auto close =
      crowded(0xaae493).add(four, theme::categories().clear_of(danger).readable_on(track));
  const auto fours = theme::derive(close, light);
  double least = 1;
  for (const hex one : fours.all(four))
    for (const hex other : fours.all(four))
      if (one != other)
        least = std::fmin(least, theme::least_difference(one, other));
  CHECK(least < 0.03);
  CHECK(theme::check(close, fours).ok());
  CHECK_EQ(count(theme::remarks(close, fours), kind::alike), 1);

  const auto many =
      crowded(0x81df0c).add(eight, theme::distinct().clear_of(danger).readable_on(track));
  const auto eights = theme::derive(many, light);
  least = 1;
  for (const hex one : eights.all(eight))
    for (const hex other : eights.all(eight))
      if (one != other)
        least = std::fmin(least, theme::least_difference(one, other));
  CHECK(least < 0.02);
  CHECK(theme::check(many, eights).ok());
  CHECK_EQ(count(theme::remarks(many, eights), kind::alike), 1);
  // One color that is to keep from every hue there is ends on the one it keeps clear of.
  const theme::role_set lone{"lone", 1};
  const auto alone = [&](const theme::rule& how) {
    return plain.add(lone, how.readable_on(surface, theme::for_marks));
  };
  const auto usual =
      theme::derive(alone(theme::categories({.first_hue = 200})), light).find(lone[0]);
  REQUIRE(usual.has_value());
  const auto cornered =
      alone(theme::categories({.first_hue = 200, .clear_of = 400}).clear_of(second))
          .with(second, *usual);
  const auto ends = theme::derive(cornered, light);
  CHECK(ends.find(lone[0]) == usual);
  CHECK(theme::check(cornered, ends).ok());
  CHECK(count(theme::remarks(cornered, ends), kind::alike) > 0);
  // A color given for a member is held against the others, and only it.
  const auto look = plain.add(lane, theme::distinct().readable_on(surface, theme::for_marks));
  const auto twin = theme::derive(look, light).find(lane[1]);
  REQUIRE(twin.has_value());
  const auto same = only(found(look.with(light, lane[4], *twin)));
  CHECK(same.what == kind::apart);
  CHECK(same.first == lane[4]);
  CHECK(same.second == lane[1]);
}

TEST_CASE("an accent that moved is a mark that can be seen, or a remark says that it is not") {
  int moved = 0;
  for (std::uint32_t seed = 0x010203; seed < 0xffffff; seed += 0x0053b5)
    for (const theme::mode shown : {light, dark}) {
      const auto colors = theme::derive(theme::from(hex(seed)), shown);
      const auto fill = colors.find(accent).value_or(hex(0));
      if (fill == hex(seed))
        continue;
      ++moved;
      for (const theme::role& behind : {ground, surface, raised})
        CHECK(theme::contrast(fill, colors.find(behind).value_or(fill)) >= 3);
    }
  CHECK(moved > 50);
}

TEST_CASE("a limit of the program's own is held for every vision, whatever the size of the set") {
  const auto strict = plain.add(lane, theme::categories({.least_apart = 0.06}));
  CHECK(count(found(strict), kind::apart) >= 1);
  CHECK_EQ(count(remarked(strict), kind::alike), 0);
}

TEST_CASE("an accent that had to move says from what, and why") {
  const auto faint = only(remarked(theme::from(0x20103a), dark));
  CHECK(faint.what == kind::faint);
  CHECK_EQ(faint.second_color.code, 0x20103au);
  CHECK(says(faint, ".with(accent, 0x20103a) insists"));
  // No text has 7 on this blue, black or white.
  const auto wordless =
      only(remarked(theme::from(0x4a7fc0).partner(0x6d28d9).contrast(theme::level::high)));
  CHECK(wordless.what == kind::wordless);
  CHECK(says(wordless, "no text would be readable"));
  CHECK_EQ(count(remarked(theme::from(0x6d28d9).partner(0x4a7fc0).contrast(theme::level::high)),
                 kind::wordless),
           1);
}

TEST_CASE("a fill with less contrast than a mark needs is a remark, from a seed or an override") {
  const auto look = plain.partner(0x0b6b4f).with(light, accent, 0xf0e0ff);
  const auto said = only(remarked(look));
  CHECK(said.what == kind::blends);
  CHECK(said.first == accent);
  CHECK(said.second == ground);
  CHECK_EQ(said.got, theme::contrast(said.first_color, said.second_color));
  CHECK(says(said, "accent #f0e0ff on ground #f6f5fa has contrast 1.15, and a mark needs 3.0"));
  CHECK(remarked(look.exempt(accent, ground).exempt(accent, surface).exempt(accent, raised)).ok());

  const auto yellow = only(remarked(theme::from(0xffd400).partner(0x0b6b4f)));
  CHECK(yellow.what == kind::blends);
  CHECK(yellow.first == accent);
  // Of the status colors, only one that the program chose.
  const auto pale = only(remarked(plain.partner(0x0b6b4f).with(success, 0x70c090)));
  CHECK(pale.what == kind::blends);
  CHECK(pale.first == success);
}

TEST_CASE("a red brand is a remark beside the red of danger, and not when exempted") {
  const auto red = theme::from(0xe11d2e);
  const auto said = only(remarked(red));
  CHECK(said.what == kind::close);
  CHECK(said.first == accent);
  CHECK(said.second == danger);
  CHECK(says(said, "is close to danger"));
  CHECK(remarked(red.exempt(danger, accent)).ok());
  CHECK(remarked(theme::from(0x6d28d9)).ok());
}

TEST_CASE("a repair removes the findings, changes one role and says how far it went") {
  const auto look = plain.with(text_soft, 0x9a9a9a);
  const auto better = theme::repair(look, light, text_soft);
  REQUIRE(better.has_value());
  CHECK(!better->value.fine);
  CHECK_EQ(better->moved, theme::difference(0x9a9a9a, better->value.value));
  CHECK(better->moved > 0.05 && better->moved < 0.2);
  CHECK(found(look.instead(light, text_soft, better->value)).ok());
}

TEST_CASE("a repair goes past a nearer shade that would bring a finding somewhere else") {
  // The badge is too close to the grey behind it. A little lighter would do for that pair,
  // but then the white text on the badge is hard to read: the way out is darker, and farther.
  const theme::role behind{"behind"};
  const auto torn = plain.add(behind, theme::fixed(0x4c4c4c))
                        .add(badge, theme::fixed(0x737373))
                        .require(theme::contrast(badge, behind, 2.0))
                        .require(theme::contrast(on_accent, badge, 4.5));
  REQUIRE(found(torn).count == 1);
  CHECK(theme::contrast(0x878787, 0x4c4c4c) > 2.0); // the nearer shade
  const auto better = theme::repair(torn, light, badge);
  REQUIRE(better.has_value());
  CHECK(theme::tone_of(better->value.value)[0] < theme::tone_of(0x4c4c4c)[0]);
  CHECK(found(torn.instead(light, badge, better->value)).ok());
}

TEST_CASE("a repair is refused when every shade would bring a finding somewhere else") {
  const theme::role behind{"behind"};
  const auto stuck = plain.add(behind, theme::fixed(0x808080))
                         .add(badge, theme::fixed(0x606060))
                         .require(theme::contrast(badge, behind, 5.0)) // nearly black
                         .require(theme::contrast(badge, ground, 4.5)) // and not white
                         .require(theme::contrast(badge, text, 2.0));  // and not nearly black
  REQUIRE(found(stuck).count == 1);
  CHECK(!theme::repair(stuck, light, badge).has_value());
  // Also when it would remove two and bring one.
  const theme::role beside{"beside"};
  const auto two =
      stuck.add(beside, theme::fixed(0x828282)).require(theme::contrast(badge, beside, 5.0));
  REQUIRE(found(two).count == 2);
  CHECK(!theme::repair(two, light, badge).has_value());
}

TEST_CASE("there is nothing to repair in a good theme, in a stranger, or in the wrong role") {
  CHECK(!theme::repair(plain, light, text_soft).has_value());
  const auto look = plain.with(text_soft, 0x9a9a9a);
  CHECK(!theme::repair(look, light, stranger).has_value());
  CHECK(!theme::repair(look, light, info).has_value());
  const theme::finding about = found(look).items[0];
  CHECK(!theme::repair(look, light, stranger, about).has_value());
  CHECK(!theme::repair(look, light, info, about).has_value());
}

TEST_CASE("a remark has a way out, the nearest shade with which it is gone") {
  const theme::finding about = only(remarked(plain, dark));
  REQUIRE(about.what == kind::blends);
  const auto better = theme::repair(plain, dark, accent, about);
  REQUIRE(better.has_value());
  CHECK_EQ(better->moved, theme::difference(0x6d28d9, better->value.value));
  CHECK(better->moved < 0.1);
  const auto mended = plain.instead(dark, accent, better->value);
  CHECK(found(mended, dark).ok());
  CHECK(remarked(mended, dark).ok());
}

TEST_CASE("the way out of a remark brings no other remark") {
  // Danger is close to a red brand. A darker red is nearer, and then hard to see on a dark page.
  const auto red = theme::from(0xdc2626);
  const theme::finding about = only(remarked(red, dark));
  REQUIRE(about.what == kind::close && about.second == danger);
  CHECK(count(remarked(red.instead(dark, danger, 0x920030), dark), kind::blends) == 1);
  const auto better = theme::repair(red, dark, danger, about);
  REQUIRE(better.has_value());
  CHECK(better->moved > theme::difference(*theme::derive(red, dark).find(danger), 0x920030));
  CHECK(remarked(red.instead(dark, danger, better->value), dark).ok());
}

TEST_CASE("the way out of one finding brings no other finding, and others may stay") {
  // The button is lost on the page. A little lighter, and it would be lost on the card.
  const auto look = plain.with(dark, accent, 0x111111).with(dark, text_faint, 0x444444);
  const theme::report before = found(look, dark);
  const theme::finding* about = nullptr;
  for (const theme::finding& each : before)
    if (each.what == kind::unseen && each.first == accent)
      about = &each;
  REQUIRE(about != nullptr && count(before, kind::unseen) == 1);
  CHECK(count(found(look.instead(dark, accent, 0x151515), dark), kind::unseen) == 1);
  const auto better = theme::repair(look, dark, accent, *about);
  REQUIRE(better.has_value());
  const theme::report after = found(look.instead(dark, accent, better->value), dark);
  CHECK_EQ(count(after, kind::unseen), 0);
  CHECK(count(after, kind::contrast) > 0); // the faint text, which nobody asked about
}
