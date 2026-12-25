# color: colors that blend, match and read well

Blend blue into yellow channel by channel and the middle is grey. Do it in Oklch, a space
built around how people see, and the middle is a clean turquoise:

![Blue to yellow: sRGB through grey, Oklch through turquoise](examples/color_picture.svg)

This library makes the second as easy to write as the first: a color carries its space in
its type, and one word converts between them.

## A first program

The same blend, both ways.

<!-- example: examples/color_first.cpp -->
```cpp
// Blends blue into yellow twice: channel by channel, and the way an eye would.
#include <cstdio>
#include <vtr/color/color.hpp>
#include <vtr/color/hex.hpp>

using namespace vtr::color;
using namespace vtr::color::literals;

int main() {
  const auto blue = 0x0000ff_srgb, yellow = 0xffff00_srgb;

  std::puts("sRGB      Oklch");
  for (const double t : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    const auto flat = mix(blue, yellow, t);
    const auto vivid = mix(convert<oklch>(blue), convert<oklch>(yellow), t);
    std::printf("%s   %s\n", to_hex(flat).c_str(), to_hex(gamut_map<srgb>(vivid)).c_str());
  }
}
```

<!-- output: examples/color_first.out -->
```text
sRGB      Oklch
#0000ff   #0000ff
#4040bf   #0089b5
#808080   #00bdb0
#bfbf40   #19f268
#ffff00   #ffff00
```

The only difference is the space the two ends were in when `mix` met them. In Oklch it
takes the shorter way round the color wheel; `hue_arc::longer`, as a last argument, sends
it the other way. `gamut_map` fits a color the screen cannot show, and `to_hex` rounds a
color to its hex; `parse_hex` reads one that somebody typed. Link `vtr::color`.

(`examples/color_picture.cpp` draws the picture above, with the same calls.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Make the tints of a brand color

A button, its hover, its background: one color on its way to white. White has no hue, and
has to be told so, or the pink passes through peach on the way. `given` is a
`color<srgb>`, such as `0xc2185b_srgb`.

<!-- example: examples/color_tints.cpp#tints -->
```cpp
const auto brand = convert<oklch>(given);
auto white = convert<oklch>(0xffffff_srgb);
white[2] = std::numeric_limits<float>::quiet_NaN(); // white has no hue: keep the brand's
for (const double t : {0.0, 0.2, 0.4, 0.6, 0.8})
  std::printf(" %s", to_hex(gamut_map<srgb>(mix(brand, white, t))).c_str());
```

Three brand colors, five tints each:

<!-- output: examples/color_tints.out -->
```text
 #c2185b #d45679 #e38399 #f0acba #f9d6dc
 #1e88e5 #58a1ec #84b9f2 #add1f8 #d6e8fc
 #43a047 #6db36d #92c691 #b7d9b5 #dbecda
```

An Oklch color is lightness (0 to 1), chroma (how strong, 0 for a grey) and hue in
degrees, at `[0]`, `[1]` and `[2]`.

## Pick chart colors of one strength

In Oklch you choose lightness, strength and hue separately, so a set of colors is one
lightness, one chroma and a list of hues. Screens reach further in some hues than in
others, so ask what you get.

<!-- example: examples/color_chart.cpp#pick -->
```cpp
const color<oklch> even{0.65f, 0.11f, hue}; // lightness, chroma, hue in degrees
const color<oklch> strong{0.65f, 0.30f, hue};
const unsigned even_hex = encode<b8g8r8x8>(gamut_map<srgb>(even));
const unsigned strong_hex = encode<b8g8r8x8>(gamut_map<srgb>(strong));
const bool fits = in_gamut(convert<srgb>(even));
```

The lightness and chroma here are those of the hex that came out:

<!-- output: examples/color_chart.out -->
```text
hue  even     light  chroma  strong   light  chroma
 30  #c97466   0.65    0.11  #ff1300   0.63    0.25
 90  #a98c35   0.65    0.11  #b38900   0.65    0.13
150  #5aa26b   0.65    0.11  #00b03f   0.66    0.20
210  #11a1b4   0.65    0.11  #00a4bb   0.66    0.12
270  #758bd3   0.65    0.11  #6080ff   0.64    0.19
330  #b576af   0.65    0.11  #e900e2   0.65    0.30
```

At a chroma of 0.11 the six fit an sRGB screen. Asked for 0.30, each gives what the screen
has: `gamut_map` holds lightness and hue nearly still and lowers the chroma, so the pink
ends up more than twice as strong as the blue-green. `clip` cuts each channel off instead,
which is quicker and can turn the hue.

How strong a color can be depends on its lightness too. For a darker or a lighter set,
lower the chroma until `fits` is true for each hue.

A palette costs nothing you would notice, a photograph does: a conversion takes about a
microsecond, and a `gamut_map` about twenty when the color does not fit, on a 2.8 GHz
Haswell processor ([the numbers](README.md#benchmarks)). For colors known when you build,
the compiler can do it: the operations are `constexpr`, and `examples/color_panel.cpp` has
it finish the pixels of a scale for a panel with primaries of its own.

## Make a brand color readable as text

WCAG asks for a contrast of 4.5 between text and its background, and of 3 for large text
and the parts of a chart. `contrast`, from `<vtr/color/contrast.hpp>`, gives the ratio of
two colors. Here the colors are plain numbers, `0xrrggbb`, which `decode<b8g8r8x8, srgb>`
turns into colors and `encode<b8g8r8x8>` back.

<!-- example: examples/color_text.cpp#contrast -->
```cpp
// The contrast of two hex colors, from 1 (no difference) to 21 (black on white).
double ratio(unsigned one, unsigned other) {
  return contrast(decode<b8g8r8x8, srgb>(one), decode<b8g8r8x8, srgb>(other));
}
```

When a color fails, move its lightness and leave its hue alone. The test is on the hex,
because rounding to it can cost a few hundredths.

<!-- example: examples/color_text.cpp#readable -->
```cpp
// The same hue, darker on a light background and lighter on a dark one, until its hex has
// the contrast. When no shade has it, the result is black or white.
unsigned readable(unsigned text, unsigned background, double wanted) {
  const bool dark = ratio(0xffffff, background) > ratio(0x000000, background);
  const float step = dark ? 0.005f : -0.005f;
  auto shade = convert<oklch>(decode<b8g8r8x8, srgb>(text));
  while (ratio(text, background) < wanted && (dark ? shade[0] < 1 : shade[0] > 0)) {
    shade[0] += step; // lightness
    text = encode<b8g8r8x8>(gamut_map<srgb>(shade));
  }
  return text;
}
```

<!-- output: examples/color_text.out -->
```text
on #ffffff
  #767676  4.54   #767676  4.54
  #ffb300  1.79   #a26a00  4.57
  #1e88e5  3.68   #0078d4  4.53
  #c2185b  5.87   #c2185b  5.87
on #202020
  #767676  3.59   #888888  4.60
  #ffb300  9.08   #ffb300  9.08
  #1e88e5  4.43   #208ae7  4.54
  #c2185b  2.77   #ed4a7e  4.56
648 more: 0 below 4.5
```

On white the amber becomes a brown, and on the dark page it stays as it was. The last line
tries 648 more pairs of a color and a background.

`simulate(color, vision::deutan)`, from `<vtr/color/vision.hpp>`, gives a color as someone
without green cones sees it: two colors that meet there want a label too. For a whole page
or a display, with a light and a dark mode, [`theme`](../theme/USAGE.md) derives the
colors from one and checks all of this when the program compiles.

## When it goes wrong

Converting, mixing and fitting a color cannot fail. (Encoding a row of pixels can: it
returns false when the output is too short.) A mistake with spaces does not compile. For
`convert` the message says what to write; for `mix`, `encode` and the others it is a "no
matching function", and means that the two colors are in different spaces, or that this
one is not RGB: `convert` first.

The mistake you are likely to meet is in Lab. Print software measures it under paper's
white (D50), screens use another (D65), and going from one to the other is an estimate
that you name.

<!-- example: examples/color_lab.cpp#adapt -->
```cpp
const auto screen = convert<lab<d65>>(red);
const auto print = convert<lab<d50>>(red, bradford{}); // without bradford{}: does not compile
```

<!-- output: examples/color_lab.out -->
```text
D65  L 53.2  a 80.1  b 67.2
D50  L 54.3  a 80.8  b 69.9
```

What stays yours to check is range. `convert` keeps the values it gets, outside 0 to 1
too, and `encode` cuts off what does not fit the pixel, which can turn a hue. Call
`gamut_map` first when a color may be outside.

## Testing your program

There is nothing to simulate: compare with the hex you expect. The last digits of a
`color<srgb, double>` can depend on the machine when the compiler joins multiplications
and additions, as GCC does by default where the processor can. Compile with
`-ffp-contract=off`, as vtr's own tests do, or compare with a tolerance. `delta_e_2000` on
two Lab colors says whether a difference can be seen (below 1, hardly).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The color science is ready to rely on: the spaces are checked against an independent
reference. Greys need care in a blend, and it is slow for photographs.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `decode<b8g8r8x8, srgb>(one)` breaks 2: a color kept as `0xrrggbb` has to be named after
  a framebuffer layout that starts with blue. Wanted: `from_hex(one)`.
- `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: rounding leaves white
  and the greys with a trace of color and a hue of 90, so a blend with one takes a
  detour. Wanted: nothing; the line should not be needed.
- `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: the blend that people
  want takes three calls, the one they regret takes one. Wanted:
  `mix<oklch>(blue, yellow, t)`.
- `shade[0] += step; // lightness` breaks 2: a coordinate has a number, not a name.
  Wanted: `shade.lightness += step`.
- "wants lookup tables for 8- and 10-bit inputs, which the library does not build yet"
  breaks 4: a megapixel takes a second to convert, and some twenty through `gamut_map` if
  none of its colors fit. Wanted: a table that the library builds for a pixel format.
