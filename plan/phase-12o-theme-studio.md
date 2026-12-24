# Phase 12o: The theme studio (M5c)

Added on 2026-12-24 at the owner's request: "as a companion to the theming library, i want
a theming website. it should be a static page with no backend. it should use wasm,
compiled from c++ and running the actual vtr color code client-side. the website would
allow a user to create a color theme visually, with the output being a snip of C++ code
that defines the theme using vtr theme. what do you think? it feels genuinely useful, it
dogfoods the library, it is an ambitious showcase. i think it has a lot to love."

Shown the lead's proposal (the items below, placed in M5c), the owner: "i love all of
this. put it into the plan." (2026-12-24). That is said of the proposal as a whole; its
details stay Claude's reading.

Claude's reading:
- The theming library is 12g (j6a) (M5): this phase starts once it has landed.
- Placed in M5c, beside the other showcases of one library (decided by the lead). The
  alternative was M5, with hello-web.
- The page and the compiler cannot disagree. The checks the page runs are the theme
  library's own, compiled to WebAssembly, so a theme the page passes gives a snippet that
  compiles and passes its `static_assert`s.
- From scratch: clang++-20's wasm32 target and wasm-ld-20 (both on this machine), no
  Emscripten or other SDK, our own JavaScript and CSS, no framework.

## Items

- [ ] A decision record for the WebAssembly target, a proposal until the owner accepts it:
  - the target triple (wasm32, freestanding or WASI);
  - exceptions through WebAssembly's native exception handling (decision 0096 keeps them
    on in every build);
  - the host layer in `hal/` (the browser's imports and exports, decision 0010);
  - a preset in `cmake/`;
  - what the page may load: its own files only.
- [ ] The WebAssembly host layer and preset, with `color` and `theme` building and their
  tests running under the preset (a JS engine or headless browser runs them).
- [ ] The studio page (`examples/`, an application):
  - an OKLCH picker that draws the sRGB and Display P3 gamut edges, from the library;
  - seeds, harmony (complementary, analogous, triadic, split-complementary), dark or
    light, and contrast level, all updated live as the user drags;
  - the theme shown on real UI (buttons, text, cards, status badges) and on hello-web's
    display (the waterfall and evolving lines);
  - each failed check named with its numbers ("text.secondary on surface.raised: 3.9:1,
    needs 4.5:1"), with a one-click fix the library computes;
  - colour-vision previews (protan, deutan, tritan) of the whole preview;
  - overrides by clicking a role, with the derived roles following and the checks
    rerun;
  - output: the C++ snippet using `vtr::theme`, and a CSS custom-property sheet;
  - a shareable link that holds the seeds and overrides in the URL (no backend);
  - a pasted snippet loaded back (the grammar of its own output only).
- [ ] Tests:
  - the library's checks natively;
  - a headless-browser test that loads the page, sets seeds and reads the snippet back;
  - a test that compiles generated snippets natively and requires their
    `static_assert`s to pass.
- [ ] Usable by people: keyboard and screen reader access, the page's own contrast held to
  the checks it teaches, a short guide on the page.
- [ ] Hosting the page publicly is the owner's decision when it is ready.

## Reached when

The studio builds from the tree as static files, runs the theme library in the browser,
and its tests pass on the outer tier.
