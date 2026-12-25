// What the library says of a design, in a person's words, and the ways out that a click takes.
#pragma once

#include <vtr/theme/check.hpp>
#include <vtr/theme/derive.hpp>
#include <vtr/theme/repair.hpp>

#include "design.hpp"

namespace studio {

// How much a note matters. With a `fault` the snippet does not compile.
enum class weight { worth_knowing, remark, fault };

struct note {
  theme::mode shown = theme::light;
  weight matters = weight::remark;
  theme::finding found{};
  // The kinds of screen on which the theme has it, by theme::gamut, and the widest of the theme.
  // The numbers of `found` are of the first; its colors are the nearest of sRGB.
  bool on[3]{true, false, false};
  theme::gamut widest = theme::gamut::srgb;

  [[nodiscard]] theme::gamut first() const noexcept {
    return on[0] ? theme::gamut::srgb : on[1] ? theme::gamut::p3 : theme::gamut::rec2020;
  }
};

// The notes of a design for every kind of screen, the faults first; one that several kinds have
// is one note. `colors` is what derive_wide gave for `whole`.
using note_list = theme::bounded_list<note, 64>;
[[nodiscard]] note_list find_notes(const theme::recipe& whole,
                                   const theme::by_mode<theme::wide_palette>& colors) noexcept;

using sentence = theme::bounded_text<240>;
// "The main button is hard to see on a card."
[[nodiscard]] sentence say(const note& what) noexcept;
// "Contrast 2.25. It needs 3.0.", and where that is so only on some screens, on which. Empty
// when neither says more.
[[nodiscard]] sentence numbers(const note& what) noexcept;

// A change that settles a note.
struct way {
  enum class kind {
    shade, // `who` gets `color`, the nearest shade that settles it and breaks nothing else
    exact, // the main or the second button gets the very color of the seed
    back,  // the given color of `who` is taken back
    fewer, // the chart has `members` colors, the most that need no note
    leave, // the pair is not checked: it stays as it is
  };
  kind what = kind::leave;
  theme::role who{};
  theme::given_color color{};
  double moved = 0; // shade: how far, in Oklab
  bool lighter = false;
  int members = 0;
};
// The ways out of a note, the best first. This looks for shades, and takes up to some hundredths
// of a second for each role: for a click.
using way_list = theme::bounded_list<way, 6>;
[[nodiscard]] way_list ways_out(const design& what, const theme::recipe& whole,
                                const note& of) noexcept;
// "Make the main button a little lighter"
[[nodiscard]] sentence say(const way& out) noexcept;

// Goes one of the ways. False when a recipe holds no more.
bool take(design& what, const note& of, const way& out) noexcept;

// The two colors of a note as they lie together, since no preview shows every pair: a button on
// the surface where it is lost, a text on its ground, or two colors side by side.
struct sample {
  enum class kind { button, text, pair };
  kind drawn = kind::pair;
  theme::given_color front{}, behind{};
  theme::given_color on_front{}; // button: the text on it
};
// As a screen of `on` has them. `colors` is the theme in the form of the note.
[[nodiscard]] sample show(const note& what, const theme::wide_palette& colors,
                          theme::gamut on) noexcept;

} // namespace studio
