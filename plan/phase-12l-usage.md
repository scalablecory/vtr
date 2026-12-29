# Phase 12l: Usage, for every library

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Added on 2026-12-23 at the owner's request: "i want to setup a new phase that will, for
every library in vtr, add usage documentation, examples, etc. for how it should be used
in real-world. as part of this exercise, the goal is that the usage has beautiful
exciting UX with a confident flexibility and feature set. in reality, most of our
libraries will not measure up to "shippable" status and likely exist closer to "informed
demo" in many cases. for the ones where that isn't the case, we should put them into a
new phase for improving the APIs itself from the perspetive of a shippable highly concise
and understandable example."

Claude's reading:
- "The ones where that isn't the case" are the libraries that do not measure up to
  shippable. Their examples can't yet be beautiful, so they go to phase 12m, where the API
  is reshaped until its target example is concise and understandable.
- "Every library" is every component under `libraries/` and `hal/`, each shippable alone
  (CLAUDE.md). The platforms and examples are compositions, not libraries; hello-web and
  the collector (12i) already show them.
- The lead placed both phases as milestone M5c, after M5b and before M6, under "go
  autonomously" (the owner, 2026-12-23). The alternatives were folding them into M18, or
  running them beside M6. Reasons: an API that changes in 12m should change before M6
  measures it, and 12i's guide sets the bar for how a newcomer is taught.

**Reached when** `tools/usage/usage.py status` shows every component under `libraries/`
and `hal/` (the build manifest's components there; `platforms/` and `examples/` are
compositions, out of scope by rule) with every step done and none unassigned, and the
"Kept current" check below is in force: its usage guide and tested examples, its grade by
the rubric, its README up to date and in the common shape, and, for each graded "informed
demo", its 12m item with its target example and the friction list that grade rests on.

## What each component gets

- **A usage guide, `USAGE.md`, beside its README.** The README stays the reference: what
  the component is, its contracts, limits, hazards and verification. The guide is the
  pitch and the path, written for someone who wants to use the component in a real
  program:
  - the problem it solves, in one paragraph;
  - a first program of a few lines that does something worth showing;
  - then the real-world tasks, one section each, from the common case to the flexible
    one (a backend of your own, an allocator, no OS, a limit set at run time), each with
    the code and what it prints or returns;
  - what goes wrong and how it looks (errors, refusals, exhaustion), and how to test a
    program that uses it (the simulated backends, the twins).

  Every code block in the guide is a tested example, never prose code. A guide of
  something one looks at shows a picture, an SVG that an example writes and its test
  compares.

  A support component, which a program links and never calls, or which only an image can
  run, has the short form instead: what you get by linking it, led by who should reach
  for it, and what then works. Its evidence may be the expected output of an image's
  QEMU test, which the tree holds already; no use is invented for it.
- **Examples in `examples/`,** each a real-world scenario, not an API tour: a program a
  person would write, registered with `vtr_example`, built and run by a ctest case that
  checks what it prints. The first is the guide's first program. A component that already
  has examples keeps those that still serve, rewritten to the guide's standard.
- **A grade, by the rubric below,** recorded in the guide's last section ("Where it
  stands") and in the component's 12l line: **shippable**, or **informed demo** with the
  friction list that kept it from shippable.
- **Its README brought up to date and in the common shape** (the owner, 2026-12-23: "this
  be an opportunity to make the README for reach library ensure it is up to date,
  consistent with other library README in structure, and so on"). Claude's reading, as
  checks a component passes:
  - every claim is true of the code today: the feature list, the API entry points, the
    `## Files` list against the tree, the limits and frames, the known hazards, "Not
    supported", the error tables (`.claude/rules/errors.md`, "Documenting"), the
    decision numbers cited; what is stale is fixed or removed, history moved to the
    CHANGELOG;
  - the structure is the common one: the sections and their order of
    `.claude/rules/readme.md` and `readme_checks.py`'s `HEADINGS`, the `Status:`,
    `Names:`, `Untrusted input:`, `Footprint gate:` and matrix lines, the shape of the
    exemplar `libraries/net/phy/README.md`; Verification at most fifteen lines, the rest
    in `tests/README.md`; benchmark numbers with their machine and load;
  - `check_release.py --only NAME` passes with nothing held for the component in
    `tools/check-release/ratchet.json` under the checks a README edit can fix (`headings`,
    `names-line`, `files`, `identifiers`, `matrices`, `case-counts`), each entry removed
    as it is fixed; the README links its `USAGE.md` in its opening. `usage.py` takes the
    check names from `ratchet.json` and `readme_checks.py`, not from this list. A held
    finding only code can fix (`config-valid`: a public config struct without `valid()`;
    `test-files` where a test must be renamed) is not this phase's: it becomes a 12m item
    of the component, listed in "Where it stands" (a listing, not by itself grounds for
    the grade), and the step passes with it listed.

## The rubric

The bar (the owner's words): usage with "beautiful exciting UX with a confident
flexibility and feature set"; "a shippable highly concise and understandable example".

Claude's reading, to grade by. A component is **shippable** when its guide's examples
can be written against today's API with all of the following, and is an **informed
demo** otherwise:
1. **Concise:** the first program reads top to bottom with no setup a newcomer must copy
   without understanding it. Nothing in it exists only for the library's sake (a
   hand-sized buffer, a magic constant, a cast, a template argument the library could
   deduce).
2. **Understandable:** names say what things are. A reader can predict what each line
   does from the guide alone. Errors are thrown kinds, or values with meaning (decision
   0096), with messages a person can act on.
3. **Confident flexibility:** the next tasks (a different backend, an allocator, a limit,
   no OS, the simulator) are a line or a type away, not a rewrite. The common case takes
   no options.
4. **Feature set:** what a real program of its kind needs is there, or its absence is
   listed in "Not supported" and is not something the first real user would hit.
5. **No workaround:** no example reaches into `detail/`, works around a defect, or needs
   a comment explaining why the obvious call is wrong.

A friction is recorded as the line of example code that shows it and the rubric point it
breaks. Grading is honest: an "informed demo" is the expected grade for most components,
and it is not a defect of the guide.

Claude's reading, added once from what the pilots' reviews showed (2026-12-23):
- **Cost counts.** The owner: "For me, when I look at async code I look at these things:
  Where is it allocating? How large is its coroutine object? Is error handling simple?"
  (`plan/adhoc/anti-monkeys-paw.md`). The guide of a coroutine, protocol or allocator
  library answers the three where the reader meets them, with numbers that a test holds.
  A bad answer is a friction: of point 2 when it is about errors, of point 4 when a real
  program cannot afford the cost.
- **A gap that no example line shows** counts as a friction does. It is quoted from the
  README, which states it, and reaches 12m the same way.
- **What holds is said too:** the 12m item gives each point that nothing breaks one line,
  `Holds N: why`, so a reviewer sees that it was looked at. The guide does not carry it.
- **A guide promises what is shown.** "Never", "every", "nearest" and "the same
  everywhere" have a header line or a test that proves them, or go. The pilots' wrong
  statements were mostly these.

Short form (Claude's choice, by what a program does with them; a batch may add one here
with its reason): `cxxabi`, `unwind`, `throw-trace`, `barrier`, `cortex_m`, `uefi`,
`x86_64`, `aarch64`, `riscv`, and from batch 13b the Windows sides of components whose own
guides teach their use: `allocators-windows`, `log-windows`, `random-windows`,
`throw-trace-windows`, `x509-windows`. From batch 13a the Linux sides for the same reason:
`allocators-hosted`, `log-linux`, `random-linux`, `throw-trace-linux`, `topology-linux`,
`x509-linux`; `gheap-windows`, from phase 12m's batch 1, whose use `gheap`'s guide
teaches; and `malloc-shim`, which a program is started with and does not call. From batch
14 `sifive`, one bus driver whose use is taught by `spi`'s guide, and `rp1`, whose pins
and buses the guides of `gpio`, `i2c`, `spi`, `pwm` and `i2s` teach: what is its own is
how the chip is found, and no board here starts with it yet. From phase 12m
`c-functions`, which a program links and does not call.

## Who does it

The Windows PC's lead and its workers, from `plan/briefs/windows-pc-usage.md` (the owner,
2026-12-23: "i don't want you to do this work -- i just want it in the plan, for the
windows PC to execute"). The Linux lead merges their branch and keeps the plan.

## How the work runs: the same steps for every component

The owner (2026-12-23): "the codebase is huge, so it must be very systematic with
processes to ensure every library is touched properly." Claude's reading: no component
is done by judgement alone. Every one passes the same steps, a tool says which steps each
has passed, and a batch closes only when the tool shows all of its components complete.

0. **The machinery first, before any guide.** A batch of its own, with tests and
   mutations like any tool (`.claude/rules/tools.md`):
   - `tools/usage/usage.py status [--batch N] [NAME...]`: for every component of the build
     manifest under `libraries/` and `hal/` (no other), each step below as done, missing
     or failing, computed from the tree, never kept by hand. The steps it can check:
     `USAGE.md` exists with the template's sections; each code block in it is the text of
     an example file under `examples/` (by a marker naming the file); each such example is
     a registered `vtr_example` with a ctest case that checks its output; the grade line
     ("Where it stands") is present and names shippable or informed demo; an informed demo
     has a 12m item citing its guide; `check_release.py --only NAME` passes with no
     ratchet entry for the component under the README-fixable checks, and each code-only
     one is cited by a 12m item; the README links the guide. `--batch` reads this file's
     batch lists, and a component in the manifest that no batch lists is reported as
     unassigned.
   - `usage.py index`: writes the index (libraries/USAGE.md, below) from the guides' grade
     lines, so it is generated, never edited.
   - A template, .claude/skills/new-library/usage-template.md (new), and a skill,
     .claude/skills/usage-guide/SKILL.md (new), holding the per-component procedure below,
     so every worker follows the same one.
1. **Pilots set the standard.** Batch 1 starts with three pilots: one component likely
   shippable, one likely an informed demo, and one hal driver. Their guides, examples,
   READMEs and grades go through the intent review and a fresh-session review before the
   rest of the batch. The template, the skill and the rubric's wording are revised once
   from what the pilots show, then held for the phase.

   More pilots (Claude's reading of what the first three could not show): the first guide
   of each new kind goes through the same two reviews before the rest of its batch goes
   on. The kinds are a coroutine library (`coro`, batch 1), an allocator (`gheap`, batch
   1), a support component in the short form (`throw-trace`, batch 2) and a protocol
   (`dns`, batch 5). So does the first guide graded shippable, whichever it is. (`arena`,
   `pools` and hello-web's path, `http` with it, are being changed on Linux, so they are
   no pilots and come at the end of their batches.)
2. **Per component, in this order** (the skill): read the README, the public headers and
   the existing examples and tests; list the real-world tasks a user of the component
   has (from its callers in the tree, hello-web, the collector, and the comparable
   libraries of other projects); write the examples, then the guide around them; grade
   by the rubric, each friction as the example line and the point it breaks; bring the
   README up to date and to the common shape; run the component's tests and examples
   and `check_release.py --only NAME`; `usage.py status NAME` shows every step done.
3. **The newcomer check, per component:** a fresh session, given only the guide, writes
   a small program for one of its tasks. What stopped it is fixed in the guide, or
   recorded as a friction when the API is the cause.
4. **Per batch:** at most about twelve components, so one review can read them all; the
   batch's gates, mutation runs and self-review once (the owner, 2026-12-21); the intent
   review on the batch with the rubric and the owner's words above; a second reader
   checks a sample of grades against the rubric, every grade of shippable included.
   The batch closes when `usage.py status --batch N` shows every component done.
5. **What a guide does not do:** change an API. A friction is recorded, not fixed here,
   so the grade describes the API as it is; 12m fixes it.
6. **Shared with the Linux lead's work:** before a batch, its components are claimed in
   `plan/briefs/windows-pc-notes.md`. A component that a running Linux batch is
   changing (hello-web's path during M5) is moved to the end of its batch, or to a later
   batch, and the notes say so. The PC merges main before each batch.

## Items

*9 done: [in full](done/phase-12l-usage.md).*

A batch lists directories; a `hal/` directory holding several components (`hal/linux`,
`hal/windows`) means each of them, and `usage.py status --batch N` lists them. Batches of
more than about twelve components once expanded are split by the batch's worker into
parts of the same area, each closed as a batch.

- [ ] First programs that meet something real. The owner, 2026-12-25, on tcp's guide:
      "using the `<vtr/tcp/testing/line.hpp>` instead of a more real source makes me
      wonder how realistic the example is". tcp's now serves `curl` over a TUN device.
      Where a PC has a real source, the first program uses it, and the simulated run goes
      under "Testing your program":
  - [x] ip, ethernet and udp: (done: plan/done/phase-12l-usage.md)
    - [x] Pings of more than 1472 bytes of data, which come in pieces: `ip_ping_large`,
          the guide's second program, answers up to 65,507 with a `reassembler` and the
          new `ip::pieces_of`, which cuts an IPv4 packet in place. The first stays short.
      - [ ] IPv6 packets are not cut: the first piece needs 8 bytes more in front than the
            packet has, for the fragment header, so it cannot be done in place alone.
  - [x] `topology`: this machine, as `topology-linux`'s `discover.cpp` does; the machines that
        are written down moved to "Testing your program".
    - [ ] On Windows nothing fills a `machine`: it needs a `topology-windows`
          (`GetLogicalProcessorInformationEx`), which nobody has asked for yet.
  - [x] audio-meter, signal-resample and signal-filter: (done: plan/done/phase-12l-usage.md)
  - [ ] `netstack` (the Linux lead's): `curl` over a TAP device.
  - [x] `mdns` and `linklocal`, over a TAP device: Avahi finds the name and the web page, and
        Linux has the address that the machine asks for first, and pings the one that it takes
        instead. `dig @224.0.0.251` got no answer (9.18): it hears the group's address alone.
  - [x] dhcp and dhcp6: (done: plan/done/phase-12l-usage.md)
  - [x] `core`, `json`, `signal-envelope` and `audio-dynamics`: the pictures, the file of
        settings and the recordings that the reader names, in place of bytes written in
        the program. The steady tone of `audio-dynamics` moved to "Testing your program".
  - Left of the other guides (those of `libraries/storage`, `contour` and the Linux lead's
    claims were not looked at):
    - [x] uri: the links that somebody pastes, one on a line. (done: plan/done/phase-12l-usage.md)
    - [x] `parse`: a mail from standard input, from a pipe or from `nc`.
    - [x] `charconv`: the words of the command line.
    - [x] field-coding stays: (done: plan/done/phase-12l-usage.md)
    - [x] `audio-transition` and `audio-effect`: a WAV file named on the command line; the
          bass is the third word. The one with two threads is `audio_effect_turn`.
    - [x] `estimation`: a gauge's readings from standard input. `linalg` stays: the five
          weights of a kitchen scale are typed into a table just so, on a chip that has no
          standard input.
    - [x] net-config: a fridge on a TAP device gets its address, its name and its page from dnsmasq and... (done: plan/done/phase-12l-usage.md)
    - [x] iocp: a browser or Windows' own curl.exe orders at the desk; the clients in the program are... (done: plan/done/phase-12l-usage.md)
- [x] Batch 0, the machinery: (done: plan/done/phase-12l-usage.md)
  - [ ] The newcomer check (step 3) leaves nothing in the tree that `status` could read:
        the batch's notes entry records it, and the lead checks that when a batch closes.
- [ ] Batch 2, I/O and the runtime's corners: `executor`, `async-io`, `simulation`,
      `charconv`, `parse`, `wide`, `wide-text`, `fmath`, `linalg`, `throw-trace`, `unwind`,
      `cxxabi`.
  - [x] throw-trace, the batch's pilot: (done: plan/done/phase-12l-usage.md)
  - [x] "In your own program" in libraries/USAGE.md says how a program outside this tree gets vtr, and... (done: plan/done/phase-12l-usage.md)
    - [ ] That test only configures. No test builds and runs a project for Windows; `iocp`'s
          first program did as one, by hand (RelWithDebInfo and Debug).
  - [x] unwind and cxxabi: (done: plan/done/phase-12l-usage.md)
  - [x] core-cache: no guide, since the library is removed. (done: plan/done/phase-12l-usage.md)
  - [x] executor: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] simulation: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] async-io: an informed demo. (done: plan/done/phase-12l-usage.md)
    - [ ] `uring`'s linked `IORING_OP_SHUTDOWN` that fails with `ENOTCONN` after its send
          (the peer reset first) throws `state_conflict` (`not_connected`) out of a write,
          where the byte-stream contract says a reset is `connection_failure`
          (`hal/linux/uring/src/ring.cpp`, `finish_send`; the async-io sceptic's probe).
  - [x] charconv: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] parse: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] wide: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] fmath: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] linalg: an informed demo. (done: plan/done/phase-12l-usage.md)
- [x] Batch 3, the web stack: (done: plan/done/phase-12l-usage.md)
  - [x] quic: an informed demo. (done: plan/done/phase-12l-usage.md)
    - [ ] `vtr/quic/connection.hpp`'s comments disagree with the code: `write` "takes
          what fits of `data` (the send ring and the peer's credit decide)", where only
          the ring does (`src/connection.cpp`, `connection::write`); `close_info::local`
          says "else the peer, a reset or the idle timer", where the idle and handshake
          timers leave it true (`src/closing.cpp`). A header change, not this batch's.
- [ ] Batch 4, the network stack, lower layers: `ethernet`, `ip`, `udp`, `tcp`,
      `netstack`, `phy`.
  - [x] udp: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] ip: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] ethernet: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] tcp: an informed demo. (done: plan/done/phase-12l-usage.md)
    - [x] Its first program is a web server that Linux's TCP visits, through a TUN device in a network of... (done: plan/done/phase-12l-usage.md)
      - [ ] `tcp_web` with a real browser: only `curl` has visited it. It needs root on a
            Linux machine with a browser.
  - [x] phy: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] netstack (the Linux lead's, 2026-12-25): (done: plan/done/phase-12l-usage.md)
- [ ] Batch 5, the network services: `dhcp`, `dhcp6`, `dns`, `mdns`, `linklocal`, `ntp`,
      `net-config`, `net-config-testing`, `neighbors`.
  - [x] net-config-testing (2026-12-24): (done: plan/done/phase-12l-usage.md)
  - [x] `net-config` came with its guide in 12m's batch 5 (2026-12-24): shippable. So did
        `dns-linux`, shippable since 2026-12-25, and `dns-windows`, an informed demo. No fresh
        agent has written a program from `dns-windows`' guide yet.
  - [x] ntp: an informed demo. (done: plan/done/phase-12l-usage.md)
    - [ ] Its frame sizes are measured by hand with `frames.py`, not held by a test.
  - [x] dns, the pilot of the protocol kind: (done: plan/done/phase-12l-usage.md)
  - [x] Where the simulated network of a guide's test lives: (done: plan/done/phase-12l-usage.md)
  - [x] dhcp: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] `dhcp6`: an informed demo. It says first that most networks do not need it, and
        serves both of the router's answers, an address or the name servers alone. Its
        cost example found Clang's frame of 30 KB (phase 12h, "Memory").
  - [x] The fresh readers' checks of dhcp's and dhcp6's guides: (done: plan/done/phase-12l-usage.md)
  - [x] mdns: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] `linklocal`: an informed demo, the shortest of the batch. Its main example joins
        the agent with `dhcp`, as most machines need. Found: a `dhcp` client that ran a
        second time asked nobody (fixed, phase 12h).
  - [ ] `neighbors`, new with decision 0261 (G): an informed demo. `today:` by hand
        `avahi-browse` or `dns-sd -B`; in a program Avahi's client library over D-Bus, or
        Windows' `DnsServiceBrowse`: not measured, since both need the system's service.
        A newcomer wrote a program that follows speakers, with a test, from the guide
        alone: it worked once three names that they had guessed were right (how to wait,
        how to pull a neighbor's plug, how a token is asked). The guide says the first two
        now. A second reader held it against the code; the remarks are worked in.
    - [ ] A second newcomer wrote an office's printer list, with a test, from the guide
          alone. It worked but for one name: `stop.cancelled()`, which is `requested()`
          and stands in the guide now. What else they had to guess is there too, and a
          made-up neighbor can be switched off and say something else while a program
          runs. Nobody has written a program from it without a wrong guess yet.
- [ ] Batch 6, security: `crypto`, `tls`, `tls-stream`, `x509`, `x509-crypto`.
  - [x] tls-stream: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] tls: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] Found by a reader of crypto's guide: (done: plan/done/phase-12l-usage.md)
  - [x] crypto: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] x509: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] x509-crypto: an informed demo. (done: plan/done/phase-12l-usage.md)
  - [x] An intent review of json, uri, field-coding, web-json, crypto, x509 and x509-crypto (2026-12-24): (done: plan/done/phase-12l-usage.md)
- [x] Batch 7, storage: (done: plan/done/phase-12l-usage.md)
  - [ ] What the guides say of real chips and cards beyond the sources in the tree is from
        general knowledge: seconds for an erase of 64 KiB, a cell that reads differently a
        day later, the volts of the chips. Not looked up.
- [x] Batch 8, time: (done: plan/done/phase-12l-usage.md)
  - [ ] The READMEs of `gpsdo` and `stability` still have more than a hundred lines of
        detail before their first section. The headings check does not see it.
  - [ ] No fresh reader has tried the guides of `timebase`, `robust`, `estimation` and
        `hatproto` again since the names that stopped the first ones were added.
- [x] Batch 13a, the Linux backends: (done: plan/done/phase-12l-usage.md)
  - [x] uring, the last of the batch, in the full form: (done: plan/done/phase-12l-usage.md)
    - [ ] `ring::init` called again after a failure that came after `io_uring_setup`
          (a missing feature, a failed `mmap`) overwrites `fd_` and the mappings and leaks
          them (`hal/linux/uring/src/ring.cpp`, the sceptic's reading; not run).
    - [ ] `vtr/uring/block.hpp`'s header says `no_buffer_space` means "the caller waits
          for a completion and retries", against decision 0124's answer at once; the
          header's comment, not the code, is to change.
- [x] Batch 13c, the firmware and hypervisor backends: (done: plan/done/phase-12l-usage.md)
  - [x] The pilot, virtio, in the full form, since a program calls the driver itself: (done: plan/done/phase-12l-usage.md)
    - [x] Found: pci_transport::probe on an object that has probed another device was true and kept the... (done: plan/done/phase-12l-usage.md)
      - [ ] It costs every image with a virtio card: `hello_web` grows by 392 bytes of
            symbols on kvm-x86_64 and 160 on qemu-aarch64 (`footprint.py diff --symbols`),
            most of it `shutdown()` inlined into `init`.
  - [x] hyperv, in the full form, since a program calls the drivers: (done: plan/done/phase-12l-usage.md)
    - [ ] A second disk at location 1, a VHDX file made by `qemu-img` as the guide says, has
          not been tried on a real Hyper-V: the runner attaches one disk of ours.
- [ ] A component added after this list gets its guide and grade in the batch of its area;
      `usage.py status` reports one no batch lists as unassigned, and that fails the
      phase's close.
- [x] Kept current (the owner, 2026-12-23: "the usage examples would be kept up-to-date as code... (done: plan/done/phase-12l-usage.md)
  - [ ] The merge-worker brief template says a change updates the guide; `vtr-worker.md`
        does, but does not name the check or the CHANGELOG line. The Linux lead's files:
        the text is in the batch's self-review.
- From phase 12g, time.local in log's and canvas's guides and fixtures:
  - [ ] `libraries/core/log`'s operation test and `libraries/media/canvas`'s
        zoned-display example, guide and screen fixture still show `time.local` as a
        sample server name; they do not name hello.cpp's server, and were left.
- From phase 12g, the theme's guide and example:
  - [ ] The theme as an example in color's (or theme's) USAGE.md: those components
        are the Windows PC's; hello-web's colors.cpp is the example to take.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 12l, mdns: an informed demo:
  - [ ] The finder has met only this repository's responders and crooked peers, not a
        real printer.
