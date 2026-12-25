# Phase 12q: The website (M5c)

Added on 2026-12-25 at the owner's request: "build a plan phase: a Github Pages website.
it is a showcase of vtr. it should also host the wasm theme studio page. claim the phase
and have a background agent work on it".

What the owner said before that bears on it:
- On the theme studio (2026-12-24): "it should be a static page with no backend. it should
  use wasm, compiled from c++ and running the actual vtr color code client-side.", and "it
  feels genuinely useful, it dogfoods the library, it is an ambitious showcase".
- On showcases (`INTENT.md`): "designed to instantly hook interest with something real",
  and hello-web is the project's current face.

Claude's reading:
- **Who comes:** a C++ programmer who follows a link and gives it a minute. They see what
  vtr is and why it is striking, can touch something, and can pass the link on. It is a
  showcase and not a documentation portal: a list of libraries is no first page.
- **It shows, before it tells.** hello-web leads: one C++ file, and the machine that boots
  from it. vtr's own code runs in the visitor's browser where that is honest, the theme
  studio first. What a browser cannot run, such as an image that boots without an operating
  system, is shown by its recorded screen and its source, said to be a recording.
- **Honest.** The first page says that this is an experiment, written by AI agents and
  reviewed by no person, in words made from the owner's (below). No number without its
  machine and date, no claim that the tree does not back, and nothing that reads as an
  offer to use it: there is no license yet (decision 0001).
- **The page comes before its machinery.** Part 1 is small, by hand where that is quicker,
  and good enough to be online. What the tree knows and a page repeats (a program, a size,
  a table) is read from the tree when the site is built, so that it cannot go stale.
- **Static, and all its own.** No backend, no framework, no font, script or counter from
  elsewhere, no cookies: decision 0238's rule for the studio, for the whole site. It works
  below a path (`/vtr/`), since that is where GitHub puts a project's pages.
- **The site wears what it sells:** its colors are a vtr theme, light and dark, checked by
  the theme library.
- **Turning it on is the owner's step,** since GitHub's setting is in their account and the
  page appears in their name. They are told in a few lines what to press as soon as part 1
  is ready. It waits for no other phase, and not for the studio's open items.
- Not asked for, so not here: a blog, an API reference, visitor counts, a domain of its own.
- Placed in M5c, beside the usage guides and the studio (decided by the lead). It does not
  hold up M5. The alternative was a milestone of its own.

## Part 1: the first page and the studio, ready to be online

- [x] A rough first page for the owner to see, on this PC, before the work around it: the
  first screen, hello-web, the way to the studio.
  - [x] The owner's remarks on it (2026-12-25), done on the page the same day:
    - "Lets find a different way to put "It is an experiment, written by AI agents and
      reviewed by no person." block in the header area. Lets not duplicate the "Who wrote
      it, and who checked it" area, and lets make the "Who wrote it, and who checked it"
      feel more like a disclaimer, maybe a little warning icon or something."
    - "I love the live demo gif with highlights. Brilliant. There are some sizes, when it
      moves to stacking instead of side-by-side, where the gif (sizing to take full width
      now) takes up too much of the vertical space."
    - ""Here the same C++ runs in your browser." is a really compact info drop: there's no
      indication wasm is being used before now. In the same spot, call out that this page
      is running VTR in wasm. This section should also call out the high fidelity color
      behind it, that it is not just some HSL picker."
    - Claude's reading: a marker in the header, "AI-written experiment", leads to the
      disclaimer, and only there is it said in full. The recorded screen is bounded by the
      window's height too, and is in sight whenever a line is chosen, from 360 to 1400
      pixels wide and from 600 high. The page says that it runs vtr once the module has
      come. Strips show how light the slider's colors are and those of HSL.
  - [x] The owner on the disclaimer (2026-12-25): "the disclaimer reads a bit too strong
    now. lets soften it. my intent is to show (make better words) "this is made by AI,
    it's riddled with bugs and its code has not been reviewed by a human. it has been
    guided (in places) design by an experienced systems engineer but only so much. this
    isn't intended to be used for professional projects. this is an experiment in
    long-running, autonomous agentic orchestration against hugely complex code bases and
    is intentionally hands-off. please don't misuse it." -- the vibe i want is an honest
    excitement of an experiment with a clear disclaimer that this is not making promises
    it wasn't intended to keep." Claude's reading: the page has words of its own, no
    longer the README's, on a quiet tint.
  - [x] The owner on the comparison with HSL (2026-12-25): "the HSL comparison gradient
    should be with the text, not next to the controls."
  - [x] The owner on the sizes (2026-12-25): "for sizes on the website, see how they are
    grouped and decide if there's something more clear. it's odd to have HTTP/3 and QUIC
    grouped together, but HTTP/2 and TCP aren't. then HTTP/1 and URI are grouped. it just
    feels inconsistent." The lead's decision: a row is one thing with a name, the rows
    stand in groups by layer in the wire's order, each group with its sum, and what
    several rows share has a row that says so. The page and the table of
    `showcases/hello-web.md` have the same seven groups
    (`tools/readme_image_parts.json`); on the page a group opens to its rows.
  - [ ] What the owner says of the page as it is now.
- [x] The first page (`examples/website/page/`): what vtr is in a sentence, hello-web's
  program beside its recorded boot, what is in that image, the studio, the notice. A line of
  the program, chosen, lights up what it did on the recorded screen; a slider gives the page
  another color.
- [x] The theme studio as a page of the site, built from `examples/theme-studio/` with
  nothing copied; below `/vtr/` a design's address, the snippet and a pasted one work.
  - [ ] The studio's page has no link to the first page: it is the same page wherever it is
    served, and a link would be a change to the studio.
- [x] The build: `tools/check.py build -p wasm website` makes the site in a directory, and
  its tests serve it from below `/vtr/` in a headless browser (`website_page_test`,
  `website_keys_test`).
- [x] Quality, checked and not only looked at: keyboard, the names a screen reader gets,
  contrast by the theme library, a telephone's width, light and dark, no request to another
  host, no broken link, the first page's weight (877 KB, 815 of them the recording), and
  something to read where scripts or WebAssembly are off.
  - [ ] No person has used it with a screen reader or on a telephone, and no browser but
    Chromium's has shown it.
  - [ ] Reduced motion and a browser without scripts are in the page's source, and no test
    runs a browser set so.
- [ ] Publishing: a GitHub Actions workflow that builds and checks the site and hands it to
  GitHub Pages, its actions pinned by commit, started by hand until the owner says
  otherwise. `.github/workflows/website.yml` is written, and the lines for the owner are in
  `examples/website/README.md`, "Publish it".
  - [x] The pages hold with a runner's fonts. Its first run (2026-12-25) installed, built
    and started Chrome, and failed: with the wide letters of Linux the studio's rows and
    buttons wrapped and moved. They no longer do, both page tests run with wide letters
    too, and a run that fails leaves its logs and pictures of the pages.
  - [ ] No run has passed yet, and none has shown whether Pages takes the folder.
- [x] A short decision record, 0258, a proposal until the owner accepts it: where the
  sources live (the site is a composition: nothing depends on it), what is read from the
  tree, and how it is published.

## Part 2: more to see

- [ ] First, from part 1's self-review:
  - [ ] A script look.py in `tools/browser/` builds a site, serves it and takes named pictures by address,
    size and light or dark, down to a telephone's width; it says which picture was not made
    and leaves no old one behind.
  - [ ] `run_page.py --write-expected` shows the difference and writes what a page reports
    into its expected text; a page test can run one of its cases.
  - [ ] A tier runs the site's and the studio's page tests when the theme and color
    libraries, `hal/wasm`, hello-web's program or the pages change. No tier runs the wasm
    preset today, so such a change can break the public site with every tier green.
    `tools/ci/` is asked of the Linux lead first (`plan/briefs/windows-pc-notes.md`).
  - [ ] A chosen chip in the studio is as wide as before it was chosen (its bold text moves
    the chips after it).
- [ ] Two or three small live pieces beside the studio, in which a library's own code
  answers what the visitor types or moves. Each is worth having besides being live.
- [ ] The libraries: each with its sentence, grade and first program, by area, read from
  the tree. Whether whole guides become pages is decided when this is seen: a link to the
  guide on GitHub may serve as well, and needs no Markdown translator of our own.
- [ ] The boards: 12n's support pages, read from the tree.
- [ ] A check in a tier that a changed guide, board or program did not leave the site
  stale, within the tier's time.

**Reached when** both parts' items are done and the owner has what they need to turn it on.
