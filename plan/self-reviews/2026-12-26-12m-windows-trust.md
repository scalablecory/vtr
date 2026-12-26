# Self-review: whom Windows trusts, and whom it does not (12m)

- **Date:** 2026-12-26
- **Task:** heed Windows' lists of distrusted certificates (M5), and ask Windows once for
  a root that its list does not show (M7), extended by eight messages of the lead (M12 to
  M19).
- **Plan item:** 12m, slice 2 of decision 0261; decision 0242 item 15.
- **Branch:** `worktree-agent-a132a4c840ae4f87b`, 80e29e4d5 to 18c22d4e2; merged as
  a6b05be26.
- **The lead's notes:** three conflicts with the test network, both sides kept (0261's
  Evidence, web-client's mutations, `tls_connect_test`'s `meeting`). The check round had
  only begun when this was written.

## Process

The two features asked for were code by 07:11 (80e29e4d5, dd1a1b16a). What came after
them, until 08:48, was mostly the answers of Windows that should have come before them.

**Three experiments belonged before the first line of code:**

1. *The table of marks.* `x509-windows` already read some of the properties that Windows
   keeps beside a root, on a reading of the documentation. On main it dropped two of this
   PC's 66 roots wrongly (an end of 0 bytes counted as an end), and trusted five for
   servers without heeding their date. Chains of our own under one root in memory, with
   one mark at a time, showed it within the batch. They needed nothing but `CryptoAPI`,
   and could have been the first act of the library.
2. *The count.* "Nine of fourteen, and 0 left out" was printed by a program of mine and
   read by me, and I had no question about it; the lead had. Comparing each root of the
   store with Windows' own verdict takes one program. It should run when a list is first
   read.
3. *The changed signature.* ECDSA accepts (r, n-s) for (r, s), so a certificate has more
   than one encoding that verifies. I matched distrusted ones by exact bytes, and a reader
   found it. The question "in how many forms does this thing still pass our verifier?" is
   to be asked of every block list before its lookup is written.

What was right: the probe of what an ask does, in the test machine, came before M7's code.
It replaced a design with a thread, a second connection and an abandonment by one call.

## Inefficiency

- **Mutations at the end, again.** The rerun of older entries found three that no longer
  proved anything: one did not compile, because a type had changed under it, and two
  survived. Run with the commit that changed the type, each is a minute. At the end they
  held up the gate, and the lead's next message arrived in between.
- **The gate ran twice** (12 min 25 s, then 7 min 53 s). It failed on a compile-fail test
  without the `compiler-contract:` label, and on two sizes in `web_client_cost`'s expected
  output. `check.py precheck x509` says the first in under two minutes; the second is the
  one test that prints `sizeof(web::client)`, and I had grown a member of it.
- **The release step had failed earlier** on three texts: two quotes that a README no
  longer held word for word, and a heading. A guide's quote of a README breaks without a
  sound when the README is edited.
- **One merge of main more than needed:** two commits of documents arrived after the gate,
  conflicted in `PLAN.md`, and brought a patch file that `commit_checks.py` refuses. I
  merged, resolved, saw the refusal and aborted.

## Rework

| What | Cause |
|---|---|
| The end mark, three times: any date, then any value but an empty one, then an empty list of purposes | each time I had tried the cases that I thought of, and not the grid of property, size and purposes |
| `certificates()` gave dated roots to callers that know no dates | a new restriction was put beside the old call, where the old call had to become the safe one; the lead's condition |
| A type with `system()` and no `trusted()` lost its distrust check in silence | a concept that falls back to less protection; it has to be a compile error |
| `x509_windows_compare`, written again at the second look | the first asked Windows about the real roots alone, under which I can sign no server, so no date was tried; the second copies the marks to a root whose key the tests have |
| The test of the one-second limit, three times | see below |

**The test that proved nothing.** "The end waits without a limit" is my own entry of
slice 1. Its test says no goodbye, and then the stream hangs up at once and the limit is
never reached; the code was so when I wrote the entry. I do not know how it once passed as
killed. My first repair did not reach the limit either (a canceled write ends the output).
The second passed on Linux and crashed on Windows, because it relied on a large send never
completing there, and Windows takes one of 64 MiB at once. The third is a stream of the
test's own that ends no write. I should have begun with it: a test of a stuck connection
does not depend on how much a system buffers.

## The work product

- `x509::trusted_view` carries authorities, their dates and the system behind them, and
  costs 24 bytes in each `web::client`, used or not. Whether a pointer would do is worth a
  try when the client is next opened, not now.
- The marks are read in `system_anchors.cpp`, 350 lines of one file, with the ask beside
  them. The table of marks deserves its own file, and its own name in the tests; it is the
  part that changes when Microsoft adds a property.
- A root whose key x509 does not take is listed and then refused by the verifier. A count
  of such roots in `certificate_list` would tell who diagnoses.
- `connect_error::expired` says "its certificate has expired" for an intermediate or a
  root too.

## Scripts and tools

- **`mutate.py --touched`:** given the working tree, names the entries whose mutated file,
  or a type used in its `to`, changed since they were last proven, and compiles only those
  mutants (no oracle). It would have shown the entry that no longer built at the commit
  that broke it. `--spec F --check --compile` does this for a whole spec, and I never ran
  it.
- **`commit_checks.py` in a merge** should look at the lines that this side adds, not at
  those that come from main: a merge cannot repair them.
- **`check_release.py`'s quote check** could run on a README's save: it names the guide
  that quotes the changed sentence. Today the release step says it, minutes later.
- **`tools/x509-certs/generate.py` makes fresh RSA keys on each run,** so one new
  certificate changes all of them. I went around it with `small_keys.py`. Fixed RSA keys
  in the script would let it add one.
- **A comparison with the system,** as `x509_windows_compare` is one, has no place where
  it is run again. A list in `tools/hyperv` of the programs that the test machine runs by
  hand, with their expected last line, would keep it alive.

## Instructions

- **The brief lacked the measure.** It said what to read (the lists, the marks), and the
  bar "what Windows itself trusts" came only with M5's acceptance. With "for each root of
  a real store, our answer and Windows' are the same, shown by a program" as its first
  line, the marks, the count and the dates would have been in the first commit.
- **It lacked the list of ways around a block:** the other form of a signature, the same
  key in another certificate, the same root twice. A brief for a refusal should ask for
  this list before the code.
- `vtr-worker.md` says "new entries, and those whose code or killing test changed in
  behaviour" for the closing run. It does not say that a changed *type* makes entries
  elsewhere uncompilable, which is how one was lost.
- "Never put a pipe between a check and `&&`": I did it once, at 409d37c0a
  (`commit_checks.py 2>&1 | tail -15 && git commit`). All checks had passed, by luck and
  not by the command. A hook could refuse that form.
- What helped most: the rule that nothing asks the owner's own Windows, enforced by a
  guard that is linked into each program and by a test that reads the build file. It let
  me run everything here without a thought.

## Recommendations

1. **rule (`drivers.md`):** a library that repeats a system's judgement comes with a
   program that compares the two over all that the machine holds, run before the first
   commit; each difference has a reason in the README. A property of the system is tried
   as a grid (absent, empty, malformed, each purpose), never from its documentation alone.
2. **rule (`protocols.md` or `code.md`):** a list of refused things states in how many
   encodings such a thing still passes our own checks, with a test for each.
3. **rule (`code.md`):** when a value gets a new restriction, the old accessor returns
   only what is safe without knowing it, and a type that cannot carry it does not compile.
4. **rule (`tests.md`):** a test of a peer or a system that is stuck uses a stream of its
   own that ends no operation; filling a system's buffers differs between systems.
5. **prompt:** a brief for a refusal asks for its ways around before the code, and names
   the comparison that decides.
6. **tool:** `mutate.py --touched`, as above, joined to `commit_checks.py`.
7. **tool:** `commit_checks.py` leaves lines alone that a merge brings from main.
8. **code:** fixed RSA keys in `generate.py`; the marks in a file of their own.
