# 0239: A theme with colors of Display P3

- Status: proposed
- Date: 2026-12-24
- Phase: 12o
- Governs: `libraries/media/theme/`, `examples/theme-studio/`

## Context
Many screens show more than sRGB. The studio's field shows those colors on such a screen,
but `vtr::theme` holds sRGB alone: a person picks a green and the theme holds a duller one.
A P3 color must be a real choice, and the theme is then seen in two ways, since other
readers have sRGB screens. Both must pass every check. A theme of sRGB colors must stay as
it is, to the bit, and its program must pay nothing.

## Alternatives
1. **Which colors may be P3:**
   - (a) Only those that were given; the rest is derived in sRGB. Little work, but a button
     is bright and turns dull under the pointer.
   - (b) The whole theme derived a second time by the same rules, with P3's limit.
   - (c) One theme in P3, and each color mapped to sRGB for the others. The mapping changes
     lightness and distance after the checks, so nothing vouches for what those readers see.
2. **What holds a color:**
   - (a) A flag in `hex`. Every program that derives at run time pays for the question.
   - (b) A second type, and the engine a template over the two.
   - (c) P3 numbers for every color of the second theme. An sRGB color has no exact place
     among 8-bit P3 values, so what is checked would not be what is painted.

## Decision
1(b) and 2(b).

- **1. Giving one**: `theme::p3(0x00c26e)`, 8 bits for each channel of Display P3, wherever
  a color is given (seed, partner, `with`, `instead`). Any other color type works too, as
  today. A color that sRGB has is kept as sRGB, so nothing changes for it. One that P3 does
  not have is refused by the check, as one outside sRGB is today.
- **2. On an sRGB screen**: the given color by `color::gamut_map`, and the theme derived
  from that as today: `p3(0x00c26e)` is `#00c06f` there.
- **3. On a P3 screen**: the same rules with P3's limit of chroma. A role that comes out
  within 0.02 (Oklab, what an eye can just tell) of its sRGB color keeps that one when it
  still meets its rule. So the two themes differ where a person sees it, and not by one
  step in each grey.
- **4. Sets keep their colors**: a set of categories has its sRGB colors on both screens.
  Derived again, a lane that was blue on one screen was green on the other. If they no
  longer pass beside a P3 color, the check says so, and the set is not moved in silence.
- **5. Checks**: every check, remark and repair runs on both themes, and a finding names
  the screen. A view for the color blind is clipped to the screen that shows it.
- **6. Types**: `hex` stays an sRGB color. `theme::shade` is a `hex` or a P3 color, exact in
  both cases, and is what the second theme holds. The recipe keeps its size: a given color
  has three unused bytes.
- **7. What it costs others**: the second theme is instantiated only for a recipe that holds
  a P3 color. `colors[accent][dark]` is the sRGB `hex` as before; `theme::on_p3<colors>` is
  the other theme, for a program that draws on such a screen itself. The fingerprint covers
  the second theme only when there is one.
- **8. The sheet**: the sRGB sheet as today, then the roles that differ, for each mode,
  behind both questions: whether the screen has P3, and whether the browser can read it.
- **9. The studio**: the address has `seed=p3-00c26e`. The box shows `#00c06f` and the word
  P3 beside it; a hex typed there is sRGB. On an sRGB screen a P3 theme that comes by an
  address stays one, and the page says so.

The snippet of one P3 theme:

```cpp
inline constexpr auto look = theme::from(theme::p3(0x00c26e));
inline constexpr theme::checked<look> colors;
```

Its sheet, all that comes after the two sRGB blocks of today (whose accent is `#00c06f`):

```css
@supports(color:color(display-p3 0 0 0)){
@media(color-gamut:p3)and (prefers-color-scheme:light){:root{
--brand:color(display-p3 0.000 0.761 0.431);
--partner:#b157f1;
--accent:color(display-p3 0.000 0.761 0.431);
--on-accent:#061b10;
--accent-hover:color(display-p3 0.000 0.694 0.392);
--accent-active:color(display-p3 0.000 0.631 0.353);
--accent-text:color(display-p3 0.000 0.506 0.278);
--second:#b157f1;
--on-second:#1a1122;
--second-hover:color(display-p3 0.706 0.420 0.973);
--second-active:color(display-p3 0.749 0.498 1.000);
--second-text:#9a3dd8;
--focus:color(display-p3 0.000 0.651 0.369);
--danger-hover:color(display-p3 0.565 0.043 0.078);
--danger-active:color(display-p3 0.494 0.000 0.047);
}}
@media(color-gamut:p3)and (prefers-color-scheme:dark){:root{
--brand:color(display-p3 0.000 0.761 0.431);
--partner:#b157f1;
--accent:color(display-p3 0.000 0.761 0.431);
--on-accent:#061b10;
--accent-hover:color(display-p3 0.176 0.827 0.490);
--accent-active:color(display-p3 0.271 0.890 0.549);
--accent-text:color(display-p3 0.000 0.761 0.431);
--second:#b157f1;
--on-second:#1a1122;
--second-hover:color(display-p3 0.710 0.424 0.980);
--second-active:color(display-p3 0.757 0.522 1.000);
--second-text:#bb61fb;
--focus:color(display-p3 0.000 0.761 0.431);
--danger-active:color(display-p3 0.639 0.039 0.086);
}}}
```

`--partner` is not a mistake: sRGB has that purple, but the partner takes its strength from
the seed, and the P3 seed is stronger.

## Consequences
- A P3 theme takes the compiler about twice the work, and its sheet is longer.
- The engine's headers become templates over the color, with `hex` as the only case that
  most programs ever build. That is the larger part of the work, and the part that can break
  the promise to them: the fingerprints, the sheets and the footprint before and after are
  its gate.
- A chart gains nothing from P3.
- `color-gamut: p3` says "about P3 or more". The screen decides what it does with the rest.
- HDR's brightness stays unused: a page's white is the reader's setting.
- We look again when screens with Rec. 2020 are common; the type then has a third case.

## Evidence
2026-12-24, a scratch copy of the library with items 2 to 4 patched in, native, Clang 20.
The colors above are its output.

- 20,000 random P3 seeds outside sRGB, both modes, each with a set of six lanes: no fault in
  either theme. On average 10.4 of 48 roles differ. Not tried: P3 colors given to single
  roles, a P3 partner, high contrast, remarks and repairs.
- Without item 3, 31 of 42 roles of the light theme above differ, 12 of them greys and tints
  that moved by a few steps of 255.
- A first form of item 3 let a text color keep its sRGB value without asking for its
  contrast; 2 of 10,000 themes had a 4.49 where 4.5 is needed. The patch now leaves the
  text on a fill and the steps under a pointer out of item 3, so the sheet above has a few
  lines more than it needs (`--on-accent`, `--danger-hover`). The library's own form asks
  for all that a color must meet, and these go.
- Item 4: for `p3(0xff5a1f)` the second lane was `#4791d2` in sRGB and `#3fa26d` in P3.
- Not measured: the time to compile, the step limit of Clang for a P3 theme, and the
  footprint.
