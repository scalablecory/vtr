# theme

Status: experimental (0.1.0).

Names: target `vtr::theme`, include `<vtr/theme/...>`, namespace `vtr::theme`.

Derives a light and a dark color theme from one or two colors, lets a program override any
of it and add roles of its own, and checks the result: a theme that breaks a requirement
does not compile. Header-only, freestanding, no allocation, on `color`. It is not a widget
library: it says what color a button has, and draws none. [USAGE.md](USAGE.md) shows it in
use.

- 42 named roles: surfaces, text in three strengths, lines, two accents and four statuses,
  each with its text, its tint and its states;
- the partner of the brand color by harmony (analogous, triad, split complement,
  complement);
- sets of up to 72 colors of equal rank, placed for normal and color-blind vision;
- rules for a program's own roles, whose promises are checked too;
- WCAG 2.2 contrast at two levels, distances to four kinds of vision, order of lightness;
- the same checks at compile time as an error and at run time as values, with repairs;
- outputs: 24-bit values, pixel formats, a style sheet, terminal colors.

```cpp
#include <vtr/theme/checked.hpp>
namespace theme = vtr::theme;
using namespace theme::roles;

inline constexpr auto look = theme::from(0x6d28d9).with(danger, 0xb00020);
inline constexpr theme::checked<look, theme::dark> night;

constexpr theme::hex fill = night[accent], words = night[on_accent];
```

API (each header's comments are the reference): `vtr/theme/recipe.hpp` (`from` and
`recipe`), `rule.hpp` (`mix`, `like`, `categories` and the other rules), `requirement.hpp`
(`contrast`, `apart`, `in_order`), `checked.hpp` (`checked`), `derive.hpp` (`derive`,
`fingerprint`), `check.hpp` (`check`, `remarks`), `repair.hpp` (`repair`), `css.hpp`
(`css_sheet`, `write_css`), `terminal.hpp` (`terminal256`, `nearest`), and the parts that
need no theme: `harmony.hpp` (`complement`, `triad`, `ramp`, `readable`, `ink`) and
`categories.hpp` (`categories`, `distinct`).

How derivation works: `core_rules.hpp` is a table of one rule for each role. `derive` goes
through it in order, then through the recipe's additions. A rule reads only roles before
it, each already rounded to 24 bits, so an override is no different from a derived color
to what follows. `brand` and `partner` are the seeds exactly; `accent` and `second` are
the same colors unless one would not stand out from the surfaces or could carry no text,
and then the nearest shade that does. An override is never adjusted: it is used and
checked.

Examples: `examples/theme_first.cpp` (a style sheet), `examples/theme_picture.cpp` (the
picture in the guide), `examples/theme_brand.cpp` (overrides), `examples/theme_lanes.cpp`
(a program's own roles), `examples/theme_picker.cpp` (a theme at run time),
`examples/theme_repair.cpp` (findings and a repair), `examples/theme_app.cpp` with
`examples/app_colors.cpp` (one file for the theme).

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
- `include/vtr/theme/terminal.hpp`: the nearest colors of a terminal.
- `include/vtr/theme/detail/derivation.hpp`: `derive`, in parts that each fit the
  compiler's limit on one constant expression.
- `include/vtr/theme/detail/examination.hpp`: `check`, in such parts.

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
- A recipe holds 32 additions, 96 overrides, 32 requirements and 32 exemptions; a rule or
  requirement names at most 4 other roles; a palette holds 192 colors. More of any is a
  finding, never cut in silence.
- A report keeps 48 findings and counts the rest.
- At run time `derive` uses about 11 KiB of stack and `check` about 25 KiB; a `recipe` is
  28 KB, so keep one in static storage on a small stack. `repair` tries up to 100 shades.
- Compiling: see "Compiling a theme takes seconds" below.

## Known hazards
- **Compiling a theme takes seconds.** Each file that declares a `checked` theme pays it
  again. Declare the colors in a header and define them in one file (USAGE.md, "Keep the
  compile time in one file"). clang's `-fconstexpr-steps` needs no change: the work is
  divided into parts.
- **A remark is not an error.** A brand color close to the red of `danger`, or more than
  four categories of one lightness, compiles. Read `checked::remarks` or `remarks` once
  when you choose the colors.
- **WCAG's ratio is not the whole of readability.** It flatters light text on black and
  says nothing about size or weight. The dark theme's quiet text goes beyond the ratio for
  that reason; an override need not.
- **A new version may give other colors.** The CHANGELOG says so, and `recipe::expect`
  refuses seeds whose colors changed.

## Not supported
Colors outside sRGB (a wide-gamut color is refused, with the nearest); translucent colors
and what they give over a background; the APCA contrast (its license allows web content
only); gradients and shadows; a third seed (add it as a role); more than one theme object
for both modes; reading a recipe from text.

## Verification
`theme_pieces_test` (26 cases) checks the parts that need no theme: harmonies, ramps, the
nearest readable shade, inks, sets, terminal colors. `theme_derive_test` (27 cases) checks
derivation: overrides, additions, harmonies, levels, that run time gives the colors of
compile time, the exact colors of one brand, and 1600 themes across the cube of brand
colors without a finding. `theme_check_test` (27 cases) checks each kind of finding and
remark, its text, exemptions, limits and `repair`. `theme_css_test` (6 cases) checks the
style sheet, short buffers included. `theme_refused_0` to `theme_refused_6` compile
`tests/theme_refused.cpp` and check that each bad theme is refused with its message.
`theme_only_constants_footprint` checks that a program keeps the colors it reads and
nothing of the library. The freestanding link probe derives a theme on every image preset.
More in `tests/README.md`, mutations in `tests/mutations.json`.

## Benchmarks
`benchmarks/theme_bench.cpp` (`theme_bench`). 2026-12-24, AMD Ryzen 9 5950X (32 threads),
Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not pinned and without
the machine lock, at a load average of 8.6 to 8.8:

| Operation | us |
|---|---|
| derive, one mode | 106.2 |
| check, one mode | 24.4 |
| derive with a role and 8 categories, one mode | 192.5 |

Compiling `examples/app_colors.cpp`, a theme in both modes with four categories, at -O2 on
the same machine at a load average of 9.7: 2.1 s with GCC 14, 3.9 s with Clang 20.
