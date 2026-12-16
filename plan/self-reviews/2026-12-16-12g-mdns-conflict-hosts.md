# Self-review: 12g (c), end-to-end mDNS conflict tests on UEFI and Linux

## 1. Header

- Date: 2026-12-16. Task: phase 12g (c), the sub-item "No end-to-end conflict test on UEFI
  (QEMU) or the Linux host". Branch `worktree-agent-ab11e4e05fc75f499`, final commit
  `d1fdce5d`, merged as `269652ec`.
- The lead's merge notes: merged cleanly, push pending its checks; asked for an
  assessment of the ready-line finding (section 5).

## 2. Process

The order worked: read the twin's case, the two host tests, `netns.py` and the
responder's `from_self` and `ours` before writing anything, then ran each mode by hand
(`python3 tests/...py IMAGE ...`, 15 to 20 s a run) before registering it in CMake. The
first QEMU run failed in a way that taught the design: the image served vtr.local on its
IPv6 link-local address before the lease, and only renamed at the lease's re-probe.

What I would do differently: decide which mutants the test must kill before choosing the
rival's behaviour. I first made the rival defend AAAA over IPv6 too (the "realistic"
rival), which made the run pass in 15 s and look complete; only when listing the mutation
entries did I see that a rename before the lease is followed by the lease's reissue, so a
`named` that renames without reissuing would survive. That cost one rewrite of the rival
(about 80 lines removed) and two more QEMU runs.

## 3. Inefficiency

Little. Builds were cached (kvm-x86_64 1.7 s, qemu-aarch64 43 s). The 8-entry mutation
run took a few minutes per pass, twice (`--only new`, `--only branch`). The first
background build failed instantly because the scratch subdirectory did not exist yet
(the redirect target); a `mkdir` first would have saved one notification round.

## 4. Rework

- The IPv6 half of the rival, written and then removed (section 2). Cause: chose the
  rival's behaviour for realism before checking what each mutant needs to be observable.
- The QEMU test's ready-line wait: written for `ready: vtr-2.local`, which never came,
  because the ready line is printed once at the first serving state (the finding below).
  Replaced by "ready line by either name, then the event log's vtr-2 serving line".
- `dig_a` treated dig's `;; communications error` lines as answers; filtered.
- The lead made no fixes after the merge.

## 5. The work product

- `tests/mdns_rival.py` serves both host tests, so the twin's oracle has one end-to-end
  copy; the twin's case names it ("change both").
- The QEMU mode runs in an IPv4-only lab on purpose; its docstring says why. The cost is
  that the conflict is not exercised in the dual-stack lab. A second mode would add
  about 20 s and kill nothing new.
- **The ready-line finding.** It is a demo defect the owner would see. Whenever the lease
  comes after the image first serves on its link-local address (every run here), and
  another host holds vtr.local, the console's last ready line says `ready: vtr.local
  serving HTTP and HTTPS`, a name the image no longer answers for. Someone typing
  `https://vtr.local/` reaches the other host, and the vtr-2 name shows only as a yellow
  event-log warning. A smaller, related oddity: the ready line is printed before there is
  an IPv4 address at all, so "ready" comes seconds before an IPv4 client can connect.
  Fixing it: `print_ready` (`platforms/web-host/uefi/src/host.cpp`) keeps the hostname it
  last printed (a 64-byte copy) instead of a bool, and prints again when the hostname
  differs, so a rename prints `ready: vtr-2.local ...`. The Linux host's
  `mdns_ready_line` (`host_mdns.hpp`) has the same `printed` flag and needs the same
  change, although on Linux the address is normally there before the first probe. The
  `rpi_app.hpp` ready line should be checked too. Tests: `hello_web_qemu_mdns_conflict`
  then waits for `ready: vtr-2.local` instead of the event-log line (drop
  `RENAMED_SERVING`), and a mutation on the new comparison uses it as oracle. Whether
  the line should also wait for the first routable address is a separate question for
  the owner (it changes the measured boot time).

## 6. Scripts and tools

- I grepped QEMU console logs by hand after failures; the test prints the whole console
  only on failure, so a passing run's event order (lease, rename, reissue) was not
  visible. A `--keep-console FILE` option on `hello_qemu_test.py` would have let me
  confirm the order without a mutant.
- `mutate.py --only new` and `--only branch` worked as documented.

## 7. Instructions

- The brief said "Prefer a mode of the existing test"; that fitted, but
  `hello_qemu_test.py` is now 870 lines with seven modes. No size limit applies to
  Python test scripts, and nothing says when a mode should become its own file.
- The worker file says to write commit messages through `git commit -F FILE`; I wrote that
  file with a heredoc into the scratchpad. The hook allowed it (outside the checkout), but
  the rule "files through Edit and Write" is ambiguous for scratch files.

## 8. Recommendations

- rule (tests.md): before choosing a peer's behaviour in an end-to-end test, list the
  mutants it must kill and check that the event order leaves each observable (a later
  reissue hid a rename-without-reissue mutant here).
- code: print the ready line again on each rename (section 5), UEFI and Linux.
- script: `hello_qemu_test.py --keep-console FILE` to keep a passing run's console.
- rule: say whether scratch files outside the checkout may be written by redirect.
