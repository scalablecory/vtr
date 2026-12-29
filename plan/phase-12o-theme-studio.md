# Phase 12o: The theme studio

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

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

- [x] A decision record for the WebAssembly target, a proposal until the owner accepts it
  (decision 0238):
  - the target triple (wasm32, freestanding or WASI);
  - exceptions through WebAssembly's native exception handling (decision 0096 keeps them
    on in every build);
  - the host layer in `hal/` (the browser's imports and exports, decision 0010);
  - a preset in `cmake/`;
  - what the page may load: its own files only.
- [ ] The WebAssembly host layer and preset, with `color` and `theme` building and their
  tests running under the preset (a JS engine or headless browser runs them).
  - [x] The host layer (`hal/wasm`), the preset `wasm`, `vtr_wasm_module` and
    `vtr_browser_test` (`cmake/vtr-wasm.cmake`), and the runner of a page in a headless
    browser (`tools/browser/`).
  - [x] What `fmath`, `color`, `charconv` and `theme` answer in a browser is what they
    answer natively, bit for bit (`wasm_answers_test` and `wasm_answers_native`, both
    against `tests/wasm/answers.txt`).
  - [ ] The test programs of `color` and `theme` themselves do not run under the preset:
    the harness (`tools/testing`) catches exceptions, so this waits for the next item.
  - [ ] Exceptions in a module (decision 0238 item 3). Until then a module that throws or
    catches does not link, and the linker's message says why.
  - [ ] No tier runs the preset: `tools/ci/run.py` has no line for it.
- [ ] The studio page (`examples/`, an application). It is built in two parts:
  - [x] What makes it useful (`examples/theme-studio/`): the field and its sliders, a
    second color by harmony with its choices to see, contrast, a color of its own for each
    part by a click, each remark at its part with its colors now and after a mend, the
    snippet and the style sheet to copy, the design in the address, undo, and the form,
    the page of text and the chart, all with the keyboard. In the library for it:
    `partner_of`, `repair` of one finding or remark, and a wider `distinct`, so that a
    color-blind reader can tell up to six chart colors from the four statuses.
  - [ ] The rest:
    - [x] the field follows the screen, with the limit of each narrower gamut drawn inside
      it, or goes as far as a person chooses, and a picked color is kept as picked;
    - [x] a color-blind view, one switch over the whole page, field and sliders included;
    - [x] a pasted snippet loaded back, parsed in C++ and fuzzed;
    - [x] a telephone: the field stays in sight while a part is changed;
    - [ ] colors beyond sRGB, Display P3, Rec. 2020 and Rec. 2100, in `vtr::theme`, the
      snippet and the style sheet (decision 0239):
      - [x] the rules and the checks as templates over the color, with today's output;
      - [x] themes of Display P3 and Rec. 2020 (items 1 to 10), with what item 6 takes
        from their colors measured, and the hardest theme within Clang's step limit;
        - [x] each contrast holds in the 24 bits that sRGB has of a wide color
          (`theme_wide_test`);
        - [x] the library's status colors stay 0.050 apart for every vision where a screen
          cuts them (`theme_wide_test`; before, 6 to 18 % of the palettes had a pair nearer
          than that, down to 0.022);
          - [ ] a color that a program gives, and a role of its own that is `clear_of`
            others, are compared on their own kind of screen only (a Known hazard);
        - [ ] a contrast can end 1 % short where a screen of 8 bits rounds a color in P3
          (a Known hazard);
        - [x] the object target in `theme`'s CMake that is never built stays: a gate refuses
          a changed source without a compile command, and its two files must not compile;
      - [x] the sheet of an sRGB theme in `oklch()`, as it was before it was rounded to 24
        bits (items 11 to 13), with its switch on the page (part of item 25);
      - [x] the sheet with wide colors, and the options `rec2020_on_hdr` and `wide_pixel`
        (items 14 to 17);
        - [x] the owner's one look at that sheet on a page of its own (2026-12-25): the P3
          green is seen with the pixel, and not without it;
          - [ ] not confirmed by eye: that a part with its own layer, and a Rec. 2020 color
            in CSS, are cut there, as Chromium's source has it; and no browser but Edge 159;
      - [ ] light above white (items 18 to 21);
      - [ ] the studio with all of that (items 22 to 29);
        - [x] a wide theme picked, seen as on each kind of screen, and exported (items 22 to
          27, and 29 but for a lit mark);
        - [ ] the field of Rec. 2020 on a screen that has it: tested by its numbers, seen
          by nobody;
        - [ ] a lit mark (item 28);
      - [ ] charts keep sRGB colors on every screen (item 8);
    - [x] a dashboard as a fourth thing that wears the theme, after hello-web's display,
      in words that a visitor knows: a lane for each color of the chart and lines close
      together. Its words are in the theme's text colors, which hold 4.5:1, and 7:1 at the
      high level (`theme_studio_steady_test`); the views are one row at every width, and
      are called Form, Article, Chart and Dashboard for that (2026-12-26);
    - [x] the time of a frame in a quiet window (2026-12-25, load 0.5 to 1.0, headless):
      while the field is dragged or the strength slid a frame's script takes 3.4 to 7.4 ms
      (median) and 4.7 to 8.6 ms (95th percentile), the longest of 2,640 frames 15.6 ms,
      and no frame came late;
      - [ ] style, layout and paint each on its own: the time between frames holds them,
        and a graphics card's work on a visible window is in none of it;
      - [x] the first field comes in two pictures, a coarse one and the fine one, worked out
        between the frames: a load holds the page for 24 to 50 ms, a change of the range for
        16 at most (2026-12-25, load 10). Before, it was 335 to 490 and 167: the 170 to 190
        that stood here was one field alone, and a load worked out two or three. A strength
        slid from the first moment on misses one frame while the rest is worked out;
      - [x] `derive_wide` measured again in a quiet window, now that it keeps the status
        colors apart after a cut: 520.9 us for P3 and 759.3 for Rec. 2020 (2026-12-25,
        load 0.96). Before that it took 482.6 us for P3 and 683.2 for Rec.
        2020 (2026-12-25, linux-clang, load about 1), and holding each contrast in the
        bytes of sRGB had made it 11 and 16 % slower.

  What was asked for:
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

  The owner, after trying the page (all 2026-12-24):
  - "i am on a HDR10 monitor, i feel like the clamping might be assuming an srgb monitor?
    should it detect the monitor used to view the page?"
  - of the line in the field that shows where sRGB ends: "i like the outline, don't remove
    it."
  - "beyond P3: rec.2020 / rec.2100 should be supported properly, lots of screens can go
    beyond p3 these days. the colorblind selector should change the colorpicker gradients
    too, basically the entire page's colors to be a live preview."

  - of the hues around blue, which had been given more width to soften an edge there: "i
    actually don't think i like the stretched hue as a fix. it makes blue have way too
    much representation on the gradient."
  - "CSS output should have an option to be put into oklch not RGB, for higher fidelity
    rather than RGB-snapped colors."

  The owner (2026-12-25): "update theme studio to have a permanently visible scroll bar.
  right now it shows and hides depending on content, and that available width change in
  the page moves everything around in a weird way as the content dynamically adds enough
  to overflow the page."
  - [x] The page's scroll bar is always there (`theme_studio_page_test`). Claude's
    reading: what else moved for such a reason stays, too: the field, under the row of
    colors when it gets a bar of its own; "Paste" and "Copy", beside "Does not compile
    yet" and "Copied".

  The owner (2026-12-26): "Theme Studio doesn't look that great when it's fullscreened for
  me. It also doesn't match the rest of the theme on the github pages static app." Of the
  first answer to it, the same day: "the 4 column layout is what i don't like, i think. i
  want the beautiful gradient to take up more space. also (this is a new ask) we have
  triad but it only shows a second color -- we should add a third color so triad shows all
  options it finds." Of the second: "theme studio: i like it but it seems like the
  neighbor/triad/split should all add a third color? only triad adds the third right now."
  - [x] The page has the website's letters, header, buttons and switches, from its own
    sheets (`theme_studio_steady_test`, `website_make_test`).
  - [x] The field is the largest thing on the page in every window from 1280 by 800 to
    3840 by 2000, in three columns at most, with the title on the edges of the work
    (`theme_studio_steady_test`). Claude's reading: nothing that is pressed moves the rest,
    the whole snippet is in the first window at 1920 by 950, and "Copy" at 1280 by 800.
  - [x] `vtr::theme` has a third color for a recipe that asks, `.third()` for the
    harmony's other partner or `.third(color)`, with the roles that `second` has, told
    apart from the others and checked (`theme_third_test`; decision 0239, item 30). A
    theme that does not ask is as before, to the bit.
  - [x] The studio's module: Neighbor, Triad and Split bring both of their colors, and a
    visit without a link opens with three; a link, a snippet and a pasted snippet have the
    third (`studio_core_test`, `studio_paste_test`, `studio_compiled_*_test`). Links from
    before open with two colors. Claude's reading: a third color can be taken away, given
    by hand, and moved, as the second can.
  - [x] The page shows it: the forms, the row of colors and the two dots of each harmony
    (`theme_studio_page_test`). Claude's reading: Opposite has no third; a third of the
    person's own stays whatever is chosen; the x takes it away, and "Add a third color" or
    the choice pressed again brings it back.
  - [x] Seen by a fresh reader, and mended (2026-12-26):
    - [x] a wrong color code gets words with an example beside the field, where nothing
      moves; names, `rgb()` and a whole line of a style sheet are taken;
    - [x] at the ends of lightness the knob ends with the field, and covers nothing of the
      page above or below it;
    - [x] a start from gray: the library lends it hues (250 degrees and those beside it), so
      its partners are colors and not the same gray, and it stays as it was, to the bit. The
      page says that any color goes with it, and at strength 0, where the whole field is
      gray, how to get colors;
    - [x] "Split" is "Near opposite", "Take back" is "Reset color" (the small x says
      "Remove"), "Colors up to sRGB" is "Colors for every screen". Three fresh readers of
      pictures alone: 3 of 10 sure of "Split" and 6 of "Near opposite", 5 of "Take back" and
      6 to 7 of the new words;
    - [x] what was still unclear to them (2026-12-27): "Triad" is "Evenly apart", beside
      "Near opposite"; "P3 screens" are "vivid screens (P3)", and "How this works" says
      what they are; a part's color goes back by one sign and one name, "Reset color", in
      its chip and in its row, and only the third color has an x, which removes it;
    - [x] on a telephone two buttons of the light and of the dark theme stand over the
      field, in the first window at 360 by 640, and follow a finger that drags
      (2026-12-27). Of two sketches the other had the previews right under the sliders,
      and at that size showed nothing of them.
  - [x] The tests in which the compiler only reads a source (`theme_refused_*`,
    `theme_wide_refused_*` and those of 30 other components) run where they can say
    something new: once with Clang and once with GCC (`VTR_COMPILE_TESTS`,
    `cmake/README.md`). linux-asan has 268 tests less, windows-clang 205, and linux-tsan,
    linux-fma, linux-coverage and linux-aarch64 theirs; each is on linux-gcc and
    linux-clang still, with the same command to the letter. By the recorded times, one
    after another, that is 800 s on linux-asan (`theme` alone 535) and 568 s on
    windows-clang. The three that give the compiler Windows' setting or belong to a
    Windows component stay.

  Claude's reading of the wish for oklch: the colors are written as derived, before any
  rounding to 8 bits, and the checks run on the values as written. Of the one before it:
  the theme library supports these colors, and not the page alone; Rec. 2100 includes
  light above a page's white. Names, hex values and the snippet keep the true color while
  a color-blind view is on. Two choices of the lead's went with it: a limit at Display P3,
  and HDR's brightness unused.

  From the lead's look at a rough page (2026-12-24), whose first view, a field of colors
  to drag and a page that wears the theme, stays:
  - a remark stands at what it is about: a small mark at the button in the dark form, in a
    person's words ("This button is hard to see on this panel"), the numbers after it, and
    a button that mends it; the snippet then shows the line that this added;
  - overrides come next after the seed: click a color in the form, move it, and the
    `.with(...)` line appears; click the line away again. Then the second color's harmony,
    whose choices are small swatches beside the field;
  - the color-blind view is one switch over both forms (since then over the whole page: the
    owner's words above);
  - more than one form: a page with text and links, and a chart with `distinct`;
  - small: a slider track that the page draws itself, a disabled button that says that it
    is one, and a long line of the snippet that wraps between its calls;
  - the address holds the whole recipe, so a link is a theme;
  - dragging updates once for each frame, and no frame takes over 16 ms on the machine it
    is measured on (the rough page's update took 3 to 4 ms).
- [ ] Tests:
  - [x] a headless-browser test that loads the page, sets seeds and reads the snippet back
    (`theme_studio_page_test`);
  - [x] a test that compiles generated snippets natively and requires their
    `static_assert`s to pass (`studio_compiled_1_test` to `_6_test`; those with faults are
    refused for as many reasons as the page gives, `studio_refused_1` and `_2`);
  - [ ] no tier runs the browser tests (the preset's item above).
- [ ] Usable by people:
  - [x] the keyboard; the page wears the theme of the seeds, which the library's own
    checks hold to its contrasts;
  - [x] every control has a name and a state that a screen reader gets, read from the
    browser's own accessibility tree, and the whole page used with real keys
    (`theme_studio_keys_test`, `tools/browser/tree.js`);
    - [ ] a person with a screen reader has not used it: how one reads it aloud, and whether
      the order makes sense to who only hears it, no test here can say;
  - [x] a short guide on the page ("How this works").
  - [x] the target `theme_studio` builds the whole page, and `theme_studio_module` the module
    alone (2026-12-26).
- [ ] The hard edge at blue in the field (`research/blue-edge-in-oklch.md`, a paper the owner
  asked for):
  - [x] the paper, with its script and figures (2026-12-24);
  - [x] the paper checked against its sources, an exact solution and an outside review: it
    tells the first exit from the gamut from the largest chroma, which jump at different
    hues (2026-12-25);
  - [x] `theme::fitted` gives `#0000ff` back from its tone, and every other color that the
    gamut has, also in sRGB's, P3's and Rec. 2020's decimals; behind the gap beside blue it
    goes on to what a screen shows without a visible difference, as the picker does. Themes
    of nearly pure blues have purer hover and pressed colors (2026-12-25);
  - [x] the way over that gap is tried only at the hues where one can be (236 to 270 degrees:
    found from 261.2 to 264.2 in sRGB, 241.8 to 245.2 in Rec. 2020, none in P3), with the
    same colors to the bit for 4,000 themes. Tried at every hue it took 7 % more of `derive`
    with GCC and 11 % with Clang, and 0.3 and 0.4 s of a theme's compile time (2.1 and 3.9 s);
    now neither differs from a library without the way (within 2 %; 4,000 themes with a third
    color, -O2, the fastest of three, on a machine in use, 2026-12-26). So `theme_bench`'s
    table in the README, from before the gap was crossed, still holds;
  - [ ] `max_chroma` (`vtr/color/gamut_edge.hpp`) is named for the largest chroma and returns
    the first exit, as its comments say now: `first_exit_chroma` would be true. The Linux
    lead has claimed the header.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 12o, Items:
  - [ ] Hosting the page publicly is the owner's decision when it is ready.

## Reached when

The studio builds from the tree as static files, runs the theme library in the browser,
and its tests pass on the outer tier.
