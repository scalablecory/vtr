# Self-review: 12g (i2)-(i4), the stack's tables sized at run time

- Date: 2026-12-17
- Task: the open sub-items of 12g item (i), "The stack's tables sized at run time", except
  MEASURE: (i2) a stale handle through `slot_chunks` and every table inside the run;
  (i3) the scans still linear in their own limits and the IPv6 four-tuple test; (i4) the
  connection limit on the Linux host, the worst case with handler frames and bodies, and
  UEFI load options.
- Branch: `worktree-agent-a7dcb56ae7b77b442`. Merge: 3c29f92a.
- Lead's notes: merged with only PLAN.md to resolve. The lead then ticked the "still
  linear, left so" sub-item, deciding it under the delegation (f5d5bc7c).

## Process

- Better order: run `--check-spec` straight after rewiring the port lookups, before the
  insn run. The rewiring made five entries stale, including the ephemeral-port one I
  knew would break, and I found them only on the next spec run. Five rewrites and a
  separate rerun came out of that.
- I wrote the port-index mutants before I had read which order each test inserts in.
  - Two mutants survived the first run. The connected-UDP priority mutant survived
    because the existing test binds the connected socket first, and the lookup stops at
    the first connected match. The wrap-around mutant survived because random ports
    seldom have a home bucket at the table's end.
  - Both tests needed a change, and the spec needed a second run.
  - The rule's "list the mutants first, then write the check" applies here. The concrete
    step I skipped was tracing the probe order for each mutant.
- I left (i4)'s worst-case item for last and almost recorded "can't bound" for bodies.
  Reading `router::read_whole` and `grow` (20 minutes) gave a real bound (four times
  `max_body`) and a test that shows the bound is close. Reading the code was the work.
  I should have done it before drafting plan text.
- LoadOptions: I decided against it after two greps (no loaded-image code anywhere;
  `handle_protocol` exists). Earlier, the brief's condition ("only if a small parser
  fits the host") had me checking parser size. The cost is in the platform plumbing and
  the test boot path, so that is the first thing to check.

## Inefficiency

- `check.py test --component-set netstack,web,simulation -p linux-gcc` built the whole
  linux-gcc tree (1,774 steps, 379 s). It also ran the components' footprint tests,
  which the agent file says to leave to the gate. Listing the test names explicitly
  would have built a fraction of that. Later I extracted the names from that run's log
  and reused them for clang (447 s, 1,661 steps, also near-whole-tree because
  `m1_sim*` and the hello-web tests pull in most of it).
- After the merge both presets rebuilt 1,154 steps (549 s gcc, 836 s clang). Main's http,
  http2 and arena changes reach most targets, so this rerun was necessary. But it
  doubled the session's build time. A merge of main before the first full test run
  would have avoided one of the two full runs.
- `git checkout --theirs` on showcases/hello-web.md took main's whole file and dropped my
  body-text edit there. That edit was outside the conflict hunks. I caught it by
  grepping for the phrase and re-applied it. Use `--theirs` only on files whose every
  change is in generated regions.
- Four background jobs only waited on mutate.py or a gate, during which I could edit
  only Markdown. Writing the plan and decision text then was the right use of that
  time. Starting the docs earlier would have shortened the end.

## Rework

- Five stale mutation entries after rewiring (cause above). Caught by `--check-spec`;
  rewritten and rerun, all killed.
- Four invalid mutants (unused parameter or variable under `-Werror`, one hang).
  - The rule in tests.md covers the first three ("a mutant that removes a name's only
    use writes `(void)name`"), and I did not apply it while writing 15 entries at once.
  - The hang came from removing the line that empties the hole. The table then fills
    and lookup probes forever. No finite mutant of that line exists, so I dropped it.
- `services_linux_test.py` and `events_linux_test.py` were fine the first time.
- `web_pull_test` failed to compile on clang. A designated initializer skipped
  `.pieces`, and `-Wmissing-designated-field-initializers` rejected it. Gcc accepts it.
  One rebuild.
- Three `short-name` lint failures on test locals (`h` reached 38 lines). I extended
  existing tests in place, and their existing `h` passed the 30-line reach.
- The QEMU mutation appended with `--append-to -p kvm-x86_64` came out without a
  `preset` field, so `--check-spec` failed until I added it by hand. Tool gap below.

## The work product

- `port_index` is right for its job: in the run, sized from the limits, no heap. Its
  `find` takes a callback and returns on the first `true`. That made connected-socket
  priority depend on insertion order until I compared the two. `find_udp` now records
  both kinds and decides after the walk, but it still stops early once a connected
  socket is found, which is correct only because a port has at most one unconnected
  socket. A comment says so. Worth keeping.
- The SYN path rose (+24 instructions with a cookie, +18 on an empty table): one hash
  and one probe where the old scan read one or two listeners. With many listeners the
  index wins. A one-listener fast path would cost code for a gain of about 1%. Not worth
  doing now. The rise is an open sub-item with its numbers.
- `pulled_body_bytes` = 4 × `max_body` is a bound on the current growth policy. Better
  still: `read_whole` gives back or reuses the abandoned copies (an arena rewind to the
  block before a copy), which would make the bound 2× and lower real memory. That is a
  web change for a later item; not filed. The lead can file it.
- The limit tests run in the services and events test programs, so they share those
  programs' namespaces and processes and need no new ctest entries. The limit constants
  are duplicated between each `.cpp` and its `.py`, with "change both" comments at both
  ends.

## Scripts and tools

- **`mutate.py --append-to ... -p PRESET` should write `"preset"`.** It ran the oracle
  on kvm-x86_64 but wrote the entry without the field, and `--check-spec` then refused
  it against linux-gcc's test list. One hand edit, and one check-spec rerun, saved.
- **`check.py test --component-set` should exclude `*_footprint*` tests and say how
  many steps it will build before it starts**, or offer a `--tests-only` that builds
  only the tests' own targets. It cost about 6 minutes of whole-tree build plus footprint
  image builds that the gate does anyway.
- **A `check.py test --from-log LOG -p PRESET`** (rerun on another preset the tests a
  previous run passed) would replace my ad hoc `grep '^\[ok\] test' | awk | sed | tr`
  pipeline. I used it three times (clang, post-merge gcc, post-merge clang).
- **A `git` merge helper for generated regions:** `tools/readme_image.py resolve`, like
  `plan.py resolve`. It would take either side of a conflict inside the
  `<!-- generated by tools/readme_image.py -->` regions, keep both sides elsewhere, and
  remeasure. It would have prevented the lost showcase edit.
- **`insn.py` with `--base` takes a binary, not a revision.** The brief asked for
  `--base $(git merge-base HEAD main)`. I built the base binary by hand at a commit
  whose only change since the merge base was the move, then copied it to the
  scratchpad. A `--base-rev REV` that builds the bench in a worktree, as `footprint.py`
  does, would make the brief's command literal.

## Instructions

- The brief: "`insn.py --by-function --base $(git merge-base HEAD main)`". `insn.py`
  takes a binary for `--base`, so the line cannot be run as written. Either the tool
  gets a revision mode (above) or the brief template should say "a base binary built
  at the merge base".
- vtr-worker.md: "A component's footprint tests (`*_footprint*`) build the images they
  measure: leave them to `check.py gate`, never in a `check.py test` list". True, but
  `--component-set` includes them silently. The rule should name `--component-set` (and
  `--like`) as forms that pull them in.
- vtr-worker.md, Before you report: "Merge main into your branch ... then rebuild and
  retest what the merge touches". When main has moved a lot (18 commits here), merging
  before the first full two-compiler run halves the build time. The agent file could
  say: merge main before the first full test run when main has moved, and again at the
  end only if it moved again.
- The brief's "load options for a UEFI image's limit, only if a small parser of the
  UEFI LoadOptions string fits the host" pointed at the parser. The deciding costs were
  the entry-point plumbing and a boot that passes options in tests. Asking "what path
  does the string take to the host, and how does a test supply it" would have settled
  it faster.

## Recommendations

1. script: `mutate.py --append-to` writes `preset` when `-p` is given.
2. script: `check.py test --component-set` leaves out `*_footprint*` tests (or warns),
   and prints its step count before building.
3. script: `check.py test --from-log LOG -p PRESET` reruns another run's passed tests.
4. script: `readme_image.py resolve` for merge conflicts in generated regions.
5. script: `insn.py --base-rev REV` builds the base bench in its own worktree.
6. agent: name `--component-set` and `--like` in the footprint-test rule; merge main
   before the first full two-compiler run when main has moved.
7. prompt: the brief template's insn line names a base binary, not a revision.
8. code: `web::router::read_whole` could reuse or give back abandoned copies, halving
   the pulled-body bound (4× to 2× `max_body`); a candidate plan item.
