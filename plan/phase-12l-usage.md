# Phase 12l: Usage, for every library (M5c)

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

**Reached when** every component below has its usage guide and its tested examples, each
graded by the rubric, and each component graded "informed demo" has its 12m item with its
target example and the friction list that grade rests on.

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

  Every code block in the guide is a tested example, never prose code.
- **Examples in `examples/`,** each a real-world scenario, not an API tour: a program a
  person would write, registered with `vtr_example`, built and run by a ctest case that
  checks what it prints. The first is the guide's first program. A component that already
  has examples keeps those that still serve, rewritten to the guide's standard.
- **A grade, by the rubric below,** recorded in the guide's last section ("Where it
  stands") and in the component's 12l line: **shippable**, or **informed demo** with the
  friction list that kept it from shippable.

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

## How the work runs

- Batches by area, in the order below (most-used first). Each batch's worker writes the
  guides and examples of its components, grades them and opens their 12m items. Writing a
  guide does not change an API: a friction is recorded, not fixed here, so the grade
  describes the API as it is.
- A guide's examples run in the outer tier as the component's own tests.
- The intent review runs on each batch's guides with the rubric and the owner's words
  above.

## Items

- [ ] Batch 1, core and I/O: `core`, `coro`, `executor`, `async-io`, `simulation`,
      `buffer`, `pools`, `arena`, `allocators`, `gheap`, `sync`, `log`, `telemetry`,
      `random`, `time`, `charconv`, `parse`, `wide`, `fmath`, `linalg`, `throw-trace`,
      `unwind`, `cxxabi`, `core-cache`.
- [ ] Batch 2, the web stack: `http`, `web`, `web-json`, `json`, `uri`, `http2`, `http3`,
      `qpack`, `field-coding`, `quic`.
- [ ] Batch 3, the network stack: `ethernet`, `ip`, `udp`, `tcp`, `netstack`, `phy`,
      `dhcp`, `dhcp6`, `dns`, `mdns`, `linklocal`, `ntp`.
- [ ] Batch 4, security: `crypto`, `tls`, `tls-stream`, `x509`, `x509-crypto`.
- [ ] Batch 5, storage: `block`, `partition`, `fat`, `exfat`, `sd`, `sdio`, `flash`,
      `spi-nor`.
- [ ] Batch 6, time: `timebase`, `clocksim`, `estimation`, `oscillator`, `robust`, `servo`,
      `stability`, `gpsdo`, `hatproto`, `nmea`.
- [ ] Batch 7, platform: `machine`, `regs`, `devicetree`, `acpi`, `pci`, `topology`,
      `serial-bus`, `i2c`, `spi`, `i2s`, `gpio`, `pwm`, `adc`, `usb`.
- [ ] Batch 8, media: `audio-sample`, `audio-process`, `audio-dynamics`, `audio-meter`,
      `audio-transition`, `gain-curve`, `signal-envelope`, `signal-filter`,
      `filter-design`, `color`, `contour`, `text-grid`, `wav`.
- [ ] Batch 9, the hosted and hypervisor backends: `hal/linux`, `hal/windows`,
      `hal/uefi`, `hal/virtio`, `hal/hyperv`.
- [ ] Batch 10, CPUs and SoCs: `hal/x86_64`, `hal/aarch64`, `hal/arm`, `hal/cortex_m`,
      `hal/riscv`, `hal/barrier`, `hal/bcm2835`, `hal/rp1`, `hal/rp2350`, `hal/sifive`.
- [ ] Batch 11, device drivers: `hal/e1000`, `hal/lan95xx`, `hal/cadence`,
      `hal/designware`, `hal/dwc2`, `hal/xhci`, `hal/sdhci`, `hal/nvme`, `hal/sciosense`,
      `hal/skyworks`, `hal/ti`.
- [ ] A component added after this list gets its guide and grade in the batch of its area
      (`tools/check.py list` is the list to compare against at each batch).
- [ ] An index, libraries/USAGE.md (new): one line per component with its grade and a link
      to its guide, and in the root README a pointer to it.
- [ ] Kept current (the owner, 2026-12-23: "the usage examples would be kept up-to-date
      as code changes, too, always representing the best showcase of the individual
      library"; `plan/rules.md`, "Usage stays the best showcase"). Checked, not only
      asked: once a component has a `USAGE.md`, `check_release.py` (and so `check.py gate`
      and `ci.sh release`) refuses a guide whose code blocks are not examples its tests
      run, an example no test runs, and a change to the component's public headers in a
      branch that leaves its guide and examples untouched without a line saying why in the
      CHANGELOG; the guide's examples run in the outer tier as its own tests. The
      merge-worker brief template and `vtr-worker.md` say a change updates the guide.
