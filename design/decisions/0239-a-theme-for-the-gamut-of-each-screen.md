# 0239: A theme for the gamut of each screen

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-25)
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
  sRGB and P3 in a style sheet.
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
   - (a) 8 bits for each channel and a flag for the space. What is written is rounded once
     more than it must be.
   - (b) Oklch in the decimals that the sheet has, for every gamut alike. One type,
     nothing lost between check and print, and the gamut is only a limit of chroma.
3. **Where the unrounded value of an sRGB theme comes from:**
   - (a) The engine decides on unrounded colors. Some themes of today would change.
   - (b) The engine decides on the 8 bits as today, and carries along what it rounded.
4. **Which question lets Rec. 2020 through:**
   - (a) `color-gamut: rec2020` alone.
   - (b) `dynamic-range: high` with P3 as well, which HDR monitors answer with yes.

## Decision
1(c), 2(b), 3(b), 4(a) with (b) as an option.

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
- **6. A screen that claims too much**: each contrast of a wide theme must hold for the
  color as written and for it cut to every narrower gamut, channel by channel, which is
  what a browser or a screen does at worst. Text stays readable where a wide gamut is only
  claimed. Where such a rule fails, the text on a fill gives way first, then the text of
  that hue, and a fill that was given keeps its color. A finding that only such a cut
  brings says so: "contrast 4.30 on a screen with fewer colors, needs 4.5". It must hold
  for the bytes too that sRGB has of the color, cut and then rounded to 24 bits. Not for
  the bytes of P3 itself: the alternative moved three times as many colors and by more
  (below), for a rounding that an sRGB page meets on that screen as well. The status
  colors that the library chooses are 0.050 apart after each cut too: one that is not is
  moved, after its rule, to the nearest shade that is. That is not a finding, and a color
  that a program gives is not compared after a cut. The alternative, the check on every
  kind of screen, refuses a program for two colors 0.03 apart on a screen that claims too
  much.
- **7. Close colors stay**: a role that comes out within 0.02 (Oklab, what an eye can just
  tell) of its color in the next narrower theme keeps that one, when it still meets all
  that it must. The themes differ where a person sees it, and not by a trace in each grey.
  A role that takes the color of another as it is (`like`) keeps it to the digit, so a
  given color stays the one that was given. The library's rules aim at 0.055 between two
  colors that must be 0.050 apart; a color of the narrower theme stays at 0.050: the
  alternative moved a given fill for a difference that nobody sees. A partner that the
  theme finds is as light as in the narrower theme. Sought anew it was darker or lighter
  by more than 0.02 in 303 of 3,000 P3 themes, by up to 0.129 (0.034 for the seed that
  showed it): the nearest that sRGB has to a seed has a slightly other hue, and the
  lightness at which the partner's hue is strongest is sought in steps of 0.05, so a
  little hue could turn a whole step.
- **8. Sets keep their sRGB colors** in every theme: derived again, a lane that was blue
  on one screen was green on another. If they do not pass beside a wide color, the check
  says so.
- **9. Checks**, remarks and repairs run on each theme, and a finding names its gamut. The
  one fingerprint covers all of them, and is that of today when there is only sRGB's.
- **10. In a program**: `colors[accent][dark]` is the sRGB `hex`, as before.
  `theme::on<color::display_p3, colors>` has the shades of a wider theme, each to be had
  in any space and pixel format, 10 bits or floats, for a program that draws by itself.

### The sheet
- **11. Two formats**: a sheet has the colors of the theme that it is given.
  `css_sheet<colors>` of a `checked` theme is in hex, as before to the byte;
  `css_sheet<exact>` of a `theme::unrounded<look>` is in `oklch()`, and `derive_unrounded`
  gives `write_css` the same at run time. The alternative, a format among the options of a
  sheet, would give the writer a theme that it has to derive again. Numbers go through
  `vtr::charconv`, as whole steps of the last digit.
- **12. An sRGB theme in `oklch()`** has what each role was before its rounding.
  It falls back to the decimals of its hex when it does not round to that hex, or when a
  rule fails with it; where those miss a contrast by the last digit, the lightness goes
  one such digit on. A given color always has the decimals of its hex: `#6d28d9` is
  `oklch(0.49067 0.24123 292.581)`, and a browser makes `#6d28d9` of it.
- **13. The unrounded values cost only who asks**: they belong to an engine type of their
  own (a hex and its tone), which `unrounded` instantiates, in a header of its own. A
  framebuffer, a terminal or a sheet in hex has the engine of today.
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
- **16. Rec. 2020 stands behind its own question**, and so today it reaches almost nobody:
  HDR monitors answer no. They get the P3 theme, derived from the Rec. 2020 color and
  checked. An option of the sheet (`css_options::rec2020_on_hdr`, off) gives those colors
  to screens with P3 and a high dynamic range too. Off, since a screen or a browser that
  cannot show them cuts them, which can turn a hue; the contrasts hold after that cut
  (item 6).
- **17. A picture for the browsers that need one**: Chromium paints a layer of a page in
  sRGB, whatever its CSS says, unless a picture in that layer has more. An option of the
  sheet (`css_options::wide_pixel`, off, and refused for a theme without wide colors) adds
  one of one pixel in P3 as a `data:` address, inside `@media(color-gamut:p3)`: a
  pseudo-element of the root, out of the layout, out of reach of the pointer and without a
  word for a screen reader. Its comment says which pseudo-element it takes. It is a
  browser's habit and not a promise. It does not reach a part of a page that the browser
  gives a layer of its own, and a content security policy without `data:` for pictures
  leaves it out, with no other harm.

### Light above white
- **18. Off unless asked for**: `look.lit(theme::focus, 1.0)`, in stops above the color
  itself, one stop (twice the light) at most. Its hue stays.
- **19. Only for small marks**: the focus ring, an outline, a role of the program's own
  that carries no text. The check refuses it for text, surfaces, tints, sets and a fill
  with text on it: large light areas dazzle, and beside them the rest of the page looks
  grey.
- **20. How it is judged**: the theme must pass with the mark not lit. The lit mark must
  pass too, both with its light as it is and with it cut at white, since a screen's room
  above white is not known to a page and shrinks when its owner turns the brightness up.
- **21. How it is written**: in C++ as `color::rec2100_linear`, where 1 is a white of 203
  cd/m². In a sheet as `color(rec2100-linear …)` behind `@supports` and
  `dynamic-range: high`, from CSS Color HDR 1, a working draft. The browser here does not
  know it, so that part is written only when asked for by name (`css_options::rec2100`),
  and its form is untested in a browser. Everybody else gets the mark not lit.

### The studio
- **22. What the screen has**: it asks `color-gamut` and `dynamic-range`, with their
  change events, and says no more than it knows: "your screen says that it has P3". Beside
  that is a pair of patches in CSS, one color inside the other, "you see a square here if
  it does". The page has the pixel of item 17, so that its samples and forms are as wide
  as its field.
- **23. The field** has a range to choose, "Colors up to" sRGB, P3 or Rec. 2020. It is the
  widest gamut that the screen says yes to until a person chooses, and it widens for a
  color that is given beyond it. A narrower one brings the color that is held with it, as
  one change to undo. Each narrower gamut has an outline with its name, and one says where
  this screen ends. What lies beyond is drawn as strong as this screen's own field is
  there, and the page says so; the knob, the box, the address and the snippet hold the
  true value. A picked color is never beyond the range: a field that is softened beside
  pure blue lies outside it by up to 0.0025, and such a color is cut to it, not moved by
  `gamut_map`, which takes a pure blue 0.049 away. Rec. 2020 on a screen that claims it is
  drawn on a P3 canvas of floats, whose values may go beyond its space: a canvas of Rec.
  2020 does not exist.
- **24. The color box** shows the nearest hex and beside it the value that is held. It
  takes a hex, `p3 00c26e`, `oklch(…)`, `color(display-p3 …)` and `color(rec2020 …)`, the
  last read with the transfer function that this browser has, which the page asks it for.
  An address has `seed=oklch-0.70165-0.22602-158.12`.
- **25. Unrounded picks**: a switch on the CSS tab, "hex" or "oklch", kept in the address.
  With "oklch" a color from the field or a slider is held as it was picked, the snippet
  has `theme::oklch(…)`, and the sheet has that format.
- **26. What the forms wear**: the theme of this screen, or as on P3 or sRGB screens where
  the theme and this screen have more. One note stands for a finding on all kinds of
  screens, names those that it is about, and shows the forms as on them until it closes.
  On an sRGB screen the forms wear sRGB's, and the page says that there is more.
- **27. The switches of the sheet** stand on the CSS tab, each with one line on what it
  does: hex or oklch; the pixel of item 17, on when the theme is wide, since whoever picks
  a strong green wants it seen; and, only for a theme beyond P3, item 16's, off.
- **28. Light above white** can be set for the focus ring and the outline. Where the
  screen says that it has a high dynamic range, the mark is seen lit in its form, through
  a small canvas of WebGPU, for the forms are CSS and that cannot show it. Elsewhere a
  line says what others see. Beside it stands which browsers show the sheet's own part
  today: none that was tried.
- **29. Seen by the color blind**: the field in each range, the wide themes and a lit mark
  go through the same eyes as everything else on the page.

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

### A third color
Added on 2026-12-26, when the owner asked for all the colors that a triad finds.

- **30. Asked for, not given to everybody**: `.third()` takes the harmony's other partner,
  and `.third(color)` one of the program's own. The roles are those of `second`. The
  alternative, a third role in every theme, would put seven colors in every sheet and
  compile time in every program for a color that most do not use, and make `on_third`
  something to choose in themes of one button. A theme that does not ask is the same to
  the bit, its fingerprint included.
- **31. Where there is none**: a complement has one partner, and `.third()` with it does
  not compile. The alternative, a color from elsewhere, would be no partner of anything.
  Beside a second color that the program gave, the third is the hue farthest from both.
- **32. It gives way**: a third color that was found becomes lighter or darker until no
  vision takes it for `accent`, `second` or `danger`, but not so far that it is nearly
  black or white; what is left is a remark. `second` never moves for it. One that was
  given stays, as every given color does, and the remark says the same of it.
- **33. The partners of a grey** have a hue all the same, since a theme of greys has no
  second color to show. The third has two thirds of the second's chroma, so that one of
  them leads.
- **34. On the studio's page** every harmony of two partners brings both, and an address
  or a snippet says that it has a third (`third=found`, `.third()`). One that does not say
  it opens with two colors, as when it was made.

## Consequences
- Each further gamut costs a compiler about as much again as the first, and the sheet a
  block for each mode. A theme of sRGB colors in the hex format costs what it does today.
- The engine's headers become templates over the color. That is the larger part of the
  work, and what can break the promise to today's themes. Its gate: the fingerprints, the
  sheets byte by byte, the compile time and the footprint of a program, before and after.
- Item 6 takes some brilliance from wide colored text, and next to none from fills (the
  numbers are below).
- A screen of 8 bits that has P3 rounds a color by itself, and can end 1 % short of a
  contrast (item 6).
- The hardest theme beyond P3 must compile without a flag for a compiler's step limit,
  with items 6, 7 and 12 in: a snippet compiles when the page says so. So a wide theme is
  derived, checked and written in parts, each a constant expression of its own.
- The pixel makes a browser paint the page anew in P3, and what that costs in memory is
  not measured.
- A theme in `oklch()` alone needs a browser of 2023 or later.
- Charts keep sRGB colors. More chroma at the same hue and lightness, in the same order,
  needs its own check of distances: an open item.
- Done when these are tried with compiled snippets: a wide color on single roles in one
  mode and in both, a wide partner, high contrast, remarks and mends, both formats, a lit
  mark.
- We look again at item 16 when monitors answer `color-gamut: rec2020` with yes, and at
  items 21 and 28 when a browser takes `rec2100-linear`.

## Evidence
2026-12-24. The library's numbers are from scratch copies of it, native, Clang 20.

- **The browser** (Edge 159). It reads `color(rec2020 …)` and `oklch()`, not
  `color(rec2100-…)`, and knows `dynamic-range-limit`. Its 2D canvas takes sRGB and P3,
  plain and linear, with 8 bits or floats; `rec2020` and `rec2100-…` throw. A canvas of
  floats keeps values beyond its space. `color(rec2020 .5 .5 .5)` comes out as 0.546 of
  sRGB; a gamma of 2.4 would give 0.473. Headless pictures are cut to sRGB.
- **A real HDR10 monitor** (one screen, Edge 159 on Windows): the answers of the context;
  it says of itself that it has 0.90 of P3's area. Two greens side by side, sRGB's and
  P3's, look the same in CSS, with `color()` and with `oklch()`. They differ on a 2D
  canvas in P3, of 8 bits or floats, and on a WebGPU canvas. A WebGPU canvas at three
  times white is brighter than white.
- **The pixel** (item 17), the same screen: the two greens differ in CSS too as long as
  the page has a picture in P3, and no longer after. Eight forms of it did that, down to
  one black pixel of 8 bits, as a CSS background, nearly transparent, or out of sight. A
  gradient in P3 did not, nor did three controls.
- **The library's own sheet** (2026-12-25, an HDR monitor, Edge 159 on Windows, no other
  browser), with `wide_pixel`, on a page with three green fields that each hold a square
  of a duller green, and a button that takes the pixel away. The first field lies on the
  page itself. The owner: "for three greens: i see the duller pixel in 1, and it goes away
  when taking the pixel away". So the page shows the P3 accent with the pixel, and cuts it
  to sRGB without. The owner said nothing of the second field, a part with a layer of its
  own, nor of the third, a Rec. 2020 color beside its cut to P3. Claude's reading: no
  square was there, as Chromium's source has it; that is not confirmed by eye.
- **Why**, in Chromium's source of 2026-12-25 (fc10ae1046df). `UnionColorVolumeInto` in
  `cc/paint` counts pictures, and neither plain colors nor gradients.
  `cc/tiles/tile_manager.cc` takes the color space of a tile from the count of its layer.
  `ui/gfx/display_color_spaces.cc` then gives sRGB, or P3 for all that is more, where the
  screen's own space is not one to blend in, as with HDR10 on Windows. So there a Rec.
  2020 color in CSS should be cut to P3. By the source alone; not tried.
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
- **The same as built** (items 11 to 13): 20,000 random seeds, both modes. At most four
  rounds, 38 texts moved by a last digit, and no contrast missed. All 16,777,216 hex
  colors come back from their decimals. A plain theme compiles as before (Clang 3.7 s, GCC
  2.0 s with its sheet) and with `unrounded` in 7.7 and 3.4 s; Clang's limit is no nearer.
- **A browser's rounding** (Edge 159, headless): of 120,000 channels of random `oklch()`
  colors 1,423 were painted one step of 255 beside the exact rounding, on a canvas and as
  a background alike, and of 109,644 hex colors in their decimals 217, all with a red of 1
  to 13. So item 12's last sentence holds for nearly every color, and for `#6d28d9`.
- **Wide themes as built** (2026-12-25): 6,000 random seeds beyond sRGB, both modes, no
  finding, and the sRGB themes of 6,000 recipes as before to the bit. What item 6 changes
  by more than 0.02, in 100 themes, and the most chroma that it takes:

  | Role | P3 | P3, high contrast | Rec. 2020 |
  |---|---|---|---|
  | `accent` | 0.03 | 12.6 (0.101) | 0.57 (0.018) |
  | `accent_text` | 8.3 (0.036) | 14.3 (0.039) | 40.4 (0.091) |
  | `second_text` | 1.7 (0.021) | not taken | 18.9 (0.051) |
  | `focus` | 0.25 (0.020) | 12.8 (0.052) | 19 |

  Measured before `like` kept its color to the digit (item 7), which can only lower
  `accent`'s and `focus`'s.
- **After the cut, rounded**: checked in full precision alone, 2,082 of 6,000 P3 palettes
  and 3,258 of 6,000 for Rec. 2020 were short of a contrast in the bytes of sRGB, by up to
  0.05 where 7 was asked. Checked in bytes too, none is, and none has a finding. For that
  1.5 % of the P3 colors moved, by 0.0007 (the median) and in 95 of 100 by less than
  0.0015, and 2.6 % of those for Rec. 2020. 31 of 252,000 moved by 0.02 or more: of 8
  palettes the partner has black or white text now where it had the other, which 4.49 does
  not carry. A P3 fill that was given stayed in all 5,237 palettes that had kept it. For
  Rec. 2020 it moved in 6 of 5,117, where neither white nor black is readable both on the
  color and on its bytes. With the bytes of P3 asked for as well, 4.5 % of the P3 colors
  moved, 3,882 of them by 0.005 or more; without, 4,514 of the 6,000 palettes are short
  there, by up to 0.07 of 7.
- **The distances after the cut**: without item 6's last step, 346 of 6,000 P3 palettes
  had a pair of status colors nearer than 0.050 after a cut to sRGB (6 %, the nearest
  0.022), and of 6,000 for Rec. 2020 1,059 after one to sRGB (18 %, 0.023) and 714 after
  one to P3 (12 %, 0.034). With it none has, although the colors are compared as sRGB cuts
  them alone: of the wide ones among 80,000 random codes of Rec. 2020, each a seed at both
  levels, none had a pair that only the cut to P3 brings too near. `danger` moved in 3 and
  8 % of the palettes for P3 and Rec. 2020, `info` in 3 and 14 %, and nothing else but the
  shades of the two. A Rec. 2020 theme cut to P3 and then to sRGB lost nothing that one
  cut straight to sRGB kept (3,000 themes).
- **Clang's step limit**: of 8,000 recipes for Rec. 2020, the 32 whose longest parts take
  the most time compile with 850,000 steps, and the hardest with sets with 950,000, below
  the default of 1,048,576. That one's checked theme takes 18 s of Clang and 11 s of GCC.
  A plain one takes 2.9, 5.8 and 8.8 s of Clang for sRGB, P3 and Rec. 2020, and 1.6, 3.6
  and 5.6 s of GCC (least of 2, load 5, without a sheet).
- **Footprint**: a program that reads one color of a P3 theme has that number and nothing
  of the library. A whole sheet is 1,753 bytes for sRGB, 2,957 with P3 and 3,969 with Rec.
  2020; the pixel adds 288.
- **A program without a third color** (2026-12-26): the object code of a sheet of 1,753
  bytes and of one for P3 is the same with these headers and with those before them, from
  GCC 14 and Clang 20, and so are the sheets, findings, remarks and fingerprints of 2,300
  recipes.
- **The third color** over 3,000 brands, 6,000 themes for each harmony: no finding. A
  remark about it have 100 themes of the triad, 365 of the split complement and 1,008 of
  the analogous one, whose partners are near by nature.
- **The field of Rec. 2020** has no step between neighboring columns above 0.045 through
  any eyes (0.025 away from blue), and has at least 0.878 of the strongest blue. By
  numbers; it was not seen on a screen that has it.
- Not measured: what the pixel costs in memory, and light above white.
