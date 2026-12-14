# Self-review: 12d, host options for `web::run` (mDNS, test services, HTTPS)

- Date: 2026-12-14
- Task: the 12d sub-item "mDNS and the discard, chargen and bulk services as optional host
  services with pay-for-use gates", and the `fetch.hpp` `-Wshadow` item below it.
- Plan item: `plan/phase-12d-application-libraries.md`, "The web app rewritten on the
  router and on the UEFI host".
- Branch: `worktree-agent-aeb251c1fc8414d0c`, fast-forwarded onto main at `5505ddb9`.
- Lead's merge notes: a fast-forward; decisions, docs_check, source_lint, `ci.sh deps` and
  compliance pass on main. qemu-aarch64's `m1_uefi_idle` failed once inside my
  `build-test` (load near 20) and passed alone; the lead reruns it on main.

## Process

The work went: an option probe (`split_options` in a scratch file, both compilers), then
common `options.hpp`, then the UEFI set and `web::run`, then sim and Linux, then
`hello_web_mdns`, then web-app's `uefi.cpp`, then docs and mutation specs, then the merge.
With the result in view I would change three things.

- **Run the twins as soon as the sim host changed.** I wrote the sim parts, the UEFI parts
  and part of the web-app conversion before running `hello_web_https_twin` and
  `hello_web_mdns_twin`. Both then segfaulted in `native_mdns`'s destructor, so I had to
  debug a destruction order across files I had written an hour earlier. The sim host was
  the cheapest place to find it (12 s build, 0.1 s run).
- **Write the mutation specs before deciding what a test covers.** I wrote the summed
  limits and assumed `m1_uefi` would see them. The spec run showed that mutant survives:
  the stack's defaults (32/8/16) already hold every option. The fix, a twin case over
  `with_needs`, needed a refactor (`detail::plus` in `uefi_services.hpp` became
  `web_host::with_needs` in common), a rebuild and a rerun. Asking "which test fails if
  this line is gone" while writing the line would have put the function in common first.
- **Merge main before the web-app conversion.** Main's router fixes (501, `OPTIONS *`, the
  wall clock as a state object) landed in `app.hpp`'s `front` and `router_over`, which my
  conversion also changed. The conflict was small, but my `front<Router, Owner>` and
  `router_over<Timers, Owner, Stats>` had to be renamed or dropped after the fact, and
  `uefi.cpp` edited again.

What I read first was right: the 0103 record, the HTTPS-on-host self-review and
`examples/web-app/uefi.cpp`. The session also crossed a context compaction partway
through the sim fix, which cost a re-read of the files being edited.

## Inefficiency

- **Whole-image rebuilds for a header edit.** Each UEFI host header change rebuilt the 9
  images (88 s on kvm-x86_64), and the QEMU batch rebuilt kvm-x86_64 again (125 s) because
  `check.py test` with a test list builds every target those tests name.
- **linux-gcc's first build was 236 s.** The `check.py test` list included `m1_sim_*` twins
  of other boards (GEM, Pi), which pulled in their whole compositions. One `m1_sim` and
  `m1_sim_https` would have shown the `app.hpp` change.
- **build-test on three presets ran back to back in one background job (677 + 299 +
  391 s).** It was the right scope (the brief asked for it), but qemu-aarch64's TCG tests
  ran while the other worker's builds held the load near 20, and one timed out. If the
  aarch64 build-test had gone first (lowest load), I would not have had to rerun it.
- **Output size.** `ctest -N | grep` over linux-gcc printed every footprint test name in
  the tree (several KB) when I wanted the web-app and hello-web test names. `check.py list
  web-app` printed one line, with no tests.

## Rework

- **The sim twins' segfault.** *Cause: a wrong assumption.* I assumed a part's destructor
  would run while the stack was there. The sim `environment` owns the bundle and outlives
  `sim_network`. So `native_mdns`'s `udp_socket` destructor called into a freed stack.
  *Fix:* a `close()` on `native_mdns` and `native_test_services`; the sim parts' `run`
  awaits the native run, then closes; the sim HTTPS part resets its listener after `serve`.
- **`hello_web` `.text` grew 608 bytes.** *Cause: a missed size check.* `option_services::run`
  was a coroutine that spawned the parts, then awaited `serve`. *Fix:* a plain function
  returning `serve(stop)`, with the spawns before it. I found this only because I compared
  sizes against the baseline; nothing gates hello_web's `.text`.
- **GCC `-Werror=unused-but-set-parameter` and clang `-Wunused-lambda-capture`.** *Cause:*
  they appear only with an empty option pack. *Fix:* `(void)options;` and `[&]`. Both were
  found by building the image with no options, which is the first one anyone builds.
- **Mutation entries:**
  - *An INVALID mutant.* `c.hostname = "other"` left `option` unused, so `-Werror` refused
    it. *Cause:* I didn't apply `tests.md`'s `(void)name` advice. *Fix:* `option.name + 1`.
  - *A survivor.* The join_group mutant survived the twin, because the twin's resolver
    queries by legacy unicast. *Cause:* I didn't check which path the test exercises.
    *Fix:* the entry moved to `hello_web_mdns_qemu`.
  - *An unsupported expectation.* I first wrote an `"expect": "invalid"` entry for
    `split_options`, which mutate.py does not support; I removed it.
- **Lint.** *Cause: a late first run.* A one-letter-name pass in the moved `bulk.hpp` and
  `options.hpp` (`s`, `t`, `f`), and two type comments, were found only when I ran
  source_lint at the first commit. *Fix:* the rename pass; the move made those names
  "new" to the ratchet.
- **Merge conflict.** *Cause: an expected overlap (see Process).* Main's `front` lost its
  `Owner` parameter, and both sides added a `router_over`. *Fix:* mine was renamed
  `owner_router`.
- **0022's Governs line.** *Cause: a missing check.* `decisions.py check` flagged that
  0022 is cited from `platforms/web-host/` once `bulk.hpp` moved. *Fix:* the Governs line
  now names `platforms/web-host/`. I first tried naming the file itself, which the checker
  does not accept, so it took a second commit.

## The work product

### The summed limits, made observable in a QEMU test

The mutant survives because no image comes near the default tables. Three ways to make
it die, cheapest first:

1. **Print the stack's limits on the boot console.** The host prints
   `stack: connections N listeners N udp N` with the NIC line, and `m1_test.py` checks
   each image's expected sum (shipped 32/8/17, test 38/10/17, TLS 48/9/17). Cheap, but it
   tests the arithmetic, not the binding.
2. **Make the base small enough that an option's socket needs its share.**
   `option_services` would take its base from `App` (`App::base_limits`, defaulting to
   the stack's defaults). The web-app test image would set exactly what HTTP needs (one
   listener, its budget of connections, the DHCP socket). Then a missing sum fails to bind
   9 and 19 and panics, which `m1_uefi` sees at boot. This is the real check, and it also
   shrinks `.bss`. Worth doing with the next host change.
3. **A saturation test.** Open `2 * bulk_sessions` bulk sessions plus the HTTP budget at
   once and count refusals. It is the most direct, but slow under TCG and close to what
   `m1_sim_bulk_idle` already does in the twin.

I would do (2) and drop the `expect: survives` entry.

### The Linux host's mDNS and test-services parts

About 120 to 160 lines for both, judging from `examples/web-app/linux_sockets.cpp`, which
does the same in about 40 lines of setup. What they need:

- **mDNS from uring:** `uring::udp_options` already has `multicast_group`,
  `multicast_interface` and `reuse_address`. `uring::interface_address(name)` gives the
  address. The responder runs over `uring::legacy::udp_socket` today in `web_app_linux`.
- **mDNS on the host:** a `--interface` (and `--hostname`) option in `main.cpp`'s
  settings; an `address_changed` hook, or an `address_poll` interval, since the OS owns
  the address and no lease event exists; and sharing 5353 with avahi (`SO_REUSEADDR`,
  which `web_app_linux` sets).
- **test services:** `bulk.hpp` is generic over `io::stream_listener`, so the part is two
  `uring::legacy::listen` calls. Ports 9 and 19 are privileged, so the host needs
  `--discard-port`/`--chargen-port` (as `linux_common.hpp` has) and a refusal message, not
  a panic, when it cannot bind.
- **The ready line:** one of its own, with the address the OS chose.

That is an S item. Its one design question is whether `web::mdns` needs a runtime field
(the interface). 0104's "revisit" line names it.

### Before web-app's UEFI handler can be a plain `web::run` table

After main's router work, `front` only counts requests for the greeting. What remains:

1. **The request count.** It needs a router hook, or a `web::request_count` state the
   router increments for every request handed to it (refusals included, as `front` counts
   now), which the greeting reads.
2. **`/stats` over the host's counters.** A route handler needs read access to the set's
   parts and the machine (stack, DHCP, NIC, pools). Two options:
   - a host-provided state object (`web::host_stats`, bound like the fetcher) whose
     `counters(emit)` the host fills;
   - letting a route bind the set (`option_services&`) as state.

   The first keeps the table portable. The second ties the app to the UEFI host.
3. **The 30 s dump and `lingering_rejections`.** The dump would be a host option
   (`web::counter_dump{seconds(30)}`) or an app task the host runs; the setting would be a
   `web::run` setting.
4. **The NIC choice.** `web::run` builds on virtio-net only. An Intel image needs `run`
   to take the NIC (a `web::nic<host::igb_nic>` option, or a per-image `run` alias).

Each is an S to M item. (1) and (2) are what make `/stats` and the greeting a route table;
(3) and (4) are host features hello-web would also use.

### The twins' segfault

The sim host's environment outliving the stack is an ordering trap that any sim part
holding a socket falls into, and the failure was a use-after-free found only by luck (a
segfault rather than silent corruption). It should be caught, not documented:

- **Simulator.** The simulated stack could count open sockets and listeners and
  `VTR_ASSERT` that none remain at its destruction. That would turn the bug into a panic
  at a named point, under ASan and without it. This is the right fix: it catches every
  composition, not only web-host.
- **Sim host.** The sim host could own the bundle in a member destroyed before the
  network. It doesn't, because the test builds the network and then the environment. A
  `sim_host::environment::shutdown()`, which the test fixture calls and which closes every
  part, is the local fix.
- **A rule.** `.claude/rules/compositions.md` could say: "a twin destroys what holds the
  simulated stack's sockets before the stack". Without a check that is advice nobody
  reads; I would add it only beside the simulator's assertion.

### Shape

- The common `option_part` pattern (one primary template per host, specializations in
  `host_*.hpp`) duplicates the primary's declaration in three places; it is two lines each.
- `uefi_services.hpp` is about 200 lines. It holds the context, the set and the detail
  concepts, which is a fair size.
- `uefi.cpp` is still about 240 lines, most of it counter tables (the NIC's and the
  dump's). Those are app-specific by the brief's terms.
- Decision 0104 is a new record rather than a rewrite of 0103. That reads right: 0103's
  "HTTPS is served by the host" still holds, and its item 1 points at 0104.

## Scripts and tools

- **`footprint.py report` over a list of images, compared with a saved baseline.** I ran it
  twice and compared by eye. Proposal: `tools/footprint/footprint.py diff BASE.txt
  ELF...`, printing per image `.text old -> new (+/-)`, or a `--save`/`--against` pair on
  `report`. It would have shown the 608-byte growth at once, and it saves pasting tables
  into the plan.
- **"Which tests cover a component" on a preset.** `check.py list web-app` gave no test
  names, and `ctest -N | grep` flooded my context. Proposal: `check.py list --tests NAME
  -p PRESET`, giving the ctest names whose source or `build-target` label lies in the
  component directory, one per line. It is the list the worker rules say to run before a
  gate.
- **mutate.py:**
  - An INVALID mutant prints only "the mutant did not build". A `--show-build-error`
    (first error line) would have named the unused parameter at once.
  - `expect` has no `invalid`. That is fine; the docstring could say so.
- **check.py test with a long list** builds the union of targets. That was right, but it
  printed no per-target time, so I could not tell which twin cost the 236 s.

## Instructions

- The worker file says "Build linux-clang as well as linux-gcc". I did that at the end,
  where it found nothing; the empty-pack warnings were found earlier by the kvm-x86_64
  clang build. The line could say: "the first image you build on a no-OS preset is clang
  already; linux-clang matters for host-only code".
- The brief said "keeping hello.cpp's 33 lines". `hello_mdns.cpp` includes hello.cpp with
  `app_main` renamed by macro, as `hello_https.cpp` does. That keeps the line count but is
  a pattern no rule describes. A note in hello-web's README says how; that is enough.
- `tests.md`'s `(void)name` advice is under "Proving a test". I hit its case (a mutation
  that removes a parameter's only use) and missed it, because the line is in the middle
  of a paragraph about `noexcept` paths.
- The brief's done list named `ci.sh build-test --keep-going` on three presets "after the
  final merge". It gave no order. Running qemu-aarch64 last, under the highest load, made
  its timing test fail.

## Recommendations

- **code (simulator):** the simulated stack asserts no socket or listener is open at its
  destruction.
- **code (web-host):** `option_services` takes its base limits from `App`, and the web-app
  test image sets them tight, so `m1_uefi` kills the summed-limits mutant.
- **plan:** an S item for the Linux host's mDNS and test-services parts (`--interface`,
  `--hostname`, port flags, `address_poll`).
- **plan:** the four steps to a plain `web::run` web-app UEFI image (request count,
  host-stats state, dump option, NIC option).
- **script:** `footprint.py report --save/--against` (or `diff`), for before-and-after
  `.text` tables.
- **script:** `check.py list --tests NAME -p PRESET`.
- **script:** `mutate.py`, the first build error for an INVALID mutant.
- **agent:** run cross-preset build-tests with emulated (TCG) tests first, or alone, when
  the machine is shared.
- **rule:** in `tests.md`, move the `(void)name` sentence to its own bullet beside the
  `-Werror` note.
