# 0238: WebAssembly in a browser

- Status: proposed
- Date: 2026-12-24
- Phase: 12o
- Governs: `CMakeLists.txt`, `cmake/`, `hal/wasm/`, `tools/browser/`, `tests/wasm/`

## Context
The theme studio (phase 12o) is a static page that runs `vtr::theme` in the browser, so
that the page and a compiler cannot disagree about a theme. That needs the libraries built
for WebAssembly, something between the module and the page, and a way to test both. The
phase asks for five answers: the target, exceptions, the host layer, the preset, and what
the page may load. Nothing may be installed, and the runtime has no third-party code.

## Alternatives
1. **Target:**
   - (a) `wasm32-unknown-unknown`, freestanding, as the images are: no system interface.
   - (b) WASI: files, clocks and arguments as imports. A browser has none of them, so the
     page would carry a shim for calls that nothing here makes.
   - (c) Emscripten: a libc, a libc++ and generated JavaScript; third-party code in the
     runtime, and an installation.
2. **Standard library headers:**
   - (a) The machine's libstdc++ 14 in freestanding mode, as x86-64 images use it. Its
     glibc part looks for `gnu/stubs-32.h`, which a 64-bit Ubuntu lacks; one empty file of
     that name on the include path is enough for what `theme` includes.
   - (b) libc++ for wasm32: a build of our own to maintain, for one program.
3. **Exceptions** (decision 0096 has them on in every build):
   - (a) WebAssembly's exception instructions, `-fwasm-exceptions`. The engine unwinds;
     the compiler calls a personality routine in each catch, through a small structure
     that it names. `cxxabi` has the tables' parser, the type matching and the pool of
     exceptions already; it needs another way to be asked.
   - (b) `-fno-exceptions`: a second dialect of every library, which 0096 refuses.
   - (c) Exceptions through JavaScript, as older engines needed: every call that may throw
     leaves the module.
4. **Getting text and colors across:**
   - (a) Exported functions that take numbers, and one buffer in the module's memory that
     each side reads and writes by offset and length.
   - (b) A generator of bindings for C++ types. One page with about ten calls does not pay
     for it.
5. **The test runner:**
   - (a) A headless browser that is already on the machine (Edge under WSL, Playwright's
     Chromium elsewhere). The studio runs there too.
   - (b) A JavaScript engine alone. None is installed, and it would not show the page.
   - (c) An interpreter of our own: a project, to test what no user runs.

## Decision
1(a), 2(a), 3(a), 4(a) and 5(a).

- **1. Target**: `wasm32-unknown-unknown`, freestanding, by `/usr/bin/clang++-20` and
  `/usr/bin/wasm-ld-20`. Only features that Chromium, Firefox and Safari ship; no threads,
  so no shared memory and no headers that a static server would have to send.
- **2. Headers**: libstdc++ in freestanding mode. The empty `gnu/stubs-32.h` is in the
  tree, beside the toolchain file.
- **3. Exceptions**: on, by `-fwasm-exceptions`. `cxxabi` serves them with a small part
  for WebAssembly in place of `unwind`, whose work the engine does. A module in which
  nothing throws does not carry it. This part is built last, by itself, since the studio
  throws nothing. Until it is there, a module that throws or catches does not link: it
  calls a function that nothing defines, whose name is the reason
  (`hal/wasm/src/no_exceptions.cpp`). The alternative, a stand-in that panics, would show
  the fault to whoever opens the page and not to whoever builds it.
- **4. Host layer**: `hal/wasm`, kind `machine`. It has the entry points that a module
  needs (`memcpy` and its like, as each board's runtime has them), the buffer that text
  crosses in, and one import: the function that gets a panic's message before the
  module stops. Time, storage and drawing stay with the page's JavaScript; the module gets
  them as arguments. A second program may need more, and adds it then.
- **5. Preset**: `wasm`, with a toolchain file, as every other target. `-ffp-contract=off`
  as everywhere, so the colors are those of the native library, bit for bit.
  `tests/wasm/answers.txt` holds what the libraries answer; the native program and the
  module in a browser are each compared with it. The alternative, a native build within
  the preset `wasm`, needs a second toolchain in one CMake build and shows no difference
  between two native compilers.
- **6. What a page loads**: its own files, by relative addresses. No request to another
  site, no storage, no cookie. It works from any static server; the content policy in the
  page says the same to the browser.
- **7. Tests**: a runner in `tools/browser/` serves the files on localhost, opens them in
  a headless browser with a profile of its own that it deletes, and reads the result. It
  ends what it started. Without a browser the test says SKIP and why; that is not a pass.
- **8. Not a new platform for everything**: only the libraries that a page uses are
  promised to build for it (`core`, `wide`, `fmath`, `charconv`, `color`, `theme`:
  `components.wasm` in `cmake/registry.json`). The executor, the network stack and the
  drivers are not.

## Consequences
- Whoever can build the tree on Ubuntu can build the page; there is nothing to fetch.
- The exceptions part is a third way into `cxxabi`, beside Itanium and the Arm EHABI, with
  its own tests in a browser. Its cost is there, though the studio itself throws nothing.
- A test in a browser takes a few seconds and depends on a program that the tree does not
  control. The checks of the library stay native; the browser test compares.
- `__int128` arithmetic (in `wide`, which the module links) calls helpers that no compiler
  runtime on the machine has for wasm32: they are written here.
- We look again when a second page needs more of the host, or when a browser's own API is
  wanted from C++.

## Evidence
2026-12-24, a probe with Clang 20.1.2 and LLD 20.1.2, not in the tree. `theme`'s `derive`
and `check`, unchanged, compiled with the flags above and stand-ins for `strlen`,
`memcmp`, `__multi3` and the panic handler:

- the module has 115,094 bytes at -O2, not compressed;
- in headless Edge, deriving and checking both modes takes 0.69 ms, the mean of 300 brand
  colors on a Ryzen 9 5950X with a load of about 10 (a frame has 16);
- the 84 colors, 42 in each mode, for `#6d28d9` equal those of the native build;
- a function that throws and catches compiles with `-fwasm-exceptions`, and the linker
  then asks for `__cxa_*`, a type info, `__wasm_lpad_context` and
  `_Unwind_CallPersonality`. Item 3 was not run beyond that.
