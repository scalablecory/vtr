# Self-review: 12g (e) IPv6 on the Linux host, routed lab test, DHCPv6-only DNS on QEMU

## Header

- Date: 2026-12-16.
- Task: the open sub-items under 12g (e)'s "The option `web::ipv6{}`":
  - Linux NTP and fetches over IPv6;
  - a routed-IPv6 lab test;
  - DHCPv6's DNS server used alone on QEMU.
- Branch: worktree-agent-ac489dad58f15d901. Merge commit: d152d0b8.
- Lead's merge notes: merged cleanly. The push waits on its checks. The timings I gave were
  not measured at load 8.

## Process

The order was:

1. Plan, wait for the lead's OK.
2. dns resolv_conf and connector.
3. uring sources.
4. The Linux host.
5. events, then routed6, then qemu_dns6.
6. Mutations, READMEs, gates.

It worked, with three exceptions:

- **The footprint diff.** I ran it last, against `--base main`. By then main had moved, so
  the diff showed about 26 changed UEFI-host names from main's own commits. I needed a
  second run against `git merge-base HEAD main`. Running it at the first connector build,
  against the merge base, would have caught a real cost early and needed one run.
- **The routed test.** I first wrote it, then debugged it: the server's queries came from
  the link-local address while SLAAC was still tentative. Booting a probe first (the
  namespace pair and dnsmasq RA, then `ip -6 addr` and a ping) would have shown the
  tentative-address window before the test existed.
- **README Verification length.** I let it grow past fifteen lines in both READMEs and
  found that only at report time. Counting the lines when I edit the section is cheap.

## Inefficiency

- The first footprint diff against `main` (about 3 minutes) bought nothing. See above.
- A `cat > /dev/null` with no input hung, and I had to stop it.
- The busy-load run's `sleep 45` was refused. The tests therefore started before the load
  average had risen, so the measurement was weaker than it could have been (see Rework).
- Context compaction mid-task. The summary carried state well, but I re-read
  mutations.json lines to recover the two INVALID entries.

## Rework

- **Two hello-web mutants were INVALID.** `if (v6)` became `if (false)` or `if (true)`,
  which left the parameter `v6` unused, and `-Werror` failed the build. tests.md says
  "never deletes a name's only use … write `(void)name;`". I had read that, but did not
  apply it to a condition whose only operand is a parameter. The fix was `(void)v6, false`.
- **Three dns spec entries went stale.** I duplicated `connect` for the dual path and
  rewrote resolv_conf, so their `from` texts no longer occurred exactly once. `--check-spec`
  found them; I extended their contexts.
- **Lint renames.** source_lint rejected the short names `r`, `t` and `l` that I first
  gave members of the new sources and fixtures. I ran it after writing them, not on the
  first build.
- **The load-8 timings were not met.** I measured:
  - routed6: 13.7 s;
  - qemu_dns6: 14.2 s;
  - hello_web_qemu: 16.8 s.

  The conditions: 5 busy loops on top of a base load of about 3.7, while the 1-minute
  load average went from 4.5 to 5.5. Three causes:
  - "load 8" in the brief names the 1-minute load average. That average lags by tens of
    seconds, and a 14 s test ends before it reaches the target.
  - I had no tool that holds a load, and foreground sleep is refused.
  - I reported runnable count, not the average the brief asked for. I said so, but did
    not get the condition right.

## The work product

- **`dns::connector`.** The two `connect` bodies, `requires(!dual)` and `requires dual`,
  share their attempt loop textually. That kept the IPv4 path byte-identical (+0 bytes),
  but duplicates about 25 lines. A shared private `attempt(order, count)` coroutine would
  remove the duplication but adds a frame per connect. It is worth doing only with a
  footprint check, so I would not do it now.
- **`fetch_resolver`.** It answers `no_data` for AAAA when the option is off. It lives in
  app.hpp, which is getting long; it could move to its own header in web-host/linux. That
  is small and worth doing when app.hpp is next opened.
- **`hello_qemu_test.py`.** It grows another mode flag (`--dns6-only`), and the `Finished`
  exception is an early-exit hack. The test is turning into several scenarios in one
  script; splitting the scenario setup from the checks would help the next variant.
- **`hello_routed6_test.py`** is self-contained. Its namespace-pair setup (holder,
  veth, nsenter) is likely reusable by the next routed test. If a second one appears, it
  should move into `tools/netns/`.
- **Decision 0108 item 33** is fine as a record. The RFC 8305 racing gap is in the plan.

## Scripts and tools

- **A load tool.** I propose `tools/load.py hold --runnable N -- CMD`. It reads the
  current runnable count from `/proc/loadavg` (its 4th field), starts `N - current` busy
  processes, and waits until the 1-minute average is at N, or a bound such as 90 s passes.
  It then runs CMD and prints CMD's own time with the minimum, mean and maximum runnable
  count and load average during the run. It stops its own processes by PID. This would
  have saved the ad-hoc busy loops, the refused sleep and a measurement that did not meet
  the condition.
- **`footprint.py diff --base`** should default to the merge base with main, or print a
  warning when REV is not an ancestor of HEAD's merge base. `--base main` on a branch
  whose base is behind main quietly includes main's changes.
- **A Verification line count.** `check_release.py` enforces the fifteen-line limit only
  at the gate. A `tools/lint/rewrap.py --count SECTION` mode, or a `docs_check` warning,
  would show it at edit time.

## Instructions

- **The brief's load condition.** It said: "(f) Both new tests stay under a minute at load
  8; give me the timings measured under load". This cannot be met as stated. Load is the
  1-minute load average, which lags. A worker cannot reach 8 on demand without a holding
  tool, and other agents set the base. tests.md frames the minute as "the time ctest
  reports … with the machine at the load two build-heavy agents make: a 1-minute load
  average up to 16". That describes the worst case the limit must survive, not a
  condition a worker sets up. Better wording for a brief:

  > Time each new test with `tools/check.py test` three times while the machine holds N
  > runnable processes (`tools/load.py hold --runnable 8`, or 8 busy loops started 60 s
  > before the first run). Report the slowest time with the load average printed before
  > and after. The limit is 60 s at that load; under 30 s at an idle load is accepted as
  > equivalent when the test is not CPU-bound (most of its time spent in waits).

  Until the tool exists, the brief should say "8 busy loops started at least 60 s before
  the run" rather than "load 8".
- **tests.md, "never deletes a name's only use".** It should add: "a condition whose only
  operand is a parameter (`if (v6)`) becomes `if ((void)v6, false)`".
- **The worker agent file's footprint guidance.** It says to run `footprint.py diff
  --symbols` "on a program that does not opt in at the first build". It should add
  "against the merge base (`--base $(git merge-base HEAD main)`)". The lead's brief said
  `--base main`, which is right only while the branch is current.

## Recommendations

- [script] `tools/load.py hold --runnable N -- CMD`, as above, so a load condition is
  something a worker can produce and report.
- [prompt] State the timing condition as "N busy loops started 60 s before, slowest of
  three runs, load average before and after", not "at load 8".
- [script] Make `footprint.py diff --base` use the merge base, or warn when it does not.
- [rule] tests.md: the `(void)param, false` form for a condition on a parameter alone.
- [agent] The vtr-worker file: run the footprint diff against the merge base, at the
  first build.
- [code] Move `fetch_resolver` out of web-host/linux's app.hpp when app.hpp is next
  touched. Split hello_qemu_test.py's scenario modes before the next variant.
