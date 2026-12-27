# Changelog: theme

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: a recipe (one or two seed colors, overrides, roles and sets of the
  program's own, requirements, exemptions) derived into a light and a dark theme of 42
  roles; checks of contrast (WCAG 2.2), of status colors and sets for normal, protan,
  deutan and tritan vision, of the order of the surfaces, of the gamut and of the recipe
  itself; `checked`, one object for both modes, whose theme does not compile when a check
  fails; the same checks at run time as values, with remarks and `repair`. A member of a
  set has one hue in both modes. A page of the program's own takes its cards and menus
  along, and a status color the other three. What the library itself chose is a remark at
  most, but for a set with two members of one color, which is refused; `no_remarks` makes
  the remarks errors. `carries` says which text lies on a color of the program's own.
- A third color, for a recipe that asks: `.third()` takes the other partner of the
  harmony, `.third(color)` one of the program's own. The theme then has `third`,
  `on_third`, `third_hover`, `third_active`, `third_tint` and `third_text`, checked like
  those of `second`, and `other_partner`, the color that they start from. A found one
  keeps clear of `accent`, `second` and `danger` for every vision; a remark says it of a
  given one. `other_partner_of` and `widest_other_partner_of` give it alone,
  `has_other_partner` and `degrees_of_other` say what a harmony has. A complement has
  none, which is a finding of the new kind `no_third`. A theme that does not ask is as
  before, to the bit, and so is its fingerprint. `third` and the other names are new in
  `theme::roles`: with `using namespace theme::roles`, a variable of that name now shadows
  one.
- **Other colors:** `distinct` with several colors to keep clear of and no `stagger` given
  now looks among lightnesses farther apart first, so that a color-blind reader can tell
  up to six chart colors from four statuses. Such a set has other colors than before, and
  its members are a little closer to each other (eight: at least 0.020, before 0.024). A
  `stagger` of 0.05 written out keeps the old colors.
- **Other colors, for pure blues:** `fitted` gave `#0031e5` for the tone of `#0000ff`, and a
  duller color for the blues beside it. A color that the gamut has now comes back as it is,
  and a tone stronger than any blue gives the strongest one. In a theme from a nearly pure
  blue (hue 264 in Oklch) a button stays pure blue under the pointer and pressed: `#0000df`
  and `#0000bf` for `#0000ff`, where they were `#0029c7` and `#0021aa`. From the blue of a
  P3 screen, `brand` and `accent` are `#0000ff` on an sRGB screen, not `#0031e5`. For such
  brands `recipe::expect` asks for a new number. Of 6,000 themes from 3,000 brands 92
  changed, all of that hue, and none has a finding.
  Usage guide unchanged: no call is written another way, and no example has such a blue.
  Only the hues near blue are tried for it, so no other theme takes longer to derive or to
  compile than before.
- `palette`, `finding` and `report` are now names for `basic_palette<hex>`,
  `basic_finding<hex>` and `basic_report<hex>`: the rules and the checks are written for
  any type of color (decision 0239). Every theme, sheet and fingerprint is as before; a
  forward declaration such as `struct palette;` no longer compiles.
  Usage guide unchanged: no call is written another way.
- `unrounded` and `derive_unrounded` (`unrounded.hpp`): the same theme before its colors
  are rounded to 24 bits, as `shade` (`shade.hpp`), Oklch in decimals. `css_sheet` and
  `write_css` write it in `oklch()`, and are templates over the type of color now. The
  sheet of a `checked` theme is as before, byte for byte.
- Colors beyond sRGB (decision 0239): `p3`, `rec2020`, `oklch` and any color of `color` as
  a seed, a partner or an override. The recipe then has a theme for each gamut it needs,
  checked for each kind of screen; `on` (`wide.hpp`) reads their colors, `derive_wide`
  makes them at run time, and `css_sheet`, `write_wide_css` and
  `write_wide_css_properties` write them for the screens that have them. `css_options`
  adds a pixel that makes Chromium show them, or sends the colors of Rec. 2020 to HDR
  screens. A theme from sRGB colors is as before, to the bit. `write_css_properties` does
  not take a wide theme as it is: it asks for the call with the wider colors, or for
  `srgb_alone`.
- The status colors that the library chooses for a wide theme stay apart where a screen cuts
  them to fewer colors. `danger` or `info` is another in some of these themes, and
  `recipe::expect` then asks for a new number.
  Usage guide unchanged: no call is written another way.
- A recipe's seed, partner and overrides, and `repaired::value`, are of type `given_color`
  now, which a `hex` or a number converts to; its `value` is the hex. `with` no longer
  refuses a color outside sRGB, only one outside Rec. 2020.
- `partner_of`: the second color of a recipe alone. `repair` also takes one finding or
  remark, and gives the nearest shade without it that brings no other.
- The parts alone: `complement`, `analogous`, `split_complement`, `triad`, `square`,
  `ramp`, `mixed`, `readable`, `ink`, `categories<N>` and `distinct<N>`.
- Outputs: 24-bit values, pixel formats, a style sheet of custom properties (`css.hpp`)
  and the nearest terminal colors (`terminal.hpp`).
- Known hazards: "Compiling a theme takes seconds", "A remark is not an error", "WCAG's
  ratio is not the whole of readability", "A new version may give other colors", "Fused
  multiply-add can change a color made at run time", "A browser may show a wide theme in
  sRGB", "A wide color on a P3 screen of 8 bits can miss its contrast by a rounding" and
  "A wide color that you give can be too near another where a screen cuts it".
