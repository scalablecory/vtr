// What the page calls (page/studio.js). Everything that decides a color, and every sentence that
// judges one, is on this side; the page draws and passes on what a person does.
//
// A change is made by one call, and `refresh` then derives and checks the theme, once for a
// frame. What the page asks for after that is of the last refresh. A list of texts has a line for
// each item and a tab between its fields: none of the texts has either. A color crosses as the
// text that color_text.hpp reads, "#6d28d9" or "oklch(0.70165 0.22602 158.12)"; on its way to the
// screen it is what screens.hpp writes for that.
#include <cstdint>
#include <string_view>

#include <vtr/theme/css.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/unrounded.hpp>
#include <vtr/wasm/module.hpp>

#include "design.hpp"
#include "link.hpp"
#include "names.hpp"
#include "notes.hpp"
#include "page_text.hpp"
#include "paste.hpp"
#include "snippet.hpp"

namespace theme = vtr::theme;

constinit vtr::wasm::text_buffer<65536> shared;
constinit theme::given_color in_hand;
constinit theme::vision eyes = theme::vision::normal;

namespace {
// Not constinit: a recipe's constructor is more than Clang takes in a constant initializer.
studio::design now = studio::opening();
theme::recipe whole;                           // `now` as it was last derived
theme::by_mode<theme::wide_palette> colors;    // with the chart's when the page shows them
theme::by_mode<theme::wide_palette> untouched; // of the seeds alone, which the page itself wears
theme::gamut asked = theme::gamut::rec2020;    // the screens that the previews are as on
studio::note_list notes;
studio::way_list ways; // of note `ways_of`
int ways_of = -1;
std::uint32_t made = 0; // the fingerprint of the seeds; 0 until a link or a snippet wants it
constinit studio::rec2020_curve curve = studio::rec2020_curve::camera;

theme::mode mode_of(int form) noexcept { return form == 0 ? theme::light : theme::dark; }
theme::gamut less(theme::gamut one, theme::gamut other) noexcept {
  return one < other ? one : other;
}
// What the previews show: of the theme for the screens that were asked for, as far as this
// screen has it.
theme::gamut worn() noexcept { return less(asked, screen_on); }

std::uint32_t fingerprint() noexcept {
  if (made == 0)
    made = theme::fingerprint(now.look);
  return made;
}

// A design from outside: 1 when it gives the theme that was sent, 2 when its seeds give other
// colors today.
int use(const studio::linked& sent) noexcept {
  now = sent.what;
  made = 0;
  return sent.made == 0 || sent.made == fingerprint() ? 1 : 2;
}
studio::pasted last_paste;

theme::css_options sheet_options() noexcept {
  return {.rec2020_on_hdr = now.rec2020_on_hdr, .wide_pixel = !now.no_pixel};
}
} // namespace

VTR_WASM_TEXT(shared)

// Takes the color that a person typed in hand. False when it is none.
VTR_WASM_EXPORT(read_color) int read_color(unsigned length) {
  const auto value = studio::read_color(shared.received(length), curve);
  if (value)
    in_hand = *value;
  return value.has_value();
}
// How the browser shows color(rec2020 .5 .5 .5), as the red of an sRGB pixel: what it reads of
// such a text is then what a person sees of it.
VTR_WASM_EXPORT(learn_rec2020) void learn_rec2020(int half_red) {
  constexpr int between = 130; // 139 for the function of a camera, and 120 for a gamma of 2.4
  curve = half_red < between ? studio::rec2020_curve::gamma24 : studio::rec2020_curve::camera;
}
// The color in hand.
VTR_WASM_EXPORT(held) unsigned held(unsigned) { return answer(in_hand.css()); }

// The changes. The first three use the color in hand.
VTR_WASM_EXPORT(set_seed) void set_seed() {
  now.look.seed = in_hand;
  made = 0;
}
VTR_WASM_EXPORT(set_second) void set_second() {
  now.look = now.look.partner(in_hand);
  made = 0;
}
// Gives it to the role that the text names, in form 0 or 1, or in both, 2.
VTR_WASM_EXPORT(give) int give(unsigned length, int form) {
  const studio::named_role* const who = studio::find_role(shared.received(length));
  return who != nullptr && form >= 0 && form <= 2 &&
         studio::give(now, static_cast<studio::where>(form), who->who, in_hand);
}
VTR_WASM_EXPORT(set_harmony) void set_harmony(int which) {
  studio::set_harmony(now, static_cast<theme::harmony>(which & 3));
  made = 0;
}
// Makes the second color that was found one of its own.
VTR_WASM_EXPORT(keep_second) void keep_second() {
  studio::keep_second(now);
  made = 0;
}
// The third color: one that is found, when there is one to find; the color in hand; the one that
// was found as one of its own; and none.
VTR_WASM_EXPORT(find_third) int find_third() {
  made = 0;
  return studio::find_third(now);
}
VTR_WASM_EXPORT(set_third) void set_third() {
  studio::set_third(now, in_hand);
  made = 0;
}
VTR_WASM_EXPORT(keep_third) void keep_third() {
  if (now.look.has_third())
    studio::set_third(now, *theme::widest_other_partner_of(now.look));
  made = 0;
}
VTR_WASM_EXPORT(drop_third) void drop_third() {
  (void)studio::drop_third(now);
  made = 0;
}
VTR_WASM_EXPORT(set_contrast) void set_contrast(int high_level) {
  now.look.wanted = high_level != 0 ? theme::level::high : theme::level::standard;
  made = 0;
}
// The number of chart colors in the theme, or 0.
VTR_WASM_EXPORT(set_chart) void set_chart(int members) {
  if (members == 0 || (members >= studio::fewest_series && members <= studio::most_series))
    studio::chart(now, members);
}
VTR_WASM_EXPORT(set_pinned) void set_pinned(int pinned) { now.pinned = pinned != 0; }
VTR_WASM_EXPORT(set_unrounded) void set_unrounded(int unrounded) { now.unrounded = unrounded != 0; }
VTR_WASM_EXPORT(set_pixel) void set_pixel(int pixel) { now.no_pixel = pixel == 0; }
VTR_WASM_EXPORT(set_on_hdr) void set_on_hdr(int on_hdr) { now.rec2020_on_hdr = on_hdr != 0; }
VTR_WASM_EXPORT(take_back) int take_back(unsigned length, int form) {
  const studio::named_role* const who = studio::find_role(shared.received(length));
  return who != nullptr && form >= 0 && form <= 2 &&
         studio::take_back(now, static_cast<studio::where>(form), who->who);
}
// Takes a line of the snippet back, by its part.
VTR_WASM_EXPORT(undo_part) int undo_part(unsigned length) {
  made = 0;
  return studio::undo_part(now, shared.received(length));
}
// Takes the design of a link: 0 when it is none, and the design stays; 1 when the theme is the
// one that was sent; 2 when its seeds give other colors today.
VTR_WASM_EXPORT(read_link) int read_link(unsigned length) {
  const auto sent = studio::read_link(shared.received(length));
  return sent ? use(*sent) : 0;
}
// The same for a snippet, which says nothing of the style sheet: that stays as it was. After 0,
// the line where it stops being one, and the reason.
VTR_WASM_EXPORT(read_snippet) int read_snippet(unsigned length) {
  last_paste = studio::read_snippet(shared.received(length));
  studio::design& what = last_paste.read.what;
  what.unrounded = now.unrounded;
  what.no_pixel = now.no_pixel;
  what.rec2020_on_hdr = now.rec2020_on_hdr;
  return last_paste.why.length == 0 ? use(last_paste.read) : 0;
}
VTR_WASM_EXPORT(paste_line) int paste_line() { return last_paste.line; }
VTR_WASM_EXPORT(paste_reason) unsigned paste_reason(unsigned) { return answer(last_paste.why); }

// Derives and checks the design. `shown` is the number of chart colors that the page shows.
VTR_WASM_EXPORT(refresh) void refresh(int shown) {
  whole = now.built();
  colors = theme::derive_wide(shown != 0 && now.charted == 0 ? now.built(shown) : whole);
  untouched = whole.replacements.count == 0 ? colors : theme::derive_wide(now.look.seeds_only());
  notes = studio::find_notes(whole, colors);
  ways_of = -1;
}

// The design as it was last refreshed.
//
// Shows every color of the page as somebody sees it: 0 most people, 1 a red-blind person, 2 a
// green-blind one, 3 a blue-blind one. What the theme is stays, and so do the codes of colors.
VTR_WASM_EXPORT(look_through) void look_through(int whose) {
  eyes = static_cast<theme::vision>(whose & 3);
}
// Shows the previews as on screens with less than this one: 0 sRGB, 1 P3; 2 as on this one.
VTR_WASM_EXPORT(show_as_on) void show_as_on(int which) {
  asked = which <= 0 ? theme::gamut::srgb : which == 1 ? theme::gamut::p3 : theme::gamut::rec2020;
}
// The widest screens that the theme has colors for: 0 sRGB, 1 P3, 2 Rec. 2020.
VTR_WASM_EXPORT(widest) int widest() { return static_cast<int>(colors.in_light.widest); }
// The same of one color.
VTR_WASM_EXPORT(gamut_of) int gamut_of(unsigned length) {
  const auto value = studio::read_color(shared.received(length));
  return value ? static_cast<int>(value->widest) : 0;
}
// A color to look at, for the true one.
VTR_WASM_EXPORT(shown) unsigned shown(unsigned length) {
  const auto value = studio::read_color(shared.received(length));
  return value ? answer(shown_here(*value)) : 0;
}
// The colors as properties of a style, through those eyes: of form 0 or 1, and 2 or 3 the same
// of the seeds alone, whose text can always be read.
VTR_WASM_EXPORT(style) unsigned style(unsigned, int which) {
  const theme::wide_palette& from = (which < 2 ? colors : untouched)[mode_of(which & 1)];
  const theme::gamut on = which < 2 ? worn() : screen_on;
  page_text out;
  for (int i = 0; i < from.srgb.count; ++i) {
    const theme::role& who = from.srgb.who[i];
    out.add("--").add(who.name);
    if (who.member != theme::role::single)
      out.add("-").add_number(static_cast<std::uint64_t>(who.member));
    out.add(":");
    out.add(shown_here(*studio::color_on(from, on, who)).view()).add(";");
  }
  return answer(out);
}
// The color that a role has on the widest screens, or the one that it was given; nothing for a
// role that the theme lacks.
VTR_WASM_EXPORT(color_of) unsigned color_of(unsigned length, int form) {
  const theme::role who{shared.received(length)};
  if (const theme::replacement* const own = now.look.replacement_of(who, mode_of(form)))
    return answer(own->color.css());
  const auto found = studio::color_on(colors[mode_of(form)], theme::gamut::rec2020, who);
  return found ? answer(found->css()) : 0;
}
VTR_WASM_EXPORT(is_given) int is_given(unsigned length, int form) {
  return studio::is_given(now, mode_of(form), theme::role{shared.received(length)});
}
// What each harmony would give as the second color: 0 to 3; 4 the one of the theme.
VTR_WASM_EXPORT(partner) unsigned partner(unsigned, int which) {
  return answer(
      theme::widest_partner_of(
          which == 4 ? now.look : now.look.partner(static_cast<theme::harmony>(which & 3)))
          .css());
}
// How many partners each harmony has, 0 to 3: two dots to show, or one.
VTR_WASM_EXPORT(partner_count) int partner_count(int which) {
  return theme::has_other_partner(static_cast<theme::harmony>(which & 3)) ? 2 : 1;
}
// The other of them, whether or not the theme has a third color; nothing for a harmony of one. 4
// is the third color of the theme, as it was found or given, and nothing when it has none.
VTR_WASM_EXPORT(other_partner) unsigned other_partner(unsigned, int which) {
  theme::recipe of = now.look;
  if (which != 4) {
    of = of.partner(static_cast<theme::harmony>(which & 3));
    of.third_from = theme::third_color::none; // the harmony's, not the person's
  } else if (!of.has_third()) {
    return 0;
  }
  const auto found = theme::widest_other_partner_of(of);
  return found ? answer(found->css()) : 0;
}
// Whether the theme has a third color: 0 no, 1 one that was found, 2 one of its own. And whether
// one can be found.
VTR_WASM_EXPORT(third) int third() { return static_cast<int>(now.look.third_from); }
VTR_WASM_EXPORT(can_find_third) int can_find_third() { return studio::can_find_third(now); }
VTR_WASM_EXPORT(seed) unsigned seed(unsigned) { return answer(now.look.seed.css()); }
// Which of them the theme has: 0 to 3, or 4 for a second color of its own.
VTR_WASM_EXPORT(harmony) int harmony() {
  return now.look.has_second ? 4 : static_cast<int>(now.look.turn);
}
VTR_WASM_EXPORT(high_contrast) int high_contrast() { return now.look.wanted == theme::level::high; }
VTR_WASM_EXPORT(charted) int charted() { return now.charted; }
VTR_WASM_EXPORT(pinned) int pinned() { return now.pinned; }
VTR_WASM_EXPORT(unrounded) int unrounded() { return now.unrounded; }
VTR_WASM_EXPORT(pixel) int pixel() { return !now.no_pixel; }
VTR_WASM_EXPORT(on_hdr) int on_hdr() { return now.rec2020_on_hdr; }

// What a person has to know of a color that not every screen has; nothing of one of sRGB.
VTR_WASM_EXPORT(about_color) unsigned about_color(unsigned length) {
  const auto value = studio::read_color(shared.received(length));
  if (!value || value->widest == theme::gamut::srgb)
    return 0;
  page_text out;
  if (value->widest <= screen_on)
    return answer(out.add("Beyond ")
                      .add(value->widest == theme::gamut::p3 ? "sRGB" : "P3")
                      .add(". Screens with sRGB get ")
                      .add(value->value.css().view()));
  return answer(out.add("Beyond this screen: ")
                    .add(studio::name_of(value->widest))
                    .add(" has it, and you see the nearest"));
}

VTR_WASM_EXPORT(snippet) unsigned snippet(unsigned, int parts) {
  return answer(studio::write_snippet(now, now.pinned ? fingerprint() : 0, parts != 0));
}
// The style sheet, for every kind of screen that the theme has colors for.
VTR_WASM_EXPORT(sheet) unsigned sheet(unsigned) {
  const std::span<char> out{shared.data(), shared.size()};
  const std::size_t length =
      now.unrounded
          ? theme::write_wide_css(out, theme::derive_wide_unrounded(whole), {}, sheet_options())
          : theme::write_wide_css(out, theme::derive_wide(whole), {}, sheet_options());
  return shared.answer({shared.data(), length});
}
// The rule with which a browser shows what is beyond sRGB on this page, too.
VTR_WASM_EXPORT(wide_pixel) unsigned wide_pixel(unsigned) {
  return shared.answer(theme::wide_pixel);
}
VTR_WASM_EXPORT(link) unsigned link(unsigned) {
  return answer(studio::write_link(now, fingerprint()));
}

// The roles: name, words, and the words among the roles of one part.
VTR_WASM_EXPORT(role_names) unsigned role_names(unsigned) {
  page_text out;
  for (const studio::named_role& each : studio::named_roles)
    out.add(each.who.name).add("\t").add(each.words).add("\t").add(brief(each)).add("\n");
  return answer(out);
}
// The colors that the person gave: form (0, 1, or 2 for both), role.
VTR_WASM_EXPORT(given_list) unsigned given_list(unsigned) {
  page_text out;
  for (const theme::replacement& each : now.look.replacements) {
    out.add_number(!each.in[1] ? 0 : !each.in[0] ? 1 : 2);
    out.add("\t").add(each.who.name).add("\n");
  }
  return answer(out);
}
// The notes: form, weight (0 worth knowing, 1 a remark, 2 a fault), the roles that they are
// about, the sentence, the numbers, whose eyes it is about, as look_through counts them, and the
// screens on which the previews show it, as show_as_on counts them.
VTR_WASM_EXPORT(note_list) unsigned note_list(unsigned) {
  page_text out;
  for (const studio::note& each : notes) {
    out.add_number(each.shown == theme::dark ? 1 : 0).add("\t");
    out.add_number(static_cast<std::uint64_t>(each.matters)).add("\t");
    out.add_role(each.found.first).add("\t").add_role(each.found.second).add("\t");
    out.add(studio::say(each).view()).add("\t").add(studio::numbers(each).view()).add("\t");
    out.add_number(static_cast<std::uint64_t>(each.found.who)).add("\t");
    const bool here = each.on[static_cast<int>(less(screen_on, each.widest))];
    out.add_number(here ? 2 : static_cast<std::uint64_t>(each.first())).add("\n");
  }
  return answer(out);
}
// A note as a picture, and its ways out. The first line is the pair as it is: how it is drawn
// ("button", "text" or "pair"), then three colors to look at, in front, behind, and of the text
// on a button. Each other line is a way: the words, the new color or nothing, and the three
// colors after it.
VTR_WASM_EXPORT(way_list) unsigned way_list(unsigned, int which) {
  page_text out;
  if (which < 0 || which >= notes.count)
    return 0;
  const studio::note& of = notes.items[which];
  const auto add_sample = [&](const studio::sample& each) {
    for (const theme::given_color& color : {each.front, each.behind, each.on_front})
      out.add("\t").add(shown_here(color).view());
    out.add("\n");
  };
  const studio::sample here = studio::show(of, colors[of.shown], worn());
  out.add(here.drawn == studio::sample::kind::button ? "button"
          : here.drawn == studio::sample::kind::text ? "text"
                                                     : "pair");
  add_sample(here);
  ways = studio::ways_out(now, whole, of);
  ways_of = which;
  for (const studio::way& each : ways) {
    const bool colored =
        each.what == studio::way::kind::shade || each.what == studio::way::kind::exact;
    out.add(studio::say(each).view()).add("\t");
    if (colored)
      out.add(each.color.css().view());
    studio::design after = now;
    (void)studio::take(after, of, each); // the page hears of a full recipe when it goes the way
    add_sample(studio::show(of, theme::derive_wide(after.built(), of.shown), worn()));
  }
  return answer(out);
}
// Goes a way that way_list named.
VTR_WASM_EXPORT(take_way) int take_way(int which) {
  return ways_of >= 0 && which >= 0 && which < ways.count &&
         studio::take(now, notes.items[ways_of], ways.items[which]);
}
