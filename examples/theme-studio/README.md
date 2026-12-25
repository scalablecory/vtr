# theme-studio

A page on which a person makes a color theme by eye, and takes it with them as C++ for
`vtr::theme` (`libraries/media/theme`). It is a folder of static files: the library runs
in the browser, compiled to WebAssembly, and no request leaves the page. The colors on the
page are the ones that a compiler gives the snippet, to the bit, and a snippet compiles
when the page says so.

- A field of every color to drag through, or sliders, or a value typed in; a second color
  by harmony or of one's own; a contrast level.
- The theme worn by a form, a page of text and a chart, light and dark side by side. A
  click on a part gives it a color of its own, in one form or in both, and what depends on
  it follows.
- What the library finds stands at the part that it is about, in a person's words, with
  the two colors now and after a mend, and one click that mends it without breaking
  another pair.
- The snippet, or a style sheet, to copy, the sheet in hex or in `oklch()`: the same
  colors before they are rounded to 24 bits. Each line can be taken back where it stands.
  A snippet can be pasted back, spaced and commented as it now stands in somebody's code;
  what is no snippet of the studio is refused with its line and the reason.
- The address holds the whole design, so a link is a theme. Undo and redo.
- Everything can be done with the keyboard.

## Build and open it

```sh
tools/check.py build -p wasm theme_studio_site
python3 -m http.server --directory build/wasm/vtr/theme-studio/site
```

The folder `site` is the whole page (about 280 KB). A browser does not load a module from
`file:`, so it needs a server, and any server of plain files will do.

## How it is made

Everything that decides a color, and every sentence that judges one, is C++ (`studio/`);
the JavaScript (`page/`) draws, and passes on what a person does. So the tests of the same
code run natively.

- `studio/design.hpp`: the choices of a person, and the changes to them.
- `studio/field.hpp`: the field of colors, for a screen of sRGB and one of Display P3: how
  strong it is at each place, with the edge softened that a screen's limit has beside pure
  blue.
- `studio/outline.hpp`: the line in it where sRGB ends.
- `studio/view.hpp`: the field and the sliders as a color-blind person sees them.
- `studio/link.hpp`: a design as the last part of an address, and back.
- `studio/snippet.hpp`: a design as C++, each line with the part that it writes.
- `studio/paste.hpp`: such a snippet back as a design.
- `studio/notes.hpp`: the library's findings and remarks as sentences, and the ways out.
- `studio/names.hpp`: the words for each role.
- `studio/page.cpp`, `page_field.cpp`: the exports of the module; `page_text.hpp`, the
  text that they pass.
- `page/index.html`, `studio.css`, `studio.js`, `preview.js`: the page, and what wears the
  theme.

The page wears the theme of the seeds alone, not the colors that were given to parts, so
that its own text can be read whatever a person tries out. `.expect`, the fingerprint that
keeps a later version of the library from other colors, is not in a snippet unless "Keep
exactly these colors" is on: a link always has it, and the page says when a link gives
other colors today.

Untrusted input: the text after an address's `#` (`studio_link_fuzz`) and a pasted snippet
(`studio_paste_fuzz`), which anybody can write. `read_link` takes exactly what
`write_link` can give and refuses the rest whole, and `read_snippet` does the same for
`write_snippet`. The page puts what comes back on itself as text, never as markup, and its
content security policy allows its own files only.

## Limits

- A theme holds as many given colors, exemptions and so on as a recipe
  (`libraries/media/theme/README.md`, "Limits and frames"), and a chart has 2 to 8 colors.
- The theme holds colors of sRGB. On a screen that shows Display P3 the field goes on to
  its limit, a line stands where sRGB ends, and a color beyond it is held as the nearest
  that sRGB has, which the page says.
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
  that the screen shows. Only near pure blue is that much more; elsewhere the last tenth
  does little or nothing.
- Not there yet (`plan/phase-12o-theme-studio.md`): a theme with colors beyond sRGB,
  hello-web's display, a guide on the page, and a check with a screen reader.

## Tests

- `studio_core_test` (15 cases): links read back and refused, colors given and taken back,
  the notes, their ways out and pictures.
- `studio_field_test` (14 cases): on both screens, a bound on the difference of
  neighboring columns in every row, through the eyes of the color blind too; how strong
  the field is at each hue; that a color comes back from the knob to the bit, and that the
  sliders reach pure blue; the outline of sRGB.
- `studio_snippet_test` (3 cases): `tests/snippets.txt` has the snippets of the designs in
  `tests/recipes.hpp`, among them each kind of line and what each kind of mend writes,
  with the number of reasons for which the page says that one does not compile.
- `studio_paste_test` (6 cases): each of those snippets read back, in other layouts too;
  each kind of refusal with its line; one cut off at every byte.
- `studio_compiled_1_test` to `studio_compiled_6_test`: each of those without a fault,
  compiled as it is; every color of both modes is the page's.
- `studio_refused_1` and `studio_refused_2`: the compiler refuses each of the others for
  as many reasons as the page gives.
- `theme_studio_page_test` (preset `wasm`, in a headless browser): the page as a person
  uses it, with the keyboard too; that every snippet of `tests/snippets.txt` is what
  "Copy" gives; that 20 moves within a frame draw once; addresses that a stranger wrote.
- `theme_studio_screen_test` (the same way, in a browser told that its screen has Display
  P3): the field, the line and the sentence there, and a window that moves to a screen
  without it and back.
- Both have `tests/sliders.js`: each slider alone from end to end, and that the knob goes
  along the field as the hue's handle goes along its slider, and otherwise stays, and so
  does the strength's handle.
- `studio_link_fuzz`: what `read_link` takes, it writes and reads back unchanged.
- `studio_paste_fuzz`: the same for `read_snippet`, and every refusal has a line of the
  text and a reason that can be shown.

Mutations are in `tests/mutations.json`. When a snippet changes on purpose,
`studio_snippet_test` writes the new file to `snippets_now.txt` in its build directory.
