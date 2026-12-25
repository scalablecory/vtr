# Self-review: driver-apis, the Pi's network socket and a disk with a limit

## 1. Header

- Date: 2026-12-25. Plan: 12m batch 15, the guides of `usb` and `sdhci` with `fat::drive`,
  and step 7 of decision 0246. Branch `driver-apis`, bc7ed55ba, merged as dfc56723e.
- The lead's notes: conflicts in the probe's list in the root `CMakeLists.txt` and in
  generated files. No fix was needed. After the merge the components' tests, the link
  probes, the QEMU guides and `ci.sh outer` (353 s) passed.

## 2. Process

- **Asking QEMU before building was worth it.** The brief expected `lan95xx` on QEMU's Pi,
  which has no such chip. One look at its device list led to the second adapter, whose
  driver the tree already had.
- **The new code went into the freestanding probe late,** after its tests, its examples
  and its mutations. The probe then showed that `lan95xx` had never compiled for a 32-bit
  target.
- **The probe that I had to add to was built, and its sibling was not.**
  `device_probe.cpp` is in `vtr_freestanding_probe`, which I built on four targets.
  `freestanding_link_probe` also has `driver_options.cpp`, which instantiates
  `usb::sockets` whole. It failed in the gate on all five presets.
- **The guide of `lan95xx` was rewritten in one go and compiled at the end.** It compiled
  at once, since `raspberry-pi`'s example had settled the shape before.

## 3. Inefficiency

The closing gate took 1,840 s, and its repeat for three components 612 s. The step times
are from its logs.

| What | Seconds | What would have saved it |
|---|---|---|
| `deps`, run in each of the four calls | 457, of which 324 for nothing | one call with all ten components |
| `bcm2835` whole: tests on three compilers, and its standalone build and tests | 447 | see below |
| the rest | about 1,070 | |

- **Those two alone bring it to about 18 minutes.** I split the gate into four calls to
  see failures early, and then read the log only at the end. The split bought nothing.
- **`bcm2835` had one more answer in a test model.** Its own tests do not ask for it. The
  test that does is `raspberry-pi`'s, which ran anyway. `--only lint,release`, and its
  test on one compiler, would have been in proportion.
- **The repeat was avoidable.** The link probe on five presets takes 43 s, `usb`'s frame
  budgets 2 s, `executor`'s release step 17 s. All three belong right after the commit
  that changed them. My loop had the tests of a component, and not its `_frames` test.
- `hello_web_qemu` on kvm-x86_64-1core ran 22 s to be skipped: this PC has no curl with
  HTTP/3. The worker file lists that now.

## 4. Rework

- **Nine of 23 new mutants were not killed at first,** in the specs of `virtio` and
  `raspberry-pi`. One hung. The other eight were of three kinds:
  - The oracle was on the wrong driver (three). `lan95xx` stops itself when it is lost, so
    only the CDC-ECM adapter shows whether the socket does its part.
  - The test did not reach the line (three): requests exactly one second apart, which is
    the period of the look; frames refused only while no chip was there; no adapter that
    waited.
  - No model reaches a state in which the line matters (two). They are marked so.
- Before that, two mutants did not compile. One of them kept the oracles of twelve others
  from running, which the log says in one line that I read late.
- **A comment was wrong, and only a mutant showed it.** It said that the driver's task
  ends at a shutdown. It ends for an adapter that says nothing of its cable.
- **Documents said three, five and "small" for the frames of `run()`.** Measured, there
  are six. A number of frames goes into a text after `frames.py list`, not before.
- `string(CONCAT)` in a CMake file made the mutation check skip a whole preset's test
  names. It says so in a line that does not fail anything.

## 5. The work product

- **`network_socket` is not of the shape of the other four objects.** It is a taker and a
  task, not a `start()` and a look each second. So the shared part that the last review
  hoped for would serve `nvme::drive`, `virtio::timed_disk` and `e1000::card` at most. The
  first two share a rule (a limit for all, a look each second) and about 30 lines.
- **A program still runs too many tasks:** the sockets, the network, the receive loop, the
  address. Both guides name that as a wish. It is the next thing that a reader would
  feel, more than `pi::interrupts`.
- The default adapter has met only a model that I wrote from the same manual. Nothing but
  a real Pi 3B changes that.
- `on_line` finds out by the return type whether a device wants to be acknowledged. That
  is a convention, and a device whose `acknowledge()` returns nothing is silently polled
  only. A named concept is there; an error for that case would be better.

## 6. Scripts and tools

- `check.py gate` could say before it starts what each component costs, by the last run's
  times, and which steps its changes can affect. A component whose change is only in
  `testing/` would show as the most expensive one.
- `check.py gate` could stop after a failed link probe, which is shared by all: it failed
  in four calls, one after the other, with the same error.
- `mutate.py --check-spec` prints "tests of PRESET unchecked" and ends well. For a preset
  that the branch changed it should fail.
- `mutate.py`: an entry that does not compile should not keep the others from running.

## 7. Instructions

- The worker file's "Building on a shared machine" names `vtr_freestanding_probe` for a
  new header. It should name `freestanding_link_probe` beside it, for a change to a class
  that is there already.
- `.claude/rules/toolchain.md` says that `freestanding_link_probe` finds missing runtime
  functions. It also finds a template that does not compile for a second set of arguments,
  which is what happened here.
- "Limits that always hold" came while my gate ran. Its 20 minutes for the end of a batch
  are right, and the table above says how this batch would have met them.

## 8. Recommendations

- [agent] One gate call for all components of a batch: each call runs `deps` again.
- [agent] After a change to a public template: its `_frames` test, and
  `freestanding_link_probe` on one 32-bit and one 64-bit preset, in the same commit.
- [agent] A component in which only `testing/` changed gets `--only lint,release` and its
  tests on one compiler; the components that use the model run anyway.
- [script] `check.py gate`: an estimate for each component before the run, and a stop when
  the shared link probe fails.
- [script] `mutate.py`: an entry that does not compile leaves the others running, and
  `--check-spec` fails when it cannot read a changed preset's tests.
- [rule] `tests.md`: with two implementations behind one object, each line of the object
  is tried with the one that does not do the same by itself.
- [code] One `run` for the takers of `usb::sockets`, and one for a network.
- [code] `on_line`: refuse a device whose `acknowledge()` it cannot use.
