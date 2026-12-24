# Scratch: the theming library and the studio (removed before the report)

1. Batch 1, A: probe the compile error (static_assert with a computed message), constexpr
   steps; pictures of six hard seeds; design to the lead. Meanwhile, in `color`: colour
   vision simulation, `contrast(a, b)`, hex text in and out, with tests.
2. Batch 1, B: `libraries/media/theme` (public header first, told to the lead), checks,
   outputs, tests, mutations, footprint, README, USAGE.md, readers, one gate.
3. Batch 2: the WebAssembly target (decision 0238), `hal/wasm`, preset, browser runner. A
   rough page with one seed to drag comes before the host layer is polished.
4. Batch 3: the studio in `examples/theme-studio`, snippet compile test, parser and fuzz.

## The design as sent to the lead

- A recipe is data: `theme::from(0x6d28d9).with(danger, 0xb00020).add(track,
  theme::mix(surface, text, 0.08)).add(lane, theme::categories()...)`.
  `inline constexpr theme::checked<look, theme::dark> night;` derives and checks it at
  compile time; `derive` and `check` do the same at run time. Roles of the program's own
  are the same type as the library's.
- Pieces without a theme: complement, analogous, triad, split_complement, square, mixed,
  ramp, readable, ink, categories, contrast, difference.
- Overrides: the role has exactly the color given and the rules that read it follow; what
  is derived earlier or from something else stays; it is checked and never adjusted.
- `brand` is the seed exactly; `accent` moves only when it would not stand out or could
  carry no text. 4000 seeds, both modes, both levels: no theme had a finding.
- Clang stops at about a million steps per constant expression, so derive and check run as
  a chain of parts (`checked.hpp`). One file, one mode: 1.67 s (g++), 2.75 s (clang); both
  modes 2.45 s and 4.52 s; single runs on a loaded machine.
- Colour blindness: Machado, Oliveira and Fernandes 2009. APCA is out: its license allows
  web content only.
- Repair (one click in the studio): the nearest shade that removes findings and adds none,
  with how far the color moved.
- Rejected: roles as an enum; silent repair of overrides; checks of additions written by
  hand.

## Decided by the lead after the intent review

1. The fingerprint covers only what the library derives from the seeds, partner and level:
   before overrides, without additions, one number for both modes. Not in the default
   snippet; offered as "pin these colors"; always in the link.
2. `categories()` has one lightness at any N; a staggered set is asked for by name, with
   its own limit. A least hue distance for normal vision, so no set has three olives.
3. Remarks (never an error): `second` and `accent` close to `danger` or to each other, and
   `accent` moved from the brand color. Values at run time, readable from `checked`.
4. One angle for `analogous`, in the piece and in the theme. `triad` takes one partner.
5. The partner keeps clear of the status colors, `danger` first. One direction of hover and
   active for each mode, if it can be had. Look again at `text-faint`.
6. The guide shows how a program keeps the compile time to one file.
7. New good-seeds.png and hard-seeds.png to the lead when lanes and partner are done.
