# Self-review: phase 12q, the routes, the error page and GET /items on the website

## 1. Header

2026-12-25. Phase 12q (`plan/phase-12q-website.md`), branch `website-routes`: the routes'
section of the first page, the error page as HTML in place of its picture, the recording's
caption, and `GET /items` in hello-web. Accepted by the lead at `1ce042af3` with one more
change of the wording. Written before the merge, as the lead asked, so what the merge
finds is not in it. Times are local, from git and the session's log.

## 2. Process

**The words of the steps were written six times.** `284947ccd`, `db30c8c5d`, `032daeaae`,
`22f596feb`, `2df74c840` and the last one each changed what the steps say, and each took
the page's expected text, the tests' patterns and some mutation entries with it. The
causes, in order:

- The first version told what the router does, in the router's order. So nearly every path
  that a visitor typed was told that it does not begin with `/items/`. That is true and is
  noise. The owner needed two remarks to say so, and the second had to spell it out: "make
  sure you're thinking of the showcase, not being 'technically correct'".
- After the first remark I explained the sentence better and kept it. A remark that a
  sentence is unclear can mean that it should not be there; I did not ask myself that.
- I tried the paths of the table. The owner typed "asdf", "z" and nothing at all. Those
  three show every fault that the first version had, and they are what a visitor types.
- When the methods and types got their own step, I dropped the word "found" from it. A
  fresh reader then asked whether any path with six characters is answered as `/items`.
  The step had held the comparison that the paragraph above promises, and I had not seen
  that the word stood for it.

**What I would do differently:** write the steps for ten careless inputs by hand, as a
plain list, and have that list read, before any script. It is ten lines, and the answers
of the script are then the test.

**The example had a gap that I could see.** hello-web had two paths with two routes, both
told apart by the type, and none by the method, the commonest case. I listed the table
many times and never asked what a reader would miss in it. I also marked the characters
that decide and left the types that decide unmarked, and marked the methods without
looking two rows up; the lead saw it in a picture.

## 3. Inefficiency

- A gate of 301 s ended just before the wish for `GET /items` came, and the closing one
  took 554 s. That was nobody's fault. The browser tests that I had started after the
  first gate were ended for the same reason.
- The error page was captured again twice after its content was settled: once to name a
  committed build (`65c980951`), once because `hello.cpp`'s lines moved (`37ed82d91`). The
  capture belongs after the last change of `hello.cpp`, and I took it before.
- Finding where 9.4 ns came from took several commands: the record says that the
  prototypes are "kept out of the tree", and the README gives no command. The harness was
  in the ignored `build/` of another worktree, which goes when that worktree is removed.
  The site shows a number that nobody could have taken again a week later.
- The expected texts of the page tests are changed by hand, a line at a time, because the
  hook (rightly) refuses a script that writes them: 6 edits for one round, 8 for the next.

## 4. Rework

- **A comparison after escaping.** `routes.py` escaped a type for HTML and then looked for
  it among the types not escaped. No route of hello-web shows the difference. The test
  with the type `a>,b`, written for another fault, did. A test input with a character that
  the output format treats specially is worth having wherever text is put into a page.
- **An index that starts at 0.** I listed the entries to run again with my own numbers
  from 1 and gave them to `mutate.py --only`, which counts from 0. The run left out entry
  57 and took one that had not changed, and its "22 of 22 killed" went into my report. I
  saw it only when I wrote this down; the entry was run afterwards.
- **A mutation run on an unfinished merge.** The merge of main stopped at `PLAN.md` in a
  background job, and I started the mutations in the same step in which I read that job's
  output. Nothing went wrong, since the conflict was in a generated file. The rule is
  there (read the result first), and I did not follow it.
- `error_pages_mutations.json` had an entry made stale by a second `if wrong:` of mine;
  the commit check found it.

## 5. The work product

- The page says what the router does in words of its own, in `routes.js` and, for the
  example without a script, in `routes.py`. The page test compares the two for the
  example. The words could be in one place, had the build run the script; it has no
  JavaScript engine, and one sentence does not pay for one.
- What holds the page true is good: the compiler's own table, through `table_steps.hpp`,
  against the page's. It found nothing wrong in this stretch, and `GET /items` needed no
  change to it.
- `hello.cpp`, its captured error page and the time on the page can each become old by
  themselves. The first two could be compared when the site is built (open in the plan).
- `list` returns a span into the store. It is the shortest form that `web` has, and the
  guide's hazard (a span is read after the handler has returned) does not apply: the store
  lives as long as the program.

## 6. Scripts and tools

- `tools/browser/look.py` clicks and scrolls but does not type. For the pictures of typed
  paths I made a copy of the site with a script of its own in it. A word
  `type=SELECTOR=TEXT` would have spared that, twice.
- The page tests' runner could write what the page gave beside the expected file, or
  replace it when asked (`--accept`), after showing the difference. Several rounds of hand
  edits on two files would have been one command.
- The matcher's timing harness (`wall.py`, `wall.cpp`, `gen_tables.py` and two more files,
  746 lines with the tables) should be in `libraries/net/web/benchmarks/`, with
  hello-web's table read from `hello.cpp` as `routes.py` reads it. Then the site's number
  has a command.
- `mutate.py --match 'routes\.(py|js)'` selects by the file's name and would have spared
  the wrong numbers of section 4. I did not look at its help; nothing has to be built.
- The hook against shell edits refused a script that wrote `build/reader/vtr/index.html`
  by a relative path, while its message says that files under `build/` are not affected.

## 7. Instructions

- The worker file says of "a retake of screenshots or a GIF" that it comes "after every
  item of the batch that draws into the pictures". A captured page is the same, and so is
  anything with line numbers of a source file in it.
- No rule says how text that answers a visitor is tried. The owner's own first inputs were
  three careless ones.
- "Copy every number ... from the file that records it" was not enough for the 9.4 ns: the
  record held the number, the machine and the load, and not the command.

## 8. Recommendations

- agent: text that answers what a visitor types is first written as a list of careless
  inputs (nonsense, one letter, nothing) with their answers, and that list is read by
  somebody before the code is written.
- agent: a remark that a sentence is unclear is answered first with "can it go?".
- agent: a capture with line numbers in it is taken after the last change of that source.
- rule (`readme.md`): a measured number names the command that gives it, and the command
  runs from a checkout.
- code: the matcher's timing harness into `libraries/net/web/benchmarks/`.
- script: `look.py` types text; the page tests' runner accepts a new expected text; the
  shell-edit hook and `build/` by a relative path.
- skill (`merge-worker`): a cheap fresh reader (six pictures, 19 s) before the tests of a
  text, and not only at its end.
