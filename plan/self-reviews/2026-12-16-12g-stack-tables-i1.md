# Self-review: 12g (i1), run-time stack limits and the tables' run

## Header

- Date: 2026-12-16
- Task: 0113 item 15, step (i1): `stack_limits` a run-time constructor argument,
  `stack_protocols` choosing the hooks, `sized_stack<L>` replaced by
  `protocol_stack<P, A>` whose tables are one run from a page source; every caller
  converted.
- Plan item: plan/phase-12g-showcase.md, (i) "The stack's tables sized at run time", (i1).
- Branch: worktree-agent-a3f6d923e6ea9e695, final commit 60cdbd03.
- Merge commit: 04e16a35. The lead's merge notes: a clean merge, no fixes.

## Process

- I worked out the hooks, layout and lifetime design while converting callers, not before.
  The pay-for-use shape changed three times:
  1. one `lay_out_tables` with all the tables;
  2. an IPv6 layout split off;
  3. TCP's split off, after `netstack_udp_only` failed on linux-clang;
  4. reassembly's split off, after the gate's standalone step failed on the same gate.

  The rule that would have settled it at the start: a table's element constructor counts
  as that protocol's code. So any table that only a protocol's hooks use must be built from
  that protocol's template branch. If I had run the netstack footprint gates
  (`netstack_udp_only`, `netstack_all_protocols`, `netstack_echo_linked`,
  `netstack_ipv6_linked`) on linux-clang and in the standalone build after the first
  compile of `vtr_netstack`, I would have found both splits before converting thirty
  callers.
- The image footprint diff ran at the first image build, as the brief says. It showed
  hello_web's .text up 4,816 bytes, against an estimate of 3.5 KB down. That number caught
  the inline element loops (`lay_out_tables` at 9,785 bytes). Without it I would have
  committed a regression.
- Saving baseline ELFs from main before editing anything (scratchpad `base/kvm`,
  `base/aa`) made every later diff a cheap rerun. Keep doing it.
- I wrote the tests (`netstack_tables_test.cpp`) before the conversion was finished. But I
  wrote mutation entries only after the second layout split, so one entry
  (`counts.reassembly = 0`) had to be rewritten when that zeroing became dead code.

## Inefficiency

- **Footprint fails found late:**
  - `netstack_udp_only` failed after a 3-minute linux-clang build and test of the
    component.
  - The standalone failure came about 15 minutes into a full gate, after tidy (100 s),
    linux-asan (195 s) and the standalone build (180 s).
  - Each cost a full rerun.
- **Footprint diffs:** I rebuilt the hello images and reran `footprint.py diff --symbols`
  four times as the design moved. Each rebuild took about 55 s per preset.
- **Context lost to compaction:** the context was compacted mid-task, and I had to rebuild
  my picture of `uefi.hpp`'s detail namespace from a summary.
- **Size limit found late:** `stack.hpp` grew past its size entry (1527 → 1575 lines). The
  lint found it only after all the tests had passed, which forced a move of `hooks_for`
  and the table templates into `detail/stack_tables_impl.hpp`, then another rebuild and
  retest on both compilers. `tools/size/size_check.py` before the work showed the header
  had 0 lines of headroom, but I did not plan the new template bodies against that.
- **Shell-edit hook:** a `$S/...` scratch path in a redirect was blocked by the hook, as
  the agent file says. I knew the rule; it cost one retry.

## Rework

- **TCP layout split** (pay-for-use). Cause: a wrong assumption that constructing
  `conn_slot` from a non-template function linked nothing TCP. Caught by
  `netstack_udp_only` on linux-clang.
- **Reassembly layout split.** Cause: the same assumption, for `reasm_slot` and
  `fragment_tracker`. Only the standalone build (no build type) kept that constructor out
  of line, so linux-clang's own run of the gate did not see it.
- **Inline element construction** made `lay_out_tables` 9.8 KB. Cause: a loop of
  value-initializations over big structs, which clang unrolls. Fixed with
  `[[gnu::noinline]] build_entry<T>`.
- **IPv6 zeroing in `effective_limits` removed.** Cause: it was unobservable, which the
  mutation design showed.
- **Short names.** I renamed `l`, `h` and `p` after the source lint; the rule says never
  `l`. I wrote them out of habit.

## The work product

- The four `lay_out_*` functions plus `destroy_*_table(s)` work, but each protocol now has
  three touch points: its layout, its destroy, and a line in `table_bytes` and
  `build_tables`. A per-protocol descriptor in `stack_tables_impl.hpp` would keep them
  together. That is worth doing at (i2), when the connection slots move to chunks and
  `lay_out_tcp` changes anyway.
- `table_bytes<P>` lays the tables out twice, once to count and once to build. That is
  fine at construction, but (i4)'s boot report will call it again. The cost is small; not
  worth changing now.
- The `effective_limits` that remains only zeroes connections for IPv6's `conn_addrs`. It
  could fold into `lay_out_v6` taking a `tcp` flag. Small; leave it to (i2).
- `netstack_tables_test.cpp` checks the run's size, its give-back and the refusals. It
  does not check that every table lies inside the run: ASan over the existing suites is
  the evidence for that. A test whose page source fills the run with a pattern and checks
  the bytes after `table_bytes` would make it explicit.
- `uefi.hpp`'s `start<>` keeps a `static std::byte stack_place[]` for placement-new, so
  the stack object itself stays in .bss (2,664 bytes). That is as the decision intends.

## Scripts and tools

- **Proposed: `tools/footprint/gate_component.py NAME [-p PRESET...]`.** It would run only
  a component's footprint ctest gates (its `*_footprint`, `*_linked`, `*_only` and
  `*_protocols` tests) on linux-clang and in the standalone tree, in about a minute.
  - Today the standalone variant is reachable only through the full gate, after tidy and
    ASan.
  - It would have caught both pay-for-use splits about 25 minutes sooner.
- **Requested: a `--against DIR` mode for `footprint.py diff --symbols`.** It would take
  saved baseline ELFs by image name and diff every image of a preset at once. I ran the
  same find-the-elf, diff and head loop five times by hand.
- **Missing mode in `check.py test`:** it has no way to say "every test that links
  `vtr::netstack`". I assembled `--component-set dns,mdns,dhcp6,simulation`,
  `tcp_differential_netns,hello_web_twin,mq_http_sim` and `--like m1_sim` by grepping CMake
  files. A `--dependents netstack` option would replace that.
- **Misleading tool:** `rewrap.py` on a README line inside a long IPv6 paragraph rewrapped
  84 lines. The diff was correct but noisy. Nothing to fix; a warning when the paragraph
  is over about 40 lines would help.

## Instructions

- The agent file's Cost bullet says "a design that cannot reach zero is the wrong design",
  and that the cost should be measured at first build. It does not say that the
  component's own pay-for-use gates (`netstack_udp_only` and the like) should run at that
  same first build, nor that the standalone tree differs from linux-clang for them (no
  build type, so different inlining). Adding "and the component's footprint ctests,
  including in the standalone build" would have saved one full gate.
- The brief listed callers well; it was complete. `tests/interoperability`'s test is named
  `tcp_differential_netns` in ctest, not after its file. A brief that gives ctest names
  rather than paths would save a grep.
- The size-check instruction ("split a file at its limit first, as a move") applies before
  writing. I read the tool's output as "ok" because nothing was over its limit yet, but
  the header sat exactly at its entry. The size tool's output could say "0 lines of
  headroom" when a file is at its recorded size.

## Recommendations

- rule (`.claude/rules/code.md` or `compositions.md`): under pay-for-use, a table's
  element type counts as its protocol's code. Its construction and destruction belong in
  that protocol's template branch, not in shared non-template code.
- agent (vtr-worker, Cost bullet): run the component's footprint ctests, in the standalone
  build too, at the first build of a pay-for-use change.
- script: `footprint.py diff --against DIR` for saved baselines; a component-scoped
  footprint-gate runner that includes the standalone tree.
- script: `check.py test --dependents NAME`.
- script: `size_check.py` reports headroom (lines left before the entry) for files at or
  near their entries.
- code (netstack, at (i2)): one descriptor per protocol for layout, destroy and size;
  a test that every table lies within the run.
