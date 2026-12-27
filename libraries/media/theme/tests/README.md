# theme tests

The evidence behind the Verification summary in `../README.md`. Mutations are in
`mutations.json`.

## theme_pieces_test

- Colors: the 24 bits in a pixel, in CSS and in Oklch; numbers above 0xffffff and numbers
  that are not finite; greys without a hue; chroma cut to what sRGB has.
- `fitted` gives a color back from its tone: every color on the twelve edges of the cube,
  5,832 through it, and 10,240 beside pure blue, where the way out from grey leaves sRGB
  and comes back. There a tone in the digits of a style sheet, or stronger than any blue,
  is still blue, and more chroma asked for gives no less. At 3,600 hues and 49 lightnesses,
  in sRGB, P3 and Rec. 2020, no such gap is found where `cut.hpp` says that none is.
- Harmonies: each turn measured in Oklch; mixes; ramps with even steps and one hue; the
  two exceptions, yellow towards amber and pastels gaining chroma.
- Readable shades: the contrast on every ground, that a shade a little nearer would not
  have it, the direction on a middling grey, and the fallback when no shade has it.
- Sets: one lightness; the least distance of 2 to 4 for every vision and of 8 for normal
  vision; that `distinct` keeps eight apart for everyone and `categories` does not.
- Terminal colors: each of the 240 finds itself.

## theme_derive_test

- The seeds unchanged; where each harmony puts the partner; a grey brand; the accent's
  three reasons to move; hover and active in both modes; the red of danger beside a red
  brand.
- Hover and pressed go the same way from a yellow, a pale pink, a green, white and black,
  and from `#0000ff` and `#0010f8` they keep the hue, with hardly any green.
- Overrides: what follows and what stays, one mode over both, any order; where two of the
  surfaces go when the third is given, or the third when two are.
- Additions: each rule builder, what several calls ask together, sets of sets, categories
  on a ground.
- The hue of each member of a set in light and dark, over 150 brand colors, sizes 2 to 8
  and both kinds: less than 2 degrees apart (1.4 was the most seen).
- The colors of `#6d28d9` and the fingerprints of three recipes. These change when
  derivation does: then the CHANGELOG says so.
- 1600 themes over the cube of brand colors, each harmony, and sets of two to eight that
  keep clear of one status color and of four, without a finding.

## theme_checked_test

A program of its own, since a mutant of a rule can keep its themes from compiling.

- A usual theme in both modes and in one alone, by the compiler and as the program runs;
  a role, a member and a whole set read from it.
- The same of twelve colors that keep clear of eight.

## theme_check_test

- Each kind of finding from a recipe that breaks one thing, and its line of text;
  exemptions by role, set and member; what a rule promised, checked of an override.
- Eighteen page colors (editors', style sheets', black, white, middling ones) for each of
  the three surfaces in both modes, over six brands, without a finding; the status colors
  of two well-known palettes; that a finding names what the program gave.
- Each remark, and when it is left out.
- `carries`: the text checked on a color of the program's own, with an override of either;
  the remark for a color that says nothing of what it is for, and none after `carries`,
  `readable_on` or `decorative`.
- What the library chose is no finding: sets of each kind at both levels and both
  contrasts, over brand colors, and a moved accent with at least 3 of contrast. The
  exception: sixty members, of which two are one color, against twenty-four, which fit.
  One color with no hue left ends on the color it was to keep clear of, with a remark.
- Six lanes of a display beside three statuses, for four brands in both modes. Two to six
  chart colors beside four, for 54 brands at the standard level, and two to five at the
  high one: no vision takes one for a status. A stagger that was asked for is kept.
- `repair`: past a nearer shade that breaks another pair, and refused when every shade
  does. Of one remark or finding: a shade that brings no other, while others stay.

## theme_third_test

- Where each harmony puts it, and beside a second color that was given; alone, without a
  theme; that it keeps clear of danger's red and of the second color, around the wheel.
- That the 42 colors of 1,600 themes are the same with it and without, and that a theme
  which does not ask has none of its roles, whose names are free there.
- 4,200 themes, a quarter at high contrast: no finding, 0.05 from the three others for
  every vision, and less than 0.26 of lightness from where it started. Greys, black, white
  and nearly both: two partners with a hue, the second quieter.
- A given one stays, also beside the brand color; each remark, and that it is left out
  once exempted; what an override of each role must hold; `repair` of a remark.
- A complement's finding, and the words for a role of a third that was not asked for.
- The fingerprint; the compiler's colors and the program's; 90 wide themes in both modes;
  the unrounded theme.

## theme_css_test

- The text for two roles; every role once for each mode; sets and members; buffers of 0
  bytes to one too few, each a heap block of exactly that size; the compiler's text and
  the program's.

## theme_unrounded_test

- `shade`: every 101st color of 24 bits comes back from its decimals (all 16,777,216 did
  once, by hand); how the decimals are written and rounded.
- 72 recipes in both modes (given colors, a partner, sets, high contrast): each color
  rounds to that of the plain theme, more than 7 in 10 are finer than its hex, and no
  contrast that the hex has is missed. The same count before anything goes back to its hex
  is not zero, so there is something to miss.
- A text that needs one digit more; a theme with faults; a report that overflowed.
- The compiler's sheet and the program's; one mode alone; a choice of roles.

## theme_wide_test

- `given_color`: the first gamut that has a color, its digits, the nearest elsewhere.
- A shade that a gamut has is fitted to it unchanged, in all its decimals: 8,392 colors
  each of sRGB, P3 and Rec. 2020, those beside pure blue among them.
- Which themes a recipe has; that the one for sRGB is that of the nearest color.
- Themes of many seeds beyond sRGB, without a finding, with every contrast measured again
  on colors cut to each narrower gamut; that a fill keeps the given color and its text
  moves; that no color differs by less than an eye sees between two gamuts.
- A wide color for one role in one mode; a wide partner; a set, which has its sRGB colors.
- The compiler's colors and the program's; the unrounded theme; the fingerprint.
- 6,000 palettes from 3,000 seeds, a quarter at high contrast: each contrast measured
  again on the 24 bits that remain of the colors where they are cut to sRGB, without
  slack. That a fill has one text for the color and for its bytes; a ninth ground;
  surfaces that follow a given one.
- That the theme for Rec. 2020 starts from the one for P3, and that a partner is as light
  in a wider theme as in sRGB's, for 72 hues on both kinds of screen.
- That the status colors of 240 seeds stay 0.05 apart for every vision where a screen cuts
  them to P3 and to sRGB, and that two which a program gives stay where they are.
- Findings and remarks on a wide screen, and `repair` looking at every kind of screen: the
  mended theme passes on each, and a way out of one finding brings no other.

## theme_wide_css_test

- What stands in the block of each gamut, and that only colors that differ do; the order
  of the blocks; both options of `css_options`; a sheet of `unrounded`.
- The compiler's text and the program's; the calls for a page with a switch of its own;
  that a theme of sRGB colors has the plain sheet, byte for byte.

## theme_wide_refused_0 to theme_wide_refused_16

`theme_wide_refused.cpp`. 0 to 2 and 10 to 16 compile, with clang held to 950,000 steps.
0 is whole sheets with both options, and 14 the sheet of a theme for Rec. 2020 with two
sets. The others are the light and the dark mode of a theme: 1 and 15 of the most
demanding one found for P3, with the sets, 2 and 12 of that for Rec. 2020, 10 and 16 of
the one whose `info` takes the longest to move where a screen cuts it, 11 and 13 of one
with a third color that steps aside. The compiler works out up to three themes for a mode,
and with a set the other mode's too: a case with all of it took 187 billion instructions
and 60 s on a busy machine. Now none takes over 130, nor a single mode over 102 (Clang 20,
`-fsyntax-only`, 2026-12-26). 3 to 9 are a text
that is hard to read only on P3 screens, a color that no screen has, seeds that changed,
two calls that would have written sRGB alone in silence, and two options for a theme that
has no use for them.

## theme_refused_0 to theme_refused_18

`theme_refused.cpp` compiled with `VTR_CASE` 0 to 18. 16 asks for the third color of a
complement, and 17 names a role of a third color that was not asked for. 14 is 12 with
`unrounded`, and compiles; 15 is 1 with `unrounded`, refused for the same reason. 13 is a
set of 80 colors, refused. 0 compiles, with a fingerprint, and with `no_remarks` where
there is no remark; so does 18, with the fingerprint of a theme with overrides and of one
with a third color. 1 to 11 are an unreadable override, an
override against a rule of the program's own, a role the theme lacks, a member past the
end of a set, seeds that changed, a color of seven digits, a fault in the mode that the
program does not read, a style sheet of an unknown role, one mode read without an object,
a remark under `no_remarks`, and a rule that names a role that was never added. 12
compiles: a theme that asks for much, with clang held to 950,000 steps in one constant
expression where its limit is 1,048,576.
