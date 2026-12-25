// Designs as people make them: the links that snippets.txt has the C++ of. Each kind of line
// that a snippet can have is in some of them (studio_snippet_test.cpp checks it).
#pragma once

#include <string_view>

#include "../studio/link.hpp"
#include "../studio/notes.hpp"

struct recipe_of {
  std::string_view link;
  // The ways out that are then gone, in their order, each of the first note that has one: 's' a
  // shade, 'e' the exact color, 'b' a color taken back, 'f' fewer chart colors, 'l' left as it is.
  std::string_view ways = "";
};

inline constexpr recipe_of recipes[] = {
    // The seeds.
    {"seed=6d5dfc"},
    {"seed=6d28d9&harmony=triad"},
    {"seed=0f766e&harmony=analogous"},
    {"seed=1e88e5&harmony=opposite"},
    {"seed=dc2626&second=0ea5e9"},
    {"seed=000000"},
    {"seed=ffffff&contrast=high"},
    {"seed=808080&second=ffff00"},
    {"seed=16a34a&contrast=high"},
    {"seed=e11d48&harmony=triad&contrast=high&pin=1"},
    // Colors that were given, for one form and for both.
    {"seed=6d28d9&dark.accent=8044f2"},
    {"seed=6d28d9&light.ground=fff8f0&dark.ground=101418"},
    {"seed=0f766e&both.second=f59e0b"},
    {"seed=1e88e5&light.text-soft=555555&dark.text-soft=b0b0b0"},
    {"seed=3b82f6&both.danger=c2185b&light.accent=1d4ed8&dark.border=334155"},
    {"seed=3b82f6&light.success=15803d&light.on-success=ffffff&pin=1"},
    {"seed=475569&second=ea580c&light.raised=ffffff&light.surface=f8fafc"},
    {"seed=3b82f6&both.accent=1d4ed8&light.accent=2563eb"},
    {"seed=0f766e&light.surface=202020"},
    // A chart, of each size.
    {"seed=6d5dfc&series=2"},
    {"seed=0f766e&series=3&harmony=opposite"},
    {"seed=dc2626&series=4"},
    {"seed=6d5dfc&series=5&pin=1"},
    {"seed=1e88e5&series=6&contrast=high"},
    {"seed=f59e0b&series=7"},
    {"seed=6d28d9&series=8&dark.accent=8044f2"},
    // Pairs that are left.
    {"seed=dc2626&leave=accent.danger"},
    {"seed=dc2626&series=3&leave=series.danger&leave=accent.danger"},
    {"seed=6d28d9&light.text-faint=aaaaaa&leave=text-faint.ground&leave=text-faint.surface"
     "&leave=text-faint.raised"},
    // What a click on a note's way out wrote.
    {"seed=6d28d9", "s"},
    {"seed=dc2626", "s"},
    {"seed=dc2626", "l"},
    {"seed=6d28d9", "l"},
    {"seed=f59e0b", "s"},
    {"seed=6d5dfc&light.text-soft=9a9a9a", "s"},
    {"seed=6d5dfc&light.text-soft=9a9a9a", "b"},
    {"seed=6d5dfc&both.on-accent=ffb0b0", "ss"},
    {"seed=6d5dfc&light.accent=ffe066&dark.danger=402020", "bs"},
    {"seed=0ea5e9&light.border=000000&dark.text-faint=444444", "s"},
    {"seed=d97706&contrast=high&harmony=triad&series=8", "f"},
    // These do not compile, for as many reasons as the page gives.
    {"seed=6d5dfc&light.text-soft=9a9a9a"},
    {"seed=6d5dfc&dark.text=222222&light.on-accent=6d5dfc"},
    {"seed=6d5dfc&light.accent=ffe066&dark.text-soft=402020&series=4"},
    {"seed=dc2626&second=0ea5e9&contrast=high&light.text-soft=9a9a9a&both.on-accent=ffb0b0"
     "&dark.danger=b00020&leave=accent.danger&pin=1"},
    {"seed=0f766e&light.ground=ffffff&light.surface=202020"},
    {"seed=0f766e&light.success=b91c1c&dark.focus=0e1a19"},
};

// Goes one of the ways of recipe_of. False when no note has it.
inline bool go(studio::design& what, char way) {
  using way_kind = studio::way::kind;
  const way_kind wanted = way == 's'   ? way_kind::shade
                          : way == 'e' ? way_kind::exact
                          : way == 'b' ? way_kind::back
                          : way == 'f' ? way_kind::fewer
                                       : way_kind::leave;
  const studio::theme::recipe whole = what.built();
  for (const studio::note& each : studio::find_notes(whole, studio::theme::derive(whole)))
    for (const studio::way& out : studio::ways_out(what, whole, each))
      if (out.what == wanted)
        return studio::take(what, each, out);
  return false;
}
