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
- **Other colors:** `distinct` with several colors to keep clear of and no `stagger` given
  now looks among lightnesses farther apart first, so that a color-blind reader can tell
  up to six chart colors from four statuses. Such a set has other colors than before, and
  its members are a little closer to each other (eight: at least 0.020, before 0.024). A
  `stagger` of 0.05 written out keeps the old colors.
- `palette`, `finding` and `report` are now names for `basic_palette<hex>`,
  `basic_finding<hex>` and `basic_report<hex>`: the rules and the checks are written for
  any type of color (decision 0239). Every theme, sheet and fingerprint is as before; a
  forward declaration such as `struct palette;` no longer compiles.
  Usage guide unchanged: no call is written another way.
- `unrounded` and `derive_unrounded` (`unrounded.hpp`): the same theme before its colors
  are rounded to 24 bits, as `shade` (`shade.hpp`), Oklch in decimals. `css_sheet` and
  `write_css` write it in `oklch()`, and are templates over the type of color now. The
  sheet of a `checked` theme is as before, byte for byte.
- `partner_of`: the second color of a recipe alone. `repair` also takes one finding or
  remark, and gives the nearest shade without it that brings no other.
- The parts alone: `complement`, `analogous`, `split_complement`, `triad`, `square`,
  `ramp`, `mixed`, `readable`, `ink`, `categories<N>` and `distinct<N>`.
- Outputs: 24-bit values, pixel formats, a style sheet of custom properties (`css.hpp`)
  and the nearest terminal colors (`terminal.hpp`).
- Known hazards: "Compiling a theme takes seconds", "A remark is not an error", "WCAG's
  ratio is not the whole of readability", "A new version may give other colors" and "Fused
  multiply-add can change a color made at run time".
