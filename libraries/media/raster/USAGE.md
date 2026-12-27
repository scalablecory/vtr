# raster: smooth lines and areas on any pixels

You have some measured values, a screen or a picture of plain pixels, and no graphics
library: a thermostat's display, a chart that a server writes into a file, a canvas in a
browser. A line drawn pixel by pixel looks like a staircase. This library takes a few
places, puts a smooth curve through them, and tells you how much of each pixel the line
covers. The colors, the pixels and the memory stay yours. For round boxes, rings and text,
take [`canvas`](../canvas/README.md), which goes well with it; where a browser or a
desktop draws for you, let it.

![A small display: the temperature as a curve, a dashed line for the wanted one, and a
gauge](examples/raster_display.svg)

## A first program

A day's temperatures as a line in the terminal. A character is a pixel here.

<!-- example: examples/raster_first.cpp -->
```cpp
// A day's temperatures as a smooth line in the terminal: a character is a pixel, and the darker
// the more of it the line covers.
#include <cstddef>
#include <cstdio>
#include <vtr/raster/sweep.hpp>

namespace raster = vtr::raster;

int main() {
  // One every four hours: how far across, and how far down from the top.
  constexpr raster::place day[] = {{2, 11}, {13, 13}, {25, 11}, {36, 4},
                                   {47, 2}, {59, 7},  {70, 10}};

  static std::byte memory[8192];
  raster::shape line(72, 15, memory);
  line.stroke(day, 1.6f, raster::ends::round);

  float shares[15][72] = {};
  if (!raster::each_pixel(line, [&](int x, int y, float share) { shares[y][x] = share; }))
    return 1; // more memory is needed: line.bytes()

  constexpr const char* shades[] = {" ", "░", "▒", "▓", "█"};
  for (const auto& row : shares) {
    int end = 72; // no spaces after the line
    while (end > 0 && row[end - 1] < 0.125f)
      --end;
    for (int x = 0; x < end; ++x)
      std::printf("%s", shades[static_cast<int>(row[x] * 4 + 0.5f)]);
    std::puts("");
  }
  std::puts("  midnight   4         8          noon       4           8     midnight");
}
```

<!-- output: examples/raster_first.out -->
```text

                                        ░▒▓▓██▓▓▒░
                                     ▒▓████▓▓▓▓███▓▒
                                  ░▓███▒░       ░▒███▒
                                 ▒██▓░             ░▓██▒
                               ░▓█▓░                 ░▓██▒
                              ▒██░                     ░▓██▓░
                             ▓█▓                         ░▓███▓▒
                           ░██▒                             ░▓███▓▒░░
                         ░▓██░                                 ░▒▓████▒
 ▒▓░                   ░▓██▒                                       ░▒▓▒
 ▒███▓▒░░         ░░▒▓███▓░
   ░▓██████▓▓▓▓███████▓░
      ░░▒▒▓▓▓▓▓▓▓▒▒░

  midnight   4         8          noon       4           8     midnight
```

Places are in pixels from the top left corner: the middle of the first pixel is at
`{0.5, 0.5}`. `each_pixel` calls you once for each pixel that the line touches, with its
share from above 0 to 1. Link `vtr::raster`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## A chart and a gauge on a small display

The picture above is 160 x 120 pixels in memory, drawn as a program without an operating
system would draw it: nothing is allocated. Its pixels are a `canvas::surface`, whose
`cover` mixes two colors as light is mixed. That is what makes the edge look smooth; to
mix the numbers of the colors makes thin bright lines on black look thin and rough.

<!-- example: examples/raster_display.cpp#paint -->
```cpp
// Lays a shape's color on the display, and empties the shape for the next one.
bool paint(canvas::surface& on, raster::shape& of, canvas::color ink, float strength = 1) {
  const bool drawn = raster::each_pixel(of, [&](int x, int y, float share) {
    canvas::cover(on, x, y, ink, static_cast<unsigned>(share * strength * 255 + 0.5f));
  });
  of.clear();
  return drawn;
}
```

The chart is an area, a dashed line, the curve itself, and a dot for the last value. An
area lies between two curves; here the lower one is a straight line. What one shape covers
twice counts once, so shapes of another color come one after the other through the same
memory.

<!-- example: examples/raster_display.cpp#chart -->
```cpp
// Room for shapes of up to 400 edges, fixed when the program is built.
static std::byte memory[raster::bytes_for(width, height, 400)];
raster::shape shape(width, height, memory);
bool drawn = true;

// The room's temperature every half an hour, 18 to 23 degrees: 11 pixels for each.
constexpr float degrees[] = {18.4f, 18.2f, 18.3f, 19.2f, 20.6f, 21.6f, 21.9f,
                             21.5f, 20.9f, 20.8f, 21.2f, 21.6f, 21.4f};
std::array<raster::place, std::size(degrees)> room;
const auto down = [](float degree) { return 114 - 11 * (degree - 18); };
for (std::size_t i = 0; i < room.size(); ++i)
  room[i] = {6 + 12 * static_cast<float>(i), down(degrees[i])};
const raster::place floor[] = {{6, 118}, {150, 118}};
shape.between(room, floor);
drawn &= paint(on, shape, warm, 0.25f);
const raster::place target[] = {{6, down(21)}, {150, down(21)}};
shape.stroke(target, 1, raster::ends::flat, {4, 3});
drawn &= paint(on, shape, wanted);
shape.stroke(room, 2.5f, raster::ends::round);
drawn &= paint(on, shape, warm);
shape.stroke(std::span(room).last(1), 7, raster::ends::round); // one place: a dot
drawn &= paint(on, shape, letters);
```

`width` and `height` are the display's, `ground`, `warm`, `wanted` and `letters` are
colors as `0xRRGGBB`. `bytes_for` gives the size of the memory when the program is built,
for the number of edges that you allow. A curve has at most two for every one and a half
pixels of its length, fewer where it is nearly straight, and some more in sharp turns and
round ends.

A gauge is a line whose places lie on a circle, which `arc` gives:

<!-- example: examples/raster_display.cpp#gauge -->
```cpp
// The valve is open to 40 %. The gauge goes three quarters around.
constexpr raster::place middle{128, 28};
shape.stroke(arc(middle, 19, 0.625f, 0.75f), 5, raster::ends::round);
drawn &= paint(on, shape, faint);
shape.stroke(arc(middle, 19, 0.625f, 0.75f * 0.4f), 5, raster::ends::round);
drawn &= paint(on, shape, warm);
```

## A picture of as many values as come

When the number of values is known only at run time, draw twice. A shape without memory
only counts; `bytes` then says what the same needs. A value that is missing goes in as a
place that is no number, and leaves a gap in the line.

<!-- example: examples/raster_file.cpp#draw -->
```cpp
std::vector<int> draw(const std::vector<double>& readings, int width, int height) {
  std::vector<raster::place> places;
  for (const double each : readings)
    places.push_back({static_cast<float>(places.size()) * static_cast<float>(width) /
                          static_cast<float>(readings.size() - 1),
                      static_cast<float>(height * (0.5 - each / 500))});

  raster::shape line(width, height); // without memory it only counts
  line.stroke(places, 3, raster::ends::round);
  std::vector<std::byte> memory(line.bytes());
  line.use(width, height, memory);
  line.stroke(places, 3, raster::ends::round);

  std::vector<int> gray(static_cast<std::size_t>(width * height), 255);
  const bool drawn = raster::each_pixel(line, [&](int x, int y, float share) {
    // Half of white's light is the gray 186, not 128.
    const double light = 1 - static_cast<double>(share);
    gray[static_cast<std::size_t>(y * width + x)] =
        static_cast<int>(std::lround(255 * std::pow(light, 1 / 2.2)));
  });
  return drawn ? gray : std::vector<int>{};
}
```

The rest of `examples/raster_file.cpp` writes the grays into a file that most image
viewers open.

A picture that moves need not be drawn whole each time: `sweep` starts at any column, so
that a program draws only those that changed. The website's page of Contour does so while
its line moves.

## When it goes wrong

There is one failure, and it is a value: the shape has less memory than it needs.
`each_pixel` then returns false and calls you for no pixel, so that no half of a picture
looks like a whole one. `fits` says it before you draw, and `bytes` how much is needed. A
shape stays so until `clear`.

Input is never refused:

- A place that is NaN or infinite is a gap. One that is farther than 131072 pixels from
  the corner is drawn as that far.
- A width of 0, less, or NaN draws nothing, and so does a single place with flat ends.
  With round ends it is a dot.
- A picture's side below 0 or above 32768 is a mistake in the program, and panics.

Do limit how many places you take from somebody you do not know. A line that goes from
side to side of a picture 2000 times takes seconds to draw, where a chart's curve takes
less than a millisecond; with 250 places it is a quarter of a second in 1920 x 1080.
The memory is a limit too: when `bytes` says more than you want to give, don't draw.

A recording has hundreds of samples for each pixel. Don't draw them all as one line, which
takes minutes: find the highest and the lowest of each column, and draw `between` the two.

A curve goes through every place, and a little beyond the highest one where it turns:
leave room above. For the straight lines of a polygon, draw a stroke for each pair of
places.

## Testing your program

There is nothing to stand in for: the same places give the same shares on every machine
that vtr is tested on. Compare the pixels with a picture that you have looked at, as the
tests of the two pictures here do. When you want a rule and not a picture, add up the
shares: a line 100 pixels long and 3 wide covers 300.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It draws the curves on the project's website, and it has met every kind of place that a
fuzzer finds. It has not run on a real display.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- ` line.stroke(places, 3, raster::ends::round);` breaks 1: a program without a fixed size
  says what it draws twice, once to count. Wanted: a call that takes the drawing once and
  asks for the memory between.
- "corners (a curve is always smooth" breaks 3: a polygon is drawn side by side, and
  cannot be filled unless it is an area between two curves. Wanted: `shape.fill(corners)`.
