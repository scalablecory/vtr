# Self-review: a program is found by a name on every network (12m, slice 7)

- **Date:** 2026-12-26
- **Task:** a program on Linux or Windows is found as `coffee.local`, and finds its
  neighbors, in one line; a web server with `web::found_as`. Later added: a computer that
  wakes from sleep, a line about the certificate after a rename, and a line in place of a
  throw for a port that the program has itself.
- **Plan item:** 12m, slice 7 of decision 0261.
- **Branch:** `worktree-agent-ac1409e890300dd38`, dfc7227c9 to 1c00a44d9; merged as
  380ef5198.
- **The lead's notes:** conflicts in `PLAN.md` and `libraries/USAGE.md`, both generated;
  `showcases/hello-web.md` kept main's numbers and is measured again. The check round had
  not begun when this was written.

## Process

What went well enough to repeat: a page before the first file, whose repair (62bd8a71b)
changed the design at the price of text. Trials in a namespace beside a real avahi were
part of it, and gave the facts that no document had (a unicast answer goes to the socket
that was bound last).

What I would do differently:

1. **The life of the program before the code.** The page had a table of events with a row
   for sleep. I wrote `partial` for it, under 10.2, and the lead sent it back. The strongest
   sentence is in section 8, a MUST. I had searched the RFC for what I was building
   (probing, conflicts), not for "wake". The rule in `protocols.md` says to search the whole
   RFC for the subject; I did it only when I was told to.
2. **`*_runs` with the first change of a member.** `responder` grew by 8 bytes in
   6de9a4e02. The example that prints its size failed in the last gate, hours later. The
   worker brief names these tests; I ran the unit tests of the component and left its
   examples out.
3. **Mutants before the README.** On the last day I wrote the documents of the sleep work
   first, and its mutants after. One mutant then showed that a "Fixed:" line of the
   changelog described a defect that never was.

## Inefficiency

- **The gate, refused.** Nine components in one call were priced at 23 min 35 s and refused.
  I had not priced it, and saw the refusal only when I looked in the log: the job ended
  with 0, since my command printed the status and then ran other commands. A minute lost;
  with nobody looking it would have been the length of a gate.
- **The first gate's deps and lint ran twice** (3 min 01 s and 2 min 05 s, then 2 min 43 s
  and 96.0 s), because the parts were two calls. Lint, release and deps had also passed just
  before on the same files, in runs of their own.
- **Ten summaries of the conversation.** The brief in `build/brief.md`, with each later
  message in it, is what kept the conditions. The list of texts to change, with their
  lines, saved a second search after the last one.
- **A build that I spoiled.** I edited `found_as.hpp` while windows-clang was building it,
  and had to take that test's result as void.

## Rework

| What | Cause |
|---|---|
| A wait for an address before the line about port 5353, written and taken out | I guessed why the test failed and did not print the line. It showed the reason at once: a machine tells its address itself |
| `deferred_.active = false`, with a comment, a test and a changelog line | I read where the answer is planned, not where it is sent, which already refuses while probing |
| The test of a question that comes on waking passed without the code it was for | It slept until 10 s, when the timer of five seconds fires too. A mutant showed it |
| `announcements_owed_` moved to save 8 bytes, and moved back | The second guess of the day. The 8 bytes were another member, which a diff of the two classes names in a second |
| Five mutation entries that quoted changed lines | `--check-spec` said so at the first lint |
| The trial's address | The program answers at `/porch` alone. My proposal said so, the message that asked for the trial's text had `/`; seen as the text was held against the routes |

Three of these are one habit: a cause taken from memory where one print would have told it.

## The work product

- **The split is right.** What belongs to the protocol is in `mdns`' responder, and what
  belongs to several links in `neighbors`. One suite runs over both bodies. The guest of the
  system's responder costs an image nothing.
- **`sleeps()` is a third way to tell a change,** beside `links()` and `changed()`. A
  neighborhood could give one number that grows with any reason to ask again (`returns` of
  a link is such a number already). That would take one hook out of the responder. Not worth
  it before a second user of `net::neighborhood`.
- **`changed()` wakes each five seconds** on both systems for three readings of a clock. The
  power notification of Windows would need no timer. Worth it only for a program that is
  meant to let a laptop sleep deeply.
- **`server_name` holds an optional name** since the port of a bare machine is opened in a
  constructor. If `machine_name` there opened it in `run()`, as on the systems, one body
  would do for all. The lead chose the specialization for the bytes; this is what it costs
  above.
- **1,285 more seeds** in `mdns`' corpus, which had 35 files, make the diff unreadable by
  its file count. A commit of their own would have kept ddf3b9877 a commit of code.

## Scripts and tools

- **Where a class grew.** `tools/size_of.py TYPE --base REV`: the members of a class with
  offset and size, before and after, from the debug information of a program that has it.
  I did it by guessing and by a diff of the text.
- **`mutate.py` and a clock.** Nothing to add; but a mutant that survives because another
  path does the same work looks like one that is not needed. Printing which test lines
  reach the mutated line would tell the two apart. I read the code for both.
- **`gate`, two parts.** When it refuses and names the parts, a form that runs them after
  each other with one deps and one lint would have saved about 4 minutes.

## Instructions

- "`check.py gate NAME`" for more than four components: the worker's text says to gate each
  group with `--only lint,tests,release`. The gate's refusal prints other commands (all
  steps, in two parts). They should say the same.
- "A printed size": the text on `*_runs` tests speaks of "a change to a caller's code path".
  A new data member is one too, and is not named.
- `.claude/rules/protocols.md` on searching the whole RFC is right, and is read when a
  requirement is to be left. It should also be read when the page is written: list the
  events of the program's life (start, sleep, another address, end) and search for each.

## Recommendations

1. **Rule (`protocols.md`):** before the first file, a search of the RFC for each event in
   the life of the program, by its everyday words ("sleep", "wake", "restart").
2. **Agent text:** a data member added to a public class runs the component's `*_runs`
   examples in the same commit.
3. **Agent text:** when a check fails on a text, print the text before changing the code.
4. **Rule (`tests.md`):** a case about one of two paths to the same effect chooses a moment
   at which the other path cannot act, and says so (the five-second timer here).
5. **Script:** `size_of.py`, as above.
6. **Tool (`gate`):** run the parts that it names itself, with one deps and one lint.
7. **Prompt:** a trial that a person is asked to do names the address that the program
   answers, taken from its routes.
