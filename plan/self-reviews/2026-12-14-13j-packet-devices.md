# Self-review: 13j E8 Packet devices

- Date: 2026-12-14
- Task: convert the packet-device family to decision 0096 (virtio-net, e1000e and igb,
  Cadence GEM, USB ECM and LAN95xx with dwc2 and xhci's tests, the two TAPs, the
  simulator's ports and netstack's `offload_port`), including the 802.1Q length fix and
  the Block devices self-review's advice.
- Plan item: `plan/phase-13j-exceptions.md`, E8, sub-item "Packet devices" (ticked, five
  gaps unticked, the last of them filed after the merge: the uncaught call sites).
- Branch: `worktree-agent-a7f69016dcb6e6210`; merged into main at `24072196` (from
  `bff5d943`).
- The lead's merge notes: merged with no fixes; decisions, docs_check, source_lint, deps
  and compliance pass on main. The lead asked for the uncaught call sites I had listed in
  the report to be filed as a defect, and the two QEMU timeouts filed in 13h.

## Process

The order was: async-io's shared pieces (`packet.hpp`, the contract's converted cases,
`failing_packet_device`) first, then one device per commit (sim/virtio/netstack, e1000,
GEM, USB ECM with LAN95xx, the TAPs), then the mutation specs, gates and build-tests.
Building the shared layer first paid off: each driver then took the same three-part
change (`stop_code()`, `packet_received` in `await_resume`, `frame_fits` in
`try_transmit`) and the same three contract cases, and the contract found the gaps.

What I would change:

- **Grep the callers once, at the start, for the whole family.** I found the call sites
  outside the drivers (dwc2 and xhci fixtures, the aarch64 demos, the web-app sim, mq-http,
  tcp_differential) driver by driver, and the ones in demos and sims only at the end,
  when it was too late to convert them; they went into the report and then the plan as
  a defect. A list made on day one (`grep -rn "try_transmit\|\.receive(" --include=*.cpp`
  outside `hal/` and `libraries/`) would have put them in scope or in the plan up front.
- **Check how each fault switch behaves on the real backend before writing the case.**
  For the TAP I wrote `fail_device()` as `ip link del` without knowing what a pending
  io_uring read does when the interface goes; the run showed receives fail with EBADFD
  but `try_transmit` (fire and forget) does not, which needed a sticky `failed` flag fed
  from the read and write completions. A five-minute probe first would have shaped the
  design instead of a second pass.
- **Write the mutation spec entries with each device, not at the end.** Written last, two
  of nine specs needed a second run (four survivors, two INVALID), each finding a
  missing test (re-init clears the failure, ECM's at-once refusal, `packet_received`'s
  value, the suite's try_transmit check). Found per device, those tests would have gone
  into the device's own commit.

## Inefficiency

- **Full-tree rebuilds after merges.** The first TAP test build took 552 s and the
  linux-clang build 952 s: both followed a merge of main that touched widely included
  headers. One more TAP rerun after the second merge cost 188 s. Merging main fewer times
  (once mid-way, once at the end) was right; the cost is that each merge rebuilds the
  world before the next single test.
- **The six-preset build-test** ran once, about 40 minutes at load 8 to 12, and two QEMU
  tests timed out under that load (both pass alone in seconds). Rerunning them alone cost
  little, but nothing in `ci.sh build-test` tells a load timeout from a regression.
- **A filter on a netns test.** `check.py test uring_tap_netns "*tagged*"` refused
  (`FILTER only applies to harness tests`); I then ran the binary under
  `run_in_netns.py` by hand, guessing its path twice (`build/linux-gcc/hal/...` does not
  exist; it is `build/linux-gcc/vtr/uring/uring_tap_test`) and its filter syntax once
  (a glob matched nothing; a substring did).
- **e1000's macro-generated test names.** Five e1000 spec entries had filters
  `--check-spec` could not find (`BOTH_CHIPS` builds the names), so I dropped the filters
  and each runs the whole `e1000_test` (1 s, so harmless).
- **The `short-name` 30-line rule** cost a rename pass twice: `s` in `tap_device::
  try_transmit` (two lines added pushed it to 31) and `f` in e1000's removal test (three
  checks appended pushed it to 33, which meant renaming every `f.` in the function).

## Rework

- **TAP tagged frames** failed twice: first because a packet socket bound to one
  EtherType sees a tagged frame only after the kernel strips its tag (and then with the
  tag gone from auxdata too, since `__netif_receive_skb_core` clears it before the
  per-protocol delivery); the fix was an `ETH_P_ALL` socket with `PACKET_AUXDATA` and
  reinsertion of the tag. Cause: an assumption about AF_PACKET I had not checked.
- **TAP `failed_device_throws`**: `try_transmit` did not throw after the interface went;
  fixed with the device's sticky `failed` (from a read's io_failure or a write's EBADFD
  or EIO). Cause: the fire-and-forget transmit has no synchronous failure, which the
  contract expects; the design followed the test.
- **Stale mutation entries**: eight existing entries quoted lines I changed or moved
  (sim's frame-size check, GEM's registers moved to `gem_regs.hpp`, ECM's lost check,
  uring's `fd_closed` block). `tests.md` says to update them in the same commit as the
  move; I did it in the spec commit instead. Cause: I ran `--check-spec` only at the
  spec stage.
- **`decisions.py check`** failed on a comment in `examples/multiqueue-echo/echo.hpp`
  citing decision 0096, whose Governs line does not cover the example. Fixed by citing
  the concept. Cause: no check ran on that file until `ci.sh compliance` at the end.
- **The async-io gate** failed once on `## Files` missing `packet.hpp`. I had written
  the header in the first commit and the README's Errors row, but not its Files line.
  Cause: running the gate only at the end, not after the first unit.
- **Lead's follow-up**: the uncaught call sites, which I reported but had not filed in
  the plan; filed after the merge.

## The work product

- **`vtr/io/packet.hpp`** is the right shape: one family mapping (`raise_packet_failure`)
  that the slot_awaiter policies (`packet_failures`) and the hand-written awaiters
  (`packet_received`) share, and `frame_fits` as the single length rule. Every driver now
  has the same three-line conversion. `transmit_failed` ended up unused by the drivers
  (each raises directly): it could go, or the drivers could use it; not worth a pass now.
- **`stop_code()` per driver** (io_failure if failed, else closed) is duplicated in
  virtio, e1000 and GEM with a `failed_` flag each. A shared mixin would save little and
  couple drivers; leave it.
- **The TAP's failure detection** is heuristic: a read's io_failure (EBADFD, EIO) or a
  write's EBADFD/EIO marks the device failed for good. It is right for interface
  deletion, the only failure a TAP really has, but a transient EIO would also be sticky.
  The README says to open the device again; acceptable.
- **The USB drivers' second-STALL rule** (io_failure with `unsupported`) is a special
  case ahead of `packet_received`, because the family mapping sends `unsupported` to
  invalid_argument (a frame the device cannot segment). It is in ECM and LAN95xx twice.
  A USB-local helper would remove the duplication; small, could ride the next USB item.
- **Header splits** (`gem_regs.hpp`, `cdc_descriptors.hpp`) were forced by
  `header-bodies` and are pure moves; both make the driver header easier to read.
  `net.hpp` (virtio) sits exactly at its ratchet, so the next change there needs a split
  first (13j's upkeep item for `blk.hpp` is the same problem).
- **Tests**: the contract's fault switch per model worked as the Block devices review
  predicted: each `fail_device()` found real behaviour to fix. The test helpers moved to
  async-io (`caught`, `caught_from`, `receive_caught`) removed four private copies.
- **Gaps left**: device init still returns codes; receive-side VLAN sizing (virtio,
  LAN95xx); e1000 notices removal only at `link_changed()`; the segmenting TAP skips
  `tagged_frame`; the uncaught demo and sim call sites. The last is the one with a real
  cost (a panic on failure) and should be next.

## Scripts and tools

- **`check.py test NAME FILTER` for netns-wrapped tests.** It refuses a filter for
  `uring_tap_netns`. Proposed: when the ctest test wraps a harness binary (`COMMAND
  run_in_netns.py ... -- $<TARGET_FILE:x>`), pass the filter through to the binary.
  Would have saved two hand-built commands and a path search.
- **A caller census for an API change.** I ran variants of `grep -rn "try_transmit\|
  \.receive(" ...` six times with different exclusions. Proposed `tools/callers.py
  SYMBOL [--outside COMPONENT]`: the call sites of a member name outside its own
  component, grouped by component and kind (test, example, platform), one line each.
- **`--check-spec` after every commit that edits a spec's quoted file.** Proposed: run
  `mutate.py --check-spec` for the specs of the components a commit touches in
  `check.py lint` (it is cheap), so a stale entry fails at the commit that moves the
  line, not at the spec stage.
- **`ci.sh build-test` timeouts under load.** Proposed: on a QEMU test's timeout, rerun
  it once alone and report "timed out under load, passed alone in N s" separately from a
  failure. Here it would have turned two red presets into two flake notes.
- **macro-built test names in `--check-spec`.** `mutate.py` reads `TEST_CASE` literals,
  so `BOTH_CHIPS("...")` names are invisible. A `"filter_macro"` list in the spec, or
  reading `TEST_CASE` names from the binary's `--list`, would keep filters usable.

## Instructions

- The brief said "Check headroom before editing driver headers. The `header-bodies`
  ratchet is tight on several: put error detail in READMEs from the start." Accurate and
  useful: three of five driver headers still needed a cut or a split. It would help to
  say which headers have under ten lines of room (`source_lint.py --headroom` does not
  exist; I checked by trial).
- `errors.md`: "A service loop ... catches `vtr::failure` at its top." The demos and sims
  are not service loops but are detached tasks; the rule's reach for demo code is not
  stated. A line saying "a demo or simulation task that drives a device directly catches
  as a service loop does" would have made the call sites in scope.
- `tests.md` ("A spec must still apply after the code moves: a change that moves or
  rewrites a line an entry's `from` names updates the entry in the same commit") is right
  and I broke it; it is checked only at `ci.sh deps`, which I ran late.
- The agent file's "Run `tools/lint/source_lint.py` on every new header... at its first
  build" saved me the rename passes the earlier reviews describe; it should also say
  "after any edit that lengthens a function", since the 30-line local rule fires on
  appended checks.

## Recommendations

- script: pass a test filter through `check.py test` to a netns-wrapped harness binary.
- script: `tools/callers.py SYMBOL --outside COMPONENT`, for a family conversion's caller
  census.
- script: `check.py lint` runs `mutate.py --check-spec` for the touched components' specs.
- script: `ci.sh build-test` reruns a timed-out QEMU test alone once and reports a load
  timeout apart from a failure.
- rule (`errors.md`): demo and simulation tasks that drive a device directly catch as a
  service loop does.
- prompt: a family conversion's brief lists the callers outside the family (demos,
  sims, interoperability tests) as in scope or as a filed gap.
- code: the uncaught packet-device call sites (filed in 13j under Packet devices), then a
  USB-local second-STALL helper shared by ECM and LAN95xx.
