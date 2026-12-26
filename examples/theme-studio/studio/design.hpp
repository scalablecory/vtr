// What a person has decided in the studio, and the changes that they can make to it. Every part
// of a design can be written in a link (link.hpp), and all but how the style sheet is written in
// a snippet (snippet.hpp).
#pragma once

#include <string_view>

#include <vtr/theme/recipe.hpp>

namespace studio {

namespace theme = vtr::theme;

// Where a color is given: in one form, or in both with one line.
enum class where { light, dark, both };

[[nodiscard]] constexpr where only(theme::mode shown) noexcept {
  return shown == theme::light ? where::light : where::dark;
}

// The colors of a chart, a set of this name, with as many members as the person asked for.
inline constexpr theme::role series{"series"};
inline constexpr int fewest_series = 2, most_series = 8;

struct design {
  // Never with additions: `built` makes the one. Nor with a third color to be found where the
  // harmony has none, nor with anything of the third's roles while there is no third.
  theme::recipe look = theme::from(first_seed);
  int charted = 0;        // members of `series`; 0 for no such set
  bool pinned = false;    // the snippet has the fingerprint of the seeds
  bool unrounded = false; // the style sheet has the colors in oklch()
  // Of a theme with colors beyond sRGB, what its sheet does (theme::css_options): not without
  // the pixel, unless the person says so, and not Rec. 2020 on HDR screens, unless they do.
  bool no_pixel = false;
  bool rec2020_on_hdr = false;

  static constexpr std::uint32_t first_seed = 0x6d5dfc; // the library has no remark on it

  // The recipe whole. `shown` is a number of chart colors to show though the design has none.
  [[nodiscard]] theme::recipe built(int shown = 0) const noexcept;
};

// What the studio opens with, when no link says something else: all colors that the usual harmony
// finds. A link says so itself, and one without a third color opens without.
[[nodiscard]] design opening() noexcept;

// Whether a role is one that only a theme with a third color has.
[[nodiscard]] bool is_of_third(const theme::role& who) noexcept;
// Whether a third color can be found: a harmony of two partners, or a second color of one's own.
[[nodiscard]] bool can_find_third(const design& in) noexcept;

// Takes the colors that the harmony finds, all of them: a second, and a third where it has two
// partners. A third that the person gave stays.
void set_harmony(design& in, theme::harmony which) noexcept;
// Makes the second color that was found one of its own, at its place. A third that was found stays
// at its place too: found again beside a given one, it would be another.
void keep_second(design& in) noexcept;
// A third color, found from the others. False when there is none to find; the design stays.
bool find_third(design& in) noexcept;
// One of the person's own.
void set_third(design& in, const theme::given_color& color) noexcept;
// No third color, nor what was given to its roles. False when there was none.
bool drop_third(design& in) noexcept;

// Gives a role a color. In one form it takes the place of what was given there; in both, of
// everything given for the role. False when a recipe holds no more, and for a role of the third
// color when there is none.
bool give(design& to, where in, const theme::role& who, const theme::given_color& color) noexcept;
// Takes a given color back, so that the role follows the others again. One that was given for
// both forms stays in the other. False when there is none.
bool take_back(design& from, where in, const theme::role& who) noexcept;
// Whether the role has a color of its own there.
[[nodiscard]] bool is_given(const design& in, theme::mode shown, const theme::role& who) noexcept;

// Leaves a pair unchecked, or checks it again. False when a recipe holds no more, or when the
// pair was not left.
bool leave(design& in, const theme::role& first, const theme::role& second) noexcept;
bool look_again(design& in, const theme::role& first, const theme::role& second) noexcept;

// Sets the number of chart colors, 0 or fewest_series to most_series. Without them, the pairs
// that name them are checked again.
void chart(design& in, int members) noexcept;

} // namespace studio
