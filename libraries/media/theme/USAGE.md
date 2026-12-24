# theme: a whole color theme from one color

You have a brand color. A program needs forty more: a background and three strengths of
text on it, a button with its label, its hover and its pressed state, a red that means
trouble, and all of it again for the dark mode. Some of the pairs will be hard to read,
and you hear about those from a user.

This library works the others out from the one, and the compiler checks every pair. Here
is the violet `#6d28d9` with nothing else said:

![A small form in light and dark: buttons, a field, and success, warning, danger and info
badges](examples/theme_picture.svg)

If you need three colors and have a designer, write the three down; `contrast` from
[`color`](../color/USAGE.md) checks them.

## A first program

It prints a style sheet, light and dark, that a page can use as it is.

<!-- example: examples/theme_first.cpp -->
```cpp
// Makes a style sheet with a light and a dark theme from one color. The compiler works the
// colors out and checks them, so the program only prints the text.
#include <cstdio>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto look = theme::from(0x6d28d9);
constexpr theme::checked<look, theme::light> day;
constexpr theme::checked<look, theme::dark> night;

int main() {
  constexpr auto sheet = theme::css_sheet<day, night, ground, surface, text, accent, on_accent>;
  std::fwrite(sheet.data(), 1, sheet.size(), stdout);
}
```

<!-- output: examples/theme_first.out -->
```text
:root{color-scheme:light dark;--ground:#f6f5fa;--surface:#fbfbfd;--text:#191623;--accent:#6d28d9;--on-accent:#ffffff;}
@media(prefers-color-scheme:dark){:root{--ground:#0e0d14;--surface:#17161e;--text:#f0eff4;--accent:#6d28d9;--on-accent:#ffffff;}}
```

`from` takes the color and gives a recipe; `checked` is the theme of a recipe in one mode.
The names in `roles` say what a color is for: `on_accent` is the text on `accent`, a menu
lies on `raised`, and [`role.hpp`](include/vtr/theme/role.hpp) lists the rest. A style
sheet has them as `var(--on-accent)`; leave the names out of `css_sheet` and you get all
of them. In C++, `day[accent]` is one color: `.code` is `0xrrggbb`, `.css()` is the text,
and `.pixel<vtr::color::b8g8r8x8>()` is the word of a framebuffer. Link `vtr::theme`.

(`examples/theme_picture.cpp` draws the picture above.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Put your own colors where they matter

A logo has two colors, warning labels have a red that legal chose, and the dark mode is
for an OLED screen. Give those three, and the rest makes room for them.

<!-- example: examples/theme_brand.cpp#look -->
```cpp
constexpr auto look = theme::from(0x6d28d9)
                          .partner(0xffb300)                    // the second color of the logo
                          .with(danger, 0xb00020)               // the red of our warning labels
                          .with(theme::dark, ground, 0x000000); // black, for an OLED screen
constexpr theme::checked<look, theme::dark> night;
```

The dark theme before and after:

<!-- output: examples/theme_brand.out -->
```text
ground       #0e0d14 -> #000000
surface      #17161e
accent       #6d28d9
second       #c79200 -> #ffb300
on-second    #1e1403 -> #1f1403
danger       #d7272c -> #b00020
danger-hover #c5041b -> #c2222f
danger-text  #f84b48 -> #ed5153
success      #3fb663
```

A color you give is used exactly. What comes from it follows: the red's hover is now a
lighter version of your red. What does not come from it stays, as `surface` did when
`ground` went black.

Without a second color, the library takes one from the other side of the color wheel.
`.partner(theme::harmony::analogous)` takes a neighbour instead, for a calm theme; there
are `triad`, `split_complement` (the usual) and `complement` too. A theme has one partner,
so `triad` uses one of its two. `.contrast(theme::level::high)` asks for more contrast
everywhere: 7 for text instead of 4.5.

## Add the colors of your own program

A theme knows buttons, not meeting rooms. A role of your own is a name and a rule, and it
is derived and checked like the others.

<!-- example: examples/theme_lanes.cpp#roles -->
```cpp
constexpr theme::role track{"track"};
constexpr theme::role_set room{"room", 6}, over{"over", 6};

constexpr auto look =
    theme::from(0x0f766e)
        .add(track, theme::mix(surface, text, 0.08)) // from the surface towards the text
        .add(room, theme::categories()               // six of equal weight
                       .clear_of(danger)             // none that looks like a failure
                       .readable_on(track, theme::for_marks))
        .add(over, theme::mix(room, track, 0.55)); // each room's color, faded
constexpr theme::checked<look, theme::dark> night;
```

`readable_on` moves the colors until each has that contrast on the track, and
`theme::for_marks` is the contrast for what is seen and not read: 3. A set is an array in
the program, here with a color for the meetings still to come and a faded one for those
that are over:

<!-- example: examples/theme_lanes.cpp#draw -->
```cpp
constexpr auto rooms = night.all<room>(), faded = night.all<over>();
constexpr int now = 12;
for (const auto& [in, from, to] : meetings)
  bar(in, from, to, to <= now ? faded[in] : rooms[in]);
```

![Six rooms, each with its color, the past meetings faded](examples/theme_lanes.svg)

The six have one lightness, so none looks more important. The price is that hue alone
cannot keep more than four colors apart for people who are color blind. Give each a label,
as the rooms have here. Where color is the only clue, as in a line chart, write
`theme::distinct()` instead of `theme::categories()`: three lightnesses, for up to eight.

## Let the user pick the color

The same functions run in your program. Here a person types a color, and gets a dark theme
and what is worth knowing about it:

<!-- example: examples/theme_picker.cpp#choose -->
```cpp
// The dark theme for a color that somebody typed, or nothing when it is no color.
std::optional<theme::palette> choose(std::string_view typed) {
  const auto code = vtr::color::parse_hex_code(typed);
  if (!code)
    return std::nullopt;
  const auto look = theme::from(theme::hex(*code));
  const auto colors = theme::derive(look, theme::dark);
  for (const auto& each : theme::remarks(look, colors)) {
    const auto words = theme::describe(each);
    std::printf("  %.*s\n", static_cast<int>(words.size()), words.data());
  }
  return colors;
}
```

<!-- output: examples/theme_picker.out -->
```text
#1E88E5
  button #1e88e5, its text #091725
2b1700
  accent #675036, not #2b1700, which would not stand out from the surfaces; .with(accent, 0x2b1700) insists
  button #675036, its text #ffffff
#e11d2e
  accent #e11d2e is close to danger #d62250; where both are buttons, give one of them an outline or an icon
  button #e11d2e, its text #ffffff
plum
  not a color: write it as #1f78b5
```

Whatever they type, the text is readable. A remark is not a fault: the brown was too dark
for a button on a dark page, so the button is a lighter shade of it. `write_css` writes a
style sheet from such a theme. Nothing allocates; `derive` uses about 11 KiB of stack and
takes about a tenth of a millisecond on a Ryzen 9 5950X, so it keeps up with a slider
([the numbers](README.md#benchmarks)).

## Keep the compile time in one file

The compiler does all this work, and it takes a few seconds in every file that declares a
`checked` theme. In a larger program, let one file do it. The others get plain numbers:

<!-- example: examples/app_colors.hpp -->
```cpp
// The colors of the program, for all its files. The theme is in app_colors.cpp.
#pragma once

#include <cstdint>

struct app_colors {
  std::uint32_t ground, text, accent, on_accent, failed; // 0xrrggbb
  std::uint32_t lane[4];
};
extern const app_colors day_colors, night_colors;
```

<!-- example: examples/app_colors.cpp -->
```cpp
// The only file of the program that includes the theme library.
#include "app_colors.hpp"
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr theme::role_set lane{"lane", 4};
constexpr auto look = theme::from(0x6d28d9).add(lane, theme::categories().readable_on(surface));
constexpr theme::checked<look, theme::light> day;
constexpr theme::checked<look, theme::dark> night;

template <const auto& Theme>
consteval app_colors pick() {
  app_colors out{.ground = Theme[ground].code,
                 .text = Theme[text].code,
                 .accent = Theme[accent].code,
                 .on_accent = Theme[on_accent].code,
                 .failed = Theme[danger].code,
                 .lane = {}};
  for (int i = 0; i < lane.count; ++i)
    out.lane[i] = Theme[lane[i]].code;
  return out;
}

constexpr app_colors day_colors = pick<day>(), night_colors = pick<night>();
```

On a Ryzen 9 5950X that second file takes GCC 14 2.2 seconds and Clang 20 3.9, for both
modes; a file that includes only the header takes 0.04. The program holds two constants of
36 bytes, and no code of the library; a test checks that.

## When it goes wrong

A theme with text that is hard to read does not compile. The error names both colors, the
numbers and a shade that would do. With `.with(text_soft, 0x9a9a9a)` in the recipe, GCC
says

`static assertion failed: text-soft #9a9a9a on ground #f6f5fa: contrast 2.59, needs 4.5;
#707070 has it`

Take the shade it offers, or say that you mean it: `.exempt(text_soft, ground)` leaves out
that one pair. A role that the theme does not have, or a color with seven digits, stops
the compiler too, with `the_theme_has_no_such_role` or `a_color_has_six_digits` in the
error.

At run time nothing fails or throws: `check` returns the findings, and an editor can offer
the way out:

<!-- example: examples/theme_repair.cpp#repair -->
```cpp
auto look = theme::from(0x6d28d9).with(theme::light, text_soft, 0x9a9a9a);
for (const auto& each : theme::check(look, theme::derive(look, theme::light))) {
  const auto words = theme::describe(each);
  std::printf("%.*s\n", static_cast<int>(words.size()), words.data());
}

if (const auto better = theme::repair(look, theme::light, text_soft)) {
  std::printf("use %s? it is %.2f away\n", better->value.css().c_str(), better->moved);
  look = look.instead(theme::light, text_soft, better->value);
}
```

<!-- output: examples/theme_repair.out -->
```text
text-soft #9a9a9a on ground #f6f5fa: contrast 2.59, needs 4.5; #707070 has it
text-soft #9a9a9a on surface #fbfbfd: contrast 2.72, needs 4.5; #747474 has it
text-soft #9a9a9a on raised #ffffff: contrast 2.81, needs 4.5; #767676 has it
use #707070? it is 0.14 away
nothing is wrong now
```

`check` has a shade for each pair; `repair` looks at the whole theme, and gives one that
settles them together and breaks nothing else. The distance is in Oklab, where 0.02 can
just be seen.

What stays yours is where the colors go. The library promises that `text` is readable on
`ground`, `surface` and `raised`, not on a photograph, and `disabled` is faint on purpose.
A status needs a word or an icon beside its color.

## Testing your program

There is nothing to simulate, and a theme that compiles has passed its checks. The same
recipe gives the same colors on every compiler and processor vtr is tested on. A later
version of the library may derive better ones. To hear about it, keep the fingerprint:
print `theme::fingerprint(look)` once and add `.expect(0x...)` with it to the recipe.
Seeds that then give other colors do not compile, and the error has the new number.

For what no theme promises, add a check of your own to the recipe:
`.require(theme::contrast(accent_text, track))`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The colors and their checks are ready to use: thousands of brand colors were derived in
both modes and none broke a requirement. What needs work is the cost of compiling it.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `consteval app_colors pick()` breaks 1: keeping the theme in one file means copying each
  color by hand into a struct. Wanted: `struct app_colors : theme::table<ground, text,
  accent, lane> {};`, filled by the library.
- `constexpr theme::checked<look, theme::dark> night;` breaks 2: light and dark are two
  objects, so every function that draws takes both or is a template. Wanted:
  `constexpr theme::checked<look> colors;` and `colors(dark)[accent]`.
- "Compiling a theme takes seconds" breaks 4: every file that declares a theme pays it.
  Wanted: under half a second.
