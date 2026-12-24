// What is said about a theme (check.hpp, finding.hpp, repair.hpp): each kind of finding and
// remark, the words for it, exemptions, and the way out of a finding.
#include <cstdint>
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

TEST_CASE("surfaces out of order are reported") {
  const auto wrong = only(found(plain.with(light, surface, 0xf0eff4)));
  CHECK(wrong.what == kind::order);
  CHECK(says(wrong, "breaks the order of lightness"));
  // Two of one lightness are no order either.
  const auto flat = plain.with(light, surface, 0xffffff);
  CHECK_EQ(count(found(flat), kind::order), 1);
  CHECK(found(flat.exempt(surface, raised)).ok());
}

TEST_CASE("a color that sRGB does not have is refused, with the nearest it has") {
  const auto wide = vtr::color::color<vtr::color::display_p3>{0.4f, 0.0f, 0.9f};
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
        plain.add(lane, theme::categories().clear_of(stranger))}) {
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
  for (const char* const name : {"", "Track", "my track", "a;}body{", "1st", "-x", "tra\x63k_a"})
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
        plain.require(theme::contrast(text, {ground, surface, raised, accent_tint, border})),
        plain.add(badge, theme::like(text)
                             .readable_on({ground, surface, raised, accent_tint})
                             .readable_on({danger_tint, info_tint, success_tint, warning_tint})
                             .readable_on(second_tint)),
        plain.add(lane,
                  theme::categories().clear_of({danger, success, warning, info}).clear_of(accent))})
    CHECK_EQ(count(found(look), kind::too_long), 1);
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
    const auto lost = found(plain.with(fill, 0xfefefe));
    CHECK_EQ(count(lost, kind::unseen), 3);
    for (const theme::finding& each : lost)
      if (each.what == kind::unseen) {
        CHECK(each.first == fill);
        CHECK(says(each, " #fefefe is lost on "));
      }
  }
}

TEST_CASE("info is checked against the other status colors") {
  const auto same = found(plain.with(info, 0x00825a));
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
  CHECK(says(said, "give each of the set a label or a shape too"));
  CHECK_EQ(count(remarked(look.exempt(eight, eight)), kind::alike), 0);
  CHECK_EQ(count(remarked(plain.add(theme::role_set{"six", 6}, theme::distinct())), kind::alike),
           0);
  CHECK_EQ(count(remarked(plain.add(theme::role_set{"four", 4}, theme::categories())), kind::alike),
           0);
}

TEST_CASE("a set told to keep clear of several colors says which some vision takes for one") {
  constexpr theme::role_set eight{"eight", 8};
  const auto look = plain.add(eight, theme::categories().clear_of({danger, warning, success, info}))
                        .exempt(eight, eight);
  CHECK(found(look).ok());
  const auto said = only(remarked(look));
  CHECK(said.what == kind::alike);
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
}

TEST_CASE("a role that nothing checks is a remark until something names it or it is decoration") {
  const auto rule = theme::mix(surface, text, 0.1);
  const auto look = plain.add(track, rule);
  const auto said = only(remarked(look));
  CHECK(said.what == kind::unchecked);
  CHECK(said.first == track);
  CHECK(says(said, "nothing checks track; add .readable_on(...)"));
  for (const auto& unpromising :
       {plain.add(badge, theme::fixed(0x112233)), plain.add(badge, theme::like(text)),
        plain.add(badge, theme::fixed(0x112233).clear_of(danger)), plain.add(lane, rule)})
    CHECK_EQ(count(remarked(unpromising), kind::unchecked), 1);
  for (const auto& vouched :
       {plain.add(track, rule.decorative()), plain.add(track, rule.readable_on(text)),
        look.require(theme::contrast(text, track)), look.require(theme::contrast(track, text, 3.0)),
        look.add(badge, theme::like(text).readable_on(track)),
        look.add(badge, theme::ink_on(track)), plain.add(lane, theme::categories()),
        plain.add(badge, theme::fixed(0x112233)).add(track, theme::step(surface, badge, 0.02))})
    CHECK_EQ(count(remarked(vouched), kind::unchecked), 0);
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
  CHECK_EQ(better->moved, theme::difference(0x9a9a9a, better->value));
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
  CHECK(theme::tone_of(better->value)[0] < theme::tone_of(0x4c4c4c)[0]);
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
}

TEST_CASE("there is nothing to repair in a good theme, in a stranger, or in the wrong role") {
  CHECK(!theme::repair(plain, light, text_soft).has_value());
  const auto look = plain.with(text_soft, 0x9a9a9a);
  CHECK(!theme::repair(look, light, stranger).has_value());
  CHECK(!theme::repair(look, light, info).has_value());
}
