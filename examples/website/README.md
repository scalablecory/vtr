# website

The project's website: static files for GitHub Pages, which nothing else depends on
(decision 0258). The first page has a preview of three things, each with something to look
at or to move and one way on: hello-web, the theme studio and Contour. `hello-web.html`
has hello-web's program beside the recorded screen of the machine that boots from it;
`contour.html` plays a song through Contour; `libraries.html` and `boards.html` list what
the project has; `theme-studio/` is the [theme studio](../theme-studio/README.md), as its
own build makes it but for the way to the other pages, which is the same on all of them.

- On hello-web's page a line of the program, when it is chosen, shows on the recorded
  screen what it did, in a sentence, and how much of the image its part is.
- A slider on the first page gives it another color. vtr's theme library, compiled to
  WebAssembly, works out the rest in the browser, and the studio opens with that color.
- A knob on the first page moves Contour's curve beside that of a simple boost, with the
  numbers that Contour's own code has for it. It makes no sound and fetches no song.
- The libraries can be searched by the words of their names, sentences and first programs.
  A guide's grade has other words there: "polished" is `shippable`, "rough edges" is
  `informed demo`.
- `contour.html` plays a demo song at one press, another at a second, or a WAV file of the
  visitor's, through [Contour](../../libraries/media/contour/USAGE.md). A song (1.4 MB) is
  fetched when its button is pressed, and not before. A switch goes between the song as it
  is, a simple boost and Contour while it plays, and what it says can be saved; the file
  stays in the browser. The song is turned down by what the strongest bass needs, so
  neither a flip nor the knobs of the bass and its movement change its level, and further
  only as the treble goes up, where the song needs it; the page then says so beside that
  knob. That is the steady level; at the loud one, a second choice, the song begins
  louder, and all three positions of the switch get softer together when one of them needs
  room. What is saved has the steady level. While a song plays with movement, the curve
  moves with each blow. The picture says what makes Contour more than a boost: all
  settings of its bass knob at once, whose peak goes deeper as it grows, beside a simple
  boost that stands. A second picture has the points that were measured on a ZO2, on
  Contour's curves.
- Light and dark, down to 320 pixels wide, with the keyboard, and with less motion where
  the system asks for it. Without scripts or WebAssembly the words are the same,
  hello-web's in the folds of "The whole program", and nothing can be chosen or dragged:
  the first page has no slider and no curve, and the studio says that it needs them.
- What a visitor presses may change what it is about, and moves nothing else on the page:
  a word that comes and goes keeps its room. In one column the words of a chosen line of
  hello-web lie at the bottom of the window, with a button that closes them.
- No request to another host, no cookie, nothing stored.

A new page begins with the sentence "a visitor comes here to ...". If it can only end with
watching or playing, the page is not built.

## Build and open it

```sh
tools/check.py build -p wasm website
python3 -m http.server --directory build/wasm/vtr/website/site
```

Then open `http://localhost:8000/vtr/`: `site` holds the folder `vtr`, as GitHub serves a
project's pages below its name. The folder is the whole site, and any server of plain files
will do.

Sizes as the files are, in KB of 1,000 bytes:

- The first page is 458, 415 of them the opening of the recording: the boot and the first
  requests, up to the first frame that stands for a second. It starts once it has come;
  until then the recording's last frame stands there (16). Two modules come when a visitor
  is within 200 pixels of their place: the studio's for the slider (523, 106 of its 519 of
  WebAssembly when compressed) and those for Contour's curves (134, 39 of their 95):
  Contour's own, and the one that draws.
- The page of hello-web is 912, 835 of them the whole recording. The server's error page
  (6) comes when it is scrolled to.
- The page of the libraries is 325, 87 when compressed.

## What is read from the tree

`make_site.py` fills the pages in: the program and its first lines, the root README's
license, the image's sizes, the recording's date and speeds. It reads the recording's last
frame with `tools/test-runner/screen_text.py`, so it knows where each row of the screen is
and what it says. `lists.py` reads the libraries from `libraries/USAGE.md` and the guides,
and the boards from `platforms/support/`. When something is not there or has changed its
shape, the build says what and makes nothing.

- **A new guide or board, or a changed one:** nothing to do.
- **A new option in `app_main`, or one less:** `lines.toml` gets or loses its words.
- **A new recording:** `tools/screenshots/screenshots.py --live-net --recording`. A line
  of `lines.toml` whose rows are no longer on the last frame is refused; take another
  expression, or say why it is not seen. The opening that the first page plays is cut from
  it anew; without a frame that stands for a second it is refused. The rows of
  `web::https{}`, `web::h2{}` and `web::h3{}` are held to the requests that end the
  recording (`FINALE` in `tools/screenshots/recording.py`).
- **Another color:** in `colors.cpp`; `website_colors_runs` then shows the new `colors.css`.
- **A new route in hello-web, or a changed one:** nothing to do. When the router
  takes routes apart in another way, `website_routes_test` fails and `routes.py` follows.
- **Another error page, or other lines in `hello.cpp`:**
  `tools/screenshots/error_pages.py` takes `examples/hello-web/docs/error-page-fail.html`
  anew; nothing checks its age.
- **Another demo song:** the file, at most 3 MB, goes into `song/` in place of one of the
  two, and what its licence asks to be said into `song/credits.toml`; the page's lines and
  `song/credits.txt` on the site are made of it. Any kind of file that browsers decode
  will do. `rate` is its own. See "The demo songs".
- **A new measurement of the router:** `TIME` and `MACHINE` in `routes.py`.

The page's own sentences are checked by nobody but their readers: read them again when
hello-web changes.

## The demo songs

Both are other people's work, under the licences that `song/credits.toml` names, and not
under this project's. Each file is a minute of the song, 0:02 to 1:02 of "Represent the
Game" and 0:46 to 1:46 of "Coven Of Witches", at the 44,100 Hz of its source: faded in
over 30 ms and out over 2 s, then encoded once by Edge's `AudioEncoder` as AAC-LC, 192
kb/s, in ADTS frames. Against the faded source, the decoded files are within 0.01 dB from
25 to 45 Hz, 0.04 dB around 1,000 Hz and 0.21 dB from 14 to 16 kHz.

## Publish it

First try it here:

```sh
examples/website/check_site.py
```

It builds the site and runs the tests that it must pass on GitHub, several at a time, each
page also in the letters that GitHub's machine has. That takes a minute or two, and it
says whether the site passes. `examples/website/check_site.py audit` is for whoever
changes a page: it lists, for each page and width, words that cannot be read, what is
wider than the window, controls under 24 pixels high and type under 12. What a page keeps
small on purpose has the mark `data-kept="low"` or `data-kept="small-type"` around it and
is listed as kept; anything else fails `website_audit_test`.

Then `.github/workflows/website.yml` builds the site on GitHub, runs the same tests there
and publishes it. A person starts it: Actions, website, Run workflow, on `main`. It needs
one setting, once: Settings, Pages, Source: "GitHub Actions". When a test fails, the run's
page says which and what it saw; `logs-and-pictures` at its foot has the whole logs and
how the pages look there, for five days. The page of Contour, a person's settings and the
sound have not run on GitHub yet: a failure there is shown and the site is published all
the same (`UNTRIED` in `check_site.py`, `continue-on-error` in the workflow).

## Files

- `page/index.html`, `page/first.js`, `page/first.css`: the first page, with `{{names}}`
  to fill in; `page/first_contour.js` draws Contour's curve there.
- `page/hello-web.html`, `page/hello-web.js`, `page/hello-web.css`: the page of hello-web;
  `page/routes.js` has the steps of a path that is typed in its section of the routes.
- `page/site.css` and `page/parts/` are for every page; `page/way.css` is the way between
  the pages, which the studio has too; `page/recording.js` plays and stops a recording.
- `page/libraries.html`, `page/libraries.js`, `page/boards.html`, `page/lists.css`: the
  libraries with their first programs, and the boards.
- `page/contour.html`, `page/contour.js`, `page/contour.css`: the page of Contour;
  `page/contour_chart.js` is the picture under the knobs, `page/contour_measured.js` the
  one of the measured points, `page/contour_demo.js` has the buttons of the demo songs,
  and `page/contour_song.js` makes a WAV file of one. The player and the module are
  [contour-wav](../contour-wav/README.md)'s.
- `ink/`: the drawing of the curves in Contour's two live pictures, compiled to
  WebAssembly. [`raster`](../../libraries/media/raster/README.md) says how much of each
  pixel a line covers, `picture.hpp` puts the shapes on each other and draws again only
  what changed (`rows.hpp`), `mix.hpp` mixes the colors as light is mixed, `module.cpp`
  has the calls. `benchmarks/ink_bench.cpp` times a knob's step and a moving line's, as a
  program and in a browser: `tools/perf/browser_bench.py website_ink_bench`.
  `page/curve_ink.js` and `page/curve_ink.css` put them into a canvas under the picture's
  SVG, which keeps the scales, the words and all that is pressed or read aloud. On paper,
  with the system's own colors, while two fingers enlarge the page, and where the module
  or a canvas is missing, the browser draws the SVG's own curves. The picture of the
  measured points is an SVG alone.
- `measured.py`: makes the page's `measured.js` from the points that Contour's own test
  reads.
- `song/`: the two demo songs and `credits.toml`, whose they are and how far each is
  turned down; `song.py` reads them. For another song, `website_contour_test` prints that
  level.
- `lines.toml`: what the page says of each line of `app_main`, and where to look for it.
- `sample.py`: the program on the first page, `hello.cpp` condensed to some fifteen lines;
  each piece that it shows is compared with the file.
- `opening.py`: cuts the recording to its opening.
- `make_site.py`: makes the site; `lists.py` reads the libraries and the boards for it,
  `routes.py` the routes of hello-web, and `tree.py` is what they use to read the tree.
- `colors.cpp`: the theme; `colors.css` is what it prints.
- `check_site.py`: the tests before a publication, for a person and for the workflow.
- `tests/curves_tool.py`: for whoever changes how Contour's curves are drawn, below.

### After a change to the curves

Are they still the same, to the pixel? Keep the site as it was, build the new one, and
compare all 392 pictures of the two live ones, which takes two to three minutes:

```sh
cp -r build/wasm/vtr/website/site/vtr build/old-site
tools/check.py build -p wasm website
examples/website/tests/curves_tool.py compare build/old-site
```

It prints each picture that is other, with the largest difference and where it is, and
their sum; the exit status is 1 when there is one. What a step costs, in milliseconds, for
the bass knob and for the moving line at two sizes, is `curves_tool.py time`, with
`--parts` also the calls in which the time goes.

## Tests

- `website_make_test`: the page from this tree has the whole program, all sizes, the
  license and one disclaimer; the lines of HTTPS, HTTP/2 and HTTP/3 each show their own
  handshake, requests and connection on the screen, and nothing of the others; the first
  page's condensed program has only what stands in `hello.cpp`, in its order; the opening
  is the recording's first frames; the same way between all pages, the studio's copy
  included; the error page as the image sent it, to the byte; the demo songs and their
  credits, on the page and beside them; the measured points, each curve against its own
  1,000 Hz; each kind of thing that is missing is refused; the pictures' format.
- `website_lists_make_test`: every guide and every board of this tree is on its page, with
  a link that is good; what each line says; an index or a page of another shape is
  refused.
- `website_colors_runs`: the style sheet is that of the theme, which the compiler checked.
- `website_routes_test`: the picture of the routes, the characters marked in it and the
  example's steps are those of the table that the compiler made, which
  `tests/routes_table.cpp` prints.
- `website_first_test` (preset `wasm`, in a headless browser, below `/vtr/`): what the
  first page asks for at first and what only when it is near, the recording stopped and
  started, Contour's numbers at four places of its knob against those of its own page, the
  contrast of every text and line in light, in dark and over the hues, the layout in 28
  windows from 320 to 1400 pixels wide, that on a wide one no preview is much higher than
  another, the way into the studio with the page's color and a snippet copied and pasted
  there, that its buttons and sliders move nothing else on the page at ten widths, the way
  between six pages at ten widths and with a finger, that on a telephone the studio shows
  both themes over its field, addresses that name a part of hello-web's page, the links.
- `website_hello_test` (the same way): every line of the program chosen, the steps of
  every route's path and of others, that no line, path or button moves anything else on
  the page, the error page's frame and folds, the contrast, that a chosen line, its words
  and the whole screen are seen in 108 windows from 360 to 1400 pixels wide, that a finger
  hits a line and the buttons, what is asked for from where, the links.
- `website_keys_test` (the same way): the first page and hello-web's with real keys, that
  each stop of the Tab key is seen, and what the browser tells a screen reader.
- `website_lists_test` (the same way): the search and the filter of the libraries, with a
  pointer and with keys; each board's squares and functions as its line counts them; both
  pages' contrast, widths and links, that no link to a page is alone in its line, and the
  areas with a finger.
- `website_contour_test` (the same way): Contour's page with both demo songs, each asked
  for when its button is pressed, and with a file, by keys and by dropping: what is heard
  of four tones with each position of the switch and other settings of the knobs, and what
  the chart, the knobs and the button say then, where the two peaks stand, a dragged peak,
  the movement in sound and picture, that only the treble moves the level, that the demo
  songs bring the level that the page would find, what is saved and how loud, a song that
  does not come, files that are none, a slow computer, and browsers that lack something.
- `website_level_test` (the same way): that page's two levels: how much louder the loud
  one is with each position of the switch, that a jump and a short pause keep it, and a
  long pause and another song begin anew, what the page says of each, and of a saved file.
- `website_contour_looks_test` (the same way): that page at first, switched off, with a
  song, at yellow, with all knobs at their ends, at the loud level and with a refusal: the
  numbers of its text against those of its pictures, the contrast of its texts and
  pictures in light and dark, that no word is cut off or on another from 320 to 1280
  pixels wide, that no knob, button or switch moves anything on the page, nor the demo
  song when it comes and is saved, nor a visitor's file, played, not played or refused,
  its links, each stop of the Tab key, and what a screen reader gets.
- `website_ink_test` (9 cases): the mixing of what is covered in part, and its table for
  every value of light; the ground and its lines, what lies over and under the area, a
  picture that moves for 300 steps against one drawn at once, the rows that are drawn
  again, and a shape that needs more memory than it has. What a line covers of each
  pixel is in `raster`'s tests.
- `website_curves_test` (the same way as the pages'): that the canvas has Contour's line
  where the SVG has it, at other settings, widths, scales and colors, while it moves, and
  after the browser lost and restored the canvas, and that the browser draws the curves,
  and nobody twice, where the canvas cannot.
- `website_curves_tool_test`: `curves_tool.py` finds nothing between a site and itself,
  and a line that is drawn wider in every picture; it times each kind of step.
- `website_bare_test` (the same way): all six pages in a browser that runs no script: what
  each says of that, that nothing is offered which then does nothing, the way between
  them, and that they fit a window 1280 and one 320 pixels wide.
- `website_audit_test`: `check_site.py audit` finds nothing on any page, at six widths and
  in both kinds of letters, but what the page marks as kept.
- `website_calm_test` (the same way), for a person whose system asks for less motion: the
  recordings stand and are not fetched until Play is pressed, a chosen line's screen is
  there at once, and nothing moves by a style sheet.
- Each page test has a second, with `_runner` after its name: the same with
  the letters of GitHub's runner ([letters.js](../../tools/browser/letters.js)), some of
  them a fifth wider than Windows'.
- `website_check_test`: the list in `check_site.py` has every test of a page, the workflow
  runs its steps, none of which waits for another, and what a failed run says is short,
  in the form that GitHub shows and without the machine's paths.

Not tested: another browser than Chromium's, and a real screen reader. Mutations are in
`tests/mutations.json`.
