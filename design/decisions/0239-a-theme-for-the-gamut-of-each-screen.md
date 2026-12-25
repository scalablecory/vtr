# 0239: A theme for the gamut of each screen

- Status: proposed
- Date: 2026-12-24
- Phase: 12o
- Governs: `libraries/media/theme/`, `examples/theme-studio/`

## Context
`vtr::theme` holds colors of sRGB with 8 bits for each channel, and many screens show
more: Display P3, some a part of Rec. 2020, and light above a page's white. A color that a
person picks there must be a real choice, not a duller one in silence. Readers of the same
page have other screens, so a theme is seen in several ways, and each must pass every
check.

Three things make this more than a second set of numbers:
- A screen's answer is not a promise. An HDR10 monitor that was asked says yes to P3, no
  to Rec. 2020 and yes to high dynamic range, and its owner sees no difference between
  sRGB and P3.
- 8 bits are coarse in a wide gamut, and a sheet in `oklch()` need not be rounded to them.
- A theme of sRGB colors must stay as it is, to the bit, and its program must pay nothing.

## Alternatives
1. **What each screen gets:**
   - (a) One theme in the widest gamut, and the browser or `gamut_map` fits it. Browsers
     cut in ways of their own, and nothing vouches for the contrasts that are left.
   - (b) The given colors wide, the rest in sRGB. A button is bright and turns dull under
     the pointer.
   - (c) A theme for each gamut, by the same rules, checked in each.
2. **What holds a wide color:**
   - (a) 8 bits for each channel and a flag for the space. The first form of this record:
     P3 only, and what is written is rounded once more than it must be.
   - (b) Oklch in the decimals that the sheet has, for every gamut alike. One type,
     nothing lost between check and print, and the gamut is only a limit of chroma.
3. **Where the unrounded value of an sRGB theme comes from:**
   - (a) The engine decides on unrounded colors. Some themes of today would change.
   - (b) The engine decides on the 8 bits as today, and carries along what it rounded.
4. **Which question lets Rec. 2020 through:**
   - (a) `color-gamut: rec2020` alone.
   - (b) `dynamic-range: high` with P3 as well, which HDR monitors answer with yes.

## Decision
1(c), 2(b), 3(b), 4(a).

### The library
- **1. The gamut is a parameter of the engine**: sRGB, Display P3, Rec. 2020. `hex` stays
  an sRGB color, and the engine with `hex` is the one of today.
- **2. Giving a color**: `theme::p3(0x00c26e)`, `theme::rec2020(0x20c04a)` (each 8 bits
  for a channel, for a color copied from elsewhere) and
  `theme::oklch(0.70165, 0.22602, 158.12)`, for a seed, a partner, `with` and `instead`. A
  color that sRGB has is sRGB's. A plain number is sRGB, as today. One that Rec. 2020 does
  not have either is refused by the check.
- **3. Which themes there are**: sRGB's always; then one for each gamut up to the smallest
  that has all the given colors. A P3 color gives two themes, one beyond P3 gives three,
  and no other is instantiated. A screen gets the widest that it says yes to. So a color
  beyond P3 is, for a P3 screen, the nearest color of P3 (`color::gamut_map`) with a theme
  derived and checked for it, and for an sRGB screen the same with sRGB.
- **4. What a wide color is**: `theme::shade`, Oklch as decimals: 5 digits for lightness
  and chroma, 3 for the hue, the chroma rounded down, so that it stays inside. The rules
  and the checks of a wide theme work on these, so what is checked is what is written.
- **5. Why so many digits**: with them every one of the 16,777,216 hex colors comes back
  from `oklch()` as itself; with 4, 4 and 2 there are 13,620 that do not. The error is at
  most 0.27 of a step of 12 bits in Rec. 2020, and 0.22 of one of 10 bits in P3.
- **6. A screen that claims too much**: each contrast of a wide theme must hold twice, for
  the color as written and for it cut to sRGB, channel by channel, which is what such a
  screen does at worst. Text stays readable where P3 is only claimed.
- **7. Close colors stay**: a role that comes out within 0.02 (Oklab, what an eye can just
  tell) of its color in the next narrower theme keeps that one, when it still meets all
  that it must. The themes differ where a person sees it, and not by a trace in each grey.
- **8. Sets keep their sRGB colors** in every theme: derived again, a lane that was blue
  on one screen was green on another. If they do not pass beside a wide color, the check
  says so.
- **9. Checks**, remarks and repairs run on each theme, and a finding names its gamut. The
  one fingerprint covers all of them, and is that of today when there is only sRGB's.
- **10. In a program**: `colors[accent][dark]` is the sRGB `hex`, as before.
  `theme::on<color::display_p3, colors>` has the shades of a wider theme, each to be had
  in any space and pixel format, 10 bits or floats, for a program that draws by itself.

### The sheet
- **11. Two formats**: `format::hex`, the default, whose sheets for today's themes are the
  same byte for byte, and `format::oklch`. Numbers go through `vtr::charconv`.
- **12. `format::oklch` for an sRGB theme** prints what each role was before its rounding.
  It falls back to the decimals of its hex when it does not round to that hex, or when a
  rule fails with it; where those miss a contrast by the last digit, the lightness goes
  one such digit on. A given color always has the decimals of its hex: `#6d28d9` is
  `oklch(0.49067 0.24123 292.581)`, and a browser makes `#6d28d9` of it.
- **13. The unrounded values cost only who asks**: they belong to an engine type of their
  own (a hex and its tone), which a sheet in `oklch()` instantiates. A framebuffer or a
  terminal has the engine of today.
- **14. Wide themes are written in `oklch()` in both formats**, behind `color-gamut`, and
  in the hex format behind `@supports(color:oklch(0 0 0))` too. Not in `color(rec2020 …)`:
  that name has two transfer functions, the older one of a camera in the browsers of today
  and in `color::rec2020`, and a gamma of 2.4 in the present text of CSS Color 4. A mid
  grey differs by 0.07 between them.
- **15. Pages with a switch of their own** for light and dark (`write_css_properties`
  under `:root[data-theme=dark]`) call `write_wide_css_properties`, which writes each
  wider theme of a mode under the selector it is given. A theme with wide colors makes the
  plain call not compile until the program says that it calls the other one or wants sRGB
  alone.
- **16. Rec. 2020 stands behind its own question only.** So the owner of the HDR10 monitor
  above gets the P3 theme, derived from the Rec. 2020 color and checked. That is less than
  the browser might pass on, and more than that monitor's panel has. (b) would hand out
  colors to screens that have denied them.

### Light above white
- **17. Off unless asked for**: `look.lit(theme::focus, 1.0)`, in stops above the color
  itself, one stop (twice the light) at most. Its hue stays.
- **18. Only for small marks**: the focus ring, an outline, a role of the program's own
  that carries no text. The check refuses it for text, surfaces, tints, sets and a fill
  with text on it: large light areas dazzle, and beside them the rest of the page looks
  grey.
- **19. How it is judged**: the theme must pass with the mark not lit. The lit mark must
  pass too, both with its light as it is and with it cut at white, since a screen's room
  above white is not known to a page and shrinks when its owner turns the brightness up.
- **20. How it is written**: in C++ as `color::rec2100_linear`, where 1 is a white of 203
  cd/m². In a sheet as `color(rec2100-linear …)` behind `@supports` and
  `dynamic-range: high`, from CSS Color HDR 1, a working draft. The browser here does not
  know it, so that part is written only when asked for by name (`css_options::rec2100`),
  and its form is untested in a browser. Everybody else gets the mark not lit.

### The studio
- **21. What the screen has**: it asks `color-gamut` and `dynamic-range`, with their
  change events, and says no more than it knows: "your screen says that it has P3". Beside
  that is a pair of patches, one color inside the other, "you see a square here if it
  does".
- **22. The field** follows the widest gamut that the screen says yes to. Rec. 2020 is
  drawn on a P3 canvas of floats, whose values may go beyond its space: a canvas of Rec.
  2020 does not exist. Without such a canvas the field ends at P3. Each narrower gamut has
  an outline with its name.
- **23. The color box** shows the nearest hex and beside it the value that is held. It
  takes a hex, `p3 00c26e`, `oklch(…)`, `color(display-p3 …)` and `color(rec2020 …)`, the
  last read with the transfer function that this browser has, which the page asks it for.
  An address has `seed=oklch-0.70165-0.22602-158.12`.
- **24. Unrounded picks**: a switch on the CSS tab, "hex" or "oklch", kept in the address.
  With "oklch" a color from the field or a slider is held as it was picked, the snippet
  has `theme::oklch(…)`, and the sheet has that format.
- **25. What the forms wear**: the theme of this screen, and a switch beside "Light" and
  "Dark" for "as on other screens", one entry for each narrower gamut. A finding opens the
  theme that it is about. On an sRGB screen the forms wear sRGB's, and the page says that
  there is more.
- **26. Light above white has no control in the studio yet**: the forms are drawn by CSS,
  which cannot show it, and a control would promise what no reader gets. The library has
  it. A canvas of WebGPU does show it, so a preview of a mark alone is possible, and is an
  open item.

A snippet, and lines of its sheet in the hex format:

```cpp
inline constexpr auto look = theme::from(theme::oklch(0.70165, 0.31871, 158.12));
inline constexpr theme::checked<look> colors;
```
```css
--accent:#00c06f;                               /* as today, for everybody */
@supports(color:oklch(0 0 0)){
@media(color-gamut:p3)and (prefers-color-scheme:light){:root{
--accent:oklch(0.70945 0.23829 155.944);}}
@media(color-gamut:rec2020)and (prefers-color-scheme:light){:root{
--accent:oklch(0.70165 0.31871 158.120);}}}
```

## Consequences
- Each further gamut costs a compiler about as much again as the first, and the sheet a
  block for each mode. A theme of sRGB colors in the hex format costs what it does today.
- The engine's headers become templates over the color. That is the larger part of the
  work, and what can break the promise to today's themes. Its gate: the fingerprints, the
  sheets byte by byte, the compile time and the footprint of a program, before and after.
- Item 6 takes some brilliance from wide colors where text lies on them. How much is not
  measured.
- A theme in `oklch()` alone needs a browser of 2023 or later.
- Charts keep sRGB colors. More chroma at the same hue and lightness, in the same order,
  needs its own check of distances: an open item.
- Done when these are tried with compiled snippets: a wide color on single roles in one
  mode and in both, a wide partner, high contrast, remarks and mends, both formats, a lit
  mark.
- We look again at item 16 when monitors answer `color-gamut: rec2020` with yes, and at
  items 20 and 26 when a browser takes `rec2100-linear`.

## Evidence
2026-12-24. The library's numbers are from scratch copies of it, native, Clang 20.

- **The browser** (Edge 159). It reads `color(rec2020 …)` and `oklch()`, not
  `color(rec2100-…)`, and knows `dynamic-range-limit`. Its 2D canvas takes sRGB and P3,
  plain and linear, with 8 bits or floats; `rec2020` and `rec2100-…` throw. A canvas of
  floats keeps values beyond its space. `color(rec2020 .5 .5 .5)` comes out as 0.546 of
  sRGB; a gamma of 2.4 would give 0.473.
- **A real HDR10 monitor**: the answers of the context, and a WebGPU canvas of floats at
  three times white is brighter than white. By what the monitors there say of themselves,
  the widest has 0.90 of P3's area. Whether the browser cuts CSS colors on the way is
  still being asked. Headless pictures are cut to sRGB and show none of this.
- **Unrounded sRGB (item 12)**: 3,000 random seeds, both modes, a quarter at high
  contrast. Of 306,000 contrasts that the hex has, 14,670 fail with the unrounded color,
  by up to 0.07, in 92 of 100 palettes. With the fallback 92 of 100 unrounded colors stay,
  3.3 roles of a palette go back to their hex, and three passes were the most. 14
  contrasts then missed by up to 0.00008. One more in the last digit of the lightness is
  about 0.0002 of contrast (worked out, not tried).
- **A cut to sRGB (item 6)**: 3,000 random P3 seeds outside sRGB, both modes. 9,831 of
  306,000 contrasts are lost by it, in 65 of 100 palettes, the worst by 0.66.
- **P3 themes**: 20,000 random seeds outside sRGB, 8 bits, without item 6: no fault in
  either theme, and 10.4 of 48 roles differ on average. Without item 7, 31 of 42 did in
  one example. For `p3(0xff5a1f)` the second lane was `#4791d2` in sRGB and `#3fa26d` in
  P3 (item 8).
- **Compile time** of a plain theme and its sheet, `-O2`, user time, the least of five on
  a busy machine: Clang 20 takes 3.0 s for sRGB, 6.3 s with P3 and 9.0 s with Rec. 2020;
  GCC 14 takes 1.5, 2.9 and 4.4 s. Of a theme that asks much, with P3: 12.4 s for 6.1 s,
  and 5.9 s for 3.0 s. Items 6, 7 and 12 are not in these.
- Not measured: the footprint, the compile time of `format::oklch`, and light above white.
