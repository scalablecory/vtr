# Self-review: the mDNS ready line reprints on a rename

- Date: 2026-12-16. Task: phase 12g (c), "The hosts' mDNS ready line is printed once, at
  the first serving state". Branch `worktree-agent-ab6fe3096e17f0332`, merged as
  `18bf03e4`. The lead's notes: merged clean, push pending its checks; asked why the name
  comparison costs 114 to 124 bytes and whether a cheaper form exists (section 5).

## Process

The code change was small (four sites); most of the time went to making each mutant
visible. In order of what I would do differently:

- I wrote the "print at every serving state" mutant for UEFI against `hello_web_qemu`
  without reading a baseline console for how many serving states that run has. It has
  one: the lease and the SLAAC address come before the link-local probes finish, so the
  responder serves once. The mutant survived a QEMU run (about 3 minutes) and moved to
  `m1_uefi`, whose link flap makes it serve twice. The rule in tests.md ("list the mutants
  before choosing a peer's behaviour ... check that the order of events leaves each one
  visible") covered this; I applied it to the rename and not to the repeat.
- The Linux repeat mutant survived for the same reason in another form: `check_move`
  returns after the first announcement, and the responder reaches `serving` a second
  after the second one, after SIGTERM. Reading `responder_impl.hpp`'s `act` (two
  announcements a second apart, then `serving`) first would have put the wait in before
  the first run.
- The Linux conflict test already waited for `serving on http://vtr-2.local`, so it could
  not tell the fix from the defect (the rival was up before the host, so the first serve
  was vtr-2). Seeing that early, from the test's `main`, was the one thing that went to
  plan: the rival now starts after the first ready lines and the default route goes and
  comes back, waiting on the host's stderr notice rather than a sleep.

## Inefficiency

- `tools/check.py test m1_sim_rpi_zero_2w,m1_linux_sockets` on linux-gcc built 1687
  steps (457 s), nearly the whole tree. I asked for two tests to check a header edit;
  `m1_linux_sockets` (or the pair) pulls in far more than its binary. Building
  `m1_sim_rpi_zero_2w` alone, then `web_app_linux`, would have cost a minute.
- Two mutation reruns on QEMU oracles that a read would have saved (above).
- `py_lint.py` is not executable (`Permission denied` running it directly); I fell back to
  `python3 tools/lint/py_lint.py`.

## Rework

- The UEFI every-serving mutant moved from `hello_web_qemu` (hello-web's spec) to
  `m1_uefi` (web-app's spec), and the hello-web README and test comments that claimed
  the lease's probes print a repeat were reworded. Cause: an assumption about the order
  of events, unchecked.
- My comment edit on `reports_ready` in the UEFI `host_mdns.hpp` made a web-app spec
  entry stale; `mutate.py` caught it as STALE in the next run. Cause: I grepped the
  hello-web spec for the lines I edited, not every spec (`--check-spec` right after the
  edit would have shown it).
- The old Linux entry #202 quoted the line I rewrote; refreshed the same way.

## The work product

The name comparison costs more than it should. On kvm-x86_64 `print_ready` grew 126 to
240 bytes, on qemu-aarch64 156 to 280; `ready_name` adds 64 bytes of .bss. From the
image's disassembly (x86-64), the growth is: two `strlen` calls (one for each
`string_view`), a length compare and a `memcmp` with an empty-string branch, then
`string_view::copy`'s clamp to 63 bytes (a `cmp`/`cmov`) which clang duplicated on both
paths into the `memcpy`, a NUL store, and three more callee-saved registers pushed and
popped on two exits. A scratch compile of the variants with the image's flags
(clang-20, -O2, freestanding; `print_ready` reduced to its check and a call):

| Form | x86-64 | AArch64 |
|---|---|---|
| once-only flag (before) | 26 | 32 |
| `string_view` compare and copy (landed) | 155 | 192 |
| one loop comparing and copying byte by byte | 119 | 84 |
| a generation number the responder passes | 26 | 36 |

A generation number is the cheap form: the responder already counts renames (`rename_`,
`set_label(++rename_)` in `responder_impl.hpp`), so an observer that keeps the last
count printed needs 4 bytes and no copy. It costs an API change, though:
`state_changed(state, const char*)` is the observer concept every observer implements
(`web_host::detail::reported_states`, `watched_names`, the UEFI `ready_line`, Linux's
`mdns_ready_line`, the web-app's `mdns_observer`, the twins'), so each takes a third
argument, or the responder exposes the count and the observer reads it through a
pointer it does not have today. The loop form needs no API change and saves 36 bytes on
x86-64 and 108 on AArch64; it is worth doing if the API change is not. The same holds
for the three other copies (Linux, `rpi_app.hpp`, `kernel.cpp`): four copies of one
small rule, which a shared helper (a `last_name` with `bool changed(const char*)` in the
mdns library, beside the observer concept) would make one.

## Scripts and tools

- I disassembled `print_ready` by hand (nm for the address, `llvm-objdump-20` with
  start and stop addresses). `footprint.py diff --symbols` could take `--disasm NAME` and
  print the function before and after, which is the next question after every growth it
  reports.
- A scratch TU compiled with the image's flags (taken from `compile_commands.json` by a
  one-off script) answered "which form is cheapest" in seconds rather than a 40-second
  image build per variant. `tools/probe.py --flags-of TARGET --sizes FILE` would make
  that a command: compile FILE with a target's flags for each image preset and print
  each function's size.
- `hello_qemu_test.py` still lacks the `--keep-console FILE` the last worker proposed; it
  would have shown the single serving state in `hello_web_qemu` without a mutation run.

## Instructions

- tests.md's "list the mutants before choosing a peer's behaviour" is phrased for a peer
  (a rival). A mutant that repeats something needs the same reading: "for a mutant that
  makes something happen more often, find in a baseline log that the run makes it happen
  at least twice".
- The brief said "Check `rpi_app.hpp`"; `kernel.cpp` has the same once-only flag and
  took the same rule. A grep for the flag's pattern (`std::exchange(.*reported_ready`)
  in the brief would have named both.

## Recommendations

- code: replace the four name copies with one helper, the loop form, or a rename count
  passed to `state_changed` (an mdns observer API change); about 36 to 108 bytes an
  image either way (section 5).
- rule (tests.md): a mutant that repeats an event is checked against a baseline log in
  which the event happens at least twice.
- script: `footprint.py diff --symbols --disasm NAME`.
- script: `tools/probe.py` with a target's flags and per-function sizes, for comparing
  forms of a small function before building the image.
- script: `hello_qemu_test.py --keep-console FILE` (proposed again).
- tool: make `tools/lint/py_lint.py` executable.
- worker brief: name the slow pairs, or advise building a test's binary alone before
  `check.py test` on a host-network test (`m1_linux_sockets` built the tree).
