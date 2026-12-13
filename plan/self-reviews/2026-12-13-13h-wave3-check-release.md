# Self-review: 13h wave 3, the release check's README and convention scans

- **Date:** 2026-12-13
- **Task:** B2 (`## Files` both ways), B5 (README names resolve), B18 (convention scans),
  with B17 remedies, in `tools/check-release/`.
- **Plan item:** `plan/phase-13h-workability.md`, wave 3, "`check_release.py`"; also
  D17 and the release-check half of the "unconfigured build tree" tool gap.
- **Branch:** `worktree-agent-a22a0491458b321c2`, final work commit `dc140647`. Merged
  as `e088e316`.
- **The lead's merge notes:** it merged cleanly and `ci.sh release` passes on main in 13 s.
  The heading-set and `Names:` additions went to the C4 worker.

## Process

I read in this order: the phase item, chapter 12's B table, then AW-2, AW-6, AW-8 and
AW-25, then `check_release.py`. Before writing any check I prototyped each scan as a
scratch script over the real tree and counted its findings. That was the right order.
The counts decided the design: the matrix-to-component mapping by Code-column prefixes
was too noisy, so I used the `Scope:` line; `cmake_tests.py` made a configure
unnecessary; and they showed the identifier rules that kept false positives down to 3.

What I would change:

- **Run the check from a commit, not from the working tree, before calling it green.**
  The first commit passed only because `ratchet.json` was untracked. `Tree` builds its
  word set from `git ls-files`. Once the file was committed, its `known` names were
  words in the tree, and every known name "resolved". The check then failed on its own
  stale-entry rule. Running `ci.sh release` again after `git commit` caught it, but only
  because I ran it after the merge. Two things would have caught it at once. One is a
  unit test for the invariant "no known name is a tree word", which I added afterwards.
  The other is a rule: a check that reads `git ls-files` is tested after `git add`.
- I wrote the unit tests after the ratchet. Writing them before seeding the ratchet
  would have found the `has_path` bug sooner (a top-level path in `files` never
  matched). The real tree hid that bug because `ROOT / path` exists there.
- I asked the lead about `mutate.py --cmd` only when asked. Checking main's log at the
  start would have shown it was in flight.

## Inefficiency

- **Prototype runs.** `proto2.py` took 9 s, and the harness moved it to the background
  twice. That cost two round trips of reading a task output file. A quiet machine would
  have kept both in the foreground. Load was 16 to 20.
- **The ratchet seed went through my context.** I printed 18 KB of seed JSON, then
  pasted it back into a Write. That is about 12 k tokens for a mechanical copy. The hook
  refused a heredoc that wrote the scratch script, even though the script writes only to
  the scratchpad. Because the scratch script's `open(...,'w')` matched the hook's
  "inline Python writing a repository file" pattern, I had to Write the script first.
- **`check_release` under load.** It reads seven presets' test lists: about 6 s on a
  quiet machine and 24 s at load 20. It was fine, but every rerun paid it.

## Rework

- **`ratchet.json` resolved its own known names.** The cause was the untracked-file
  blind spot above, a missing check. It was fixed in `dc140647` with a test and a
  mutation.
- **`decisions.py check` flagged `ratchet.json` for citing decisions 0046 and 0093.**
  One came from a heading name I held verbatim, the other from my own reason text. The
  cause: I did not know that `compliance` scans every tracked file for decision numbers.
  The `.claude/rules/` text about "compliance when a file cites a decision" says so,
  but I read it as concerning matrices. I renamed the x509 heading to "The profile".
- **The first `## Files` reverse check flagged 18 valid names**, such as `server.hpp`,
  `detail/curve25519.hpp` and `vtr/core/printf.hpp`. The cause was a wrong assumption
  that a Files section names full paths. I widened it to tails of the component's own
  paths and to other components' `include/` paths.
- **The `Names:` parser failed on three hal READMEs.** Their line breaks inside the
  field, and one names a header rather than a directory. The cause was writing the regex
  from the 16 examples' first lines only.

## The work product

- **Shape.** Splitting into `check_release.py` (release fields, ratchet, main, about
  270 lines) and `readme_checks.py` (the scans, about 300 lines) is right. Each scan is
  a pure function that returns `(check, item)` pairs, which made the tests small.
- **The ratchet format** is one file with per-check `held` maps, optional `until` and a
  `known` map. It is easy to shrink by hand. It has no `--prune` mode. Removing fixed
  entries is manual, and the failure message names the entry, which is enough for now.
- **Is 521 findings the right size?** For two scans, no. They should be narrower or
  converted rather than held:
  - **Headings: 229 findings in 83 READMEs.** About 100 of them are order findings from
    one family: the time and media libraries put "Not supported" before ownership. This
    is one consistent variant, not drift, and a single D-item pass that reorders those
    15 READMEs clears it. The topic headings (tcp's ten, netstack's, uring's) are the
    real content of those READMEs. Demoting them to `###` is cheap, but no worker will do
    it "when next opened". This ratchet will sit near 230 for a long time. Two choices
    would make it smaller: allow one free-form `## Design` heading for topic sections,
    or apply the fixed set only to READMEs written after today. I would raise the
    `## Design` slot with C4.
  - **Test files: 138 findings in 53 components.** The rule "starts with the component
    name" flags `crypto/tests/aead_test.cpp`, whose target is `crypto_aead_test`. The
    target name is already derived; the file name adds nothing an agent searches by. The
    review's actual finding was ten `tests/test.cpp` files. A narrower rule would cover
    almost all of the navigation problem with a backlog of about 15: no generic name
    (`test.cpp`, `control.cpp`), and each file's ctest target starts with the component.
    I would narrow it.
  - **`Names:` line: 90 findings.** Each is a one-line edit derivable from
    `check.py list`. Holding it is right only if someone fills it in bulk soon; a
    D-item of one session would clear it.
  - **`config-valid`: 66 findings.** A real convention gap. Each fix needs a test, so a
    ratchet is right here.
- **The B5 identifier heuristic** checks last segments against any word in the tree.
  It catches removed names, which is the review's case (`load_be64`). It does not catch
  a name used in the wrong namespace. A tighter check would need a symbol index (clangd
  or ctags). That is not worth doing now.

## Scripts and tools

- **A seed mode for a new ratchet.** I wrote `seed.py` (findings as JSON) and ran it
  three times. Proposal: `check_release.py --findings [--check NAME]` prints the current
  findings as ratchet JSON to stdout, to `build/`. It would never write `ratchet.json`
  itself, so growth stays a reviewed diff. It would have saved the 18 KB print-and-paste
  round.
- **A prune mode.** `check_release.py --prune` would remove fixed entries from
  `ratchet.json` and print what it removed. It only shrinks the file, so it is safe, and
  it saves the "remove it by hand" step for a worker who fixed 20 headings.
- **`no_shell_edits.py`** refused `cat > scratchpad/x.py <<EOF` because the script
  inside contained `open(..., 'w')`. The target was outside the checkout, but the cwd
  was the worktree. The hook should judge the redirect target, not the heredoc body.
- **`compliance` counting decision numbers** in any tracked file, JSON data included,
  surprised me. The failure message ("cited in X, not in its Governs line") does not say
  that data files count, or how to exempt one.

## Instructions

- `vtr-worker.md`: "Every behaviour you add or fix has a named test that fails without
  it." I followed it, but nothing tells a worker writing a check over the tree to test
  it against a committed tree. A line in the new-library skill's tool section would
  cover it: "a check that reads `git ls-files` runs after `git add`."
- The prompt's "B5 ... backlog is small" was true for identifiers (3). It was not true
  for the `Names:` line, which is part of B5 (90 missing). That cost a decision mid-way,
  to ratchet rather than fill.
- `.claude/rules/readme.md` arrived mid-task with a section order that omits
  `Benchmarks`, which 80 READMEs have. I kept `Benchmarks` last. The lead has passed
  this to C4.

## Recommendations

- **rule:** a check over the tree (one that reads `git ls-files`) is tested after
  `git add`, and its data file is excluded from what it reads.
- **script:** `check_release.py --findings` (prints, never writes) and `--prune`
  (shrinks only).
- **code:** narrow B18's test-file rule to "no generic name, and the ctest target
  starts with the component". This cuts that ratchet from 138 to about 15.
- **skill / C4:** decide on a `## Design` slot for topic sections, or the headings
  ratchet stays near 230. Reorder the time and media READMEs in one D-item pass (about
  100 order findings).
- **prompt:** when a B-item has several parts, give the backlog size per part. "Small"
  covered one part of B5 and not the other.
- **script:** `no_shell_edits.py` judges the write target of a heredoc, not the Python
  text inside it.
