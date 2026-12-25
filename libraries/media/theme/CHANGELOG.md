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
- The parts alone: `complement`, `analogous`, `split_complement`, `triad`, `square`,
  `ramp`, `mixed`, `readable`, `ink`, `categories<N>` and `distinct<N>`.
- Outputs: 24-bit values, pixel formats, a style sheet of custom properties (`css.hpp`)
  and the nearest terminal colors (`terminal.hpp`).
- Known hazards: "Compiling a theme takes seconds", "A remark is not an error", "WCAG's
  ratio is not the whole of readability", "A new version may give other colors" and "Fused
  multiply-add can change a color made at run time".
