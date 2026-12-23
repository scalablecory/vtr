# Self-review: one tls::server instance for TCP and QUIC in hello-web

1. **Header.** 2026-12-22. Task: the batch "one `tls::server` instance for TCP and QUIC
   in hello-web" (M5). Plan item: phase 11, the item that began "hello_web grows .text by
   262,400 bytes", now ticked as "One `tls::server` instance for TCP and QUIC (decision
   0217)". Branch `worktree-agent-a44c09bd5f823a1c1`, final commit 1cbda513f, merged and
   pushed with main at 4397a2e4d. Lead's notes: ci.sh deps passed, and so did
   hello_web_qemu on kvm-x86_64 and qemu-aarch64, the twins, and the tls/quic option
   tests. The intent review found it serves, with no findings. The lead made no fixes.

2. **Process.** With the final shape in view, I would have changed four things:
   - Checked the decision numbers on main (`git ls-tree --name-only main
     design/decisions/`) before writing the record. My tree's `ls` showed 0207 free.
     Main had gained a 0207 from the hyperv merge, so the record was renumbered after
     the fact: 20 files, about 15 Edit calls and a second index regeneration.
   - Grepped for a handshake benchmark before anything else. The brief made the
     benchmark conditional on one existing, and none does: `tls_bench` measures records
     and `quic_bench` measures packets. One grep at the start would have settled it
     instead of leaving it to the end.
   - Written mutation filters from `grep TEST_CASE`, not from memory. Four entries named
     "every suite with every group", which is no case's name; `--check-spec` caught it.
   - Listed, for each guard, the observable effect its mutant changes before writing the
     option's test cases. The `write_alert` guard's mutant only writes an alert record
     into the caller's scratch, which no case looked at. It survived the first run (#33)
     and needed a new case ("a refused ClientHello writes no alert record into the
     scratch") and a rerun.

   The order otherwise worked:
   - The split as its own commit first, with `--same` diffs.
   - Then the option, with all six footprint witnesses right after the first build.
   - Then tests on the three hosted presets, the compositions, QEMU, the gate, and the
     closing mutations.

3. **Inefficiency.** About 1.8 hours from first edit to report. Times are from the tools'
   own lines where they print them; the rest are estimates from commit times (20:40 for
   the split, 22:15 for the last merge) and are marked so.

   | Item | Time | What it bought |
   |---|---|---|
   | The split (commit 1) | about 30 min, estimate | One wasted attempt; two `--same` diffs at about 4 min each |
   | Six `footprint.py diff --symbols` runs | about 4 min each, about 24 min serial | Necessary; each rebuilt the base's image in its own tree |
   | First run of the 22 new mutation entries | `--estimate` said about 16 min | The kills |
   | Closing `--only branch` run | 699 s | The 21 entries from the first run again, with no code change between |
   | `check.py gate tls,quic` | 806 s | Includes deps (118.5 s) and the standalone builds (tls 75.2 s, quic 219.6 s) |
   | Separate `ci.sh deps` runs | 115 s and 113 s | The first repeated what the gate ran anyway |

   - **The split.** The first attempt moved a block of helpers into a new
     `core_parts.hpp`, which tripped `header-bodies`. I reverted it and used
     `split_header.py`. Then GCC at -Og outlined `set_read_key` (+192 bytes), so it went
     back in its class, which cost a second `--same` diff.
   - **The closing mutation run.** About 10 of its 699 s re-proved the 21 entries the
     first run had killed, with no source change in between except the comment
     renumbering. The vtr-worker rule asks for a closing run regardless.
   - **deps.** The brief said the gate "runs deps itself". The worker file says to run
     `tools/ci.sh deps` once after each library's first commit and before the first gate.
     I followed the worker file, so 115 s bought nothing new. The second run, after the
     last merge, was needed.
   - **The spec scan.** I ran `--check-spec` in a shell loop over every tracked
     `*mutations*.json`, plan/ included. It overran the 120 s foreground limit, and the
     harness moved it to the background. `mutate.py --check-spec --changed` exists and
     would have taken seconds; I did not know it.
   - **Context compaction** mid-task cost a re-read of the spec, the plan line and the
     changed functions.

4. **Rework.**
   - **The `core_parts.hpp` attempt.** Wrong assumption: that moving helpers would
     satisfy `header-bodies`. `split_header.py` was the documented path (headers.md,
     "Splitting a header").
   - **`set_read_key` back in its class.** Missed rule: headers.md says a helper of a line
     or two stays in class because GCC at -Og inlines only in-class bodies. I moved it
     anyway, and the diff showed +192.
   - **The `l` short-name lint after the split.** A preexisting name that the moved code
     exposed. Renamed to `level`, and the ratchet entry dropped.
   - **Editing `provider.hpp` during a build.** Broken rule: one writer per tree. Undoing
     it cost a saved diff, a `git checkout` and the edits redone by hand, because `git
     apply` is refused.
   - **`check_quic_hello` const, but it writes `quic_.violation`.** A compile error at the
     first build.
   - **The QUIC checks moved out of `on_client_hello`.** Its size exception (entry 182)
     left no room for the new branch. That forced the extraction, which in turn costs
     quic_hq +16 bytes on clang.
   - **Mutation filters naming no case.** Written from memory; `--check-spec` caught them.
   - **#33 survived.** A missing case: see section 2.
   - **0207 renumbered to 0217.** The worker file's numbering line reads the tree, not
     main (section 7).
   - **The review spec's stale entries.** My split and rename made #2 and #4 stale; #3
     was already stale on main. I fixed all three, but #2 and #3 duplicate entries
     already in `libraries/security/tls/tests/quic_mutations.json` (#18 and the P11T-20
     entry), so the fix bought little (section 6).
   - **The 32-bit probe.** It reported `(2 steps) (0.0 s)` and I nearly took that as
     coverage. It instantiates no `tls::server` at all (section 5).

5. **The work product.**
   - **What decision 0217 costs images with HTTP/3.**
     - Each TCP TLS connection carries `quic_state`, 32 bytes on 64-bit: handler pointer,
       local-parameter span, two levels and the violation flag.
     - Each `receive`, `write`, `update_key` and `close` call tests the handler pointer.
       That is per call, so about one test per record on the data path.
     - Each handshake message (`emit`), key install and alert tests it as well.
     - Nothing measures the run-time part: no handshake or record benchmark covers the
       option provider. Before anyone acts on it, a `tls_stream_bench` case over
       `with_quic_option` would say whether the branch is measurable at all.

     A later change could remove most of it:
     - **The 32 bytes.** Down to 8: keep only a `quic_state*` in core, with the state
       owned by quic's adapter (`tls_bridge`) for the session's life. Down to 0 bytes in
       new fields: carry the QUIC context as an argument of `provide()` and `start()`,
       the only entry points a QUIC connection uses. `emit` and the key installs run only
       inside those calls, so they would reach it through a call-scoped pointer stored in
       an existing field. The mode itself would be one bit in padding the object already
       has.
     - **The per-call tests on the record path.** Typestate: `set_quic()` would hand out
       a QUIC handle, and the stream API would be reachable only through a stream handle.
       Misuse would then not compile, and the guards in `receive`, `write`, `update_key`
       and `close` could go.
     - **What stays.** The tests inside the shared state machine (`emit`, key
       installation, alerts, KeyUpdate, the ClientHello checks) are the price of one
       instance. These are per handshake message, not per record. Only alternative B
       (an indirect call per message for every TLS user) removes them, and 0217 rejects
       it for TCP-only programs.

     I would do the 8-byte version only if a connection-count limit makes 24 bytes per
     connection matter, and the typestate only if a benchmark shows the branch.
   - **Code shape.** In connection.hpp and its detail file, a nest repeats about ten
     times: `if constexpr (has_quic_option<P>) { if (over_quic()) ... }` beside the
     `is_quic` branch. I kept the pure-QUIC paths textually unchanged so `with_quic`
     images compile identically. Folding both into `if constexpr (quic_capable<P>) { if
     (over_quic()) ... }`, as `emit` now does, would read better. It risks bytes on
     quic_hq, so it is not worth doing now.
   - **quic_hq's +16** comes from `check_quic_hello` being out of line. It could be
     defined in its class, or the pure-QUIC path could keep its checks inline. That
     removes 16 bytes and is not urgent.
   - **The tests.** `connection_test.cpp` and `quic_test.cpp` are each built twice
     (`VTR_TLS_QUIC_OPTION`), which doubles their compile in every gate. Template test
     cases over the provider would avoid the second build, but the harness has no typed
     cases. Acceptable as it is.
   - **The 32-bit gap.** `vtr_freestanding_probe` (`tests/freestanding/probe.cpp`,
     `http3_probe.cpp`) never instantiates `tls::server`, and tls is header templates,
     so the link probe has nothing of tls to link either. Two ways to close it:
     - A third TU in the probe, `tests/freestanding/tls_probe.cpp`. It would explicitly
       instantiate `tls::server<default_provider, ecdsa_p256_sha256::signer>`,
       `tls::client<default_provider, x509_authenticator<...>>`, the server over
       `with_quic_option<default_provider>`, and `quic::tls_server_session` over that.
       The gate's link-probe step would then build it on qemu-cortex-m and qemu-riscv32.
       Its compile cost per preset is unmeasured; I would expect tens of seconds, since
       tls's test TUs take that on the host.
     - Running tls's tests on 32 bits. The host has no 32-bit libstdc++ (a `-m32` scratch
       compile failed at `<array>`), so that needs a multilib install, which is a system
       install and so the owner's call.

6. **Scripts and tools.**
   - **`tools/decisions.py renumber OLD NEW`.** It would rename the record, rewrite
     "decision OLD" in the files changed since the merge base, and regenerate the index.
     Output: one line per file changed. It would have saved the ~15 Edits of the 0217
     renumbering.
   - **Several witnesses in one `footprint.py diff`.** For example `footprint.py diff
     --symbols --base REV hello_web@kvm-x86_64 hello_web@qemu-aarch64
     hello_web_events@linux-gcc ...`, building the base tree once and printing one
     sections line plus the top five symbols per witness. Saves the per-run setup and my
     collation of six logs.
   - **`mutate.py --skip-proven`.** It would skip an entry already killed at the same
     mutated-file content and oracle binary. The closing run here would have been about
     40 s instead of 699 s.
   - **Probe coverage: `tools/footprint/probe_coverage.py PRESET`.** It would list the
     component namespaces whose symbols appear in `vtr_freestanding_probe`'s objects,
     against `registry.json`'s components. A header-only library with no instantiation
     would show as missing. It would have shown the tls gap at once.
   - **Review specs.** The answer to the lead's question is not to add them to deps.
     `mutate.py`'s no-argument scan leaves plan/ out on purpose ("review records there
     are snapshots of the code they reviewed").
     - Checking them is cheap: `--check-spec plan/reviews/*mutations*.json` took 0.80 s
       for 8 specs and 97 entries.
     - But 57 of those 97 are stale today, so turning it on means first moving or
       retiring 57 entries, and then every split pays for snapshots too.
     - The P11T spec shows the entries are mostly duplicates: two of its five live
       entries are already in tls's spec.
     - Better: when a review's spec is merged, copy each entry not already in a
       component spec into that component's spec. Leave the review spec frozen as the
       record, and tell workers not to maintain it.
   - **A tool that misled me.** `check.py build -p qemu-cortex-m vtr_freestanding_probe`
     printed `[ok]` in 0.0 s, which read as coverage of a changed library. The probe's
     README or the worker rule should say which libraries it instantiates.

7. **Instructions.**
   - vtr-worker.md: "A new or changed library (every library reaches the 32-bit link
     probe) is also built on a 32-bit preset (`qemu-cortex-m`, `qemu-riscv32`, through
     `vtr_freestanding_probe`) at its first build." This is false for header-template
     libraries such as tls: the probe instantiates nothing of them. It gives false
     assurance.
   - vtr-worker.md: "Number it as the brief reserves, else the next from `ls
     design/decisions` at commit". The tree's `ls` misses records main has gained since
     the branch; it should read main's (`git ls-tree main`) too. The brief also reserved
     no number.
   - vtr-worker.md: "After editing a library header, run `mutate.py --check-spec` on
     every spec, not only your own". It doesn't say whether plan/reviews/ specs count.
     The no-argument scan excludes them, but "every spec" led me to fix snapshots.
     `--changed` should be named there as the fast form.
   - vtr-worker.md: "After each library's first commit, and before the first gate:
     `tools/ci.sh deps` once (every gate runs it)". The brief said the final gate runs
     deps. For a batch with one gate at the end, the separate run duplicates the gate's
     (115 s here).
   - The brief: "hello_web on kvm-x86_64 and qemu-aarch64: target -51.5 KB or more". The
     51.5 KB was the duplicate's size on kvm-x86_64. On aarch64 the duplicate itself
     measured about 50.5 KB (symbols -50,574), so no change could reach the target there.
     The target should be stated per architecture, or as "the duplicate's symbols, as
     measured on each".
   - The brief: "Mutations: ... closing with `--only branch` plus `--match` for older
     entries whose lines I rewrote". Here `--only branch` did select the rewritten
     entries (#4-7, 18, 20), since the spec file changed on the branch, so the `--match`
     part was not needed. The earlier lesson that `--only branch` misses rewritten
     entries holds only when the spec is untouched.
   - The brief did not say whether a handshake benchmark exists, or that plan/reviews/
     specs quote tls lines. A grep at briefing time would have settled both.

8. **Recommendations.**
   - **rule** (vtr-worker.md): the 32-bit line says the probe covers only libraries it
     instantiates. A changed header-template library adds an instantiation, or reports
     the gap.
   - **code** (`tests/freestanding/tls_probe.cpp`): instantiate tls's client and server,
     and the option server with its QUIC session, in `vtr_freestanding_probe`.
   - **rule** (vtr-worker.md): number decision records from main's list as well as the
     tree's. **prompt** (merge-worker): briefs reserve a decision number when the batch
     may write a record.
   - **rule** (vtr-worker.md): "every spec" means the tracked component specs, as the
     no-argument scan selects them. plan/reviews/ specs are frozen records; name
     `--check-spec --changed` as the fast form.
   - **skill** (merge-worker): when merging a review's spec, copy its entries that are
     not already in a component spec into that spec. Do not add plan/reviews/ specs to
     `ci.sh deps`; 57 of their 97 entries are stale.
   - **prompt** (merge-worker): footprint targets are given per architecture. A brief
     checks that a conditional step (a benchmark, a fuzz target) has a subject before
     including it.
   - **rule** (vtr-worker.md): when the brief's only gate is at the end, skip the
     separate `ci.sh deps` run before it, since the gate runs deps.
   - **script**: `decisions.py renumber`, multi-witness `footprint.py diff`, `mutate.py
     --skip-proven`, `probe_coverage.py` (section 6).
   - **code** (tls, later and only if measured): the QUIC context passed through
     `provide()` and `start()`, and typestate handles for the two transports. Together
     they take decision 0217's per-connection 32 bytes to 0-8 and drop its record-path
     tests. Add a `tls_stream_bench` case over `with_quic_option` first, to see whether
     the branch shows.
