# Self-review: Hyper-V's decision record and enlightenments on QEMU/KVM

## Header

- Date: 2026-12-22. Task: batch 1 of phase 13g (M9): decision 0200, a new `hal/hyperv`
  (detection, hypercall page, reference TSC page, SynIC, synthetic timers), and
  `hal/x86_64`'s hypervisor-leaf search and local APIC fallback.
- Plan items: `plan/phase-13g-virtual-machines.md`, the decision record and
  "Enlightenments on QEMU/KVM" with its two sub-items.
- Branch: `hyperv`, not merged when this was written. The PC's lead reviewed it at
  7112a305d and found no defects; the benchmark numbers and the leaf search's cost were
  added after that.

### For the lead who merges

- `showcases/hello-web.md`'s image numbers drift with this branch, and the brief kept me
  from editing the file. Code goes from 1,094,426 to 1,094,554 bytes, "Boot and platform"
  from 29.7 to 29.8 KB, "Read-only data" from 113.6 to 113.7 KB, and "Headers and
  alignment" from 2.8 to 2.5 KB. `hello_web.efi` stays at 1,464,832 bytes. Refresh with
  `tools/readme_image.py measure --build`, after both branches are in: `gheap` moves
  these numbers too if it changes the image.
- The first `check.py gate hyperv` at 7112a305d failed in `deps`: 1 of 1271 tool unit
  tests. I do not know which: two more gates and `ci.sh deps` ran in the same background
  command and overwrote `build/ci-logs/deps.log`. `deps` passed four times straight after
  at the same commit. The cause is unknown, not established as a flake. If it comes back,
  copy that log before running anything else.
- `deps` can also be very slow on this PC: 842 s once, against 83 s. Ubuntu's login profile
  sets `DEBUGINFOD_URLS`, so `llvm-symbolizer-20` asks debuginfod.ubuntu.com about the
  binaries `tools/tests/test_symbolize.py` builds, and waits. Its ten tests took 6.6 and
  33 s with the variable and 1.3 s both times without it; in a full run of the tool tests
  its four slowest took 226 of 294 s. A slow answer may also explain the lost failure, which
  I have not shown. I did not change `tools/symbolize/symbolize.py`; until it clears the
  variable for its child process, run `DEBUGINFOD_URLS= tools/ci.sh deps`.
- The PC lead's trial merge of `hyperv` with `gheap` conflicts in three files. In
  `platforms/x86_64-uefi/CHANGELOG.md` both sides' lines stay. `PLAN.md` and
  `design/decisions/README.md` are generated: both sides' lines stay there too, through
  `tools/plan.py resolve` and `tools/indexes.py write decisions`.

## Process

- The order was right: the decision record, then the `hal/x86_64` seam, then the library
  on a host model, then the images. The footprint diff ran at the first build of the seam
  and its +128 bytes of code never moved, so nothing was redesigned for cost.
- I should have booted a probe against `hyperv-testdev` before writing the demo's message
  test. The device has rules only its source and KVM's show (one interrupt route per SINT,
  one staged message, payloads under 240 bytes, a third post overwriting the kept one).
  I learned them from a hung `hyperv_direct_qemu`.
- The cost of `find_hypervisor_leaves` where nothing answers was the lead's question, not
  mine. I measured the search's bytes and never its time, though each step is a VM exit:
  about 1 ms a search here, twice on the first core. A "what does this do at run time on
  the target we cannot test" line belonged beside the footprint numbers.
- The short fuzz run and the 20 repeat rounds came after the gates. The fuzz run then
  collided with the quiet window and had to be stopped and repeated. It takes two minutes
  and belonged with the first commit of the fuzz target.

## Inefficiency

- The three gates and `ci.sh deps` ran the same `deps` step four times (84, 110, 84 and
  83 s) at one commit, about six minutes in all, for one answer. `check.py gate` takes
  several components separated by commas and runs lint and `deps` once: I ran it three
  times instead, which also lost the failed log.
- The hyperv gate was run twice because of the lost log above; its `deps` step alone took
  181 s the second time.
- Two passes went on old overlong lines in `tools/test-runner/qemu_run.py`, which
  `py_lint.py` reported a few at a time as I touched the file.

## Rework

- The SINT shared by messages and events (above): a wrong assumption about KVM, fixed by
  giving each its own source.
- `hyperv_smp_demo` counted bells that may coalesce under load. Each ring now waits until
  the peer took the one before. The cause was a test that assumed interrupts queue.
- Three of `hal/hyperv`'s 45 mutants survived the first run. One (#41) showed a weak test:
  KVM wakes a halted core without an interrupt while a timer's message cannot be
  delivered, so "it woke up" proved nothing, and the demo now counts timer interrupts. One
  needed the model to set reserved flag bits (#27), as KVM does. One was not a valid
  mutant (#24).
- GCC refused `unsigned __int128` under `-Wpedantic` where Clang took it: the known rule
  (build a new header on both compilers first), applied one step late.
- The README named `tests/mutations.json` a commit before the file existed, which failed
  the release step once.
- I first ran the timing loop without `qemu_run.py`'s required `--image`: ten runs that
  only printed a usage error.

## The work product

- `hal/hyperv`'s classes are templates over a register-access policy, so the host tests,
  the fuzz target and the benchmark run the guest's own code against a model. That shape
  should carry over to VMBus.
- The fallback seam (`vtr_local_apic_fallback`, a weak symbol) keeps an image that does
  not select it free of xAPIC code. Its limit: an image using both the interrupt hook and
  the xAPIC fallback fails to link. A named error would be better than the linker's; not
  worth doing until an image wants both.
- `kvm_features()` searches again on every call. Searching once a boot would halve the
  first core's cost and remove every other core's. I left it, since the brief asked for no
  redesign and the cost on a real host is unknown; the open sub-item carries the numbers.
- None of this has run on a real Hyper-V. Decision 0200 and the README say so. The first
  boot there should compare `hyperv_demo`'s output line by line with the QEMU one.

## Scripts and tools

- `ci.sh deps` could print the names of failed unit tests in its summary. The tail it
  prints ends with `FAILED (failures=1, skipped=8)` and the tests' own noise, but no
  `FAIL:` line. Keeping the last failed log under another name would do as well.
- A repeat mode for QEMU tests (`check.py test NAMES --repeat 20`, one summary line and
  the first failure's output) would replace the shell loop I wrote.
- `check.py test` gives no way to see a passing QEMU test's serial output, so timing the
  search needed `qemu_run.py` by hand.

## Instructions

- The worker file always writes the gate as `check.py gate NAME`, and never says that it
  takes a comma-separated list. I read `gate -h` only while writing this.
- The worker file's rule on QEMU items ("boot a probe image on every architecture before
  writing the feature") is about platform calls. It should also name QEMU's test devices.
- The brief's "report the drift; don't commit an edit" for `showcases/hello-web.md` was
  clear, and avoided a conflict between two branches.

## Recommendations

- agent, CLAUDE.md: write the gate as `check.py gate NAME[,NAME..]`, which runs lint and
  `deps` once for all of them.
- script: `ci.sh deps` names the failed unit tests in its summary, and a failed log
  survives the next run.
- script: `symbolize.py` clears `DEBUGINFOD_URLS` for `llvm-symbolizer`, with a test: a tool
  test must not depend on, or send build ids to, an outside server.
- script: `check.py test --repeat N` for QEMU tests.
- rule (`drivers.md`): a QEMU test device or a KVM emulation gets a probe boot, and a
  reading of its source, before a test is written on it.
- rule (`drivers.md`): code that leaves the guest (CPUID, MSRs, port I/O) in a loop states
  its count and its measured time, as a footprint states its bytes.
- agent: run a new fuzz target for two minutes at its first commit, not at the close-out.
- code: search for KVM's leaves once a boot, if the real host shows the cost matters.
