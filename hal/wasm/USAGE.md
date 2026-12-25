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
of its answer; `ask` does the page's half of that. The module has about 1 KB. Make it with
`vtr_wasm_module` (in `cmake/vtr-wasm.cmake`) on the preset `wasm`, and put it beside the
page and `page/module.js`. Any server of plain files will do, but the page needs one: a
browser does not load a module from a file that you double-clicked.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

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

On a computer `VTR_WASM_EXPORT` makes an ordinary function, so a test of yours can call
`greet` as the page does, with your debugger and sanitizers. For the page itself there is
`vtr_browser_test`: it opens a page of yours in a browser that shows no window, and
compares what the page reports with a file. The output above is checked that way.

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
