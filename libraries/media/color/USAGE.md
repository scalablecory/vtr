# color: colors that blend, match and read well

Blend blue into yellow channel by channel and the middle is grey. Do it in Oklch, a space
built around how people see, and the middle is a clean turquoise. This library makes the
second as easy to write as the first: every color carries its space in its type, and one
word converts between them.

## A first program

The same blend, both ways.

<!-- example: examples/color_first.cpp -->
```cpp
// Blends blue into yellow twice: channel by channel, and the way an eye would.
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

int main() {
  const color<srgb> blue{0, 0, 1}, yellow{1, 1, 0};

  std::puts("sRGB      Oklch");
  for (const double t : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    const auto flat = mix(blue, yellow, t);
    const auto vivid = mix(convert<oklch>(blue), convert<oklch>(yellow), t);
    std::printf("#%06x   #%06x\n", encode<b8g8r8x8>(flat),
                encode<b8g8r8x8>(gamut_map<srgb>(vivid)));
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

The left column goes through `#808080`; the right one goes round the color wheel and
stays bright. The only difference is the space the two ends were in when `mix` met them.
`gamut_map` brings a color the screen cannot show back to the nearest one it can, and
`encode<b8g8r8x8>` gives the number that prints as hex. That header is the whole library;
link `vtr::color`.

## Make the tints of a brand color

A button, its hover, its background: one color on its way to white. The hex comes in
through `decode`. White has no hue, and has to be told so, or the pink passes through
peach on the way.

<!-- example: examples/color_tints.cpp#tints -->
```cpp
const auto brand = convert<oklch>(decode<b8g8r8x8, srgb>(hex));
auto white = convert<oklch>(color<srgb>{1, 1, 1});
white[2] = std::numeric_limits<float>::quiet_NaN(); // white has no hue: keep the brand's
for (const double t : {0.0, 0.2, 0.4, 0.6, 0.8})
  std::printf(" #%06x", encode<b8g8r8x8>(gamut_map<srgb>(mix(brand, white, t))));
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

## Give a chart six colors that look equally strong

In Oklch you choose lightness, strength and hue separately, so six colors of one weight
are six hues. Some will be stronger than the screen can show, and what you do about those
matters.

<!-- example: examples/color_chart.cpp#fit -->
```cpp
const color<oklch> wanted{0.65f, 0.3f, hue}; // lightness, chroma, hue in degrees
const auto cut = clip(convert<srgb>(wanted));
const auto dulled = gamut_map<srgb>(wanted);
```

<!-- output: examples/color_chart.out -->
```text
wanted        cut off               dulled
0.65 hue  30  #ff0000 0.63 hue  29  #ff1300 0.63 hue  30
0.65 hue  90  #d57700 0.66 hue  60  #b38900 0.65 hue  87
0.65 hue 150  #00ba00 0.68 hue 142  #00b03f 0.66 hue 147
0.65 hue 210  #00b3f2 0.72 hue 233  #00a4bb 0.66 hue 213
0.65 hue 270  #526bff 0.59 hue 271  #6080ff 0.64 hue 270
0.65 hue 330  #e900e2 0.65 hue 330  #e900e2 0.65 hue 330
```

Look at hue 90. Cutting the channels off turns the yellow into an orange, 30 degrees
away; `gamut_map` keeps it a yellow and gives up strength instead. The two are different
functions with different names, and neither ever happens behind your back: `convert` keeps
the values it gets, outside 0 to 1 too, and `in_gamut` tells you when they are.

## Make a brand color readable as text

WCAG asks for a contrast of 4.5 between text and its background. The ratio needs each
color's luminance, which is the `Y` of its XYZ value.

<!-- example: examples/color_text.cpp#contrast -->
```cpp
// WCAG 2's contrast ratio, from 1 (no difference) to 21 (black on white).
double contrast(color<srgb> a, color<srgb> b) {
  const double ya = convert<xyz<d65>>(a)[1], yb = convert<xyz<d65>>(b)[1];
  return (std::max(ya, yb) + 0.05) / (std::min(ya, yb) + 0.05);
}
```

When a color fails, darken it and leave its hue alone.

<!-- example: examples/color_text.cpp#readable -->
```cpp
// The same hue, darkened until it reaches `wanted` on `background`.
color<srgb> readable(color<srgb> text, color<srgb> background, double wanted) {
  auto shade = convert<oklch>(text);
  while (contrast(text, background) < wanted && shade[0] > 0) {
    shade[0] -= 0.005f; // lightness
    text = gamut_map<srgb>(shade);
  }
  return text;
}
```

<!-- output: examples/color_text.out -->
```text
brand    on white   text      on white
#767676   4.54      #767676    4.54
#ffb300   1.79      #a26a00    4.57
#00bcd4   2.30      #008297    4.53
#ff5722   3.16      #de3500    4.55
```

`#767676` is the lightest grey that passes on white, and it comes back unchanged. The
amber becomes a brown that is recognizably the same color.

## Drive your own panel, with no color math at run time

A display with primaries of its own is a struct with the numbers from its data sheet, and
from then on a space like any other.

<!-- example: examples/color_panel.cpp#panel -->
```cpp
// From the panel's data sheet.
struct panel_definition {
  static constexpr chromaticity red{0.62, 0.34}, green{0.32, 0.58}, blue{0.155, 0.07};
  using white = d65;
  using transfer = gamma_transfer<2.2>;
};
using panel = rgb<panel_definition>;
```

Everything here is `constexpr`, so a fixed scale can be finished pixels in the image: no
heap, no math library, no floating point on the device. `r5g6b5` is one of the pixel
formats that come with the library; a format of your own is a line too.

<!-- example: examples/color_panel.cpp#scale -->
```cpp
constexpr auto heat = [] {
  const color<oklab> cold = convert<oklab>(color<srgb>{0.1f, 0.2f, 0.6f});
  const color<oklab> hot = convert<oklab>(color<srgb>{1, 0.8f, 0.3f});
  std::array<std::uint16_t, 8> pixels{};
  for (unsigned i = 0; i < pixels.size(); ++i)
    pixels[i] = encode<r5g6b5>(gamut_map<panel>(mix(cold, hot, i / 7.0)));
  return pixels;
}();
```

<!-- output: examples/color_panel.out -->
```text
 11b3 3292 5332 73d1 9490 b50f ddad fe49
```

For colors that change at run time, count on about a microsecond a conversion and twenty
for a `gamut_map`: fine for a palette, slow for a photograph. The library computes, it has
no lookup tables ([README](README.md#benchmarks)).

## When it goes wrong

Nothing here throws or returns an error. A mistake with spaces does not compile, and says
what to write. The one you are likely to meet is Lab: print software measures it under
paper's white (D50), screens use another (D65), and going from one to the other is an
estimate that you name.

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

What stays yours to check is range. `encode` cuts off what does not fit the pixel, so call
`gamut_map` (or `clip`) first when a color may be outside.

## Testing your program

There is nothing to simulate: a conversion gives the same digits on every machine, so
compare with the values you expect. Convert `color<srgb, double>` rather than the default
`float` when the last digits matter, and use `delta_e_2000` on two Lab colors to ask
whether a difference can be seen (below 1, hardly).

## Where it stands

Grade: **informed demo**.

The color science is ready to rely on: every space and formula is checked against an
independent reference. The ends of a program, where colors come in as hex and leave as
hex, are not as good as the middle.

- `encode<b8g8r8x8>(flat)` breaks 2: `#rrggbb` is what comes out, yet the line names a
  framebuffer layout that starts with blue. Wanted: `to_hex(flat)`, and `0x1f78b5_srgb`
  on the way in.
- `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: rounding leaves white
  and every grey with a trace of color and a hue of 90, so a blend with one takes a
  detour. Wanted: nothing; the line should not be needed.
- `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: the blend that people
  want takes three calls, the one they regret takes one. Wanted:
  `mix<oklch>(blue, yellow, t)`.
- `(std::max(ya, yb) + 0.05) / (std::min(ya, yb) + 0.05)` breaks 4: the first question
  about two colors on a page has to be written out by hand. Wanted: `contrast(a, b)`.
- `shade[0] -= 0.005f; // lightness` breaks 2: a coordinate has a number, not a name.
  Wanted: `shade.lightness -= 0.005f`.
