---
name: usage-guide
description: Writing or updating a vtr component's usage guide (USAGE.md), its tested real-world examples and its shippable or informed-demo grade, and bringing its README to the common shape; the per-component and per-batch procedure of phase 12l. Use for a batch of phase 12l, for a new component's guide, and when a change to a library makes its guide stale.
---

# A component's usage guide

The bar is the owner's: usage with "beautiful exciting UX with a confident flexibility and
feature set". The guide is judged by whether a person enjoys reading it and then writes
the program, not by whether the steps say `ok`.

Read first: `plan/phase-12l-usage.md` ("What each component gets", "The rubric"),
`.claude/skills/new-library/usage-template.md`, `.claude/rules/readme.md`, and one
finished guide of the same kind (`libraries/USAGE.md` lists them). Take its shape, not its
sentences: the voice is yours. A component in the phase's "Short form" list takes the
template's short form. The title's words stand alone in lists (`libraries/USAGE.md`, the
website): they name the thing before any image, so that a stranger knows what it is.
`tools/usage/usage.py status NAME` says what is left, with reasons, at any point.

## 1. Find the tasks

Read the README, the public headers, the examples and the tests. Then list what someone
uses this for, from evidence, before you write any code:

- its callers in the tree (`git grep 'vtr/<name>/' -- libraries hal examples platforms`),
  hello-web and the collector first: what do they do with it, and what do they wrap
  around it?
- the first page of the documentation of two or three comparable libraries: which tasks
  do they lead with? Take the tasks, never the text or code.

Choose the first program and one to three tasks, more only for a large component. Prefer
the one that a real caller has over the one that shows a feature.

## 2. Write the examples, then the guide

- Write each example as you wish it read. Where it does not compile, change it to what
  the API takes and note the wished-for line: that is a friction.
- Build and run on linux-gcc, then write the `.out` file (the template says how). A
  hand-checked result (a value from the standard, a second tool) beats one copied from the
  program.
- The first program meets something real where a PC has it: Linux itself behind a TUN or TAP
  device (`tools/netns/example_net.py`), a file, a port, in the pieces in which the system
  gives them. A simulated peer sends what we expect; it belongs under "Testing your
  program" (the owner, 2026-12-25). Try it by hand with the peer before writing its test,
  and type a session that the guide shows once in a terminal: a driver has none, and a
  background program that a shell stops passes there.
- Rewrite or delete the examples that are there. One that only exercises the API is a
  test: check that a test covers it, then remove it. A `FOOTPRINT` moves to the smallest
  one left.
- For a library that keeps data, before the page is written: a table of each example's calls
  against their failures (what does this line do when the call before it failed, when the
  card is somebody else's, when the table is not there?), and a second reader of the
  examples alone. Three storage examples lost data, and the prose around them was written
  twice.
- Two questions of each example before a reader sees it: "what if this is called again after
  it failed?" for each call, and "what does this read when the wire is loose, high or low?"
  for each pin.
- For a library that answers "is this genuine?", the example with the forgery is the first
  to write: the refusal stands beside the success. It takes its keys from the real source
  of entropy, and prints only what does not depend on them.
- A recorded output shows that a program did not change, not that it is right: ask the
  reader with the code what it should print, before showing it.
- Before a wish goes into 12m, look for a decision on the matter
  (`design/decisions/README.md`): two asked for what decision 0124 refuses.
- Write the guide around them from the template, then `tools/usage/usage.py sync NAME`.
- Read it from the top as someone who has never seen vtr. Cut what they do not need yet.
- A new or changed call goes to a fresh reader who is asked to write the program that breaks
  it, before the guide is written: two guides were written twice for what that found.
- Show the comparison that goes against the library too, with its numbers, and say what to
  use instead: `gheap`'s opening once promised what plain `malloc` does better. Before you
  settle on the first program, write and run it on what the reader has today: the
  platform's plain call or the standard library, none of ours (another vtr component comes
  second: `rio` won against `iocp`, and a blocking `recvfrom` had not been tried). Lead
  with what the library wins, and put a line in the batch's notes for each component:
  `today: <what they use>, <the numbers, or "not measured: why">`.
- For a driver, a processor or firmware, the first page answers "does it work on my
  machine?" with a short table, "Where it works today": each machine that a reader is
  likely to have, and tried, not tried, or no and why. Beside it, in one sentence, what
  only a model has shown. `xhci`'s reader had a PC and a Raspberry Pi, and learnt on the
  last page that neither works yet.
- A watcher or a loop over several devices is tried with one that hangs, one whose contact
  breaks while it is being asked, and a stop meanwhile.
- Then read it as someone who wants it to be wrong. Most of what the pilots' reviewer
  corrected was a claim true of the example and false of a reader's program. Check each
  sentence that says what the library does against the header or a test, each loop against
  a fault that would keep it going, each number against what prints it. List the claims
  that you cut or corrected in the batch's notes; an empty list means the pass was
  skipped.
- Write a program for each piece of advice ("do this instead", "limit that, not this"),
  which does it as a reader would, under ASan, or TSan for threads. A guide's own
  recommendations are its most dangerous statements: three of `time`'s and `arena`'s
  caused the harm that they warned of.
- An image test that types to the guest is run five times under load on the day it is
  written (`check.py test --repeat 5 --load N`): alone, one that hangs in 1 of 5 passes.
- Run the code that people will copy on other input than yours: the same bytes cut
  elsewhere, all of them in one piece, another order, empty, 0, a negative, a fraction,
  swapped ends; a count or length that a stranger chose, which needs a limit of its own, or
  an address that they chose, to which you would send; a resource that runs out, and each
  lender destroyed first; one object used for two things; a parameter left at its
  default; a callback that comes again with the same content; a run of days, a start that
  comes late, a stop at every wait. List what you ran.
- What ends the demo (a time limit, a cancel) stays in `main`, never in a function that
  people will copy. Run a handler, callback or loop on each way that its program can end.
- A call that erases or overwrites stands behind a person's decision, never behind an error:
  `fat`'s log once formatted any card that it could not mount. Run it on a medium that
  another system wrote, on a full one, and with a read that fails once.
- An example that takes a file never overwrites its input (`std::filesystem::equivalent`,
  before it opens anything), tells what it cut or left out, and returns non-zero when it
  failed. It writes a file as `X.part` and gives it its name when it is whole. One that
  prints its answer to what somebody typed ends with `vtr::end_of_output`; one that tells
  a story, without words or input, needs none. Before its guide is written,
  `tools/usage/careless.py NAME` runs it as people do who take no care, and its `bad`
  lines are repaired; read each `look`. The gate runs it over changed examples too. A
  clean run is not enough: it knows nothing of the formats (a header that says 0 bytes),
  of what is right, or of two runs at once.
- For each first program, from its first draft, answer these eight in the batch's notes, a
  line each, and use it once for a task of your own, with its output in a pipe:

  | | The question |
  |---|---|
  | Lost output | Does it look at the last write and the close (`/dev/full`)? |
  | Cut input | Which ways of ending has this loop, and does the answer tell them apart? A terminal's line ends at 4095 characters. |
  | Half a file | What lies there after a failure, and does the second run work? |
  | Names | Is it the same under `./x`, from another folder, and for each file that the program makes itself? |
  | Numbers | Is the whole word read (`1,5`, `10x`)? |
  | Size | Does it read to the end, or to the size? A file in `/proc` says 0. |
  | Reach | What would the reader's own data do here? |
  | Waits | What may somebody else change while this `co_await` waits, and is the answer after it still about the same thing? |
- A program that awaits between a look and an answer or a write gets a test that includes
  the program and changes the world at each turn of the loop
  (`libraries/security/passwords/tests/passwords_club_test.cpp`): a sign-up was taken
  over in such a gap. Where a call's answer is a verdict (a password, a permission), try
  the WRONG one through all that takes an answer: `when_any`, `within`, `std::optional`,
  `std::expected`, a `task<bool>`. What compiles is run, and never says yes.
- A file with a secret is made with its rights, not given them after.
- For each `if (!x)` in code that people will copy, list the errors that reach it: a failed
  read is not a missing file, and a pause meant for one failure may serve all. The same for
  each `(void)` and each result dropped: what does it say when something is wrong?
- For each sentence under "When it goes wrong", ask what is true after a power cut, and
  after the peer keeps what it was lent.
- A header in one component's `examples/` is not included from an image's demo (`ci.sh
  deps`): the example's folder gets a file whose functions take plain library types. Run
  `deps` after the first commit that adds an include.
- Code or a table that names a cause ("no server answers") is checked the other way too:
  for each reading, list every path in the source that gives it. An answer that two causes
  share names both.
- Write one program that uses the component beside another one, as a real program does. An
  example's peer greets, stays silent, hangs up and resets, each once.
- An example that must call something "so that it works" before each run names a defect: file
  it before the guide goes to a reader. A claim from a sweep says which party was watched.
- A cost section measures the call that the guide recommends, not the cheapest one. An
  example whose output is a compiler's (frame sizes) has none under `CMAKE_CXX_FLAGS OR
  WIN32` (`dhcp`'s CMakeLists.txt): windows-clang is Clang too, and `ci.sh deps` fails
  where it is configured.
- A program that writes to a medium writes only where it finds its own mark, or where a
  person has said so by name. A block of zeros is not free. Its output shows the refusal, on
  a medium that holds something of somebody else's. After a lesson like this about one
  example, search the others for it in the same batch.
- At the first `co_await` of the guide, one or two sentences: what allocates, what does not,
  and how large the frames are with Clang and with GCC (`tools/frames/frames.py list` on the
  example).
- The opening says first what only this library gives; then, in plain type, when something
  else is the better way.

## 3. Grade it

Use the rubric's five points and grade the API as it is. "Informed demo" is the
expected grade for most and no fault of the guide; "shippable" is a claim that a second
reader checks, who gives a grade of their own and is not told yours before.

A friction is the example's line and the point it breaks, never an opinion alone:

```markdown
- `parser.feed(std::as_bytes(std::span(text)))` breaks 1: the text has to be made bytes by
  hand. Wanted: `parser.feed(text)`.
```

- Give each friction its own item, in the guide's "Where it stands".
- Something missing altogether (point 4) is shown by the line that stands in for it. When
  no line does, quote the README's words for it (at least three):
  `- "wants lookup tables for 8- and 10-bit inputs" breaks 4: ...`. The README has to say
  it first.
- For a coroutine, protocol or allocator library, answer the owner's three questions (the
  rubric, "Cost counts"); a bad answer is a friction or a gap.
- A friction that several components share (errors without text, models under `tests/`) is
  one "Shared" item of 12m, which links each of their guides and holds the line; the
  component's item points to it.
- Fix no API here, public header, source or test of the library. A defect found is an open
  item in the component's phase. A mutation entry for an example that you fixed is allowed.

For an informed demo, add one item to `plan/phase-12m-apis-from-examples.md`. So does a
component of either grade that has a `config-valid` or `test-files` entry in
`tools/check-release/ratchet.json`:

```markdown
- [ ] `<name>` ([guide](../libraries/<area>/<name>/USAGE.md)): <the change that would help
      most, in a sentence>.
      Target example: examples/<name>_target.cpp (new): <what it does that today's cannot>.
      - `<friction code, as in the guide>` breaks <point>: wanted `<line>`.
      - "<gap, as in the guide>" breaks <point>: wanted <what>.
      - Holds <each point that nothing above breaks>: <why, in a line>.
      - Held by the release check: `<item in ratchet.json>`.
```

The target example is written in 12m, not here. Leave its path out of backticks: the file
does not exist yet.

## 4. Bring the README up to date

- Check every claim against the code: features, entry points, `## Files`, limits, frames,
  hazards, "Not supported", the errors, the decision numbers. Fix or remove what is stale;
  move history to the CHANGELOG. A claim that is right where the code is wrong is a defect
  to record, not to reword.
- Give it the sections and lines of `.claude/rules/readme.md`, and remove the component's
  entries under `headings` and `names-line` in `tools/check-release/ratchet.json`. Never
  add one. An old example that you deleted may have an entry in `tools/lint/ratchet.json`,
  and `deps` fails until it is gone: `tools/lint/source_lint.py --prune` removes it (check
  that its diff shows only files you deleted), and nothing is ever added there either.
- Link the guide in the opening: `[USAGE.md](USAGE.md) shows it in use.`
- Verification is at most fifteen lines; the rest goes to `tests/README.md`.
- Add a line to the CHANGELOG for the guide and the examples.

## 5. The two readers

Before they start: each of the README's "Known hazards" is in the guide or left out on
purpose, and the drivers of any part that an example talks to are read for the values they
refuse. A reader's advice on the guide's form (the first program first, the grade last) is
not taken: `usage.py status` holds that form.

Two fresh `general-purpose` agents for each guide, started together when its draft is
ready, and for a batch's pilot before the other guides are written: a wrong sentence there
is copied. For a new API, a reader gets its header and the examples before the guide is
written out and before the mutation entries: that finds the faults of the calls while they
are cheap to change. Every example, new or existing, goes to the second reader before the
prose around it is written, asked what it does over a real transport with partial reads
and writes (an in-memory test shows neither), what ends each wait, and what an input
longer than the example's does. A test example returns non-zero on any wrong answer, and
that reader checks it does. Every size and frame the guide states is measured first
(`probe.py --sizeof`, `frames.py list`), never estimated. The second reader gets the error
table and the cost paragraph as soon as they exist, beside the examples, to check each row
against the code path it cites, the streaming and connection paths included. A defect a
reader files comes with a probe that runs. An error table is written from the code paths
that produce each error (a mapping in another component included), never from the header
comments, and each row names its file and function (the one with the `status =` or
`++stats`), not a line number, which every fix to the file moves. A library defect a
reader finds goes, unticked with its probe, to the phase of the milestone the component is
on the path of, not to 12m, in the same commit as the README hazard that names it (a
hazard that is a defect, not a design choice, is always such an item); ask the lead when
unsure. The reader against the code gets a list to follow: every `try_acquire`, every
`(void)` and every unchecked value in every example, and what reaches each.
`usage.py numbers` runs again after each reader's corrections. The tests "Testing your
program" names come from `check.py list NAME`. Before the readers see a server example, it
runs under `ulimit -n 64` with many clients, and with its peer absent: both must end, not
hang or spin. A program that meets a server is tried with the server late, silent, full
and restarted with other data, and with an outage of 2, 5, 12 and 40 s: a simulated
network hides the outages of middle length. A measured time that does not grow with its
cause is explained before it stands in a table. When the guide says that a program runs on
several boards or systems, each is a target in the tree. An example that derives from a
library's class to add a member names a gap of the library. Each command that the guide,
the README or a message of the program prints is typed once as it stands. The newcomer
sees the page alone and cannot
find a sentence that is clear and wrong. The second reads it against the code:

> Read `<path>/USAGE.md` against the code: find each sentence that is false, or true of the
> example and false of a reader's program. "Then X happens": follow it to its end, through
> the platform, until nothing runs. "It needs A and B": list every refusal and panic on the
> way. "First A, then B": find what gives the order. "Ask C, it tells you": find each path
> on which C does not look. For each default it recommends, read the README's hazards; for
> hardware, the errata and the data sheet: for each flag that the driver waits for, what sets
> it, what clears it, and what happens when it is already set. In the examples: a refusal
> ignored, a wait without an end. Findings in order of harm, each with the sentence, the
> code against it and the right wording.

Give the second reader a list of odd inputs to try as well. In a batch, both readers start on
a commit after the first program of its kind, not after the last, and their files stay as
they are until they answer.

The newcomer gets nothing but the guide's path and one of its tasks changed a little:

> Read only `<path>/USAGE.md`; open no other file of the repository. Write a program that
> <a variation of a task>, to `<scratch path>`. Then list each point where you had to
> guess, and what you guessed, and each sentence that is unclear or that you doubt. Last:
> what would you have used without this library, and does the page say why not to?

Compile and run what it wrote with `tools/probe.py FILE`. What stopped it, and each guess
it had to make, is fixed in the guide, or becomes a friction when the API is the cause.
Record in the batch's notes: the component, the task, whether it compiled and what
changed.

After a change to the API, one more fresh agent gets the guide with its grade cut out,
writes programs from it, hunts for results that are wrong (the ends of each range, an empty
input, other compiler options), and grades it by section 3. It is asked again after each
change, and told that a lower grade is a fine answer. A call that a reader wishes for is
checked against the brief and the decision's "Not now" first; what stands there becomes a
sub-item, not code.

## 6. Close the component, then the batch

For each component:

```sh
tools/check.py test --component-set NAME
tools/check-release/check_release.py build/linux-gcc --only NAME
tools/usage/usage.py index
tools/usage/usage.py status NAME
```

Every step says `ok`, and the component's `gate NAME --only release,lint` passes, after
its own commit: a batch cut short then leaves its finished guides gated. Rewrap only with
`rewrap.py --fix FILE` before the commit, which takes the paragraphs you changed;
`--whole` rewraps other people's text. A worker takes three or four guides: each costs one
or two context compactions. A brief's order is its cut order, and gives each guide's size
(its README's lines and held headings); a worker that finds one will not fit says so at
the start. For the batch, once: `tools/check.py gate NAME[,NAME...]`, the intent review
(the `anti-monkeys-paw` skill) with the rubric and the owner's words,
`usage.py status --batch N`, `tools/plan.py write`, and the self-review. A batch changes
only what `plan/briefs/windows-pc-usage.md` ("What a batch may change") lists.

The quiet window for the batch's numbers comes before the intent review. Until it, a
sentence leaves its conclusion open too ("about as fast"), not only its number. An example
that prints how much memory it holds is not built under TSan, whose own memory counts.

A batch that holds the first guide of a new kind, or the first one graded shippable, stops
after that guide until its two reviews are in (the phase file, "More pilots").

## When the library changes later

The guide is the library's best showcase, and stays it:

- An example's text changed: `tools/usage/usage.py refresh NAME`, which formats, builds and
  runs the examples, writes their outputs and syncs the guide. Then read the prose around
  the block, and the diff of each output: it is written, not checked.
- A shorter way to do a task, or a new feature that a user would reach for: the example
  and the guide take it in the same commit.
- A friction is gone: remove its item. When the last one goes, regrade.
- A public header changed and the guide is as good as before: say why in the CHANGELOG,
  `- Usage guide unchanged: <why>`. The release check asks for the one or the other.
