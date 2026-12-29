# Tools: J. QEMU, netns, lab and interop scripts

## J. QEMU, netns, lab and interop scripts

*7 done: [in full](../done/tools.md).*

- [ ] **J23.** `interop_runner.py`: keep a case's logs and capture when it times out, and
  a `--reference CLIENT SERVER` mode that runs a case between two peers, so a finding is
  checked against the runner before quic is blamed; and a per-packet decrypted summary of
  a case's capture (packet type, number, frames), instead of reading tshark by hand. (From
  the QUIC and HTTP/3 batch's self-review, 2026-12-24.)
- [ ] **J24.** `tools/boards.py check` is not run until deps: a change to a library an
  image links leaves its support page stale, found only after the merge. Run it from
  `commit_checks.py` when a component a board page lists changed. (From the QUIC and
  HTTP/3 batch's self-review, 2026-12-24.)

- [x] J1. interop_runner.py --sweep: (done: plan/done/tools.md)
  - [ ] Not run: no sweep and no docker listing has run against a real Docker (the PC has
    none). Run `tools/interop/interop_runner.py --sweep` once on the Linux machine.
- [x] J2. One runner case list, tools/interop/qns/runner_cases.txt, read by CMake, interop_runner.py... (done: plan/done/tools.md)
  - [ ] Not run: the image has not been built with the list in it, nor a case run on it
    (the PC has no Docker). `ctest -R quic_runner_quic_go_retry` covers both.
- [x] J6. The hello-web QEMU lab (netns, dnsmasq, chronyd) and its console helpers are... (done: plan/done/tools.md)
  - [ ] Not run: `tools/screenshots/screenshots.py` has taken no picture since the move
    (the PC has no headless Chromium shell); its unit tests pass. The next capture shows
    it.
- [ ] **J8.** `qemu_run.py` stops as soon as every `--expect` matches, where the run does
  not also need the guest to go quiet (a 13 s boot took 32 s of wall time). (From the web
  minimal-API research self-review, 2026-12-13.)
- [ ] **J9.** A shared helper in `qemu_run.py` that kills a guest still holding a test's
  forwarded port, for every QEMU test that can leak one. (From the 12d run-command
  self-review, 2026-12-14.)
- [ ] **J10.** `qemu_run.Guest` dumps the QEMU monitor state before killing a guest on
  timeout (opt-in by an environment variable). (From the load-failures self-review,
  2026-12-13.)
- [ ] **J11.** `qemu_run.py` options: `--firmware` (choose the firmware build),
  `--silent-timeout S` (fail when the image prints nothing within S seconds of the
  firmware handing over), `--print-defaults` (each architecture's default memory and CPU
  count; the tables design took three greps to find `-m 256`); and `screen_text.py
  --crop`. (From the 12g display self-review, 2026-12-15; also 12g page-heap chunks,
  2026-12-16; tools batch 5, 2026-12-15.)
- [ ] **J12.** QEMU introspection: an inspect mode of `qemu_run.py` that runs `info
  qtree`, `info mtree` and `info registers` on a machine, and tools/qemu/qemu_caps.py over
  QMP, a device's options and a CPU model's properties for the pinned build (`-cpu
  host,help` prints no `hv-*` properties, so the research worker grepped QEMU's source).
  (From the three research self-reviews, 2026-12-13.)
- [ ] **J13.** tools/lab/host_caps.py: which kernel modules, device nodes and test peers
  (hostapd, btvirt, `mac80211_hwsim`, `/dev/vhci`) this machine has. (From the three
  research self-reviews, 2026-12-13.)
- [ ] **J14.** `check.py pycheck FILE`: import a lab test script and compile its regexes
  without booting QEMU. (From the link-local loose-ends self-review, 2026-12-16: a first
  QEMU run died in 0.3 s on a Python error.)
- [ ] **J15.** `hello_web_qemu` creates `VTR_SAVE_SCREEN_DIR` when it is missing (the
  save is in `tools/test-runner/qemu_run.py`; the test script is held). (From the RTC
  time-quality self-review, 2026-12-16.)
- [ ] **J16.** A bounded prerequisite report taking a declared interpreter and peer list:
  the selected executable paths, versions, import origins and required capabilities
  (with B23); add it when another provisioning task repeats the inspection. (From the
  ordinary interoperability peers self-review, 2026-12-19.)
- [ ] **J17.** When extending the hashed-wheel installer, a tiny offline wheel fixture
  proving artifact rejection independently of host packages and network access. (From
  the ordinary interoperability peers self-review, 2026-12-19.)
- [ ] **J18.** A bounded package extraction evidence helper taking an image digest,
  package names and an output directory: package versions, extraction paths and loader
  dependencies under the caller's UID, container evidence apart from the host's packages;
  a peer-startup mode taking the effective UID and executable, recording exit status and
  bounded logs without installing host services. (From the cold-prerequisite
  self-review, 2026-12-19; also nginx startup.)
- [ ] **J19.** An inventory of the tests that run an external suite or peer. (From the
  test-suites research self-review, 2026-12-22.)
- [ ] **J20.** `--no-ping` in hello-web's IPv6 labs too (`hello_lab.py`'s
  `dnsmasq_options`), once `libraries/net/ntp` recovers from a first request without a
  reply: as that repair's regression test, and 3 s a boot. The repair is on the PC's
  branch `speed` (1ba966e79, pushed as 8e7a2554a); netstack's half, a link-local source
  address while the global one is tentative, is open and the Linux lead's. Until then the
  ping stays: with `--no-ping`, 5 of 8 boots had no time 30 s after the routes. DHCPv6's
  DNS server was known before the SLAAC address was usable, so NTP's first request left
  from the link-local address and got no reply; a source needed all four of its first
  burst, and the next poll was 64 s later. (From tools batch 8, 2026-12-23.)
- [ ] **J21.** `--no-ping` as `netns.Dnsmasq`'s default, for the other labs that boot an
  image or a host by DHCP (the web app's `m1_test.py` first): dnsmasq holds every offer
  3 s to ping the address. Run each test five times after it: an earlier lease can
  uncover a race, as in J20. (From tools batch 8, 2026-12-23.)
- [x] J61. The scripts of examples/ (https, sntp-tool, storage-demo, web-app) and... (done: plan/done/tools.md)
  - [ ] `libraries/net/quic/tests/interop_test.py` and
    `libraries/security/tls/tests/interop_test.py` still use `mkdtemp`: both components are
    claimed by the Linux lead (`plan/claims.md`, 2026-12-24). They delete it at their end,
    not after a run that raises or is killed. The change is three lines, as in
    `examples/https/interop_test.py`.
- [ ] **J63.** A runner for a closing list of checks: a line for each with its status, and an
  exit status that is the worst of them. Workers write one each time, and two reported a
  failed gate as "exit code 0", the status of an `echo`. (From the usage-cpus self-review,
  2026-12-24.)
- [ ] **J65.** `tools/hyperv/hv_run.py --repeat N`: N boots, a line for each and a count of
  empty consoles. Ten boots are what shows a cure, and each worker wrote the loop by hand.
  (From the vmbus-again self-review, 2026-12-24.)
- [ ] **J64.** The guides' demo images take one file for each guide, with one function, from
  a list in CMake. `guides_demo.cpp` holds the code of six guides in one `app_main`, whose
  order matters; one that hangs hides the others, and every batch conflicts there. (From
  the usage-cpus self-review, 2026-12-24.)
- [x] J62. usage.py numbers [NAME...] lists each number with a unit in a USAGE.md's text that neither... (done: plan/done/tools.md)
  - [ ] It is not quiet enough to fail on: 218 numbers in 51 guides on 2026-12-24, many of
    them fair (an example's input, a voltage from a data sheet). Nobody has read the list
    through yet. What would tell an input from a claim is open.

Done:

- [ ] **J25.** `tools/qemu/repeat.py TEST -n N -p PRESET`: run a registered test's command N
  times, one line per run and the pass count (hand-written twice in one batch). (12g hwnet,
  2026-12-24.) With `--rev REV`, the same against a clean build of REV, to tell a flake
  the branch brought from one main had (built by hand for h3spec: 12g defects,
  2026-12-25).
- [ ] **J26.** `quic_hq` traces each refusal (its slots' states and the records held):
  `--trace` samples every 20 ms, too coarse for h3spec's 0.2 s run, and a temporary
  `fprintf` found the cause. (12g defects, 2026-12-25.)
- [ ] **J27.** A keep-console mode for passing QEMU script tests (a passing run's console
  is not kept, so "0 drops" was read from a log that held none), its ring-drop and
  sink-drop lines counted apart; and `tools/qemu/bisect.py TEST GOOD BAD` over a
  registered QEMU test (a bisect of `hello_web_qemu` was run by hand). (12g j display,
  2026-12-26.)
- [ ] **J28.** An event-log lookup that names which outputs (console, `/log`, display)
  show a given record kind, and how many console lines a request makes; with a
  display-only record kind in `vtr/log`, so a mark meant for the panel never needs a
  console filter. (12g j observe, 2026-12-26.) The feed to `/log` carries an aside marker
  too, so log.js filters by the flag, not by matching words. (12g j extras, 2026-12-26.)
- [ ] **J29.** `check.py gate --base REV`: names which failures the merge base has too, so
  main's failing tests are told from the branch's at once; and `commit_checks.py` reminds
  of an image's kvm-x86_64 test list when a commit changes code the image links. (12g j
  extras, 2026-12-26: three failures, all main's, found only at the closing gate.) Again in
  12g T3 (2026-12-27): three of main's failures cost 10 to 30 minutes each to place. Also
  wanted: a finder for the tests and outputs that print a type's size (`sizeof`, frame
  bytes), and a check of every reader of `CMakePresets.json` for the first-parent-only
  reading of `inherits` that `tools/cmake_tests.py` had.
