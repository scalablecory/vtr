# text-grid: a screen of text where there is only a screen

A board with a display and no operating system has no console: there is memory, and what
you put there lights up. Give this library that memory and you have a status line, a
coloured log that scrolls under it, and a font.

![A screen with a blue status line of a greenhouse, log lines in green, yellow and white
on red, and a small table](examples/grid_picture.svg)

## A first program

The same screen, on your desk: the memory is a `std::vector`, and the program saves it as
an image.

<!-- example: examples/grid_first.cpp -->
```cpp
// Draws a screen of text into plain memory, and saves it as a picture: screen.ppm.
#include <cstdio>
#include <vector>
#include <vtr/text_grid/grid.hpp>

using namespace vtr::text_grid;

int main() {
  // A screen: 480 by 160 pixels, a byte each for red, green and blue.
  const int width = 480, height = 160;
  std::vector<std::byte> pixels(width * height * 3);
  const framebuffer_view view{
      pixels.data(), width, height, width, {0x0000ff, 0x00ff00, 0xff0000, 3}};

  std::vector<cell> cells(cells_needed(view)); // 60 by 10 characters
  grid screen(view, cells);

  screen.status(" greenhouse  21.4 °C  up 3 days", {color::bright_white, color::blue});
  screen.write("06:00 ", {color::bright_black});
  screen.write("vents open to 40 %\n", {});
  screen.write("06:12 ", {color::bright_black});
  screen.write("pump 2 started\n", {color::bright_green});
  screen.write("06:13 ", {color::bright_black});
  screen.write("pump 2 draws 9.1 A, twice as much as yesterday: is the filter clogged?\n",
               {color::bright_yellow});
  screen.write("06:14 ", {color::bright_black});
  screen.write(" pump 2 stopped ", {color::bright_white, color::red});
  screen.write("\n┌─ today ──────┬──────────────┐\n", {color::cyan});
  screen.write("│ water 41 l ↑ │ sun 0.2 h  ↓ │\n", {color::cyan});
  screen.write("└──────────────┴──────────────┘\n", {color::cyan});
  screen.paint();

  std::FILE* file = std::fopen("screen.ppm", "wb");
  if (!file)
    return 1;
  std::fprintf(file, "P6 %d %d 255\n", width, height);
  const auto written = std::fwrite(pixels.data(), 1, pixels.size(), file);
  if (std::fclose(file) != 0 || written != pixels.size())
    return 1;
  std::printf("screen.ppm: %u by %u characters\n", screen.layout().columns, screen.layout().rows);
}
```

<!-- output: examples/grid_first.out -->
```text
screen.ppm: 60 by 10 characters
```

`framebuffer_view` says where the pixels are, the width, the height, how many pixels there
are from one line to the next, and where in a pixel red, green and blue are. The two usual
kinds have names: `rgbx_8888` and `bgrx_8888`. On a UEFI machine `hal/uefi` finds all that
for you.

A character is 8 pixels wide and 16 high. The first row is the status line, the others are
the log. Each `write` continues the line of the one before, until a `\n`; a long line
wraps, and when the screen is full the log scrolls. `{}` is light grey on black. Nothing
shows until `paint`, which draws from the first row that has changed to the last. A large
screen gets larger letters: twice the size from 2560 by 1440.

Pixels and cells are yours and must outlive the grid, which allocates nothing. Link
`vtr::text-grid`. (`examples/grid_picture.cpp` draws the picture from the same pixels.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Drive a small display on a slow wire

Many small displays take 16 bits a pixel, and their wire is the slow part. The masks say
where the colours are:

<!-- example: examples/grid_lcd.cpp#format -->
```cpp
// 320 by 240 pixels: 5 bits of red, 6 of green, 5 of blue.
constexpr tg::pixel_format rgb_565{0xf800, 0x07e0, 0x001f, 2};
constexpr std::uint32_t width = 320, height = 240, line_bytes = width * 2;
std::vector<std::byte> pixels(height * line_bytes);
const tg::framebuffer_view view{pixels.data(), width, height, width, rgb_565};
```

`paint` writes to memory only, so sending is your part. The grid does not say which rows
it drew, so keep a copy of what you sent, compare a row of text at a time, and send what
differs. `display.send` stands for your driver:

<!-- example: examples/grid_lcd.cpp#send -->
```cpp
wire display;
std::vector<std::byte> shown(pixels.size()); // what the display has now
const auto update = [&] {
  screen.paint();
  for (std::uint32_t line = 0; line < height; line += 16) { // a row of text is 16 lines high
    const auto count = std::min(16u, height - line) * line_bytes;
    const auto now = std::span(pixels).subspan(line * line_bytes, count);
    const auto old = std::span(shown).subspan(line * line_bytes, count);
    if (!std::ranges::equal(now, old)) {
      display.send(line, now);
      std::ranges::copy(now, old.begin());
    }
  }
};
```

<!-- output: examples/grid_lcd.out -->
```text
the first time     153600 bytes
a new temperature   10240 bytes
a new line          10240 bytes
nothing new             0 bytes
```

Once the log is full, each new line moves all the others up, and then nearly the whole
screen is sent. Lines left over below the last row, as on a display of 135 lines, are sent
once, for they stay black. If the display wants
the high byte of a pixel first, as most of them do, swap each pair of bytes on the way.

## Show your program's log

If you use [`log`](../../core/log/README.md) and an
[`executor`](../../io/executor/README.md), `<vtr/text_grid/log_sink.hpp>` makes the
screen one more place for the log to go. A task paints it, at most 20 times a second:

<!-- example: examples/grid_log.cpp#task -->
```cpp
tg::log_sink sink(screen, {});
using to_screen = log::sinks<tg::log_sink&>;
log::logger<log::config, to_screen> logger{vtr::time::clock_ref(clock), to_screen(sink)};
uptime status;
vtr::io::cancel_source stop;
executor.spawn(tg::paint(sink, executor, status, stop.token()), "paint");
```

`status` is asked once a second for the top line:

<!-- example: examples/grid_log.cpp#status -->
```cpp
struct uptime {
  void refresh(tg::log_sink& screen, vtr::time::instant now) noexcept {
    char text[40];
    std::snprintf(text, sizeof text, " oven  up %d s", int(now.ns / 1'000'000'000));
    screen.status(text);
  }
};
```

From then on, log as always. `drain_some` hands what was logged to the screen; a program
that uses `log` calls it already:

<!-- example: examples/grid_log.cpp#log -->
```cpp
logger.info<log::cat::app, "heating to {degrees} C">(220);
logger.warning<log::cat::app, "the door is open">();
logger.drain_some(8);
```

What the screen then shows, and how often it was painted when the program logged a line
each millisecond:

<!-- output: examples/grid_log.out -->
```text
 oven  up 2 s
+2.100 I app  heating to 220 C
+2.100 W app  the door is open
1000 lines in a second: painted 20 times
```

The call of `paint` allocates one coroutine frame, and nothing after it does.
`stop.request_cancel()` ends the task; keep the executor running until it has ended.

## When it goes wrong

A grid needs 8 by 2 characters, the status line included, and as many cells as
`cells_needed` says. The constructor throws `vtr::invalid_argument` otherwise. The other
calls return no error and throw nothing:

<!-- example: examples/grid_refused.cpp#screens -->
```cpp
const auto try_screen = [&](std::uint32_t width, std::uint32_t height) {
  const tg::framebuffer_view view{pixels.data(), width, height, width, tg::bgrx_8888};
  try {
    tg::grid screen(view, cells); // room for 100 characters
    std::printf("%u by %u: fine\n", width, height);
  } catch (const vtr::invalid_argument& e) {
    std::printf("%u by %u: %s\n", width, height, e.what());
  }
};
try_screen(160, 80);
try_screen(40, 40);
try_screen(640, 480);
```

The font has 117 characters: ASCII, `° ± × µ · …`, arrows and lines for boxes. For any
other you see a question mark in a diamond, and the same for text that is not UTF-8:

<!-- example: examples/grid_refused.cpp#text -->
```cpp
screen.write("Zürich 21 °C ✓", {});
std::printf("%d characters are not in the font\n", int(screen.stats().replaced));
```

<!-- output: examples/grid_refused.out -->
```text
160 by 80: fine
40 by 40: text_grid: the framebuffer holds too few cells for a grid
640 by 480: text_grid: fewer cells of storage than the grid needs
2 characters are not in the font
```

If red shows as blue, use the other format. If the letters lean over or fall into stripes,
the fourth number of the view is wrong: the display has more pixels in memory from one
line to the next than it shows.

## Testing your program

You need no display: give the grid a vector, as here, and read the screen back.

<!-- example: examples/grid_log.cpp#text -->
```cpp
// A row of the screen as plain text. Row 0 is the status line.
std::string row_text(const tg::grid& screen, unsigned row) {
  std::string text;
  for (unsigned column = 0; column < screen.layout().columns; ++column) {
    const char32_t c = tg::font_8x16::code_points[screen.at(row, column).glyph];
    text += c < 128 ? char(c) : '?'; // enough to look for words
  }
  return text.substr(0, text.find_last_not_of(' ') + 1);
}
```

The rows of the log above were printed with it. Test the longest line that you write, and
the longest status: what is wider than the screen is cut off there, not wrapped. For the
looks, save the pixels as the first program does, look at them once, and compare from then
on.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It turns bare memory into a screen that one likes to read. It writes a
log and a status line, and nothing in between: no text at a place, no second font.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "glyphs beyond the font" breaks 4: no ä, é, ß or €, so most languages are left out.
  Wanted: Latin-1 at least, as an option, and a font of your own.
- "Cursor movement, escape sequences" breaks 4: a value in the log cannot be changed
  later, only logged again. Wanted: `screen.put(3, 10, "21.4 °C", {});` in rows kept free
  of the log.
- `if (!std::ranges::equal(now, old)) {` breaks 5: the grid does not say what it drew, so
  a second copy of the picture to find out. Wanted:
  `for (const auto rows : screen.paint()) display.send(rows);`.
- `const char32_t c = tg::font_8x16::code_points[screen.at(row, column).glyph];` breaks 2:
  a program's own test looks up numbers in the font. Wanted: `screen.text(row)`.
- `const framebuffer_view view{` breaks 2: five values in a row, of which three are
  numbers of pixels. Wanted:
  `framebuffer_view view(pixels, {.width = 480, .height = 160}, rgb_888);`, which would
  also check the size of `pixels`.
- `log::logger<log::config, to_screen> logger{vtr::time::clock_ref(clock), to_screen(sink)};`
  breaks 1: the sink's type is written three times. Wanted:
  `auto logger = log::to(clock, sink);`.
