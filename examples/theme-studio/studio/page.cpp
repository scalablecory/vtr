// What the page calls (page/studio.js). Everything that decides a color, and every sentence that
// judges one, is on this side; the page draws and passes on what a person does.
//
// A change is made by one call, and `refresh` then derives and checks the theme, once for a
// frame. What the page asks for after that is of the last refresh. A list of texts has a line for
// each item and a tab between its fields: none of the texts has either.
#include <cstdint>
#include <string_view>

#include <vtr/color/gamut_edge.hpp>
#include <vtr/color/hex.hpp>
#include <vtr/theme/css.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/wasm/module.hpp>

#include "design.hpp"
#include "link.hpp"
#include "names.hpp"
#include "notes.hpp"
#include "snippet.hpp"

namespace color = vtr::color;
namespace theme = vtr::theme;

namespace {
constinit vtr::wasm::text_buffer<65536> shared;
using page_text = theme::bounded_text<32768>;

// Not constinit: a recipe's constructor is more than Clang takes in a constant initializer.
studio::design now;
theme::recipe whole;                      // `now` as it was last derived
theme::by_mode<theme::palette> colors;    // with the chart's colors when the page shows them
theme::by_mode<theme::palette> untouched; // of the seeds alone, which the page itself wears
studio::note_list notes;
studio::way_list ways; // of note `ways_of`
int ways_of = -1;
std::uint32_t made = 0; // the fingerprint of the seeds; 0 until a link or a snippet wants it

// The field of colors: the hue runs from left to right, the lightness from the top down, and
// each has the strongest chroma that sRGB shows there, or a part of it.
// The browser stretches it smoothly.
constexpr int wide = 300, high = 90;
constinit std::uint8_t field[wide * high * 4]{};
constexpr double top = 0.98, bottom = 0.14;
// The strongest chroma at each pixel, as Oklab's a and b: the slow part of the field, the same
// for every strength. Filled by the first draw.
struct chroma_edge {
  float green_red = 0, blue_yellow = 0;
};
constinit chroma_edge field_edge[high][wide]{};
bool field_has_edges = false;

double lightness_at(double y) noexcept { return top - (top - bottom) * y; }

theme::hex color_at(double x, double y, double strength) noexcept {
  const double lightness = lightness_at(y), hue = 360 * x;
  const double most = color::max_chroma<color::srgb>(lightness, hue);
  return theme::fitted({lightness, most * strength, hue});
}

theme::mode mode_of(int form) noexcept { return form == 0 ? theme::light : theme::dark; }

template <std::size_t Most>
unsigned answer(const theme::bounded_text<Most>& text) noexcept {
  return shared.answer(text.view());
}

std::uint32_t fingerprint() noexcept {
  if (made == 0)
    made = theme::fingerprint(now.look);
  return made;
}
} // namespace

VTR_WASM_TEXT(shared)

VTR_WASM_EXPORT(field_width) int field_width() { return wide; }
VTR_WASM_EXPORT(field_height) int field_height() { return high; }
// The field's pixels, at a strength of 0 to 1: each one, or of each `step` in a row and of each
// `step` rows one, while the strength moves.
VTR_WASM_EXPORT(draw_field) const std::uint8_t* draw_field(double strength, int step) {
  if (!field_has_edges) {
    for (int y = 0; y < high; ++y)
      for (int x = 0; x < wide; ++x) {
        const color::color<color::oklch, double> at{
            lightness_at((y + 0.5) / high),
            color::max_chroma<color::srgb>(lightness_at((y + 0.5) / high), 360 * (x + 0.5) / wide),
            360 * (x + 0.5) / wide};
        const auto edge = color::convert<color::oklab>(at);
        field_edge[y][x] = {static_cast<float>(edge[1]), static_cast<float>(edge[2])};
      }
    field_has_edges = true;
  }
  VTR_ASSERT(step > 0 && wide % step == 0 && high % step == 0);
  std::uint8_t* out = field;
  const float part = static_cast<float>(strength);
  for (int y = step / 2; y < high; y += step)
    for (int x = step / 2; x < wide; x += step) {
      const chroma_edge& edge = field_edge[y][x];
      const color::color<color::oklab, float> at{static_cast<float>(lightness_at((y + 0.5) / high)),
                                                 edge.green_red * part, edge.blue_yellow * part};
      const std::uint32_t code = color::encode<color::b8g8r8x8>(color::convert<color::srgb>(at));
      *out++ = static_cast<std::uint8_t>(code >> 16);
      *out++ = static_cast<std::uint8_t>(code >> 8);
      *out++ = static_cast<std::uint8_t>(code);
      *out++ = 255;
    }
  return field;
}
// The color at a place of the field, and the place of a color: 0 its x, 1 its y, 2 its strength.
VTR_WASM_EXPORT(pick) unsigned pick(double x, double y, double strength) {
  return color_at(x, y, strength).code;
}
VTR_WASM_EXPORT(place) double place(unsigned code, int which) {
  const theme::tone at = theme::tone_of(theme::hex(code));
  if (which == 0)
    return at[2] / 360;
  if (which == 1) {
    const double y = (top - at[0]) / (top - bottom);
    return y < 0 ? 0 : y > 1 ? 1 : y;
  }
  const double most = color::max_chroma<color::srgb>(at[0], at[2]);
  return most <= 0 ? 0 : at[1] >= most ? 1 : at[1] / most;
}
// The color that a person typed, or -1.
VTR_WASM_EXPORT(read_color) int read_color(unsigned length) {
  const auto code = color::parse_hex_code(shared.received(length));
  return code ? static_cast<int>(*code) : -1;
}

// The changes.
VTR_WASM_EXPORT(set_seed) void set_seed(unsigned code) {
  now.look.seed = theme::hex(code);
  made = 0;
}
VTR_WASM_EXPORT(set_second) void set_second(unsigned code) {
  now.look = now.look.partner(theme::given_color(code));
  made = 0;
}
VTR_WASM_EXPORT(set_harmony) void set_harmony(int which) {
  now.look = now.look.partner(static_cast<theme::harmony>(which & 3));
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
// Gives the role that the text names a color, in form 0 or 1, or in both, 2.
VTR_WASM_EXPORT(give) int give(unsigned length, int form, unsigned code) {
  const studio::named_role* const who = studio::find_role(shared.received(length));
  return who != nullptr && form >= 0 && form <= 2 &&
         studio::give(now, static_cast<studio::where>(form), who->who, theme::hex(code));
}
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
  if (!sent)
    return 0;
  now = sent->what;
  made = 0;
  return sent->made == 0 || sent->made == fingerprint() ? 1 : 2;
}

// Derives and checks the design. `shown` is the number of chart colors that the page shows.
VTR_WASM_EXPORT(refresh) void refresh(int shown) {
  whole = now.built();
  colors = theme::derive(shown != 0 && now.charted == 0 ? now.built(shown) : whole);
  untouched = whole.replacements.count == 0 ? colors : theme::derive(now.look.seeds_only());
  notes = studio::find_notes(whole, colors);
  ways_of = -1;
}

// The design as it was last refreshed.
//
// The colors as properties of a style: of form 0 or 1, and 2 or 3 the same of the seeds alone,
// whose text can always be read.
VTR_WASM_EXPORT(style) unsigned style(unsigned, int which) {
  const theme::palette& from = (which < 2 ? colors : untouched)[mode_of(which & 1)];
  return static_cast<unsigned>(theme::write_css_properties({shared.data(), shared.size()}, from));
}
VTR_WASM_EXPORT(color_of) int color_of(unsigned length, int form) {
  const auto found = colors[mode_of(form)].find(theme::role{shared.received(length)});
  return found ? static_cast<int>(found->code) : -1;
}
VTR_WASM_EXPORT(is_given) int is_given(unsigned length, int form) {
  return studio::is_given(now, mode_of(form), theme::role{shared.received(length)});
}
// What each harmony would give as the second color: 0 to 3; 4 the one of the theme.
VTR_WASM_EXPORT(partner) unsigned partner(int which) {
  return theme::partner_of(which == 4 ? now.look
                                      : now.look.partner(static_cast<theme::harmony>(which & 3)))
      .code;
}
VTR_WASM_EXPORT(seed) unsigned seed() { return now.look.seed.value.code; }
// Which of them the theme has: 0 to 3, or 4 for a second color of its own.
VTR_WASM_EXPORT(harmony) int harmony() {
  return now.look.has_second ? 4 : static_cast<int>(now.look.turn);
}
VTR_WASM_EXPORT(high_contrast) int high_contrast() { return now.look.wanted == theme::level::high; }
VTR_WASM_EXPORT(charted) int charted() { return now.charted; }
VTR_WASM_EXPORT(pinned) int pinned() { return now.pinned; }

VTR_WASM_EXPORT(snippet) unsigned snippet(unsigned, int parts) {
  return answer(studio::write_snippet(now, now.pinned ? fingerprint() : 0, parts != 0));
}
VTR_WASM_EXPORT(sheet) unsigned sheet(unsigned) {
  const theme::by_mode<theme::palette> own = theme::derive(whole);
  return static_cast<unsigned>(
      theme::write_css({shared.data(), shared.size()}, own.in_light, own.in_dark));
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
// about, the sentence, the numbers.
VTR_WASM_EXPORT(note_list) unsigned note_list(unsigned) {
  page_text out;
  for (const studio::note& each : notes) {
    out.add_number(each.shown == theme::dark ? 1 : 0).add("\t");
    out.add_number(static_cast<std::uint64_t>(each.matters)).add("\t");
    out.add_role(each.found.first).add("\t").add_role(each.found.second).add("\t");
    out.add(studio::say(each).view()).add("\t").add(studio::numbers(each).view()).add("\n");
  }
  return answer(out);
}
// A note as a picture, and its ways out. The first line is the pair as it is: how it is drawn
// ("button", "text" or "pair"), then three colors, in front, behind, and of the text on a
// button. Each other line is a way: the words, the new color or nothing, and the three colors
// after it.
VTR_WASM_EXPORT(way_list) unsigned way_list(unsigned, int which) {
  page_text out;
  if (which < 0 || which >= notes.count)
    return 0;
  const studio::note& of = notes.items[which];
  const auto add_sample = [&](const studio::sample& each) {
    for (const theme::hex color : {each.front, each.behind, each.on_front})
      out.add("\t").add(color.css());
    out.add("\n");
  };
  const studio::sample here = studio::show(of, colors[of.shown]);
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
    out.add(colored ? each.color.css().view() : std::string_view());
    studio::design after = now;
    (void)studio::take(after, of, each); // the page hears of a full recipe when it goes the way
    add_sample(studio::show(of, theme::derive(after.built(), of.shown)));
  }
  return answer(out);
}
// Goes a way that way_list named.
VTR_WASM_EXPORT(take_way) int take_way(int which) {
  return ways_of >= 0 && which >= 0 && which < ways.count &&
         studio::take(now, notes.items[ways_of], ways.items[which]);
}
