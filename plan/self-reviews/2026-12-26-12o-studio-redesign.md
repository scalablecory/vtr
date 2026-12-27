# Self-review: the theme studio's new layout and its third color on the page

- **Date, task:** 2026-12-26, phase 12o: the studio good on a large screen and plainly a
  page of the website; then no fourth column, a larger gradient, and a third color.
- **Branch:** `worktree-agent-a10d4237e4d86514c`, reviewed at 9135be385. The lead merges
  it with a conflict in `PLAN.md` alone.
- **Lead's notes:** the gate of `theme` passed; its three failing page tests were those of
  the old page. The wasm page tests and `theme` run on every preset in the round after the
  merge.

## The rounds, and what each cost

Times are those of the commits and pictures; the work began at about 13:28.

| Round | Until | What it was | What it cost |
|---|---|---|---|
| First look | 13:44 | the site's style, four columns at 1920 | 16 minutes, a fresh reader and a test of all sizes for a layout that did not stay |
| The lead's five remarks | 13:53 | edges of the title, room at 1280 by 800 | 9 minutes, polish of the same four columns |
| The owner: no four columns, a larger gradient, a third color | 14:05 | three columns at most, drawn from sketches; a stand-in for the third color | 12 minutes |
| The owner: a third for Neighbor and Split too | 14:46 | the real module, the stand-in out | 25 minutes of small wins and waiting for the module, then 11 to merge and test it |
| The end | 15:41 | mutations, merges, gate | 55 minutes, of which 24 were two mutation runs and 8 the gate |

**What an earlier picture would have saved.** The owner's first words were that the page
is not good "when it's fullscreened". I read that as "use the width" and answered with
more columns. They meant that the gradient is what they came for. Three sketches at 1920
by 950 (four columns, three, the gradient large) take five minutes and show the difference
at once. The first look, the fresh reader and the lead's five remarks, 25 minutes, were
spent on the one that lost. The sketches came in the second round, and that round was
right the first time.

The third color had the same fault in small. "Triad only shows a second color" was built
for the triad alone. The two dots that I drew on Neighbor and Split said that these had
two partners as well, and choosing them brought one. A look at my own picture with "what
does this promise?" would have found it before the owner did.

## Rework

- **A test that did not parse** cost three runs of a minute and two rounds of probes: I
  declared `patches` twice in `page_test.html`. The runner said "no report from the page",
  as for a page that hangs, and I first suspected the new module.
- **The keys test lost a case without failing.** With a third color the code box has one
  more line to take back, so the test no longer emptied it. Only a mutant that survived
  showed it.
- **18 mutations refused at the start:** I had changed a sentence of the sample and not
  renewed `keys_test.txt`. One run of the page's four tests before the mutations would
  have said so.
- **I told the lead of a directory of pictures that did not exist.** Since then: `ls`
  before a report names a path.
- **`check_site.py` refused my new test** after the merge, because no step had it. Right
  of it; whoever adds a page test must know that list.
- **Two mutations of the website** named a test that no longer killed them. I found it
  only because I ran the entries of every sheet that I had touched.

## What the next worker on the studio must know

- **The gradient comes first.** The owner accepted this layout. Whatever is added takes
  its room from the previews or the code, not from the field; `theme_studio_steady_test`
  holds the field as the largest area and three columns as the most.
- **`fit()` and the compact rules are a budget.** At 1920 by 950 the longest usual snippet
  ends about ten pixels above the window's edge. A line more in the form or in the code
  breaks a promise, and the test says which. From 1640 to 1919 pixels the form's rows wrap
  and the code goes below the window: known, and in the report.
- **Nothing pressed may move the rest.** What comes and goes keeps its room (`.away`,
  `visibility`, words laid over each other). A new control goes into `acts` of the steady
  test.
- **`site.css` is shared.** A change there is a change of six pages: run `check_site.py`,
  two minutes.
- **The page decides no color.** What a choice brings is the module's
  (`studio/design.cpp`); the page asks `third`, `can_find_third`, `other_partner`. Parts
  of a color that the theme has not are `.away`, and the arrow keys pass over them.
- **Expected texts are rewritten with `VTR_PAGE_WRITE=1`, and the diff is read.** A line
  that is missing or shorter there is the only sign that a test lost a case.

## The work product

`studio.css` is long, with four tiers and two sets of rules for low windows. It could be
two files, the page and the previews. Not worth doing now. The part "Team plan" is called
"Third button" by the module, and it is a tag; one word in `studio/names.hpp`.

## Scripts and tools

- `run_page.py`: a module that does not parse should be reported as that, with the
  browser's message, not as "no report from the page" after a minute.
- `mutate.py --only new` refuses a whole run for one oracle that fails; it could run the
  entries of the other oracles and name the rest.
- `mutate.py --union` with two conflicted specs takes the second for a version of the
  first and ends in a traceback. It should refuse and say "one spec at a time".

## Recommendations

1. **Rule** (vtr-worker, "Work that the owner looks at"): for a layout, the first thing
   shown is two or three sketches at the owner's own window size, before a test, a reader
   or a mutation.
2. **Rule:** a fresh reader and tests of sizes come after the owner has chosen the layout.
   The tests of what will not change come first, as the rule says now.
3. **Rule:** when a wish names one of several equal things, look at the others before
   building.
4. **Script:** the three points above, `run_page.py` first.
5. **Code:** the name of the third's part.
