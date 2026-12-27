# theme-studio

A page on which a person makes a color theme by eye, and takes it with them as C++ for
`vtr::theme` (`libraries/media/theme`). It is a folder of static files: the library runs
in the browser, compiled to WebAssembly, and no request leaves the page. The colors on the
page are the ones that a compiler gives the snippet, to the bit, and a snippet compiles
when the page says so.

- A field of every color to drag through, or sliders, or a value typed in; a second and a
  third color by harmony or of one's own; a contrast level.
- Colors of sRGB, of Display P3 or of Rec. 2020, as far as the person wants to go: the
  field shows where each narrower gamut ends, and the theme holds the color that was
  picked. The previews can be seen as on a screen with fewer colors. A color is typed as
  six digits, also of P3 or Rec. 2020, or as a style sheet writes it: its name, `rgb()`,
  or a whole line such as `--accent: #6d28d9;`. What is not a color yet is said beside the
  field, with an example.
- It can start from a gray: other colors that go with it are there at once, and the page
  says how to give the gray itself a color.
- The theme worn by a form, an article, a chart and a dashboard, light and dark side by
  side. A click on a part gives it a color of its own, in one form or in both, and what
  depends on it follows. On a telephone they begin below the first window, so two buttons
  of each stand over the field, where they are seen while a finger drags.
- What the library finds stands at the part that it is about, in a person's words, with
  the two colors now and after a mend, and one click that mends it without breaking
  another pair.
- The snippet, or a style sheet, to copy, the sheet in hex or in `oklch()`: the same
  colors before they are rounded to 24 bits. The sheet of a wide theme has the colors for
  each kind of screen. Each line can be taken back where it stands.
  A snippet can be pasted back, spaced and commented as it now stands in somebody's code;
  what is no snippet of the studio is refused with its line and the reason.
- The address holds the whole design, so a link is a theme. Undo and redo.
- Everything can be done with the keyboard, and a screen reader gets the name and the
  state of every control. A short guide opens from "How this works".

## Build and open it

```sh
tools/check.py build -p wasm theme_studio
python3 -m http.server --directory build/wasm/vtr/theme-studio/site
```

The folder `site` is the whole page (580 KB, 120 when a server compresses it). A browser
does not load a module from `file:`, so it needs a server, and any server of plain files
will do. After every change, build `theme_studio` again. The module alone is the target
`theme_studio_module`, which leaves `site` as it was.

## How it is made

Everything that decides a color, and every sentence that judges one, is C++ (`studio/`);
the JavaScript (`page/`) draws, and passes on what a person does. So the tests of the same
code run natively.

- `studio/design.hpp`: the choices of a person, and the changes to them.
- `studio/field.hpp`: the field of colors, over sRGB, Display P3 or Rec. 2020: how strong
  it is at each place, with the edge softened that a gamut's limit has beside pure blue,
  and what a screen shows of it that has less.
- `studio/outline.hpp`: the lines in it where the narrower gamuts end.
- `studio/view.hpp`: the field and the sliders as a color-blind person sees them.
- `studio/screens.hpp`: the color of a role on each kind of screen, and any color as this
  screen shows it.
- `studio/color_text.hpp`: the texts that are a color: typed, in an address, in a snippet.
- `studio/link.hpp`: a design as the last part of an address, and back.
- `studio/snippet.hpp`: a design as C++, each line with the part that it writes.
- `studio/paste.hpp`: such a snippet back as a design.
- `studio/notes.hpp`: the library's findings and remarks as sentences, and the ways out.
- `studio/names.hpp`: the words for each role.
- `studio/page.cpp`, `page_field.cpp`: the exports of the module; `page_text.hpp`, the
  text that they pass.
- `page/index.html`, `studio.css`, `studio.js`, `preview.js`: the page, and what wears the
  theme. Its letters, header, buttons and switches are the website's own sheets
  (`examples/website/page/site.css` and `way.css`), copied beside it, so the two look alike
  and the studio still stands alone.

The field is the largest thing on the page. From 1640 pixels on it stands left, and beside
it are the previews, light and dark, with the code under them; from 1081 on there are two
halves, with the dark preview under the light one; below that, one column. `fit()` in
`studio.js` gives the field the height that the window has left, and the code box what is
then left for it. Nothing that a person presses moves the rest: what comes and goes has its
room kept.

The page wears the theme of the seeds alone, not the colors that were given to parts, so
that its own text can be read whatever a person tries out. `.expect`, the fingerprint that
keeps a later version of the library from other colors, is not in a snippet unless "Keep
exactly these colors" is on: a link always has it, and the page says when a link gives
other colors today.

Untrusted input: the text after an address's `#` and a typed color (`studio_link_fuzz`)
and a pasted snippet (`studio_paste_fuzz`), which anybody can write. `read_link` takes
exactly what `write_link` can give and refuses the rest whole, and `read_snippet` does the
same for `write_snippet`. The page puts what comes back on itself as text, never as
markup, and its content security policy allows its own files only, and a picture in an
address (`data:`) for the wide pixel.

A page cannot know what a person sees. It knows what the screen says that it has, so it
says that and no more, and beside it stands a square of P3's green in one of sRGB's: who
sees it has P3.

## Limits

- A theme holds as many given colors, exemptions and so on as a recipe
  (`libraries/media/theme/README.md`, "Limits and frames"), and a chart has 2 to 8 colors.
- What a screen does not have is drawn as strong as that screen's own field, so a
  difference between two such colors is not seen there; a line and a word say where that
  begins. A field of Rec. 2020 on a screen that has it was tested by its numbers, and
  nobody has seen it.
- A color beside the limit of the chosen colors is the one that they have, up to 0.0025
  in Oklab from its place, which no eye tells.
- The colors of a chart are those of sRGB on every screen.
- The brightness of an HDR screen is not used: every color stays at or below the white of
  a page, on any screen.
- The view for the color blind is of a person who has no cones of one kind, the strongest
  form. Every color of the page is seen through it; the theme, the snippet, the codes and
  the address stay as they are. A sample, the knob too, is what the library measures its
  findings with (`theme::seen_by`). In the field and along the sliders, what it puts
  beyond the screen comes a little grayer (`studio/view.hpp`), since a clip has edges
  there. So the knob differs visibly (by more than 0.02 in Oklab) from the field under it
  in 5 to 8 of 100 places, the strongest colors.
- The strength slider has the field up to nine tenths, and in the rest goes on to the most
  that the chosen colors have. Only near pure blue is that much more; elsewhere the last
  tenth does little or nothing.
- What a screen reader gets of the page is tested, in one browser. How a certain one reads
  it aloud is not: nobody has used the page with one yet.
- The dashboard has the chart's colors as squares and bars, and its words in the theme's
  text colors: a chart's colors are held apart from each other, not to a contrast for
  small text. It is as high as the highest of the other previews, and shows the lines that
  fit.
- Not there yet (`plan/phase-12o-theme-studio.md`): light above white.
- The first picture of the field is a coarse one, without its lines, and the fine one
  follows. The module works a field out in rows, each when it is needed, and the page has
  it do the rest between its frames, 10 ms at a time, or 4 while a slider moves. A load
  holds the page for 24 ms with a color of sRGB, 38 ms with one of P3 and 50 ms with one
  of Rec. 2020, the first picture included, and has the fine one 0.2 to 0.3 s after its
  beginning. Another range holds it for 16 ms at most. Medians of five on a P3 screen
  (Edge, headless, the machine below, 2026-12-25, at a load average of 10).
- After that a field takes 10 ms, or 24 ms where it goes beyond P3, a change of the theme
  1 to 4 ms and its sheet up to 2.4 ms. While the field is dragged or the strength slid, a
  frame's script took 7.4 ms or less (the median of each of twelve runs of 220 frames),
  15.6 ms at most, and no frame came late (Edge, headless, AMD Ryzen 9 5950X, 2026-12-25,
  load average 0.5 to 1.0).

## Tests

- `studio_core_test` (26 cases): links read back and refused, colors given and taken back,
  which harmony brings a third color and what goes with it, the notes, their ways out and
  pictures; the same of wide colors, and what each kind of screen shows of them.
- `studio_field_test` (20 cases): over each gamut, a bound on the difference of
  neighboring columns in every row, through the eyes of the color blind too; how strong
  the field is at each hue; that a color comes back from the knob to the bit, that the
  sliders reach pure blue, and that no picked color is beyond the gamut; the outlines; a
  field on a screen with less; that a row is worked out when it is needed, and not before.
- `studio_snippet_test` (3 cases): `tests/snippets.txt` has the snippets of the designs in
  `tests/recipes.hpp`, among them each kind of line and what each kind of mend writes,
  with the number of reasons for which the page says that one does not compile.
- `studio_paste_test` (11 cases): each of those snippets read back, in other layouts too;
  each kind of refusal with its line; one cut off at every byte; the texts that are a
  color, and texts that are none.
- `studio_compiled_1_test` to `studio_compiled_6_test`: each of those without a fault,
  compiled as it is; every color of both modes is the page's.
- `studio_refused_1` and `studio_refused_2`: the compiler refuses each of the others for
  as many reasons as the page gives.
- `theme_studio_page_test` (preset `wasm`, in a headless browser): the page as a person
  uses it, with the keyboard too; what people type for a color, and what they are told; a
  gray, white and black, and that the knob covers nothing outside the field; that every
  snippet of `tests/snippets.txt` is what
  "Copy" gives; that 20 moves within a frame draw once; addresses that a stranger wrote;
  that nothing moves when the page outgrows the window, a fault appears, another second
  color is chosen, or "Copy" answers; the third color brought by each choice, taken away,
  added again and given by hand.
- `theme_studio_steady_test` (the same way): the page in windows from a telephone's to a
  3840 pixel screen's: that the field is the largest thing on it, that there are three
  columns at most, that the title and the work have the same edges, that nothing pressed
  moves the rest, and that "Copy" is in the first window from 1280 by 800 on and the whole
  snippet at 1920 by 950, but for one row where the letters are wider than Windows'. That
  every word of the page can be read, and of the dashboard at both contrast levels.
- `theme_studio_page_test_runner`, and so the others: the same with the letters of
  GitHub's runner, which are a fifth wider than Windows'.
- `theme_studio_screen_test` (the same way, in a browser told that its screen has Display
  P3): the field, the lines and the sentence there, the previews as on another screen, the
  sheet and its switches, and a window that moves to a screen without P3, to one with
  Rec. 2020, and back.
- `theme_studio_keys_test` (the same way): the page with real keys alone, and what the
  browser tells a screen reader (its accessibility tree) of every control in ten states
  of the page: that none is missing, or without a name or a state. That each stop of the
  Tab key is seen, and where the focus goes after each step.
- The first two have `tests/sliders.js`: each slider alone from end to end, and that the
  knob goes along the field as the hue's handle goes along its slider, and otherwise
  stays, and so does the strength's handle.
- `studio_link_fuzz`: what `read_link` and `read_color` take, they write and read back
  unchanged.
- `studio_paste_fuzz`: the same for `read_snippet`, and every refusal has a line of the
  text and a reason that can be shown.

Mutations are in `tests/mutations.json`. When a snippet changes on purpose,
`studio_snippet_test` writes the new file to `snippets_now.txt` in its build directory.
