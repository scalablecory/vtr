# Phase 12q: The website (M5c)

Added on 2026-12-25 at the owner's request: "build a plan phase: a Github Pages website.
it is a showcase of vtr. it should also host the wasm theme studio page. claim the phase
and have a background agent work on it".

What the owner said before that bears on it:
- On the theme studio (2026-12-24): "it should be a static page with no backend. it should
  use wasm, compiled from c++ and running the actual vtr color code client-side.", and "it
  feels genuinely useful, it dogfoods the library, it is an ambitious showcase".
- On the usage guides (2026-12-23): "the goal is that the usage has beautiful exciting UX
  with a confident flexibility and feature set", and "the usage examples would be kept
  up-to-date as code changes, too".

Claude's reading:
- **Who comes:** a C++ programmer who follows a link and gives it a minute. The first
  screen says what vtr is and shows something that only it does; whoever stays finds the
  libraries, each with its first program, and the boards.
- **It shows, before it tells.** vtr's own code runs in the visitor's browser where that is
  honest: the theme studio first, and other libraries that need no operating system. What a
  browser cannot run, such as an image that boots without one, is shown by its recorded
  screen and its source, and is not imitated.
- **Honest.** The README's notice stands on the first page: written by AI agents, reviewed
  by no person, an experiment. No number without its machine and date, no claim that the
  tree does not back, and nothing that reads as an offer to use it: there is no license
  yet (decision 0001).
- **It cannot go stale.** What the tree knows (the libraries, their first programs, the
  boards' levels, the sizes) is generated from it by one command, and a check fails when
  the site and the tree disagree.
- **Static, and all its own.** No backend, no framework, no font, script or counter from
  elsewhere, no cookies: decision 0238's rule for the studio, for the whole site. It works
  below a path (`/vtr/`), since that is where GitHub puts a project's pages.
- **The site wears what it sells:** its colors are a vtr theme, light and dark, checked by
  the theme library.
- **Putting it online is the owner's step.** It makes something public in their name, and
  GitHub's setting for it is in their account. All else is built, tested and shown on this
  PC first. The workflow that publishes starts by hand alone until they say otherwise.
- Placed in M5c, beside the usage guides and the studio that it shows (decided by the
  lead). It does not hold up M5. The alternative was a milestone of its own.

## Items

- [ ] A rough first page for the owner to see, before the work around it: the first screen,
  one live piece, the way to the studio. Their remarks go here.
- [ ] A decision record, a proposal until the owner accepts it: which pages there are, what
  is generated and from what, where the sources live (the site is a composition: it may use
  all of the tree and nothing depends on it), how a guide's Markdown becomes a page with
  code of our own (a third-party tool needs its own record), and what runs live.
- [ ] The build: one command makes the whole site in a directory, from a clean checkout,
  the same bytes each time. A page is served from below `/vtr/` in its test.
- [ ] The first page: what vtr is, hello-web's program beside its recorded boot, the notice.
- [ ] The theme studio as a page of the site, built from `examples/theme-studio/` with
  nothing copied; a design's address keeps working below `/vtr/`.
- [ ] The libraries: each one with its sentence, grade and first program, found by area and
  by a search that runs in the page; its guide as a page, links between guides kept.
- [ ] The boards: the support pages of 12n, as pages.
- [ ] Live pieces beside the studio: two or three small ones in which a library's own code
  answers what the visitor types or moves. Each has a reason to exist besides being live.
- [ ] Quality, checked and not only looked at: keyboard and screen reader, contrast by the
  theme library, a telephone's width, reduced motion, light and dark, no request to another
  host, no broken link, a first page that is light to load (its size is reported), and
  something to read where scripts or WebAssembly are off.
- [ ] A check in a tier that a changed guide, board or program did not leave the site
  stale, within the tier's time.
- [ ] Publishing: a GitHub Actions workflow that builds and checks the site and hands it to
  GitHub Pages, started by hand. Its actions are pinned by commit. The owner turns Pages on
  and starts it; what they need to do is written down in a few lines.

**Reached when** one command builds the whole site from a clean checkout, its checks pass
in a tier, the studio works as one of its pages below `/vtr/`, the owner has seen it on
this PC, and the workflow is ready for them to start. Being online is not part of it.
