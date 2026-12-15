# Self-review: 12g (f), one example, everything at once

- Date: 2026-12-15
- Task: fold HTTPS, HTTP/2 and `/cert` into hello.cpp, delete the https/ and mdns/
  programs and move their tests into hello_web's, with tests/hello-minimal (decision 0108
  item 31) first; root README remeasured with TLS, crypto, X.509 and HTTP/2 rows.
- Plan item: phase-12g-showcase.md (f), with ticks in (c), (d) and (e).
- Branch: worktree-agent-aa77073b9c1dc1b5a; merged as afbfcecf.
- Lead's merge notes: no conflicts and no fixes. Plan, docs, decisions, indexes, readme
  sources, `measure --check`, deps (58 s) and compliance all passed. The question of
  hello.cpp's 64 lines goes to the owner. The lead filed two follow-ups: the mirrored TLS
  client helpers, and the older mutation entries not rerun.

## Process

The order was right: the minimal app and its gates first (one commit), then the fold,
then the README and the plan. The fold was tested on linux-gcc and kvm-x86_64 before
anything else, and that caught the two QEMU harness problems early (the ready line's new
wording, and a transient `None` from the console read of the identity).

What I would change:

- Write each mutation entry right after the test it proves, as tests.md says. I re-pointed
  the spec's test names in one pass and ran the spec at the very end. Three entries were
  wrong in ways the fold itself caused, and only the end-of-task run showed them:
  - #79's oracle disappeared once the twin passed `web::mdns`.
  - #86 was a duplicate of #76 with a filter that went stale.
  - The UEFI lease reissue became unobservable once `web::ipv6`'s reissue also named the
    lease.

  Each one meant another round of edit, format, `--check-spec` and a mutate run (about 15
  minutes in all). Rule of thumb: when a fold changes what a twin passes, the entries
  whose filters name the moved cases are suspect at once.
- Run `source_lint.py` on the renamed twin files at their first build. I ran it after the
  first code commit was ready, and it found a one-letter local `t` used 32 lines on.
  Cheap to fix, but it meant another format and lint pass before the commit.
- Cite decisions knowing their Governs lines. tests/hello-minimal's CMake comments cite
  0103, 0104, 0105 and 0108. `ci.sh deps` refused all four only at the end, though the
  worker file says to extend Governs "the first time you cite a decision record in a new
  place". A new directory counts as a new place.

## Inefficiency

- `mutate.py --spec examples/hello-web/tests/mutations.json --since main --estimate`
  selected 83 entries (est. 78 min): adding twin sources changes the oracle of every
  hello_web_twin entry. I picked the 34 entries the fold actually touched by `--list`,
  then fed their indices to `--only` by hand, which took two listing passes. The other
  about 45 were never rerun (now an open plan item).
- QEMU on two architectures and both Linux presets each ran once per stage. They were not
  the cost; the hand-made mutation selection was.
- `$D/list.txt`: the shell-edit hook refused a redirect through a variable even though it
  pointed at the scratchpad. One wasted call; the agent file already says to write the
  literal path.

## Rework

- A plan Edit whose `old_string` ended in the middle of the next item's first line ate
  the "(g) Screenshots" heading. I saw it only in the Edit tool's context snippet and
  repaired it. Cause: I matched on a line prefix rather than a whole line. `docs_check`
  would not have caught it (the text was still valid Markdown).
- The merge of main conflicted in tools/readme_image.py, its mutation spec and its tests:
  main had added `--map` to the same functions where I added `--minimal-efi`. I combined
  the two by hand and remeasured. "Boot and platform" moved from 24.6 to 28.9 KB and
  "Other" from 22.1 to 15.0 KB because of main's link-map change. Correct, but it was a
  second remeasure.
- `hello_web_footprint_https`: two required patterns were vacuous (`vtr::http2::server<`,
  and `vtr::x509::issue`, which is inlined on UEFI). Each failed only when its gate ran.
  Grepping `llvm-nm-20 -C` on the built image for each pattern first would have saved
  both reruns.

## The work product

- `web::tls_identity_page` is a library handler in web-host's https.hpp, defined in
  detail/self_signed.hpp. It is the right home (like `web::time_status_page`), but it
  allocates from the request arena and raises `out_of_space`. No test exhausts the arena
  for it. Worth a case when the error-page tests next change.
- sim/twin_https.cpp is now templated over the endpoint (`stream_to<Endpoint>`,
  `connect_to` overloads) so one client works over IPv4 and IPv6. Together with
  events_twin_test.cpp's copy, this is the shared helper the lead filed. Extracting it into
  examples/hello-web/sim/ as a header is small and worth doing with the next twin change.
- hello.cpp is 64 lines. The owner's layout (one argument per line, blank lines between
  functions) is what makes it 64. It is not worth compressing without the owner.
- The minimal image is 312,832 bytes against hello_web's 1,100,800. The README states
  both from one tool run, so they cannot drift apart.

## Scripts and tools

- `mutate.py --since main` selects entries whose oracle changed. A fold that only *adds*
  cases to an oracle selects everything that oracle runs. Proposal: a `--since-file`
  selection, or a mode of `--since` that leaves out entries whose `file` is unchanged and
  whose oracle only gained sources. Input: the spec and REV. Output: the count, and the
  `--only` list. That would have selected 34 entries instead of 83 with no hand listing.
- `--list` output is long. An `--only-indices` print (one comma-separated line) would let
  `--list | ... --only` be one step.
- A `footprint.py probe IMAGE PATTERN...` that reports which patterns match (and how many
  symbols) before a gate is written would catch vacuous requires before the gate's first
  run.

## Instructions

- The worker file, "The first time you cite a decision record in a new place, extend its
  Governs line in the same commit": true, but easy to miss for a new directory's CMake
  comment. A line saying a new component's or test directory's citations count would
  help.
- tests.md says to write each entry right after the test it proves. It does not say what
  to do when a change *re-points* existing entries (a fold, a rename). Re-pointed entries
  need the same immediate run as new ones.

## Recommendations

- script: a `mutate.py --since` mode that ignores oracle-only source additions, and an
  indices-only list output.
- script: `footprint.py probe` to check patterns before a gate is written.
- rule (tests.md): re-pointed mutation entries (test renamed, case moved) are run at once,
  like new ones.
- agent: citing a decision from a new directory extends its Governs line; name new
  test directories explicitly.
- code: extract the twin's TLS client helpers into one header (filed in (f)).
