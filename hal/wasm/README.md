# wasm

Status: experimental (0.1.0). Decision 0238.

Names: target `vtr::wasm`, include `<vtr/wasm/...>`, namespace `vtr::wasm`.

What lies between C++ compiled to a WebAssembly module and the page that loads it: a mark
for the functions that the page calls, a buffer in which text crosses, the runtime that
the compiler expects, and the page's side in JavaScript. It is no binding generator and
gives C++ nothing of the browser: a page passes the module what it needs. How to use it:
[USAGE.md](USAGE.md).

- `VTR_WASM_EXPORT(name)`: a function that the page calls, with numbers.
- `VTR_WASM_IMPORT(name)`: a function of the page's that the module calls, one of those
  given to `Module.load`. It answers at once: the module cannot wait for the page.
- `view` in JavaScript: the module's memory, where such a function finds or puts bytes.
- `text_buffer`: UTF-8 both ways, through one buffer of a fixed size, which
  `VTR_WASM_TEXT` shows to the page.
- `Module.load`, `call`, `tell` and `ask` in JavaScript, without a tool that generates
  code.
- A panic becomes an error on the page, with its message, file and line.
- A module that throws does not link, and the linker says why.
- Nothing from outside the tree: Clang, `wasm-ld` and the machine's libstdc++ headers.

Entry points: `VTR_WASM_EXPORT` and `text_buffer` in `<vtr/wasm/module.hpp>`; `Module` in
`page/module.js`; `vtr_wasm_module` and `vtr_browser_test` in `cmake/vtr-wasm.cmake`.

Untrusted input: none parsed here; the module checks what `received` gives it.
Footprint gate: `wasm_footprint`.

## Files
- `include/vtr/wasm/module.hpp`: the mark for an export, and `text_buffer`.
- `include/vtr/wasm/detail/multiply.hpp`: the product of two 128-bit numbers.
- `src/runtime.cpp`: `_initialize`, the memory functions, `__multi3`, and the way out of a
  panic.
- `src/no_exceptions.cpp`: what a module that throws or catches fails to link with.
- `page/module.js`: loads a module, passes text, and turns a panic into a `ModuleStopped`.

## Ownership, cancellation, allocation
The module owns its memory, and `text_buffer` is an object in it. The page writes there
only between two calls, so a view that `received` gave is valid until the module answers
or returns. `ask` returns a string of the page's own, and `bytes` a copy.

Calls are plain function calls: one thread, no suspension, nothing to cancel. A long call
holds the page. Nothing here allocates, and there is no heap: a module that needs one
brings its page source.

### Errors
Nothing here throws. In C++:

- `received` panics for a length past the buffer, a fault of the page's code.
- `answer` panics for a text that does not fit, since a text cut off would look whole.

On the page:

- `Module.load` rejects when the file is not there or is no module.
- `call` throws `TypeError` for a name that the module does not export; `tell` and `ask`
  throw `RangeError` for a text that is longer than the buffer. The module is as it was.
- After a panic or a trap (the stack is full, a null function is called), the call throws
  `ModuleStopped`, and so does every later call, since what the module holds may be half
  changed. Load it anew.

## Limits and frames
The stack has 512 KiB and lies below the module's data, so one that is full traps
(`cmake/vtr-wasm.cmake`). `text_buffer` has the size that the program gives it, at most
2^31 - 1 bytes. The runtime has less than 1 KB of code. No coroutine frames.

## Known hazards
- **Bytes are the page's.** `received` gives what the page wrote. `ask` writes valid
  UTF-8; another caller may write anything.

## Not supported
- Exceptions: a module that throws or catches does not link, and the message names
  decision 0238, whose item 3 says how they would come.
- Threads, shared memory, a clock, storage, random numbers and drawing: the page has them.
- WASI, Node.js and other hosts than a page. `Module.load` needs `fetch`.
- Libraries beyond `core`, `wide`, `fmath`, `charconv`, `color` and `theme`: they may
  compile, but nothing here builds them for WebAssembly.

## Verification
`wasm_module_test` (3 cases, on hosts) checks the 128-bit product against the compiler's
and the text buffer at its limits. On the preset `wasm`, in a headless browser:
`wasm_probe_test` checks the runtime and `module.js` (constructors, memory functions, text
of every length, panics, a full stack, a missing file), and `wasm_greeting_test` and
`wasm_moon_test` use the examples' pages as a person does. `wasm_throws_refused` and
`wasm_catches_refused` check the linker's message. `wasm_answers_test` (`tests/wasm/`)
compares what `fmath`, `color`, `charconv` and `theme` answer in a browser with what they
answer natively, bit for bit. More in `tests/README.md`; mutations in
`tests/mutations.json`. The browser tests skip on a machine without Edge (under WSL) or
Playwright's Chromium.

## Benchmarks
`benchmarks/wasm_bench.cpp` (`wasm_bench`) runs on a host, not in a browser. First numbers
(2026-12-24, Ryzen 9 5950X, Clang 20.1.2, not under the machine lock, load average 8;
median of 5 runs): the product of two 128-bit numbers 2.1 ns; 65 bytes received and 64 of
them answered 5.0 ns.
