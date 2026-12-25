# theme

Status: experimental (0.1.0).

Names: target `vtr::theme`, include `<vtr/theme/...>`, namespace `vtr::theme`.

Derives a light and a dark color theme from one or two colors, lets a program override any
of it and add roles of its own, and checks the result: a theme that breaks a requirement
does not compile. Header-only, freestanding, no allocation, on `color`. It is not a widget
library: it says what color a button has, and draws none. [USAGE.md](USAGE.md) shows it in
use.

- 42 named roles: surfaces, text in three strengths, borders, two accents and four
  statuses, each with its text, its tint and its states;
- the partner of the brand color by harmony (analogous, triad, split complement,
  complement);
- sets of up to 72 colors of equal rank, placed for normal and color-blind vision, each
  member with one hue in both modes;
- rules for a program's own roles, whose promises are checked too;
- WCAG 2.2 contrast at two levels, distances to four kinds of vision, order of lightness;
- the same checks at compile time as an error and at run time as values, with repairs;
- outputs: 24-bit values, pixel formats, a style sheet, terminal colors.

```cpp
#include <vtr/theme/checked.hpp>
namespace theme = vtr::theme;
using namespace theme::roles;

inline constexpr auto look = theme::from(0x6d28d9).with(danger, 0xb00020);
inline constexpr theme::checked<look> colors;

theme::hex button(theme::mode now) { return colors[accent][now]; }
```

A program with one mode writes `checked<look, theme::dark>`, where a role is one color;
only that mode is then checked.

API (each header's comments are the reference): `vtr/theme/recipe.hpp` (`from` and
`recipe`), `rule.hpp` (`mix`, `like`, `categories` and the other rules), `requirement.hpp`
(`contrast`, `apart`, `seen`, `in_order`), `checked.hpp` (`checked`), `derive.hpp`
(`derive`, `partner_of`, `fingerprint`), `check.hpp` (`check`, `remarks`), `repair.hpp`
(`repair`, of a role or of one finding or remark),
`css.hpp` (`css_sheet`, `write_css`), `unrounded.hpp` (`unrounded`, `derive_unrounded`,
whose sheet is in `oklch()`), `terminal.hpp` (`terminal256`, `nearest`), and the
parts that need no theme: `harmony.hpp` (`complement`, `triad`, `ramp`, `readable`, `ink`)
and `categories.hpp` (`categories`, `distinct`).

How derivation works: `core_rules.hpp` is a table of one rule for each role. `derive` goes
through it in order, then through the recipe's additions. A rule reads only roles before
it, each already rounded to 24 bits, so an override is no different from a derived color
to what follows. `brand` and `partner` are the seeds exactly; `accent` and `second` are
the same colors unless one would not stand out from the surfaces or could carry no text,
and then the nearest shade that does. An override is never adjusted: it is used and
checked. A set of categories is the one part that reads both modes: its hues are chosen
once, for the mode and the vision that tell them apart worst.

Two kinds of override are known to what is derived before them. Of `ground`, `surface` and
`raised`, those not given follow the given one (`detail/surfaces.hpp`), so any one of them
can be any color that black or white text is readable on; `success`, `warning`, `danger`
and `info` each keep apart from those of the four that are given. Between two surfaces
that are both given, the one in front must not be the darker one.

A finding is about a color or a requirement that the program gave, names it, and offers a
shade of that color. What the library chose and could not make better is a remark, with
one exception: a set in which two members are one color is refused, since that is not the
set that was asked for.

`unrounded` (decision 0239) is the same derivation with a type of color that remembers
what each was rounded from. All that the theme must hold is then checked again on the
decimals of these, as a sheet has them. Where one is missed, one color of the pair goes
back to the decimals of its hex, until nothing is: of 48,000 colors that a rule chose, 91
in 100 stay unrounded, and four rounds were the most in 20,000 seeds. Exactly computed,
every color rounds to that of the plain theme. A browser computes in less than double:
Edge 159 shows about one channel in 80 of random colors one step of 255 beside it, and of
110,000 hex colors 217, strong colors with a red of 1 to 13.

A set aims at 0.03 in Oklab between each two, to every vision (simulated) for `distinct`
and for up to four `categories`, to normal vision for more; and at 0.05 from what
`clear_of` names, to every vision when that is one color and to normal vision for several.
With several to avoid and no `stagger` given, `distinct` first looks among lightnesses
farther apart (0.11, not 0.05), clear of each to every vision, and takes that when there
is room. Beside the four statuses, on `surface`, over 756 brand colors in both modes,
nobody then takes a member for a status, or one for another, in a set of up to six, or
five at the high level; of seven, 7 of the 756 themes have such a remark, and at the high
level more than half. A remark names the worst pair that is nearer. The least in 6000
themes, on `surface`: 0.028 for eight `distinct` colors and 0.014 for eight `categories`;
for eight `distinct` beside the four statuses 0.020 in 2520. About 0.02 can just be seen.
The more is asked, the less room is left: at the high level, as text on a darker
background, eight `distinct` colors came to 0.0099. Below 0.005, to normal vision, two
members are one color, and the theme is refused; no set of up to 24 came to that in 600
themes of each kind; one of 40 beside eight colors can, and any above 72 does. An override
of a member, or a `least_apart` that the program wrote, is checked as an error.

Examples: `examples/theme_first.cpp` (a style sheet), `examples/theme_oklch.cpp` (the same
in `oklch()`), `examples/theme_picture.cpp` (the picture in the guide),
`examples/theme_brand.cpp` (overrides), `examples/theme_lanes.cpp` (a program's own
roles), `examples/theme_picker.cpp` (a theme at run time), `examples/theme_terminal.cpp`
(terminal colors), `examples/theme_repair.cpp` (findings and a repair),
`examples/theme_app.cpp` with `examples/app_colors.cpp` (one file for the theme).

Standards: WCAG 2.2 (contrast, criteria 1.4.3, 1.4.6 and 1.4.11); Machado, Oliveira and
Fernandes 2009 (color vision, in `color`).

Untrusted input: none; colors are numbers, and `color`'s `parse_hex` reads text.
Footprint gate: `theme_footprint`, `theme_only_constants_footprint`.

## Files

- `include/vtr/theme/hex.hpp`: one color of 24 bits, its lightness, chroma and hue, and
  distances between colors.
- `include/vtr/theme/harmony.hpp`: turns of the wheel, mixes, ramps, readable shades,
  inks.
- `include/vtr/theme/categories.hpp`: sets of equal rank.
- `include/vtr/theme/category_options.hpp`: their lightness, chroma and distances.
- `include/vtr/theme/role.hpp`: `role`, `role_set` and the library's roles.
- `include/vtr/theme/rule.hpp`: how a color comes from others, as a value.
- `include/vtr/theme/requirement.hpp`: what must hold between roles, as a value.
- `include/vtr/theme/recipe.hpp`: seeds, overrides, additions, exemptions.
- `include/vtr/theme/core_rules.hpp`: the tables of the library's rules and requirements.
- `include/vtr/theme/palette.hpp`: the colors of one theme.
- `include/vtr/theme/derive.hpp`: from a recipe to a palette, and the fingerprint.
- `include/vtr/theme/finding.hpp`: what is wrong with a theme, as values and as text.
- `include/vtr/theme/check.hpp`: `check` and `remarks`.
- `include/vtr/theme/checked.hpp`: a theme the compiler has checked.
- `include/vtr/theme/repair.hpp`: a shade that settles the findings of a role.
- `include/vtr/theme/css.hpp`: custom properties, at compile time and at run time.
- `include/vtr/theme/shade.hpp`: a color in Oklch, in the decimals that a sheet has.
- `include/vtr/theme/unrounded.hpp`: a theme before its colors are rounded to 24 bits.
- `include/vtr/theme/terminal.hpp`: the nearest colors of a terminal.
- `include/vtr/theme/detail/category_search.hpp`: how the hues of a set are chosen.
- `include/vtr/theme/detail/demands.hpp`: the nearest shade that has all that is asked of
  one color.
- `include/vtr/theme/detail/derivation.hpp`: `derive`, in parts that each fit the
  compiler's limit on one constant expression.
- `include/vtr/theme/detail/set_placement.hpp`: the colors of a set in a theme, for both
  modes at once.
- `include/vtr/theme/detail/surfaces.hpp`: where the surfaces go that a recipe with one or
  two of its own did not give.
- `include/vtr/theme/detail/examination.hpp`: `check`, in such parts.
- `include/vtr/theme/detail/settling.hpp`: which colors of an unrounded theme go back to
  their hex.

## Ownership, cancellation, allocation
Values only: no allocation, no state, nothing to cancel. A role's name is a
`std::string_view` whose characters must outlive it; a string literal's do. The recipe
given to `checked` is a constexpr variable with static storage.

### Errors
Nothing throws. A broken requirement is a compile error with `checked`, and a `finding` in
the `report` of `check` at run time. `find`, `repair` and `color`'s `parse_hex` return
nothing when there is no answer. A color above `0xffffff` does not compile in a constant
expression; at run time its upper bits are dropped. Numbers that are not finite give some
color, and are reported as outside sRGB.

## Limits and frames
- A recipe holds 32 additions, 96 overrides, 32 requirements and 32 exemptions; one list
  of roles names at most 8, and a rule asks for at most 8 distances or contrasts and keeps
  clear of 8 colors; a palette holds 192 colors. More of any is a finding that says the
  limit, never cut in silence.
- A report keeps 48 findings and counts the rest.
- Stack at run time, at -O2 (GCC 14 and Clang 20, the larger): `derive` 18 KiB, or 77 for
  a recipe with a set of categories; `derive_unrounded` 86 KiB, or 156 with a set
  (measured another way, by which `derive` in both modes takes 38 and 113); `check` 27
  KiB, or 115 for a recipe with a fingerprint. A `recipe` is 39 KB, and each call in a
  chain can hold another: on a small stack keep it in static storage. `repair` tries up to
  100 shades.
- Compiling: see "Compiling a theme takes seconds" below.

## Known hazards
- **Compiling a theme takes seconds.** Each file that declares a `checked` theme pays it
  again. Declare the colors in a header and define them in one file (USAGE.md, "Keep the
  compile time in one file"). The work is divided into parts that fit clang's limit on one
  constant expression. A recipe with far more in it than any tried here could still pass
  the limit; the error then says "constexpr evaluation hit maximum step limit", and
  `-fconstexpr-steps=4000000` raises it.
- **A remark is not an error.** A brand color close to the red of `danger`, a yellow
  button on white, more than four categories of one lightness, or a role that nothing
  checks compiles, and the compiler prints nothing about it. `no_remarks()` in the recipe
  makes a remark an error; `remarks` lists them at run time.
- **WCAG's ratio is not the whole of readability.** It flatters light text on black and
  says nothing about size or weight. The dark theme's quiet text goes beyond the ratio for
  that reason; an override need not.
- **A new version may give other colors.** The CHANGELOG says so, and `recipe::expect`
  refuses seeds whose colors changed, or sets that would be chosen differently.
- **Fused multiply-add can change a color made at run time.** Where the processor has it,
  a compiler may use it, and a rare color can then differ slightly. `-ffp-contract=off`
  prevents it, and is what vtr's own targets are built with. A theme made at compile time
  is not affected.

## Not supported
Colors outside sRGB (a wide-gamut color is refused, with the nearest); translucent colors
and what they give over a background; the APCA contrast (its license allows web content
only); gradients and shadows; a third seed (add it as a role); a focus ring in two tones
(give the ring a gap); reading a recipe from text.

## Verification
`theme_pieces_test` (26 cases) checks the parts that need no theme: harmonies, ramps, the
nearest readable shade, inks, sets, terminal colors. `theme_derive_test` (36 cases) checks
derivation: overrides, additions, harmonies, levels, that a member of a set keeps its hue
between modes, the exact colors of one brand, and 1600 themes across the cube of brand
colors without a finding. `theme_check_test` (54 cases) checks each kind of finding and
remark, its text, exemptions, limits, `repair`, that sets the library chose are never
findings, that nobody takes one of up to six chart colors for a status, and that eighteen
page colors, from white to a middling grey, each give a theme. `theme_checked_test` (3
cases) checks that run time gives the colors of compile time, for a usual theme and for
one with a crowded set. `theme_css_test` (6 cases) checks the style sheet, short buffers
included. `theme_unrounded_test` (12 cases) checks the theme before its rounding: that
each color rounds to the plain one, and that every contrast holds for the decimals in the
sheet. `theme_refused_0` to `theme_refused_15` compile `tests/theme_refused.cpp` and check
that each bad theme is refused with its message, and that a demanding one stays a tenth
below clang's limit on one constant expression. `theme_only_constants_footprint` checks
that a program keeps the colors it reads and nothing of the library. The freestanding link
probe derives a theme on every image preset. More in `tests/README.md`, mutations in
`tests/mutations.json`.

## Benchmarks
`benchmarks/theme_bench.cpp` (`theme_bench`). 2026-12-24, AMD Ryzen 9 5950X (32 threads),
Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not pinned and without
the machine lock, at a load average of 11:

| Operation | us |
|---|---|
| derive, one mode | 111.6 |
| check, one mode | 51.8 |
| derive with a role and 8 categories, both modes | 368.0 |
| derive_unrounded, both modes (one run, load 10) | 698.0 |

Compiling `examples/app_colors.cpp`, a theme in both modes with four categories, at -O2 on
the same machine at a load average of 12, fastest of 3: 1.8 s of processor time with GCC
14, 3.4 s with Clang 20. The headers alone are 0.4 and 0.7 s of that. `expect` adds 0.6
and 1.4 s. A theme with eight `distinct` colors beside the four statuses takes 2.2 and 5.0
s (without the wider spread it was 1.9 and 3.8 s; the faster of two, at a load average of
11), and compiles in half of clang's default limit of steps. With its whole style sheet,
the first of these themes takes 2.0 s (GCC) and 3.7 s (Clang), and with the sheet of
`unrounded` instead 3.4 and 7.7 s (fastest of 3, load 9); a program that does not include
`unrounded.hpp` pays nothing for it. At a load of 25 and more the same compile took up to
twice that. The object holds 80 bytes, 40 bytes for each mode.
