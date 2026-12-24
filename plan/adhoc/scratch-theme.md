# Scratch: the theming library and the studio (removed before the report)

1. Batch 1, A: probe the compile error (static_assert with a computed message), constexpr
   steps; pictures of six hard seeds; design to the lead. Meanwhile, in `color`: colour
   vision simulation, `contrast(a, b)`, hex text in and out, with tests.
2. Batch 1, B: `libraries/media/theme` (public header first, told to the lead), checks,
   outputs, tests, mutations, footprint, README, USAGE.md, readers, one gate.
3. Batch 2: the WebAssembly target (decision 0238), `hal/wasm`, preset, browser runner. A
   rough page with one seed to drag comes before the host layer is polished.
4. Batch 3: the studio in `examples/theme-studio`, snippet compile test, parser and fuzz.

Shape: a recipe (`theme::from(0x6d28d9).with(...).add(...).require(...)`) is data; roles
of the program's own are the same type as the library's; `theme::checked<look> app;`
derives and checks it at compile time; `derive` and `check` do the same at run time.
