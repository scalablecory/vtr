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

A batch lists directories; a `hal/` directory holding several components (`hal/linux`,
`hal/windows`) means each of them, and `usage.py status --batch N` lists them. Batches of
more than about twelve components once expanded are split by the batch's worker into
parts of the same area, each closed as a batch.

- [ ] First programs that meet something real. The owner, 2026-12-25, on tcp's guide:
      "using the `<vtr/tcp/testing/line.hpp>` instead of a more real source makes me
      wonder how realistic the example is". tcp's now serves `curl` over a TUN device.
      Where a PC has a real source, the first program uses it, and the simulated run goes
      under "Testing your program":
  - [x] `ip`, `ethernet` and `udp`: Linux's `ping`, its ARP and its sockets, over a TUN or
        TAP device (`tools/netns/example_net.py`, which the next ones use). Linux found
        nobody at first: it asks with 42 bytes on a TAP device, and the example wrote its
        answer of 60 into the part that was read. `ethernet_ping` joins both halves, a
        machine that Linux finds and pings.
    - [x] Pings of more than 1472 bytes of data, which come in pieces: `ip_ping_large`,
          the guide's second program, answers up to 65,507 with a `reassembler` and the
          new `ip::pieces_of`, which cuts an IPv4 packet in place. The first stays short.
      - [ ] IPv6 packets are not cut: the first piece needs 8 bytes more in front than the
            packet has, for the fragment header, so it cannot be done in place alone.
  - [x] `topology`: this machine, as `topology-linux`'s `discover.cpp` does; the machines that
        are written down moved to "Testing your program".
    - [ ] On Windows nothing fills a `machine`: it needs a `topology-windows`
          (`GetLogicalProcessorInformationEx`), which nobody has asked for yet.
  - [x] `audio-meter`, `signal-resample` and `signal-filter`: a WAV file named on the command
        line, read with `wav`: how loud it is and what each channel is like, the same at
        another rate, the same without its hum. No recording is committed: the tests make
        theirs by a formula and measure the results with code of their own
        (`tools/usage/example_wav.py`).
  - [ ] `netstack` (the Linux lead's): `curl` over a TAP device.
  - [x] `mdns` and `linklocal`, over a TAP device: Avahi finds the name and the web page, and
        Linux has the address that the machine asks for first, and pings the one that it takes
        instead. `dig @224.0.0.251` got no answer (9.18): it hears the group's address alone.
  - [x] `dhcp` and `dhcp6`: `dnsmasq` in a namespace gives a machine on a TAP device its
        address (`dhcp_first`, `dhcp6_first`), and a second program says there why none
        came: no server, none of its addresses left, other addresses (`dhcp_watch`,
        `dhcp6_watch`). The simulated network is under "Testing your program"
        (2026-12-27). `today:` the system's own client, `udhcpc` or systemd-networkd,
        needs no program at all, and both pages say so first; a stack of one's own with a
        DHCP client, such as lwIP, was not measured.
    - [x] A newcomer wrote a doorbell from `dhcp`'s page. It lacked two includes, and did
          the right thing in four networks. The lines, pasted at once, lost the client's
          first question: they have a `sleep 1` now. A second reader found, and it is
          repaired: a host that left the stack a pointer to a client that was gone; a
          program that ended with a panic when its device was deleted; one that made a
          device of its own, and lost it, when the reader had forgotten a line.
    - [x] The seven questions: every line is flushed; no input is read; no file is left
          but `server.log`; the device's name is the one in the program; there is no
          number to type; the device has to be there and up, or the program says so and
          ends with 1; the reader's own network is not reached from the namespace.
    - [x] The lines about the device that is not there, is not up or is deleted are
          `desk-board`'s, with a test for each (`desk_board_card_test_netns`,
          `desk_board_troubles_netns`).
  - [x] `core`, `json`, `signal-envelope` and `audio-dynamics`: the pictures, the file of
        settings and the recordings that the reader names, in place of bytes written in
        the program. The steady tone of `audio-dynamics` moved to "Testing your program".
  - Left of the other guides (those of `libraries/storage`, `contour` and the Linux lead's
    claims were not looked at):
    - [x] `uri`: the links that somebody pastes, one on a line. Not on the command line,
          where a stranger's link runs commands, and not out of a page with `grep`, which
          names the wrong server for one that is written with `&#64;`. A link of 4095
          characters gets no answer: a terminal cuts it there.
    - [x] `parse`: a mail from standard input, from a pipe or from `nc`.
    - [x] `charconv`: the words of the command line.
    - [x] `field-coding` stays: its 17 bytes are RFC 7541's own and can be checked by
          hand. A block that `curl` sends needs HTTP/2's frames and the whole static table
          around it, and is worse to read. The guide's first lines send to `web-client`
          and `web`.
    - [x] `audio-transition` and `audio-effect`: a WAV file named on the command line; the
          bass is the third word. The one with two threads is `audio_effect_turn`.
    - [x] `estimation`: a gauge's readings from standard input. `linalg` stays: the five
          weights of a kitchen scale are typed into a table just so, on a chip that has no
          standard input.
    - [x] `net-config`: a fridge on a TAP device gets its address, its name and its page
          from `dnsmasq` and Python's web server, and shows a cable that is out and a
          network without a server or without an address left (`fridge_first`,
          2026-12-27). Its day in the simulated office is under "Testing your program".
          The later programs of the page, the coffee machine's among them, stay in the
          office: each is about one trouble at a time. `today:` a shell loop with `curl`
          on Linux, which the page names; for a device, lwIP's clients, not measured.
          - [x] A newcomer's greenhouse did what the page promised after one guess at an
                include. It also showed a defect: with the cable back after 11 to 16 s the
                display said that nobody gave an address, while one was on its way. The
                lookup of a network that is given up now begins again in the next
                (`net_machine_test`). Repaired in the example: "4.5" was 4 degrees.
    - [x] `iocp`: a browser or Windows' own `curl.exe` orders at the desk; the clients in
          the program are `iocp_limits`'s. `rio` stays: it is about 32 players at the same
          moment, each of whom brings back a ticket, and nothing that a PC has speaks
          that.
- [x] Batch 0, the machinery: `tools/usage/usage.py` (`status`, `sync`, `index`,
      `check`), the template (`.claude/skills/new-library/usage-template.md`) and the
      `usage-guide` skill, as "How the work runs" step 0 says. Its first `status` run
      (2026-12-23) lists the 136 components under `libraries/` and `hal/` that a preset
      builds, none unassigned and none done: the release step passes for 40 and fails for
      96 on what `ratchet.json` holds, and every other step is missing for all. Tests:
      `tools/tests/test_usage.py`, `tools/tests/test_usage_guide.py`,
      `tools/tests/test_run_example.py`. Claude's choices:
      - A code block names its source on the line above it
        (`<!-- example: examples/x.cpp#part -->`); a part lies between `// guide: part`
        and `// guide: end` in the example, so a guide can show ten lines of a program.
      - "Checks its output" is `OUTPUT examples/x.out` in the `vtr_example`: the test
        compares every line printed, and `...` matches what varies.
      - A grade lives in the guide alone; `libraries/USAGE.md`, generated from it, is "the
        component's 12l line", so no list here repeats it.
      - A friction starts with its line of code, which an example must still have.
  - [ ] The newcomer check (step 3) leaves nothing in the tree that `status` could read:
        the batch's notes entry records it, and the lead checks that when a batch closes.
  - [x] `OUTPUT` runs a Windows program from WSL: `iocp`'s six examples (batch 13b) are
        compared so in the `windows-clang` preset.
  - [x] `usage.py refresh` builds and runs the examples on the preset that registers them,
        windows-clang for a Windows component (`plan/tools.md`, C62).
- [x] Batch 1, core: the pilots first (step 1), then `coro`, `gheap`, `core`, `buffer`,
      `allocators`, `sync`, `log`, `telemetry`, `random`, `time`, `arena`, `pools`.
  - [x] The pilots' guides, examples, grades and READMEs: `color` and `wav` (batch 12) and
        `hal/ti` (batch 15), which stay in those lists. All three are informed demos, each
        with a 12m item. A fresh agent wrote a program from each guide: `color` and `ti`
        compiled and ran the first time; `wav` did not (the guide had not named the
        encodings), and a second fresh agent's did after the guide was fixed. A driver's
        guide, as `ti` has it (Claude's choice): the first program is a function over the
        bus and the delay, as it runs on a board, beside a `main` that is a bench with the
        register model on the simulated bus; the text says what replaces the bench. The
        alternative, code for a board alone, shows no output that a test can check or a
        reader without the board can see.
  - [x] The pilots' intent review ("serves", no findings) and fresh-session review (the
        grades right, eleven statements wrong, all confirmed and corrected), then the one
        revision of the template, the skill and the rubric's wording. `usage.py` checks
        what the revision added: a gap quoted from the README, the `Holds` lines, the
        short form and its list, a picture that a test compares. `vtr_example` takes an
        expected exit status (`STATUS`) and an example that is only compiled, for a
        board's processor (`BOARD`). After the corrections a fresh agent wrote one more
        program from each guide (an eight-color palette for a dark page, a mono 8-bit
        converter, two sensors steering the DAC with one failing): all three compiled and
        ran right the first time, and what each had to guess is now in the guides.
  - [x] The phase's other guides of something one looks at have their pictures: the two
        boosts in `contour`'s, a screen in `text-grid`'s, a waveform in `wav`'s.
  - [x] Two of the four other kinds' pilots, `coro` and `gheap`: guides, examples, READMEs
        in the common shape, evidence moved to each `tests/README.md`; both are informed
        demos, each with a 12m item. `coro_cost` prints frame bytes and allocations, and
        its test compares them with GCC's numbers and with Clang's. A fresh agent wrote a
        program from each guide (three sensors, one failing, with frames in a fixed block;
        500 documents loaded on another thread): both compiled and ran right the first
        time, `coro`'s on both compilers, and what each had to guess is now in the guides.
        Claims cut or corrected: a frame lasts as long as its task, not until the
        coroutine ends; an arena is no frame allocator, and what is none is ignored;
        `when_all`'s own frames remain under Clang; the README's "fixed frame pools and
        size-class sets" did not exist; `vtr::coro` alone does not link; `destroy()`
        inside a `when_all` panics; a heap's memory in use is `held` less `returned`; a
        block can be more than a quarter larger than asked for; a pool is not always
        faster than the heap; `collect()` returns no gaps between blocks.
  - [x] Their two reviews (the grades right) and the corrections. `gheap`'s opening sold
        what plain `malloc` does better, giving memory back; it now leads with a write to
        a freed note, which this heap names and glibc does not notice, and shows glibc's
        numbers and answers beside its own. Corrected: `collect()`'s `false`, how far into
        a freed block a write is found, that Linux overcommits, which time limits
        `vtr::executor` has, an `on_failure` that lets an exception out, a buffer in a
        scope. Both test ordinary behaviour first. The wish for a limit on the heap is
        gone: a limit belongs to the work let in (`INTENT.md`, "Limits"). A fresh agent
        wrote an address book from `gheap`'s new guide, with a bug on request: it
        compiled, ran right and was caught the first time.
  - [x] The third, `dns`, landed with batch 5's work (2026-12-24). The fourth,
        `throw-trace`, is batch 2's first guide (step 1).
  - [x] `core`: an informed demo. A fresh agent wrote a WAV file's length and a cache of
        the last three sounds from the guide: it compiled and ran right the first time,
        and the header names, the codes that go with each kind and an object in two lists
        are now in the guide. Claims cut or corrected: that a file cut short is tested by
        a view of the whole one (AddressSanitizer sees nothing past a view); that every
        vtr library is written with it; that a failure is 24 bytes everywhere; that the
        example's memory map is a Raspberry Pi's; the README's cross-core queues "in phase
        7", which `sync` has. Found: a copied list element copies its links (12m).
  - [x] `allocators`: an informed demo. The guide was first written around `default_pool`
        as the faster `malloc`; measuring showed that this holds for a queue and not for a
        large container, so it leads with memory chosen by place instead. A fresh agent
        wrote an image viewer's thumbnails in a block of its own, and an undo history with
        a test: both compiled and ran right the first time. Claims cut or corrected: that
        AddressSanitizer finds a block leaked from the pool, or one given back with the
        wrong size; that an arena serves containers and frames (the README); that the pool
        suits large containers. Found: freeing many blocks to `default_pool` takes
        quadratic time (13i), and `from_pmr` and `from_std` end the program when what is
        under them throws (12m).
  - [x] The second reader of `core` and `allocators` left both grades and corrected the
        guides: `session` could still be assigned; `core` allocates when it throws; the
        pool's slow case is scattered order, not many blocks; AddressSanitizer does find a
        double free of a large block, and `free_list_heap` misses one after the block's
        reuse. `allocators` gained a section on which memory to choose, `malloc` first.
  - [x] `buffer`: an informed demo. A fresh agent wrote a sound recorder's pool and a
        reader of packets, for which it guessed two header names and the shape of a slice:
        the guide now gives them, and `spare()` with `commit()`. Claim cut: that what a
        slice's last copy calls stays on its thread. Found: nothing in the tree uses
        `share`, `chain` or `io_vector` (12m).
  - [x] `sync`: an informed demo. A fresh agent wrote a kitchen (a queue of orders, two
        ovens, an opening, a waiter who gives up) and a logger fed by two threads: both
        compiled and ran right the first time, and the event, the shape of `mpsc_ring` and
        what a ring left over does are now in the guide. Corrected: the README said that
        every wait takes a token, which `mutex::lock` does not.
  - [x] `log`: an informed demo. A fresh agent wrote a lift's log (categories, settings, a
        sink that adds up floors, a burst, a test) from the guide. Its questions are
        answered there: which member of a value to read, whose clock the time is, and that
        a sink never sees an event that was left out.
  - [x] `telemetry`: an informed demo. A fresh agent wrote a ferry's page (three threads,
        a kitchen, a fixed buffer, a check) from the guide, and it was right the first
        time. It nearly read the peak of a sum as the ferry's: the guide now says what it
        is.
  - [x] `random`: an informed demo. A fresh agent wrote a lottery (two draws, tickets
        nobody can forge, a source that fails) from the guide; it guessed one header's
        name wrong, which the guide now gives, and missed that a key must be kept for the
        codes to outlive the program. Found: `between` is wrong for wide ranges (12m).
  - [x] `time`: an informed demo. A fresh agent wrote four chess clocks from the guide; it
        compiled at the third try, because the guide named no header, which it does now.
        Programs written to break the guide found that a copied timer node counts as being
        in the list (12m).
  - [x] `arena`: an informed demo. A fresh agent counted the words of a text in one arena:
        it compiled and ran right the first time, and `allocate`, `extend` and `held()`
        are now explained. Corrected: `test_memory` does not overwrite a room of the
        caller's own; two arenas on one memory are only wrong on two threads; the guide's
        first `read_line` took an empty line for an error.
  - [x] `pools`: an informed demo. A fresh agent wrote a mixer that sends sound to several
        listeners from both kinds of pool; it compiled at the third try, because the guide
        did not name `fixed_buffer_pool`'s header, which it does now, with a packet that
        gets its address in front. Found: `object_pool` is slower than `new` in random
        order (12m); a first measurement said "always", because it zeroed the pool's large
        objects and not the heap's. A fixed object pool is no wish: decision 0113 item 9
        removed it.
  - [x] The second reader's second round: `buffer`'s line reader broke twice and is now a
        photo (the line reader is a wish in 12m); `random` says that a key has one use;
        `log`'s example checks its thread's number.
- [ ] Batch 2, I/O and the runtime's corners: `executor`, `async-io`, `simulation`,
      `charconv`, `parse`, `wide`, `wide-text`, `fmath`, `linalg`, `throw-trace`, `unwind`,
      `cxxabi`.
  - [x] `throw-trace`, the batch's pilot: an informed demo, in the short form. Three
        programs, for a throw that is caught, one that nobody catches and one in a
        coroutine; Windows and images are only linked to. Cut: "only your application's
        functions", since optimized Clang's `main` counted as the platform's (12m). Also
        run: 30 calls deep, 20 exceptions held at once, 32 threads that throw at once, a
        stripped program, and what the capture costs
        (`research/exception-traces/capture_cost.cpp`). A fresh agent wrote an adder of
        lines `name=number` from the guide alone. It would use the library for coroutines
        and without an operating system, and cpptrace for this program, which is what the
        guide advises. What it doubted is now said plainly. A sceptical reader ran the
        copied code: the handler hid deaths (`throw 42`, a core dump), a plugin's trace
        named a function that never ran, and a child of `fork()` hung at its first throw.
        The handler now ends in the usual one, `print_trace` works from any library and
        shows what has no name by its file, and the hang is fixed in the library.
  - [x] "In your own program" in `libraries/USAGE.md` says how a program outside this tree
        gets vtr, and each guide links it (`usage.py sync` writes the line). Its CMake
        text is a project that a test builds (`tests/consumer/`). `throw-trace`'s fresh
        reader had to guess all of that. Behind it, no program outside the tree that takes
        memory linked, and two `add_subdirectory` calls failed: both work now. Such a
        program also got vtr's fuzz targets and its test harness, found in the first real
        use from outside. Now a test requires every library that a hosted build has
        (`consumer_every_library`) and refuses any target that is no library.
    - [x] `consumer_every_library` runs for Windows too (windows-clang). It found that such
          a project could not require `log-windows` or `iphelper`, whose CMake files named
          a test that it does not have.
    - [ ] That test only configures. No test builds and runs a project for Windows; `iocp`'s
          first program did as one, by hand (RelWithDebInfo and Debug).
  - [x] `unwind` and `cxxabi`: informed demos, in the short form. One image shows a throw,
        its destructors and its `what()`, another a panic two calls deep with its
        functions named; both boot in tests (`guides_qemu`, `guides_panic_qemu`). Cut: a
        backtrace on microcontroller boards. A fresh agent wrote a greenhouse's sensor
        errors (compiled, not booted). It had to guess how `symbolize.py` is called, that
        an uncaught exception does not show its `what()`, and which boards print a trace;
        the guides say so now.
  - [x] `core-cache`: no guide, since the library is removed. Its guide had two programs
        and a measurement (`research/core-cache/`), and what these showed was that a
        reader should take `default_pool`: about as fast, and nothing to flush (decision
        0040's second amendment).
  - [x] `executor`: an informed demo. A rocket in seven programs: a countdown, a valve with
        a time limit, a beacon that runs until it is stopped, engines of which one fails,
        what a thousand tasks cost, one that lets nobody in, and a test. Cut: `yield` as the
        whole cure for a task that computes, since timers still wait for 64 of them. A fresh
        agent's coffee machine was right as soon as it compiled; it had to guess three
        headers, now named. Its sceptical pass found the race's "go" when nobody had
        answered, a `catch` that missed `std::bad_alloc`, and that `exec::when_all` was not
        shown at all, though it is the easier tool.
  - [x] `simulation`: an informed demo. A pizza ordered over a radio that loses messages: a
        search over a thousand seeds finds the evening with two pizzas and shows the cure
        in foul weather; memory that runs out; text in pieces. The same code orders over
        `uring::udp_socket` (run by hand). Writing it found that a receive with an empty
        lease loses a message (12m). A fresh agent's collector of readings was right after
        three compiles; the guide had not named the settings of the network, now a table.
        Its sceptical pass found the check that a storm breaks, a shop that remembered one
        order, and that an allocator which refuses in the middle of a run changes nothing.
        Cut: "Every network test runs on it".
  - [x] `async-io`: an informed demo. A greeting written once for any stream: served over
        io_uring with a task per visitor, with a limit for visitors who say nothing, leave
        or reset, and tested over `scripted_stream` with the name in pieces and a write cut
        short. `today:` blocking `recv`/`send`, a thread each and `SO_RCVTIMEO`: the same
        server and visitors in 70 lines, about as many; the guide says so. A fresh agent
        wrote a voting server from the guide alone (not compiled): it had to guess the
        headers, how a stream closes, how `within` finds `timed_out` and `describe`, now
        all on the page. The sceptic ran a probe: a visitor who sends its name and closes
        without reading made the linked shutdown throw `state_conflict` (`not_connected`),
        which both servers let escape into a panic; the first server served one visitor at
        a time with no limit; an accept failure spun; the error table lacked
        `invalid_argument`, `write_all`'s `io_failure` value and `not_connected`. All
        corrected: `welcome` catches `vtr::failure`, each visit is a task, `closed` ends
        the loop and other refusals pause, `greet` takes `converted_stream`. Cut: "a read
        allocates nothing" (it takes a slot of the ring's growing table). The README's
        hazards now name the missing NUL of `io::format`.
    - [ ] `uring`'s linked `IORING_OP_SHUTDOWN` that fails with `ENOTCONN` after its send
          (the peer reset first) throws `state_conflict` (`not_connected`) out of a write,
          where the byte-stream contract says a reset is `connection_failure`
          (`hal/linux/uring/src/ring.cpp`, `finish_send`; the async-io sceptic's probe).
  - [x] `charconv`: an informed demo. Three programs: amounts from a form, a port and a
        clock without floating point, and the shortest text of a `double`. Also run: odd
        inputs (`1.`, `.5`, `+1`, `0x10`, `1e-400`) and arrays that are too small. A fresh
        agent's reader of `name=temperature` lines was right at once. Changed: what
        `to_double` accepts, and a limit for text from strangers.
  - [x] `parse`: an informed demo. The text of a mail over pieces, from a reused read
        buffer and in a test of every cut; 400,000 random mails in random pieces gave what
        a plain parser over the whole text gives. A sceptical reader ran the class that it
        first told people to copy: a second message in one read waited for the next, and
        after a refusal it kept all that came. That class is now `feeder`, in the library.
        A fresh
        agent's remover of C comments was right however it is cut, once it had
        `check_splits`' header, which the guide did not name. It would write a loop over
        the bytes instead, and the guide now says when that is better. Its doubts led to
        a defect: a parser that looked further ahead than two bytes ended the program on
        some cuts (fixed).
  - [x] `wide`: an informed demo. Clock ticks, a standard deviation without rounding and a
        factorial that stops in time; the results were checked in Python. A fresh agent's
        largest Fibonacci number in 192 bits was right at once. Changed: what an
        overflow leaves behind, and the types of `low64` and `isqrt`.
  - [x] `fmath`: an informed demo. A dimmer's table made by the compiler, a die, a poll.
        Measured against `<cmath>`: `pow` takes ten times as long, and the guide says to
        use `<cmath>` where there is one. A fresh agent's sine table and load balancer
        check compiled and ran. Cut: "works for anything that you can count", and errors
        by weekday, which are not independent.
  - [x] `linalg`: an informed demo. A scale's calibration and the ingredients of a granola.
        Writing it showed that `nnls` called right answers not converged, and that both
        functions let a NaN pass; a reader found more, now fixed (12m). A fresh agent's
        thrown ball compiled, gave 9.78 m/s^2, and refused a lost reading. Cut: "five
        lines" and "the calculations are exact".
- [x] Batch 3, the web stack: `http`, `web`, `web-json`, `json`, `uri`, `http2`, `http3`,
      `qpack`, `field-coding`, `quic`.
  - [x] `http`, `web`, `http2` and `http3`: left to the Linux lead, not the PC's
        (`plan/claims.md`, "Free to take"). What `web-json`'s readers found in `web` is in
        that item below.
    - [x] `http`: an informed demo. Today: Boost.Beast, cpp-httplib, or nginx in front;
          not measured, none installed. Four examples: a word counter that reads uploads
          of any size as they come (100 MiB through a 16 KiB buffer, the server under
          16 MiB at its peak), a report of up to ten million rows written as the client
          takes it, a client asking stations that answer, are absent, say nothing or hang
          up, and the counter tested on simulated streams and virtual time. Under `ulimit
          -n 64` with 200 clients the server took no CPU while full and served again
          after. Two readers. The newcomer's summing server compiled from the page alone
          and failed only at link outside CMake; it guessed a dozen things (the piece's
          type, `max_body`'s, whether `write` copies, the framing of a short answer, the
          default content type, the headers, the simulation's library), all said now. The
          sceptic's thirteen findings, all corrected: `body_timeout` is one deadline for
          the whole body (a 1 GiB upload had 30 s), a failed body after the response
          started sends what was written as whole, a cut upload got an empty 200 (the
          example now answers 400; a README hazard and a 12m sub-item), a short report goes
          out with a length and an HTTP/1.0 one unframed, a streamed 408 is counted twice,
          an empty pool can close without a 503, the client's error table had four rows
          wrong, a slow reader is bounded per buffer only (a new hazard), the fetch's
          connect and body had no deadline, a refused body's answer waits for the body,
          `serve_connection` lets `out_of_space` escape, the test ignored its refusals, and
          the report answered HEAD with 400.
    - [x] `web`: an informed demo. Today: Drogon, Crow or cpp-httplib; not measured, none
          installed. Two examples: the lamps of a house, served on io_uring with a list
          that takes a query, a switch per lamp and a server-sent events route that keeps
          a vanished page from holding its connection, and the same routes tested by
          `ask` without a server. Under `ulimit -n 64` with 200 clients the server took no
          CPU while full and served again after. Two readers. The newcomer's thermostat
          compiled from the page once the two names it guessed were in it (the 422 tag
          `unprocessable_t`; it was not linked outside CMake); it guessed the query
          syntax, the error tags, the includes, the head type and where `lamp_api` is
          defined, all said now. The sceptic's fifteen findings, all corrected: `list`
          wrote past its arena array for longer names (now sized from the names), an
          optional query that does not convert takes its default and a query value is not
          checked for `..`, an events stream held its connection for ever after a vanished
          client (the example sends a comment; a 12m sub-item), a full server may reset
          rather than answer 503, a literal beside a capture compiles, `/lamps/7` is the
          handler's 404, `ask` answers an events path 404, the error table lacked 413 and
          three 500s, the error page shows internals, 507 for exhaustion where the project
          answers 503, the driver spun at end of stream, `send`'s false has three causes,
          the router (not `fetch.hpp`) does no I/O, `ask` leaves out more than it said, and
          `8080x` was taken as a port (in all five servers of the batch).
    - [x] `http2`: an informed demo. Today: nghttp2, or nginx or a proxy in front of an
          HTTP/1.1 server; not measured, none compared. Two examples: a weather station
          served over HTTP/2 and HTTP/1.1 by one streaming handler, asked by curl (the
          same log byte for byte from both, the reading beside a log of a million rows on
          one connection ending first), and asked by this library's client over simulated
          streams. Under `ulimit -n 64` with 200 idle connections on each port the server
          took no CPU while full and answered both after. Two readers. The newcomer's
          program did not compile: it guessed the test's headers, the client's type,
          `said()` and `main`, which were outside the regions shown (the guide now shows
          the test whole), and found eight unclear sentences, all rewritten. The sceptic's
          findings, all corrected in the guide: a streamed write that finds no response
          buffer is neither answered nor reset (a defect: a README hazard and a 12m
          sub-item), a streamed response holds two `answers` buffers, a connection is
          115,576 bytes and not 54 KiB, the 408 and REFUSED_STREAM rows were true only of
          some handler kinds, body buffers are held while the handler runs (five a
          stream), `exchange` has four ways to return false and `failed` does not cover
          the others, the client's 16 slots, the log compared by length only, the request
          timeout comment, and the server's end unreported.
    - [x] `http3`: an informed demo. Today: nginx or Caddy in front, or a server on ngtcp2
          with nghttp3, quiche, lsquic or MsQuic; not measured, none compared. Three
          examples: `http2`'s weather station served over HTTP/3 on io_uring with TLS 1.3
          from a certificate and key on the command line, asked by curl 8.24.0 over HTTP/3
          (the reading beside a log of a million rows on one connection ending first,
          HEAD, a client that does not trust the authority refused at the handshake); the
          same handler tested over simulated datagrams that lose one in twenty; and
          `server_connection` driven from a loop of one's own with a response in steps (it
          replaces examples/hello.cpp as the footprint gate's program). Under
          `ulimit -n 64` the idle server took no CPU; ten clients at once on its four
          slots: eight served, two refused (CONNECTION_REFUSED, curl exit 56), and after a
          client was killed the server took no CPU and served the next. Three readers. The
          examples' reader found a failed respond kept its request, the test asserted
          nothing, the station's comments were wrong for HTTP/3 and HEAD got 405
          (`station.hpp` now answers HEAD, in `http2` too), and the `server::refuse`
          defect (a README hazard and a phase 11 item). The newcomer's greenhouse did not
          compile: it guessed the station's headers, the test's storage, socket and
          `serve`, which were outside the regions shown (the guide now shows them whole).
          The sceptic's findings, all corrected in the guide: a streaming handler's
          invalid status is sent as set (a defect, probed: a README hazard and a phase 11
          item), a request stream's framing and QPACK errors close the connection,
          `peer_resets` counts no connection's end, a refused fifth client is not retried
          by curl, six refusals had no row, the cost left out the connection's and
          request's heap records and that a write is queued whole past `write_window`,
          GCC's two frames per write, and the stop without GOAWAY and the response without
          a whole-time bound (two 12m frictions).
  - [x] `quic`: an informed demo. A thermometer served over io_uring with TLS 1.3, a
        client's question and its answer, a server name the certificate does not hold
        (`bad_certificate`) and a port where nobody serves (the handshake's time out);
        the same two applications over the harness's lossy link, twenty seeds.
        `quic_initial` and `quic_hq --self-test` now compare their output. `today:`
        ngtcp2 (the same shape, a TLS library from outside), MsQuic, quiche; not
        compared. A fresh agent's echo server and client, from the guide alone, compiled
        and ran; it had to find the libraries to link by hand outside CMake, and asked how
        to send a stream in pieces, when `readable` comes again, what the ALPN must match
        and how the server stops: the guide now says each. The sceptic found four wrong
        claims, now right: `write` takes what fits the ring (the peer's credit holds back
        the sending), no event follows a `limit` from `open_stream`, the close reason of a
        timer leaves `local` true and the code 0 (the program named a timeout "closed by
        us, code 0x0"; it now reads the flags first, and a third client shows it), and a
        close before the handshake reaches the peer as APPLICATION_ERROR. Also `run`'s
        return, and the rings `send_rings` lends.
    - [ ] `vtr/quic/connection.hpp`'s comments disagree with the code: `write` "takes
          what fits of `data` (the send ring and the peer's credit decide)", where only
          the ring does (`src/connection.cpp`, `connection::write`); `close_info::local`
          says "else the peer, a reset or the idle timer", where the idle and handshake
          timers leave it true (`src/closing.cpp`). A header change, not this batch's.
  - [x] `qpack`: an informed demo. Today: ls-qpack (pylsqpack 1.1.3 run on the guide's
        three responses: 36, 11 and 11 octets, where this encoder writes 21 each time and
        19 once on the encoder stream) or nghttp3. The first program compresses three
        responses and reads them back; the second holds a section that came before its
        entries and an encoder stream cut inside an instruction; the third shows each
        error with its HTTP/3 code and a section past the output. `qpack_example` is gone:
        the first program does what it did.
    - [x] Two readers. A fresh agent's client program, written from the guide alone, was
          not compiled; it guessed whether the API is the same from the client's side and
          what bounds a buffer, both said now. The sceptic's twelve findings changed the
          examples: the pending buffer of the cut encoder stream could be overrun by a
          peer's piece, the encoder's buffers were unchecked (`encode` takes pointers
          without lengths), the decoder stream's cut was not kept, the blocked streams
          were not counted and the insert count increment not sent; a decoded field's
          lifetime, the default `indexing` and `http3` being no client are said now.
          Four new README hazards; five new frictions, three of them breaking 5.
  - [x] `json`: an informed demo. Today: glaze, nlohmann/json, simdjson, from what they
        document; none was installed, so no speeds were compared. Four readers. Two fresh
        agents' programs (a backup tool's settings, a shop's export) compiled at once and
        were right, places of the mistakes included. The third, a sceptic, found that the
        guide's own code took `-3` from a text cut inside `-3.5` (12m; a hazard in the
        README), and that the page hid glaze, which now stands at its top. Cut or corrected:
        "a parser is happy with it, and your program finds out later" (two of the three
        mistakes are caught), a list example that lost the reason, "keep the text" without
        "and `room`", half a kilobyte of stack (up to 3.3 KB), and "50 ms", which was
        reckoned and not measured. The fourth read the corrected guide; its gateway for
        messages from strangers was right on ten good and broken messages, and it would take
        the library for that and not for a desktop tool, as the page says. It found that the
        list example gave a wrong reason for a list of texts. A fifth read the page against
        the code and found what the four had passed: a loop that waits for `end` never ends
        on broken text (the README's sample did so), `complete()` is false without a
        `failure()` when something is still open, the string example threw where it promised
        an empty result, a full disk that shows only at `fflush`, the writer's end at the
        65th level, and a check of the whole text that `refuse_unknown` turns into a
        refusal. All corrected.
  - [x] `uri`: an informed demo. Today: Boost.URL, and ada where a browser's reading
        counts; both stand at the page's top, because this library cannot encode. Three
        readers. The newcomer's redirect check, from the page alone, was right on its 26
        targets after one missing `#include`, which the page now names. The second,
        against the code, found an arena said to need 3 bytes more and not 76, `normalize`
        advised for a host alone, IPv6 brackets handed to `getaddrinfo`, and a redirect
        compared before it was decoded. A third read the corrected page and tried to break
        its programs: no other host got through, and nothing out of the folder, but an
        empty folder served the whole disk, `next` could carry a name and password to the
        own server, and a site address without `https://` made every login a 400. All
        corrected.
  - [x] `field-coding`: an informed demo. Today: nghttp2 and nghttp3, which are whole
        protocols and not this piece. Two readers: the newcomer's response headers were
        right after one fix (`0u`), which the page now tells; the second found that the
        README's sample wrote its value over the name, and that a text of "72 characters"
        has 70. Cut: a claim of millions of broken inputs, which nothing recorded.
  - [x] `web-json`: an informed demo. Today: Drogon, or cpp-httplib with glaze; the page
        says so at its top. Two readers. The newcomer's guest list compiled at once and
        was right in 24 of 26 checks; the other two were the page's omissions (a missing
        member is a 400, and the words for a long text). The second sent 65 hostile
        requests: `web::run`, named as the shorter way, listens on every address; "no such
        limit" for answers was false (about 250 KB for all clients together, and slow
        readers can use it up); a returned span of a local list reads what is gone;
        `json_limit` cannot raise the server's limit; a 500 does not undo what the
        function changed; coroutines do interleave; a web page can reach 127.0.0.1 by DNS
        rebinding. All corrected. For `web`, the Linux lead's: 409, 415 and 422 go out
        with the word "Status" as their reason, and 413 and 507 have no text of their own.
        A last reader took only what had changed since in `uri`'s and `web-json`'s pages:
        five and fifteen sentences were wrong or too wide. The worst: with one coroutine
        in the table the guide's own `ask` runs nothing and answers 200 (`web`'s
        `pulled_response` can be dropped without a warning; the Linux lead's); a relative
        `<base>` skipped every link; `https:/` typed for the site's address was accepted.
        All corrected.
- [ ] Batch 4, the network stack, lower layers: `ethernet`, `ip`, `udp`, `tcp`,
      `netstack`, `phy`.
  - [x] `udp`: an informed demo. Today: an operating system's socket, which the page says
        at its top. A fresh agent's name service compiled at once and was right. A sceptic
        found that the answering example would answer another service like it forever,
        answered addresses that no machine has, and could be made to send more than it got;
        the example now refuses all three. Cut or corrected: "the order matters" (only for
        `finish`), and what it said of a sum of zero.
  - [x] `ip`: an informed demo. A ping's answer, the reason why a packet did not arrive,
        pieces put together, a neighbour's question over IPv6. A fresh agent's search for a
        path's packet size compiled at once and was right. Cut or corrected: "a piece ends
        its packet", a count of hops that was off by one, `parse_ns` "checks" a message
        whose type it never looks at, and a collector that a flood could keep full.
  - [x] `ethernet`: an informed demo. Who has this address, a sender that finds its
        neighbours, a watcher. A fresh agent's presence watcher took five tries to
        compile, all over the types for time, which the page now explains. Cut or
        corrected: advice to drop every frame that is not for your own address (which
        drops the questions too), `false` where a packet can never go, and a watcher that
        was full and did not say so.
  - [x] `tcp`: an informed demo. What losses cost a download, a web server that is the
        whole computer, how each kind of trouble looks. Linux's `curl` fetched its page, by
        hand. A fresh agent's comparison of buffer sizes was right after two compile errors,
        and took a connection never opened for one that ended well; the page now says so.
        A sceptic found that the server reset whoever sent a body, refused visitors with
        ECN and cut a long page silently (all corrected), and two defects of the library,
        hazards in the README and open in 12m. Cut: advice to end with `orphan`, "without
        a timer nothing is sent again", and an example of an end that never reads which
        did not show one.
    - [x] Its first program is a web server that Linux's TCP visits, through a TUN device
          in a network of its own (the owner, 2026-12-25: the simulated line "makes me
          wonder how realistic the example is"). `curl`'s answer is its tested output,
          skipped where there is no TUN device or namespace; the simulated line is under
          "Testing your program". `curl` at two visits a moment apart was refused, so the
          example's server now leaves an opening segment unanswered while it is busy.
      - [ ] `tcp_web` with a real browser: only `curl` has visited it. It needs root on a
            Linux machine with a browser.
  - [x] `phy`: an informed demo. A port brought up, a bus of one's own, a link followed. A
        fresh agent's four ports compiled at once and ran. A sceptic found that the
        follower reported a perfect link when the PHY lost its power at the wrong moment,
        did not start it again after, and that the bus could hand out the answer to the
        question before; all corrected. No PHY on a board has been tried, and the page
        says so. The intent review of these five: serves, no findings.
  - [x] `netstack` (the Linux lead's, 2026-12-25): an informed demo. A page served to a
        laptop on a simulated cable, a sensor put together by hand with no TCP (1984 bytes
        of tables) over a cable that loses one frame in five, and how each failure looks
        and how long it takes. `today:` an operating system's sockets: the kernel's stack
        served 186,130 requests a second at 24 connections and this one over TAP 190,003,
        an upload 3471.3 against 482.7 MB/s (the web app's numbers); lwIP on a board, not
        measured (not in the tree). A sceptic read the examples before the prose: the
        laptop let a refusal escape as a panic and waited without a limit, an empty lease
        was a panic at `append`, an accept loop would spin on a closed listener, and the
        collector misnamed a lost datagram; all corrected. The trouble example found two
        defects, in phase 12g ("From the netstack guide"): a connect with no route, and
        one to an address nobody has, wait 183 s for `timed_out`. The README's Errors had
        claimed `network_unreachable` for no route; corrected, and a hazard. Of the two
        defects named here before: `subnet_broadcast()` is right on a /31 since `ip`'s 12m
        work, and the test netstack lacks is open in 12m; the IPv4 reassembly that frees
        its slot on an overlap is in 12g. The newcomer, given only the guide, served "/"
        and "/count" with a 404 on port 8080 and a laptop that asked each with a limit:
        it compiled and ran first time (`tools/probe.py`); its guesses gave the page
        `office.ex` and `run`'s limit, why the second visit is faster, which value or
        throw a short-cut request meets, the frame sums spelt out, that `receive_loop`
        is started by the program (the guide's `#work` block now holds it), that `http`
        is the way to a real server, and what lwIP lacks beside it. The reader against
        the code corrected: `with_scope` asks only what takes its token (a visitor ends
        at its own deadline); IPv6 also waits a connect's timeout (a soft error, then
        `host_unreachable`), in the README too; Linux refuses no route at once; the
        simulated hosts' 8 KiB buffers; a close sends a reset only over unread bytes;
        `run` is false on a stall too; the UDP refusal comes at a send too, and
        `no_buffer_space` also for no free port; `canceled` after partial writes; and in
        `netstack_trouble` a read lease and a UDP send's value that went unchecked.
- [ ] Batch 5, the network services: `dhcp`, `dhcp6`, `dns`, `mdns`, `linklocal`, `ntp`,
      `net-config`, `net-config-testing`, `neighbors`.
  - [x] `net-config-testing` (2026-12-24): an informed demo. `today:` network namespaces with
        dnsmasq and avahi: not measured, since they run in real time. A fresh agent wrote a
        wall display that counts scanners, on a cable that loses frames. It did not compile
        as written: the guide had not said that `laptop_finds` gives a `std::optional`. With
        that corrected it gave the right numbers for three seeds. The second reader read the
        guide against the code and corrected: what each of the two seeds changes, which
        server knows which manner, when a new manner shows, that a task which never waits
        stops the clock, that the tables are not those of an image, and what the servers do
        not check. It doubted the grade "shippable", rightly.
  - [x] `net-config` came with its guide in 12m's batch 5 (2026-12-24): shippable. So did
        `dns-linux`, shippable since 2026-12-25, and `dns-windows`, an informed demo. No fresh
        agent has written a program from `dns-windows`' guide yet.
  - [x] `ntp`: an informed demo. Today: chronyd or systemd-timesyncd for the machine, and
        `chronyd -Q`, which measured the guide's server in a line in 0.2 s and said "No
        suitable source" for a refusal, an unsynchronized server and silence alike, after
        8 to 10 s each. The first program asks one server over io_uring and tells those
        three apart; the full client keeps a clock from four servers with a liar outvoted,
        and a server limits a gadget that asks twice a second, both in a simulated office.
        Found writing it: `client` and `server` keep a pointer to their config, so one
        passed as a temporary compiles and drops every request (a README hazard, first in
        12m).
    - [x] A fresh agent's comparison of two servers compiled as written and ran right
          against the guide's servers; it had to guess whether one client asks several
          servers and what the offset's sign is, both said now. The sceptic's twelve
          findings are answered: `run` ends only on a refusal or a stop (the table had
          said it returns each error), a refusing server is the program's not to ask
          again, a board before 1972 gets nothing from the full client (two new README
          hazards, with the 36 h poll after an outage), the raw clock must be one nothing
          else steers, a test swaps three things, not one, and `add_server`'s refusal is
          checked. Cut: "so that time never jumps again", "cannot be used to flood
          somebody else".
    - [ ] Its frame sizes are measured by hand with `frames.py`, not held by a test.
  - [x] `dns`, the pilot of the protocol kind: an informed demo. Three readers. A fresh
        agent wrote a lookup of both address families and a choice among three servers
        with its test; it broke what the guide said of lifetimes. The intent review:
        serves, no findings. The second fresh reader would not have replaced `getaddrinfo`
        after reading it, because it hid what it cannot do: that stands at its top now.
        They found defects in the library, fixed with their tests: an empty pool answered
        after 6 s, a name of 64 labels and more never resolved, an answer from servers no
        longer set went into the cache, a TCP retry needed two buffers, an address as the
        host was asked of the name server, and GCC 14 did not deduce the resolver's types.
        Filed: concurrent lookups of one name (phase 11d).
  - [x] Where the simulated network of a guide's test lives: in the public header
        `vtr/net/testing/sim_network.hpp`, which each guide uses directly, so nothing is
        shared between example directories. `dns`'s `test_network.hpp` adds only a
        resolver's wiring and stays with it, as `dhcp`'s `small_office.hpp` adds a server.
        Both are wishes in 12m (`dns::testing::network`, `dhcp::testing::server`).
  - [x] `dhcp`: an informed demo. It leads with a machine on the in-tree stack, and shows
        how the client's counters tell the causes of a missing address apart. Its first
        drafts found two defects, fixed before it (a refusing server asked without a
        pause, an address that no host may have).
  - [x] `dhcp6`: an informed demo. It says first that most networks do not need it, and
        serves both of the router's answers, an address or the name servers alone. Its
        cost example found Clang's frame of 30 KB (phase 12h, "Memory").
  - [x] The fresh readers' checks of `dhcp`'s and `dhcp6`'s guides: two newcomers'
        programs (a weather station, a door lock) written from the guides alone compile
        and do what their authors expected. A sceptical reader's ten findings and five
        smaller ones are answered in the examples and the text; what needed the library
        landed with batch `dhcp-frames` (phase 12h, "Memory"), and both guides follow it.
  - [x] `mdns`: an informed demo. It opens with a machine that others find by name, and
        answers what happens with two of one name and why nobody finds one. The library
        only answers; the guide's `finder.hpp` asks. Found: a second `run` was silent,
        and any text was a host name (both fixed, phase 12h). A sceptical reader's eleven
        findings on this guide and `linklocal`'s are answered in the libraries, the
        examples and the text.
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
  - [x] `tls-stream`: an informed demo. Today: OpenSSL; `openssl s_client
        -verify_hostname`, asked for the wrong name, printed the mismatch, then sent the
        line and exited with success. The first program is a client over io_uring TCP
        against OpenSSL servers (Python's `ssl`, credentials made by `openssl` each run)
        that answer, have the wrong name or authority, speak no TLS, hang up, are not
        there or say nothing; the simulated pair is the server and the test. Two readers.
        The newcomer's fetch was not compiled; it had to invent a handshake deadline,
        which the first program shows now. The sceptic's sixteen findings: an expired
        certificate is `certificate_expired`, not `bad_certificate` (the table has every
        alert a client meets now); a read canceled by a deadline was taken for
        close_notify; no wait had a limit; the client never sent its own close_notify;
        static buffers would be shared by two connections; a dropped handle closes the
        connection; `x509::system_anchors()` exists, which a friction had asked for. Two
        README hazards.
  - [x] `tls`: an informed demo. Today: BearSSL, whose engine also moves buffers the
        caller gives, or Mbed TLS; both have TLS 1.2 and outside reviews. The guide is
        over the existing examples, their output checked now: both sides in memory, the
        record layer alone, and a refusal; a program that wants a stream is sent to
        `tls-stream`.
    - [x] Two readers. The sceptic's sixteen findings: `feed` cleared a record only half
          arrived, which over TCP fails the connection (it keeps those bytes now); `say`
          took a partial `write` for a failure (it loops now); the certificate row had
          three of seven alerts and no word on an RSA-signed chain or an unset clock; a
          TLS 1.2 server is received `handshake_failure` or `protocol_version`, not sent;
          no rows for small storage or the server's own alerts; a close_notify during
          the handshake is `peer_closed`, not `failed`; what must outlive an endpoint;
          `data` views `in`, decrypted in place; the record layer limits only sealing.
          The newcomer's: the clock type, the entropy source to link, and the costs
          beside the example's per-call vectors.
  - [x] Found by a reader of `crypto`'s guide: an Ed25519 public key of 32 zero bytes, one
        never filled in, verified a signature that needs no key for 83 of 400 messages.
        `verify` refuses every public key of small order now (decision 0045, amendment of
        2026-12-24), at 0.2 % more instructions and 96 bytes; a dropped `fill`, `equal` or
        answer about a certificate draws a warning.
  - [x] `crypto`: an informed demo. Today: libsodium, Monocypher on a small board, and
        OpenSSL for TLS; the page sends everybody there who protects something that
        matters. Three readers, the third on the rewritten page. It found: a key that was
        never filled in locks and opens without a word, sealing in place at another offset
        loses the content and says `true`, the constant-time check did not run at the
        `-O3` of CMake's `Release` (it does now, and passes), and "nine times faster with
        AES" as the section that nobody would miss (cut to a sentence).
  - [x] `x509`: an informed demo. Today: OpenSSL, or Mbed TLS. The newcomer's two programs,
        a folder of certificates by date and a chain by hand, compiled at once. The second
        reader found 23 points. The worst: "put the authority on your list" for
        `unknown_issuer` is how somebody in between gets in; a copied certificate passes a
        comparison of fingerprints; the advised tests passed a verifier that believes
        everything; OpenSSL checks no withdrawals unless told to; the device's key could
        not be kept. All corrected, in the programs where one showed it.
  - [x] `x509-crypto`: an informed demo. Today: OpenSSL. The newcomer's program, for ECDSA
        and RSA, compiled at once, from a guess for one name that the page now gives. The
        second reader found 19 points. The worst: "check it first with `verify_chain`" for
        a certificate that comes with a bill is met by anybody with any certificate; the
        page did not say that only the key is taken from the certificate; "as this
        repository's TLS" was false, for TLS has code of its own. All corrected.
  - [x] An intent review of `json`, `uri`, `field-coding`, `web-json`, `crypto`, `x509` and
        `x509-crypto` (2026-12-24): it serves the ask, no findings. One number was
        corrected after it: the 21 chains that `x509` takes and x509-limbo refuses are
        those by choice, without the withdrawn ones. Decided by Claude, and the owner's to
        change: `json`, `uri` and `web-json` name the better-known library before their
        own first program (the alternative: after it); an outside review counts among
        what keeps the security libraries from "shippable" (the alternative: grade the
        interface alone, and state the review beside it).
- [x] Batch 7, storage: `block`, `partition`, `fat`, `exfat`, `sd`, `sdio`, `flash`,
      `spi-nor`, and later `kept`, `drive` and `any-drive`.
  - [x] Grades: all eleven are informed demos, each with a 12m item.
  - [x] Alternatives today, for the last six. `block`: a file with `fsync` and `rename`, or
        SQLite, and for testing `kill -9`, which was measured: 200 kills of a program that
        never flushes lost nothing, where the disk in memory lost the score in 423 of 1000
        power cuts. `partition`: `sfdisk` and `sgdisk`, tried on the guide's images: both
        list the same table and repair a damaged first copy. `flash`: the store of the
        chip's maker, NVS or littlefs. `spi-nor`: Linux's mtd, the maker's code, SFUD.
        `sd`: the driver of the board's maker; a PC's reader is a USB device. `sdio`:
        Linux's own layer. Those of the last four were not measured, and each guide sends
        there whoever is served better by them.
  - [x] Newcomer check: a fresh agent wrote a program from each of the last six guides.
        Four compiled and ran right at once: two counters that never disagree, with a wrong
        version that the test catches (`block`), a copy of 64 blocks through a swapped card
        (`sd`), only the changed units of an image rewritten (`spi-nor`), a name through
        9,300 power cuts (`flash`). Two did not: `sdio`'s compiled and wrote nothing, since
        no example showed `commit`; `partition`'s stopped at the name of the disk in memory.
        The guides show both now, and no second newcomer has read them since.
  - [x] Second readers for the last six. The findings that would have hurt a reader most:
        `flash`'s log lost its newest entries after one failed write; `partition`'s `find`
        said "no such partition" for a disk whose first block was erased; `sd`'s station
        repaired a camera's card, and left a healthy one marked when it was full; `sd`'s
        loop never came back from an empty slot; `sdio`'s loop did not stop while frames
        came; `block` told a program to go on after a failed flush, which loses data on
        Linux. The examples are corrected, and what is the library's is in 12m.
  - [ ] What the guides say of real chips and cards beyond the sources in the tree is from
        general knowledge: seconds for an erase of 64 KiB, a cell that reads differently a
        day later, the volts of the chips. Not looked up.
  - [x] Intent review of the last six: "serves", no findings. It proposed three corrections,
        which are made: no wish waits for room (decision 0124), `partition`'s second example
        prints the error's text and not its number, and `flash`'s guide sends the reader to
        the data sheet for a unit's erases. `partition::describe` was added within this
        phase, by the lead's order, as 12m's shared item on errors.
  - [x] `exfat`: an informed demo, read by a newcomer and by a second reader against the
        code. Alternatives today: the system's own exFAT driver and plain files, or `fat`
        for cards of up to 32 GB, and FatFs on a small controller; none was measured:
        mounting needs root, and the guide's opening sends a PC's program and a small
        controller's there. Found while writing it: the notes of a repair come once, so a
        program that checks only the noted files misses one when the power goes again
        after the repair, or when another machine repaired the card; the guide's `start`
        checks its last recording every time. The second reader also found a clip lost
        when its name was taken, and 127 records of a deleted recording after one torn
        sector: both are tests now (`exfat_clips_test`, `exfat_records_test`). A newcomer
        with the guide alone wrote a temperature log that survives a power cut: it
        compiled and ran once the names of two headers were corrected, which the guide did
        not say. It says them now, and shows how to read, to find the newest file and to
        make the test's card.
- [x] Batch 8, time: `timebase`, `clocksim`, `estimation`, `oscillator`, `robust`,
      `servo`, `stability`, `gpsdo`, `hatproto`, `nmea`.
  - [x] Grades: all ten are informed demos, each with a 12m item. Claude's choices: the
        general libraries open with everyday things (an oil tank, a freezer, a watch) and
        not with this project's clocks; `hatproto`'s guide says first that it is of use
        only with the HAT.
  - [x] Newcomer check: a fresh agent wrote a program from each guide. Six compiled at
        once: `nmea`, `stability`, `servo`, `oscillator`, `clocksim`, `gpsdo`. Four did
        not, each at a name that the guide had not given: `timebase`, `robust` and
        `estimation` (a header), `hatproto` (an enumerator). The guides name them now.
  - [x] Second readers for seven guides (all but `timebase`, `clocksim`, `nmea`). The
        claims that would have hurt a reader: two receivers are "often enough"; a clock
        that is set may be measured as set; a timer's steps need no `bias_allowance`;
        `efc_model::learn` may run for ever; a steered clock's record tells its holdover;
        `exact_moments` for readings with a fraction. Then every number in the guides was
        reproduced by their author, and about ten that came out different were corrected.
  - [x] Intent review: "letter only" at first, because `gpsdo`'s guide stopped before the
        oscillator and wished for a call that exists; "serves" after both were added.
  - [ ] The READMEs of `gpsdo` and `stability` still have more than a hundred lines of
        detail before their first section. The headings check does not see it.
  - [ ] No fresh reader has tried the guides of `timebase`, `robust`, `estimation` and
        `hatproto` again since the names that stopped the first ones were added.
- [x] Batch 9, platform, the machine: `machine`, `regs`, `devicetree`, `acpi`, `pci`,
      `topology`.
  - [x] Grades: all six are informed demos, each with a 12m item; none was near
        shippable.
  - [x] `machine` has the full guide and not the short form (Claude's choice): it is a
        support for drivers, and its first paragraph sends application authors away, but
        its console and its DMA buffer are programs that a driver's author writes. The
        alternative was a page on what drivers bring along.
  - [x] The inputs are real where the tree or QEMU has them: the fuzz seeds' device trees,
        and ACPI tables and PCI configuration space saved from QEMU 11.1.4's `q35`, beside
        the examples. The boards of `machine` and of two `pci` programs are models, and
        the text says so.
  - [x] Newcomer check: a fresh agent wrote a program from each guide, and all six
        compiled the first time. Five gave the right answers: a watchdog (`regs`), devices
        in use with their interrupts (`devicetree`), the HPET (`acpi`), thread pairs
        (`topology`), sending over DMA (`machine`). The sixth, a card reset and started
        again (`pci`), stopped because the guide did not name `snapshot`; after the
        corrections another agent's program (one of two cards reset, the other untouched)
        ran right the first time. What each had to guess is in the guides now; no second
        newcomer has read the other five since.
  - [x] Intent review: "letter only" at first, for the bound of the first `regs` driver
        (1000 looks, less than a byte takes at an ordinary baud rate, so it could cut a
        text on a port that works) and for `machine`'s table of HAL backends, which was
        out of date. Both corrected as it proposed; it has not judged again.
  - [x] Second reader: a sample of three guides had 24 wrong or incomplete statements, so
        the other three were read too, with 24 more. The confirmed ones are corrected, in
        the example where the code was at fault. The kinds that repeated: an example's
        bound or check too small for a real device; "any", "each" or "one call answers"
        where the library has a limit; a result counter that the text did not name; the
        barriers, which no guide had.
  - [x] Claims cut before that: `regs`, "most drivers use it" and a claim on machine code
        beyond the compilers tested; `devicetree`, "none of it can be probed for";
        `topology`, "the answers are right" and a container with "ten processors less";
        `machine`, that a real cache may write a line back "by luck".
  - [x] Defects found, open in 12m: `devicetree`'s `interrupts-extended` and its clock
        rate behind a controller, `topology`'s 64 caches, `pci`'s reset that is `done` for
        an absent vendor or before the devices behind a switch are ready.
- [x] Batch 10, platform, the buses: `serial-bus`, `i2c`, `spi`, `i2s`, `gpio`, `pwm`,
      `adc`, `usb`.
  - [x] Grades: all eight are informed demos, each with a 12m item. What they share is one
        item: every program writes the loop that drives its bus.
  - [x] Boards: the programs of `i2c`, `spi`, `gpio` and `usb` for a Raspberry Pi 3 are
        booted on QEMU's model of it (`kernel_guides_raspi3b_qemu`), and each guide says
        what that did not show. Those of `pwm` and `i2s` are only compiled, because QEMU
        models neither. `adc` has no board program. Batch 9's boot programs are booted
        now too (`kernel_guides_virt_qemu`, and `acpi`'s on UEFI). Nothing has run on a
        real board.
  - [x] Claude's choice: every board program is for the Raspberry Pi 3, which QEMU can
        boot. The alternative was the RP2350, which QEMU does not model.
  - [x] Claude's choice: `usb` reads a stick's first block and sends the reader to `fat`
        and `exfat` for files. The alternative, a file read from a stick, needs two more
        libraries on the page.
  - [x] Sceptical readers read every guide. What they found was mostly in the examples:
        a button's bounce of more than 20 ms counted twice, a tone and a meter for one
        format only, buffers that ended before the controller, a USB device that hangs
        reported as canceled; and in the texts, wiring, voltages and the loss of data on a
        stick. Corrected. Programs written to break them tried the new button, tone and
        USB timeout, not the meter.
  - [x] Newcomer check: a fresh agent wrote a program from each guide but `serial-bus`'s.
        All seven compiled the first time and gave the right answers. It could not find
        how a simulated bus shares an executor's loop, and without that a program hangs;
        `adc` has a program for it now, which the others point to.
  - [x] Intent review: "serves", no findings. As it proposed, `adc` says at the start that
        its only driver has never run on a board.
  - [x] Defects found, open in 12m: the Pi's I2C controller reports success when it lost a
        repeated start; `usb`'s keyboard remembers a held key over a replug; and two
        suspicions to check.
- [x] Batch 11, audio: `audio-sample`, `audio-process`, `audio-dynamics`, `audio-meter`,
      `audio-transition`, `gain-curve`, `signal-envelope`.
- [x] Batch 12, signals and pictures: `signal-filter`, `filter-design`, `color`,
      `contour`, `text-grid`, `wav`, and later `theme`, `audio` and `audio-effect`. With
      batch 11, eleven new guides, all informed demos: most have the reader set up arrays or keep a state
      that only the library uses.
      - A fresh agent wrote a program from each of the eleven guides. Ten compiled as
        written; `text-grid`'s guessed the name of a cell's member, which the guide shows
        now. What the others had to guess (array sizes for stereo, what a refusal
        returns) is in the guides.
      - The intent review said "serves", no findings. A second reader checked all eleven
        guides and agreed with the four grades it sampled (`gain-curve`, `audio-meter`,
        `audio-dynamics`, `text-grid`); its twelve wrong statements are corrected.
      - Claude's choice: the examples write the sounds (a WAV that the reader plays), and
        no clip is stored in the tree. The alternative, short clips of before and after,
        is heard without a compiler and adds binary files.
      - `theme` came with its guide in phase 12g's (j6a) (2026-12-24): an informed demo.
      - `raster` came with its guide in phase 12q (2026-12-26): an informed demo. No second
        reader has seen it.
- [x] Batch 13a, the Linux backends: `hal/linux`. All eight have their guide, all
      informed demos, each tried by a fresh reader.
  - [x] `uring`, the last of the batch, in the full form: an informed demo. Two hundred
        echo visitors on one thread, each with a limit; a UDP question with a limit and a
        taken port; a note kept in a disk image only where its mark is. `today:` blocking
        sockets and a thread each, 55 lines: 6475 system calls under `strace -f` against
        885 (206 ring entries), not timed. `tcp_echo` and `udp_echo` are removed (the
        contract suites cover them; `tcp_echo` spun at the descriptor limit). A fresh
        agent's daytime server compiled once it had `within.hpp` and a result `within`
        takes: the guide now names both, the tokens, the pool's argument and the close at
        destruction. The sceptic reproduced a hang: with `ulimit -n 150` the first program
        waited for ever for visitors that could not connect; it now ends after a second.
        Corrected: an empty buffer is refused (`invalid_argument`), not `no_buffer_space`,
        and a UDP receive takes it as no bytes; `out_of_space` for a socket with no
        descriptor; accept's values; the disk mark checked on the file that is written;
        "an idle connection holds no buffer" is `tcp_exchange_stream`'s alone; the tests
        do run in a container that forbids io_uring. Cut: "a client who finds no memory
        is turned away at once" for frames (a frame throws). The README's accept and bind
        errors were wrong the same way, now right.
    - [ ] `ring::init` called again after a failure that came after `io_uring_setup`
          (a missing feature, a failed `mmap`) overwrites `fd_` and the mappings and leaks
          them (`hal/linux/uring/src/ring.cpp`, the sceptic's reading; not run).
    - [ ] `vtr/uring/block.hpp`'s header says `no_buffer_space` means "the caller waits
          for a completion and retries", against decision 0124's answer at once; the
          header's comment, not the code, is to change.
  - [x] The pilot, `gheap-linux`: an informed demo. `today:` `malloc` and `malloc_trim(0)`,
        and with `GLIBC_TUNABLES=glibc.malloc.hugetlb=1` they do most of what the first
        program shows, so the guide opens with them. A fresh agent wrote a server that loads
        and closes a document of 200 MiB and sleeps in `poll`. It compiled as written and
        ran: 232 MiB, then 0, after 70 steps and 3 waits. It would have used `malloc_trim`
        for that server, as the guide says. It missed the code for sleeping, which is an
        example now (`gheap_linux_idle`), what `more::none` says of other threads, and why
        42 MiB are held for 20.
  - [x] `allocators-hosted`, `log-linux`, `malloc-shim`, `random-linux`, `throw-trace-linux`
        and `topology-linux`, in the short form: informed demos. A fresh agent wrote one
        program with five of them, a ticket booth, and a script that starts it on the sixth.
        It compiled as written, as a project of its own, and ran both ways. It found that
        the trace's places were wrong for a program linked with `-no-pie`; the example now
        lets glibc print them, and was tried with both.
    - [x] `allocators-hosted`: `today:` `mmap` and `madvise`. The reader would call them for
          one region.
    - [x] `log-linux`: `today:` `fprintf(stderr)`, which waits for the reader. The guide
          says now when a loss is not reported, and that standard error keeps its flags.
    - [x] `malloc-shim`: `today:` AddressSanitizer, `valgrind` and `MALLOC_CHECK_=3`. The
          last finds the guide's bug too, and an overflow besides, and is slow with several
          threads; the guide says all of it.
    - [x] `random-linux`: `today:` `arc4random_uniform` and `getrandom`. The reader would
          call the first for a few codes, and the guide now opens with it.
    - [x] `throw-trace-linux`: `today:` `catch throw` in `gdb`, a core dump, and
          `std::stacktrace`, which knows only the place that asks. The reader found this one
          the most useful of the six.
    - [x] `topology-linux`: `today:` `sched_setaffinity`, `taskset` and `hwloc`. Its README
          said that the affinity is the program's to apply; `discover` applies it, and what
          it does not see is a limit on CPU time.
  - [x] `gheap`'s guide says below its table that glibc's column is without
        `glibc.malloc.hugetlb=1`, with which 4 KiB takes 19 ns and not 779, and what small
        blocks that stay cost. Why they do is a question in `gheap`'s 12m item.
- [x] Batch 13b, the Windows backends: `hal/windows`. Eight guides, all informed demos,
      each tried by a fresh reader.
  - [x] The pilot, `iocp`: an informed demo. A fresh agent wrote a server for a guessing
        game from the guide, with clients that keep their connection; it compiled as
        written and ran three times of three. What it had to guess (what a write sends,
        which failures are values, a time limit for each message, `drain` as the only
        loop) is in the guide now, and so is a trap that its program avoided: a stream
        closed with bytes unread resets the connection, and the answer is lost.
  - [x] The test files of `iocp`, `ioring`, `allocators-windows` and `random-windows` are
        named for their component, as the release check's `test-files` asks. A pure move:
        every test of the four and of `rio` passes on windows-clang.
  - [x] The gate's release step and `check_release.py --only` look at the components of
        `hal/windows`, and `usage.py refresh` runs the examples of the preset that
        registers them (`plan/tools.md`, C62).
  - [x] What the release check then found, each fixed with its component's guide:
    - [x] `rio` has a CHANGELOG entry for 0.1.0.
    - [x] `iphelper` has a benchmark: how long each question holds its thread. The
          alternative was an exemption in the checker, which has none.
    - [x] `ioring` and `allocators-windows` have a CHANGELOG entry for 0.1.0.
    - [x] `throw-trace-windows` has a footprint gate that runs,
          `throw_trace_windows_unselected`. It reads the names in the program's PDB. Its name
          is not `..._footprint`, since the top-level project turns such tests off on
          Windows.
  - [x] `rio`: an informed demo. A fresh agent wrote a collector for sensors from the
        guide. It did not compile as written (`port` of an endpoint is a function; the
        guide showed no endpoint printed), and with that one line changed it ran, 120 of
        120 packets. It would not use `rio` for so small a load, as the guide advises. The
        guide now says what a turn of the loop is, what `dry` does and does not prove,
        what a place in `sends` costs, and which failures are values.
  - [x] `iphelper`: an informed demo. A fresh agent wrote a monitor of the address and the
        name servers from the guide, with an event in place of a coroutine. It compiled as
        written and ran; no change of the network happened while it did. It would call
        Windows itself for so small a tool. The guide now has a version with an event, says
        at the top of its section that a new name server alone brings no call, and says
        what the count of `name_servers` means.
  - [x] `ioring`: an informed demo. A fresh agent wrote a store of 200 records from the
        guide, with 24 writes at a time and one flush. It compiled as written and ran three
        times of three. It found that `load` in the guide lost the good page when the other
        could not be read, and that a cached read may hold the thread, against the guide's
        opening; both are put right. The guide now shows several writes with one flush, and
        says which writes a flush answers for.
  - [x] `allocators-windows`, `log-windows`, `random-windows` and `throw-trace-windows`, in
        the short form: informed demos. A fresh agent wrote one program with all four, a
        ticket booth, as a project of its own. It did not configure (`log-windows`, above),
        and it had to guess the header of `find`. With both put right it ran, with every
        function and line of the traces correct. It would call Windows itself for the memory
        and for a few random bytes, as those guides say. The guides now name the header, say
        where the `.pdb` comes from and that the first trace takes some 50 ms to name, and
        that `printf` beside the log mixes the order.
  - [x] `iphelper_bench`, measured in a quiet window on 2026-12-24, for the README.
  - [x] `rio`'s UDP rows, measured again in the same window, for the README and the guide:
        `rio_bench --repeat 5` with the filters `iocp: UDP`, `rio:  UDP` and
        `each burst one`, in turn, five rounds (20 s). `rio` is as it was (5,712 ns, before
        5,728), and so is one segmented send, whose ranges overlap (2,660, before 2,916).
    - [x] The same row of `iocp` had read 10,127 ns, against 9,542 on 2026-12-22. It was not
          the library: four builds in turn (86bb3af41, 1fb41d89b, 0fca9ee05 and this one),
          ten rounds in a quiet window on 2026-12-24, gave 9,420, 9,338, 9,306 and 9,293 ns,
          and `rio` 5,658, 5,653, 5,620 and 5,648. What made the machine slower that
          morning is not known.
  - [x] The findings of a sceptical reader on the seven guides that had none: worked in,
        with a server in `rio`'s guide that forged addresses cannot fill, and blocking calls
        in its comparison.
- [x] Batch 13c, the firmware and hypervisor backends: `hal/uefi`, `hal/virtio`,
      `hal/hyperv`. An intent review said that they serve the request, and its second
      reading agreed with the three grades. It missed what the Hyper-V guide's program
      allocates, which the guide now says.
  - [x] The pilot, `virtio`, in the full form, since a program calls the driver itself: an
        informed demo. `today:` under Linux the kernel's drivers, `pread` and a socket;
        without an operating system the firmware's disk service until it is sent away. A
        fresh agent wrote a copier from one disk to another from the guide. It guessed three
        names wrong (`max_blocks`, `capacity`), so it did not compile; the guide has them
        now, and an example of bare frames, which it could not sketch. A sceptical reader
        ran the examples on other input and found that the guard switched off a healthy
        disk after 30 s, that a buffer read into twice shows the old block, and that the
        image left its card running. All three are put right, and tried.
    - [x] Found: `pci_transport::probe` on an object that has probed another device was true
          and kept the first one's registers. `probe` starts from nothing, and panics while a
          queue is set up; `init` on a running driver shuts it down first. The siblings in
          `hal/` that do the like are in 13f ("Drivers called a second time").
      - [ ] It costs every image with a virtio card: `hello_web` grows by 392 bytes of
            symbols on kvm-x86_64 and 160 on qemu-aarch64 (`footprint.py diff --symbols`),
            most of it `shutdown()` inlined into `init`.
  - [x] `uefi`, in the short form, since the two UEFI platforms call it and a program does
        not: an informed demo. `today:` EDK II or gnu-efi and the firmware's own table of
        calls, or a boot loader such as Limine. A fresh agent wrote a greeter that paints
        the largest free piece of memory as a bar. It guessed the fields of a piece and of
        the framebuffer (two wrong: `base` and `size` of a piece), did not know that
        `reserve_framebuffer` returns nothing, and found no clock to wait by; the guide
        has these now, and why sending the firmware away goes wrong by hand. A sceptical
        reader found that nobody runs the constructors of global objects, that a PC goes
        dark before one can read the text, and that `console_init` differs on Arm; the
        guide says so.
  - [x] `hyperv`, in the full form, since a program calls the drivers: an informed demo.
        `today:` the kernel's drivers under Linux or Windows, and a file, a socket and
        `time()`; without an operating system nothing that we know of but one's own driver.
        A fresh agent wrote a recorder that survives its disk controller taken away and
        given back. It guessed `block_count()` and `block_size()`, so it did not compile,
        and each write was refused, since a borrowed lease is empty; the guide has both now.
        A sceptical reader found that the adapter's loop lent the same memory again although
        the host had kept it, that the diary did not leave the bus when `stop` threw, and
        four sentences that were wrong or half true. All are put right. The loop was tried
        with an adapter that hangs, one taken away while it is asked, a host that keeps the
        memory, and a stop meanwhile.
    - [x] The guide's image writes its diary on a real Hyper-V. The demo asks the boot disk
          when there is no second one, and `mkvhdx.py --first-bytes switched` marks that
          disk. Its second start asked for the time again and waited 5 s in vain: Hyper-V
          tells it once in 5 s, whoever asks (decision 0209, "Evidence"). The guide now keeps
          the reading for the whole boot, and the simulated service is as sparing
          (`hyperv_diary_test`). Ten boots of ten wrote it in 0.6 to 0.7 s, and two more told
          the time before a reset (2026-12-24).
    - [ ] A second disk at location 1, a VHDX file made by `qemu-img` as the guide says, has
          not been tried on a real Hyper-V: the runner attaches one disk of ours.
    - [x] Found: the simulated host did not notice when a guest lends it memory that it
          still holds from an earlier device. It does (`hyperv_vmbus_host_test`), and the
          drivers' tests found nothing with it.
- [x] Batch 14, CPUs and SoCs: `hal/x86_64`, `hal/aarch64`, `hal/arm`, `hal/cortex_m`,
      `hal/riscv`, `hal/barrier`, `hal/bcm2835`, `hal/rp1`, `hal/rp2350`, `hal/sifive`.
  - [x] `usage.py status` takes an image's test as the output of a guide's board code, if a
        tier runs the test (`tools/tests/usage_mutations.json`).
  - [x] The pilot, `aarch64`, in the short form: an informed demo. `today:` Linux on the
        Pi, and Circle without Linux; the guide advises both, since no image has booted on
        a real board. A fresh agent wrote a lamp that blinks. It had to invent every
        `#include`, because the guide showed a region of its example; it shows the whole
        file now. With those lines put right the program ran on QEMU by the four steps
        that the guide gained: 6 lines, 6 timer interrupts. The guide also says now that
        the board turns itself off, where the coroutines' memory comes from, and which
        page has the files for a Pi's SD card. The example which printed a page table is
        gone: `aarch64_drivers_test` has the same.
  - [x] `x86_64`, `cortex_m` and `riscv`, in the short form: informed demos. `today:` Linux
        with `SCHED_FIFO` and `isolcpus`; the maker's SDK or Embassy; the maker's SDK. The
        guides advise these, since none of the three has run on a real machine. A fresh
        agent wrote a metronome, a house with a door and a window, and the paint robot with
        a list of its tiles. All three compiled as written and ran on QEMU. It could write
        the coroutines of `riscv` only from the other two guides, so its example has one
        now. The guides say now how long an interrupt is kept, where the whole path of the
        image is, what a complete program looks like, and that nobody has measured the
        strobe light on a PC.
  - [x] `barrier` and `sifive`, in the short form: informed demos. `today:` a fence of C++
        or the processor's own instruction; Linux's driver. A fresh agent wrote a driver
        that receives packets, and a thermometer on chip select 1. Both compiled as written.
        The driver ran. The thermometer did not: `attach` refused it, since the block has
        one chip select unless the program says `chip_selects`, which the guide did not
        name. With `.chip_selects = 2` it ran, and the guide says so now, as well as what a
        full queue does, that `flash_interface` does not depend on the device, and why a
        sleeping processor makes a transfer late. The guide of `barrier` had no line for
        giving a buffer back after reading it, and did not say that its test misses either
        one of two barriers; it has both now.
  - [x] `arm`: an informed demo. `today:` Linux's `/dev/ttyAMA0`; without Linux, Circle on
        a Raspberry Pi. A fresh agent wrote a GPS receiver at 4800 baud that gives up after
        two seconds without a character. It did not compile as written: the guide said only
        "give `read` a cancel token", so the header, the type and the call were guesses.
        With these three names corrected it compiled and ran, and gave the right lines. The
        guide has a section on time limits now, with an example that runs, and says early
        that there is no parity, that the PC program opens no real port, and which numbers
        of the board example come from the device tree.
  - [x] `bcm2835`: an informed demo. `today:` `vcgencmd` and `/dev/watchdog` on Linux;
        without Linux, Circle. A fresh agent wrote a brewing box: it asks for the board, its
        memory and the processor's speed, and a watchdog guards each round. It compiled as
        written, and its output was right. It asked for 20 seconds, and the guide had told
        it that the chip counts to 16. The call for the speed and the type of an error it
        had to guess. The guide has a table of the questions now, its first program tells
        "no answer" from "not known", and the models' switches are named.
  - [x] `rp1`: an informed demo, short form. `today:` Linux with `libgpiod`; nothing here
        starts on a Pi 5. A fresh agent wrote the door of a chicken coop on the model, with
        a link that is lost while the door moves. One name was invented, the model's call
        that takes the link away; with `link_down()` in its place it compiled, and its
        output was right. The guide has that case as an example now: a waiting task sleeps
        on, and an output stays as it was.
  - [x] `rp2350`: an informed demo. `today:` the Pico SDK, which has the first program among
        its examples. A fresh agent wrote a servo for a garden gate with a PIO program of
        its own. It compiled as written and measured the right pulses on the model. It did
        without a loop, because the guide showed none, so its servo stops when the queue is
        empty. The guide has a servo now that repeats its pulse, with labels, a jump and
        what `load` refuses, and says that PWM and the SDK do this one better.
  - [x] Each guide of a processor, a chip or a part of one begins with a table, "Where it
        works today", after the lead's rule of 2026-12-24. No example of the batch loops
        over several devices.
  - [x] Intent review: "serves", no findings. It noted that `bcm2835`'s guide leaves the
        picture on the screen out, which is in 12m now, and that all guides so far are
        informed demos, so the grade alone does not say which API to improve first.
  - [x] A second reader checked five of the guides against the code. Six errors would have
        cost a user of a real board something: `bcm2835` and `aarch64` said that a watchdog
        helps after a crash (the platform turns the board off), `rp1` gave the chip its
        addresses before its firmware had run and called `gone()` enough for a program with
        outputs alone, `x86_64` named two of the four things that a PC must have, and
        `rp2350` kept quiet about an input that sticks (erratum E9). Corrected, with four
        frictions more in 12m.
  - [x] After a merge the image of `arm`'s guide failed once: its till sold every code that
        one `read` brought, more than it was asked for, and the image wrote past its list.
        No reader had seen it. The till stops now, and `arm_queue` has two codes in one
        `read`. Under load the image also hung, 1 run in 5: it asked for codes before its
        port was open. The till asks through the open port now, and 12m has the driver's
        part of it.
  - [x] The sceptical read cut three claims: that `bcm2835`'s models fail as the chip can
        fail, that the firmware slows the processor above `max_temperature`, and that an
        output of a lost RP1 stays for as long as the chip has power.
  - [x] A second reader checked the other five after the merge, and each had an error that
        costs something on a real board; 15 findings, all corrected. `cortex_m` told the
        reader to clear a device from the coroutine, which never runs while the device holds
        its interrupt (its guide has a water meter now that does it right); `barrier` sent a
        ring to `noncoherent_dma`, which maps buffers only; `arm` had no word on the 32
        missing from the tree's interrupt number, the Pi's clock, 3.3 V, or Bluetooth on the
        port; `riscv` and `cortex_m` did not say that nothing restarts the chip after a
        report. Two examples were wrong as well: `arm`'s till left the interrupt sink on a
        dead frame, and `barrier`'s `send` wrote over a packet on its way. The first five
        guides were read again for the same faults: `x86_64` and `aarch64` say what follows
        a report, `bcm2835`, `rp1` and `rp2350` what the pins bear.
- [x] Batch 15, device drivers: `hal/e1000`, `hal/lan95xx`, `hal/cadence`,
      `hal/designware`, `hal/dwc2`, `hal/xhci`, `hal/sdhci`, `hal/nvme`, `hal/sciosense`,
      `hal/skyworks`, `hal/ti`.
  - [x] The pilot, `xhci`: an informed demo, read and corrected. `today:` Linux, whose
        `lsusb` lists what is plugged in; the firmware in a UEFI program; U-Boot's driver;
        not measured: nobody takes this driver for speed. A fresh agent wrote a program
        that waits for sticks, with one that hangs. It did not compile: the guide did not
        name the header of `breaking`. With that line it ran, and said what it should.
        The guide now also says what each error of `meet` means, that `disk` and the
        memory can be used again after a failure, and how a program ends the watch.
        Corrected: that a failed device is always turned off (only one without an
        address), that one device at a time is the driver's rule for longer than until
        it has its address, and that a board whose memory is not coherent is always
        refused (only when its `dma` type says so). Run beside the examples: `usb`'s
        `typing` over `root_port(5)`, which works, with its fixed address 1 now named.
        The reader found three faults in `xhci_watch`: a contact that broke for 5 ms cost
        the device, `stop` waited for devices that hang, and an exchange meanwhile went
        unseen. The first two are fixed, the third is the driver's (12m) and the guide
        says for how long. The first page now says where the driver works today.
  - [x] `nvme`: an informed demo, read and corrected. `today:` a file under Linux or
        Windows, the firmware's block protocol in a UEFI program; speed not measured, for
        want of a real drive. A fresh agent wrote a program that keeps a list on a drive.
        It compiled, and its first write failed: a borrowed lease is empty until
        `commit`, which the guide did not say. The guide has a section on it now, "Keep
        something". Corrected: which failures are values, the kinds of the others, how
        long `init` and `shutdown` hold up the program, and what the guard does not see.
        The reader found that `init`'s wait for an admin command took milliseconds, not
        seconds, and that a program that `shutdown` woke could not start the driver
        again. Both are fixed.
  - [x] `e1000`: an informed demo, read and corrected. `today:` a socket or a raw socket
        under Linux; `virtio` in a virtual machine; not measured. A fresh agent wrote a
        doorbell on bare frames from the guide. Corrected in the example: a cable pulled
        while the question waits said "no router answers", and so did a pool without
        buffers. The reader found that `shutdown` of a card that was pulled panicked, and
        that a frame of less than 17 bytes went to a chip that refuses it. Both are fixed.
  - [x] `sdhci`: an informed demo, read and corrected; its board code boots on QEMU's Pi 3.
        `today:` a file under Linux; Circle without it; not measured. A fresh
        agent wrote a program that counts its starts in one block; it had to guess how a
        block is written, so an example does it now. The reader found that the door log
        never wrote again after one power cut, and that the example of a card put back
        stayed stuck: both corrected. In the driver, two writes to one register now keep
        the time that the Pi's block needs, for a bus named `bcm2835_emmc` only.
  - [x] `dwc2`: an informed demo, read and corrected; its board code boots on QEMU's Pi 3.
        `today:` Linux; Circle; not measured. A fresh agent wrote a list of sticks that
        come and go: a header and the clock's type were missing from the guide. The reader
        found that the keyboard example turned off a real Pi 3B's network chip, which the
        guide says now, and that `usb`'s requests said `canceled` for their own time limit,
        which ended the watch of a slow hub: fixed in `usb`.
  - [x] `cadence`: an informed demo, read and corrected; its board code boots on QEMU's
        ZCU102. `today:` Linux's `macb`; AMD's `emacps` and `uartps`; not measured. A fresh
        agent wrote a listener that compiled and ran at the first try. The reader compared
        the driver with Linux's and found that a failed frame woke nobody and cost the next
        one, that an empty bus passed for the controller, and that the serial port was used
        before its reset had ended: all fixed. The guide now says that on a real chip the
        driver must not run without the setting for the caches.
  - [x] `lan95xx`: an informed demo, read and corrected; its board code only compiles, as
        QEMU has no such chip, and no real one was met. `today:` Linux's `smsc95xx`;
        Circle and U-Boot without it; not measured. A fresh agent wrote a greeter that ran
        at the first try, but found its frames gone from the bench. The reader found that a
        receive loop begun before the first start ended for good, and that a receive
        stopped inside a frame left its rest to pass for the next one: both fixed, here
        and in `usb`'s `ecm_device`.
  - [x] The faults behind these, looked for in every driver of `hal/`: a function that
        ends several requests and resumes a caller before its own state is final. `nvme`,
        `virtio`'s disk, `sdhci` and `bcm2835`'s SDHOST had it and are fixed, each with a
        test that starts the driver again from the program that is told. A reset waited
        for on a device that has left the bus: `e1000` and `virtio` panicked, and no
        longer do.
  - [x] `designware`: an informed demo, read and corrected. `today:` Linux, which has
        drivers for all four blocks; not measured: nobody takes these drivers for speed.
        Writing it found that `i2c_controller::start()` could only fail on the RP2040 and
        RP2350 (12m), fixed. A fresh agent wrote two sensors on one bus; it was right the
        first time, but `when_all` and the time between two rounds came from the headers,
        so that program is in the guide now. A second reader held the guide against the
        code: 14 points, all corrected but one, which the README lists for phase 15 (how a
        real block counts the bytes of a refused transfer). Those that cost something on a
        board: the block's select 0 moves in every transfer with a pin as select; a wire
        lost in mid-transfer is not asked again; a wire is let go of, never driven high; an
        interrupt handler has to turn the interrupt off; the block's clock, reset and pins
        are the program's. The example took the sensor's 0x8000, "not measured yet", for
        -256 degrees.
  - [x] `sciosense`: an informed demo, read and corrected. `today:` own SPI code after the
        data sheet; not measured, and nothing here has run on a chip. A fresh agent wrote
        a meter for a bullet's speed, right the first time; it missed the headers to
        include, that `drain` counts inputs from 1 and the model from 0, and the order of
        the edges. A second reader held the guide against the code: 19 points, all
        corrected. Those that cost something: a data line held low reads as edges at
        period 0 (0.0000 m on every shot, now an error of the example, a hazard and a 12m
        line); edges left from one shot spoilt the next; the board's loop never started a
        converter again that had lost its power; the 24-bit count is the driver's reading
        and not a fact.
  - [x] `skyworks`: an informed demo, read and corrected. `today:` own register writes
        after the manual, or an oscillator with a control voltage; not measured, and
        nothing here has run on a chip. A fresh agent wrote an output whose frequency
        follows a sine, through a power failure; right the first time, but nothing told it
        when to open its `dco` again, so `poll` says so now. A second reader held the
        guide against the code: 22 points, all corrected. Those that cost something: a
        slide after a failed one took the fast frequency for the right one; the loop asked
        a chip for its status before it was ready; a trim by opening the `dco` anew adds
        to the last one; OEb, RSTb and the pull-ups; a guide for 1.8 V whose loop told the
        chip 3.3 V.
  - [x] `ti`: an informed demo, read and corrected. `today:` two bytes and a factor;
        Linux's `tmp117`; not measured, and nothing here has run on a chip. A fresh agent
        wrote an oven that turns its heater off when the sensor is unplugged; it compiled
        and ran at the first try. A second reader held the guide and the driver against
        the data sheets: 19 points and some small ones, corrected, but for one that no
        page can settle (whether a write clears Data_Ready; the README has it). Those that
        cost something: `measure()` could return the conversion before, and stay one
        behind from then on, fixed in the driver; the loop gave up after a number of turns
        and not after a time; a reference of 4.096 V needs a DAC on 5 V; the pin has 6
        kilohms in series.
  - [x] After the intent review of the batch: `nvme`'s game and `sdhci`'s counter write
        only to a block with their mark, and their output shows it on a medium that holds
        something else. `nvme`, `e1000`, `sdhci`, `dwc2`, `cadence` and `lan95xx` say
        what allocates and how large the frames are, and what they are good for before
        they say when something else is better.
- [ ] A component added after this list gets its guide and grade in the batch of its area;
      `usage.py status` reports one no batch lists as unassigned, and that fails the
      phase's close.
- [x] An index, `libraries/USAGE.md`, written by `usage.py index`: one line per component
      with its grade and a link to its guide, the components without one named by area,
      and in the root README a pointer to it; `ci.sh deps` fails when it is stale
      (`usage.py check`, `tools/tests/test_usage.py`), as for `PLAN.md`'s generated
      section.
- [x] Kept current (the owner, 2026-12-23: "the usage examples would be kept up-to-date
      as code changes, too, always representing the best showcase of the individual
      library"; `plan/rules.md`, "Usage stays the best showcase"). Checked, not only
      asked: once a component has a `USAGE.md`, `check_release.py` (and so `check.py gate`
      and `ci.sh release`) refuses a guide whose code blocks are not examples its tests
      run, an example no test runs, and a change to the component's public headers in a
      branch that leaves its guide and examples untouched without a line saying why in the
      CHANGELOG (`Usage guide unchanged: <why>`, a line the branch adds); the guide's
      examples run in the outer tier as its own tests. A change of comments or layout, and
      what a merge or a rebase brought from main, ask for nothing. Tests:
      `tools/tests/test_usage_current.py`, `tools/tests/test_check_release.py`.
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
