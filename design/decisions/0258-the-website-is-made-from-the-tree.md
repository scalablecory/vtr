# 0258: The website is made from the tree and published by hand

- Status: proposed
- Date: 2026-12-25
- Phase: 12q
- Governs: `.github/workflows/`, `examples/website/`

## Context

The owner (2026-12-25): "build a plan phase: a Github Pages website. it is a showcase of
vtr. it should also host the wasm theme studio page." The rest is Claude's reading
(`plan/phase-12q-website.md`). Three questions had to be answered before it could be built:
where its sources live, what keeps a page from saying what the tree no longer does, and who
publishes it, how and when. What a page may load is settled: decision 0238 item 6.

## Alternatives

1. **Where the sources live:**
   - (a) `examples/website/`: a composition like the theme studio beside it. The tools that
     look over components, their tests and their mutations find it with no new rule.
   - (b) `docs/` or a branch `gh-pages`, which GitHub can publish as they are. The built
     files, the studio's module among them, would be committed.
   - (c) A repository of its own: it could not read the tree, and would go stale.
2. **How a page repeats what the tree knows:**
   - (a) One script fills pages written by hand in and refuses what it does not find.
   - (b) A site generator, of our own or another's: a handful of pages does not pay for
     the first, and the second is a dependency.
   - (c) By hand, with a check that compares: the numbers change with every measured image.
3. **The colors:**
   - (a) A program prints the sheet from a checked theme; the sheet is committed, and the
     program's test compares the two.
   - (b) The build runs the program: the preset `wasm` would need a second compiler for this
     machine, which 0238 item 5 refused.
4. **Publishing:**
   - (a) A workflow that a person starts.
   - (b) The same on every push to `main`: a page that nobody looked at would be public.

## Decision

1(a), 2(a), 3(a) and 4(a).

- **1. A composition.** `examples/website/` depends on hello-web's source and pictures, the
  showcase, the root README and the theme studio, and nothing depends on it.
- **2. Read at build time.** `make_site.py` reads the program, the README's words on the
  license, the sizes and their dates, and the recording with its date and speeds. The
  places on the recorded screen that a line of the program lights up come from the picture
  itself, read by the reader of the image's own tests
  (`tools/test-runner/screen_text.py`). What is written by hand, a sentence for each line
  of `app_main`, is in `lines.toml`. The libraries come from the index of the guides and
  the guides, the boards from their support pages (`lists.py`), so a new one needs no
  edit. Whatever is missing on either side ends the run.
- **3. The colors are a vtr theme**, from one color, checked by the compiler. A visitor can
  give the page another one, which the studio's module works out in the browser.
- **4. The site is one folder**, made by the target `website` of the preset `wasm`. The
  studio is in it as its own target makes it, and only the way to the other pages, the
  same as theirs, is added above it with its style sheet. Every address in the folder is
  relative, but for those of the page and its picture that a link shows elsewhere.
- **5. Published by a workflow** (`.github/workflows/website.yml`), started by hand, from
  `main` alone, after the site's tests passed there. Its actions are pinned by commit. The
  job that builds can read the repository and nothing more; the job that publishes runs no
  code of the tree.
- **6. Turning it on is the owner's.** Until GitHub's setting names Actions as the source of
  the pages, the workflow publishes nothing.
- **7. The first page previews; each showcase has a page.** hello-web, the theme studio
  and Contour each have a title, a sentence or two, something to look at or to move, and
  one way on. An address that named a part of the first page which is on hello-web's leads
  there.
- **8. The first page plays the opening of the recording**, cut from it when the site is
  built (`opening.py`): its frames up to the first that stands for a second, which then
  stands for three; the pictures are not encoded again. A still picture would weigh 16 KB
  and not show that the machine boots; a second recording would have to be taken and kept
  beside the first.

## Consequences

- A new recording or a changed `app_main` can ask for an edit of `lines.toml`; the test says
  which line.
- The sentences in `lines.toml` and the page's own are checked by nobody but their readers.
- The studio's own page has no way to a site; only the site's copy does, so another shape
  of the two lines where it is put in ends the run until `make_site.py` knows it.
- The opening is nine tenths of the first page's weight before a visitor scrolls (415 of
  457 KB), and half of the recording's.
- We look again when whole guides are to be pages, which would need a translator of Markdown,
  and when the owner wants the site to follow `main`.

## Evidence

2026-12-26: `website_first_test`, `website_hello_test` and `website_keys_test` serve the
folder below `/vtr/` in headless Edge and use the first page and hello-web's; the theme
studio opens there from the first page's link with its color, and takes a pasted snippet.
`website_make_test` holds the opening against the recording's frames. The workflow has
published (2026-12-25, d01da9165); it has not run with items 7 and 8.
