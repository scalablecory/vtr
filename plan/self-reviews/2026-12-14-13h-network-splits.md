# Self-review: the network protocol header splits (13h D7, B14)

- Date: 2026-12-14
- Task: split the nine network and TLS headers on the `header-bodies` ratchet (mdns
  responder, dhcp, dhcp6, dns resolver, icmp6, ntp engine, phy, tls client and server)
  into `detail/`, as pure moves with identical images per symbol.
- Plan item: `plan/phase-13h-workability.md`, D7 (the network sub-item).
- Branch: `worktree-agent-a05b50808cac3507c`, merged as `346cabeb`.
- Lead's merge notes: no conflicts and no fixes. decisions check, docs_check, `ci.sh deps`
  (68 s) and compliance were ok after the merge. The lead files the GCC `-Og` finding and
  the `move_entries.py` notes.

## Process

What went right: I extracted the merge base into the scratchpad with `git archive` and
built its images (all `.elf` targets of three presets) in the background before the
first edit. That gave a fixed base for every comparison, and no `git switch` was needed.
I did the first header (ntp) by hand and wrote a stripped-line multiset check
(`movecheck.py`). Only then did I fork the three largest sets (mdns; dhcp and dhcp6;
tls). Each fork's verification was a `-fsyntax-only` pass over `compile_commands.json`,
so the forks never ran ninja in the shared build tree.

What I would change:
- I would compare the linux-gcc executables at the same time as the clang images. I
  compared them last, as an afterthought, after the clang images had all matched. That
  comparison found the only real codegen change (`kinds_of`, `retry_invariant`), and the
  fix then cost a second round of builds, image comparisons and a commit.
- I would merge main before the first move. The tools batch (`move_entries.py`,
  `footprint.py diff --symbols`, the scanner fix) landed during the work. Had I merged it
  first, I would not have written my own image-comparison script or hand-edited three
  ratchet entries.
- I would test each split after all edits in that component had landed. I edited
  `icmp6.hpp` while a dns test build ran, which left netstack dirty. The new
  `check.py build` check failed it as "still out of date" after 206 s, and the rerun
  rebuilt 1504 steps (1509 s at load 25).

## Inefficiency

- **Forks' syntax checks:** about 15 minutes each. Three ran at once with load averages
  of 22 to 31. Two forks checked `/examples/` whole (274 and 70 TUs). Checking only the
  TUs that include the header would have taken a fraction of that.
- **The 1504-step linux-clang build** above. Most of it was the merge of main (core and
  tools) invalidating the tree, not my change.
- **`ci.sh build-test linux-gcc`:** 1339 s, the largest single cost. It was required, but
  it rebuilt what the gate's linux-gcc builds had already built for the component
  targets only.
- **The `run_serve_uefi` failure:** a 40 s ready timeout at load 25. It cost one rerun
  (15.3 s alone).
- **Base builds:** the first kvm-x86_64 base build failed on `alloc_config_mismatch.elf`
  (a target that is meant not to link), and stopped there. The rerun excluded it. A
  target list of "images to compare" should leave it out.

## Rework

- **`kinds_of` and `retry_invariant` back in their classes.** Cause: a wrong assumption
  that the rule "no `inline` on out-of-line template definitions" makes codegen identical
  on every compiler. It does on clang. GCC `-Og` inlines only functions declared inline,
  and an in-class body is one, so moving it out turns inlining off. The header rule and
  the brief named clang images only.
- **Four dns mutation entries and one tls entry fixed.** They were INVALID or unmarked
  before the move: the `to`s left variables unused under `-Werror`. Rerunning them with
  `--match detail/` exposed them. This was not rework of mine, but it cost a 20-minute
  rerun cycle.
- **The dns and ip moves were committed together, then split.** I missed the brief's "each
  header's move is its own commit" in a chained command, and fixed it with
  `git reset --soft`.
- **`size_check.py --prune` tightened two unrelated entries** (`virtio_test.cpp` and
  `gem_fuzz.cpp:run`) in components I did not touch. I reverted both by hand. The prune
  has no path filter.
- **A conflict marker survived my first merge resolution** (`<<<<<<< HEAD`), because my
  Edit replaced the middle and the end but not the opening marker. The commit hook caught
  it.

## The work product

- The detail-file names follow the precedent (`<file>_impl.hpp`; mdns has a second file,
  `responder_answer.hpp`, along the receive-path seam). mdns's two detail files are about
  650 lines each, well under the limit.
- `icmp6.hpp`, `dns`, `dhcp` and `dhcp6` now hold non-template `inline` functions in
  `detail/`. The header rule says non-template bodies go to `src/`, but moving them there
  changes linkage and inlining, so it is not a pure move. Moving them is a separate
  decision, with images compared, and is not worth doing as part of a split.
- The dhcp and dhcp6 forks moved whole `namespace detail` blocks (`option_reader` and the
  option walkers), not only bodies. They are internal and nothing in the public header
  uses them, so this is fine.
- The three dns short-name findings that appeared only after the move (`ask_tcp`'s `a`
  and `l`, `resolver::entry::q`) were ratcheted. Renaming them would have broken the
  pure move. They are cheap follow-ups.

## Scripts and tools

- **`movecheck.py ORIG NEW...`** (scratchpad): a multiset diff of stripped lines between
  a header at HEAD and the new header plus its detail files. Output is about 50 lines.
  Every split used it, three times each with the forks. `split_header.py` may make it
  redundant, but a mode like this in that tool would still catch a hand move gone wrong.
- **`syncheck.py SUBSTR...`** (scratchpad): `-fsyntax-only` on the
  `compile_commands.json` entries matching a path, with no ninja involved. It let forks
  check their moves beside a running build. Proposal: `tools/check.py syntax PATH...`,
  which picks the TUs that include a given header (from the `.d` files) rather than a
  path substring.
- **`cmpimages.sh PRESET`** (scratchpad): runs `footprint.py diff --symbols --same` on
  every `.elf` image against a base tree, one line per image. `footprint.py diff --base
  REV TARGET` does one target; a mode that takes "every image of a preset" and a
  base build directory would have replaced the script. It should know that
  `web_app_uefi_tls`'s credential arrays differ per configure (an `--ignore` default or a
  fixed throwaway seed in CI).
- **`size_check.py --prune`** needs a path filter, as `source_lint.py --prune` does
  implicitly through the files it is given. Its tree-wide prune touched other
  components.
- **`move_entries.py`:** with two detail targets, or two headers sharing a spec (tls's
  `quic_mutations.json`), the first run prints STALE for entries the second run will
  move. It could take several `--to` files in one run.
- **`docs_check.py FILE`** rejects a path argument ("unknown check"). It accepts only
  check names, and a path is the natural thing to pass.

## Instructions

- `.claude/rules/headers.md`: "compare per symbol the clang images that include the
  header with main's". This is incomplete: the GCC Debug executables differ when an
  in-class body moves out. The lead files it.
- The brief: "The images that include each header have identical `.text`, PER SYMBOL ...
  on every compiler that builds one". This was right, and it is the line that made me
  compare GCC. The rule file should say the same.
- The brief named `ninja -C build/PRESET TARGET` because `check.py build` could leave an
  ELF stale. By the time I compared, main had fixed that (the "still out of date" check
  fired on me once). The brief's advice was stale by mid-session; that is harmless.
- `.claude/rules/plan.md` says to cite `tools/lint/backlog.py CHECK` rather than a
  count. That rule loaded from the main checkout while my branch did not yet have the
  tool, so I wrote the ratchet file's path. Rules files load from the main checkout, not
  the worktree, so a worker sees rules ahead of its tools until it merges main. Worth a
  line in the worker agent file: "merge main when a rule names a tool you lack".

## Recommendations

- [rule] `headers.md`: compare the linux-gcc executables that include the header as well
  as the clang images, and keep in its class any small body GCC `-Og` inlines.
- [script] `footprint.py diff`: a mode for every image of a preset against a base build
  directory, ignoring the throwaway-credential arrays.
- [script] `size_check.py --prune PATH...`: limit the prune to the given files.
- [script] `move_entries.py --to A --to B`: one run for a header split into several detail
  files.
- [script] `check.py syntax HEADER`: `-fsyntax-only` on every TU that includes a header,
  with no ninja, for forks and for checks beside a running build.
- [agent] `vtr-worker.md`: merge main early when a loaded rule names a tool the branch
  lacks. Rules load from the main checkout.
- [prompt] A split brief should list the linux-gcc executables to compare beside the
  clang images, and say to edit each component only after any running build of its
  dependents ends.
