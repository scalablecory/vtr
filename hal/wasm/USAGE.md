# wasm: your C++ on a web page

You have a calculation in C++ that is right, and you want it on a web page: a color
picker, a file viewer, a simulator that a colleague opens with a link. Writing it again in
JavaScript gives you two versions that disagree one day. With this component the page runs
the C++ itself, as a WebAssembly module of a few kilobytes, and nothing has to be
installed but Clang. If you need files, threads or a whole C library in the browser, take
Emscripten.

## A first program

A module that greets whom the page names:

<!-- example: examples/greeting.cpp -->
```cpp
// A module that greets whom the page names. The page is greeting.html.
#include <cstddef>
#include <string_view>
#include <vtr/wasm/module.hpp>

constinit vtr::wasm::text_buffer<256> shared;
VTR_WASM_TEXT(shared)

VTR_WASM_EXPORT(greet) unsigned greet(unsigned length) {
  constexpr std::string_view hello = "Hello, ";
  const std::string_view name = shared.received(length);
  char out[64];
  if (name.empty() || hello.size() + name.size() + 1 > sizeof out)
    return shared.answer("Hello, whoever you are.");
  std::size_t at = hello.copy(out, hello.size());
  at += name.copy(out + at, name.size());
  out[at++] = '.';
  return shared.answer({out, at});
}
```

The page, which asks it at each key:

<!-- example: examples/greeting.html -->
```html
<!DOCTYPE html>
<html lang="en">
<meta charset="utf-8">
<title>A greeting from C++</title>
<label>Your name <input id="name" value="Ada" maxlength="40"></label>
<p id="said" role="status"></p>
<script type="module">
import { Module } from "./module.js";

const greeter = await Module.load("./wasm_greeting.wasm");
const name = document.getElementById("name"), said = document.getElementById("said");
name.oninput = () => { said.textContent = greeter.ask("greet", name.value); };
name.oninput();
</script>
</html>
```

What it says for "Zoë", for no name, and for a name that is too long:

<!-- output: examples/greeting.out -->
```text
Hello, Zoë.
Hello, whoever you are.
Hello, whoever you are.
```

The page writes text into `shared` and passes its length, and `greet` returns the length
of its answer; `ask` does the page's half of that, and `tell` is for a function that takes
a text and answers with a number. The module has about 1 KB. Make it with
`vtr_wasm_module` (in `cmake/vtr-wasm.cmake`) on the preset `wasm`, and put it beside the
page and `page/module.js`. Any server of plain files will do, but the page needs one: a
browser does not load a module from a file that you double-clicked.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Draw a picture

A list of numbers, a picture or a sound does not need the text buffer. The function fills
an array of its own and returns where it is:

<!-- example: examples/moon.cpp#draw -->
```cpp
constexpr int side = 128;
constinit std::uint8_t pixels[side * side * 4]; // red, green, blue, opacity

// The light comes from (light_x, 0, light_z), a direction of length 1.
VTR_WASM_EXPORT(draw_moon)
const std::uint8_t* draw_moon(double light_x, double light_z) {
  std::uint8_t* out = pixels;
  for (int row = 0; row < side; ++row)
    for (int column = 0; column < side; ++column) {
      const double x = (column + 0.5) * 2 / side - 1, y = (row + 0.5) * 2 / side - 1;
      const double depth = 1 - x * x - y * y; // below 0: beside the moon
      const double lit = depth < 0 ? 0 : x * light_x + vtr::fmath::sqrt(depth) * light_z;
      const auto gray = static_cast<std::uint8_t>(20 + 235 * std::clamp(lit, 0.0, 1.0));
      out = std::fill_n(out, 3, gray);
      *out++ = depth < 0 ? 0 : 255;
    }
  return pixels;
}
```

The page passes the numbers to `call`, and `bytes` copies the array out:

<!-- example: examples/moon.html -->
```html
<!DOCTYPE html>
<html lang="en">
<meta charset="utf-8">
<title>A moon from C++</title>
<label>Days since new moon <input id="day" type="range" max="29" value="11"></label>
<canvas id="sky" width="128" height="128" role="img" aria-label="The moon"></canvas>
<script type="module">
import { Module } from "./module.js";

const moon = await Module.load("./wasm_moon.wasm");
const day = document.getElementById("day");
const sky = document.getElementById("sky").getContext("2d");
day.oninput = () => {
  const angle = (day.value / 29) * 2 * Math.PI;
  const at = moon.call("draw_moon", Math.sin(angle), -Math.cos(angle));
  sky.putImageData(new ImageData(moon.bytes(at, 128 * 128 * 4), 128), 0, 0);
};
day.oninput();
document.body.dataset.ready = "";
</script>
</html>
```

A pointer is a number for the page. How long the array is, both sides have to know.

It works the other way round, too. For a file that is too large for the module's memory,
declare a function with `VTR_WASM_IMPORT(read)` and pass yours to
`Module.load(url, { read })`: the module calls it for each piece, and it writes the bytes
into `module.view(at, length)`. It has to answer at once, so it cannot `await`; in a
worker the browser's `FileReaderSync` reads that way.

## When it goes wrong

- **The C++ panics,** on a failed `VTR_ASSERT` for instance. The call on the page throws
  `ModuleStopped`, whose message has the panic's text, file and line. The module takes no
  more calls, since what it holds may be half changed: load it again.
- **A function calls itself without end.** The stack is full after 512 KiB, and the call
  throws `ModuleStopped`, too. It does not write over your data.
- **The text is longer than the buffer.** `ask` throws `RangeError` and the module is as
  it was. Give `text_buffer` a larger size, or the field on your page a limit.
- **The C++ throws an exception.** Then there is no module: the linker stops, and names a
  function that begins with `this_module_throws_or_catches`. Exceptions do not work here
  yet.

A long calculation holds the page still while it runs. Split it, or start the module in a
worker.

## Testing your program

On a computer `VTR_WASM_EXPORT` makes an ordinary function. This program, linked with
`greeting.cpp`, calls it as the page does, under your debugger and sanitizers, and prints
the three lines above:

<!-- example: examples/greeting_native.cpp -->
```cpp
// greeting.cpp without a browser: a program that calls greet() as the page does.
#include <cstdio>
#include <string>
#include <string_view>

extern "C" {
char* text_at();
unsigned text_size();
unsigned greet(unsigned length);
}

int main() {
  for (const std::string& name : {std::string("Zoë"), std::string(), std::string(65, 'x')}) {
    const auto length = name.copy(text_at(), text_size());
    const std::string_view said{text_at(), greet(static_cast<unsigned>(length))};
    std::printf("%.*s\n", static_cast<int>(said.size()), said.data());
  }
}
```

For the page itself there is `vtr_browser_test`: it opens a page of yours in a browser
that shows no window, and compares what the page reports with a file.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Good for calculations: numbers and text in, numbers and text out. The colors that `theme`
gives in a browser are the ones that it gives natively, to the bit.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Exceptions: a module that throws or catches does not link" breaks 4: code that
  throws cannot be on a page. Wanted: an exception that the C++ catches, and one that it
  does not catch as an error of the page.
- `const std::string_view name = shared.received(length);` breaks 1: a length goes in and
  a length comes out, where the function is about text. Wanted: `greet` takes a
  `std::string_view` and returns one.
