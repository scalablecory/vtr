# Self-review: SD high speed, USB hub hot-plug and three review fixes (13f)

## Header
- Date: 2026-12-23. Plan items: 13f's high speed by CMD6, a hub's status-change endpoint,
  P13BU-13 and P13BS-10; with them exFAT's repair, the GPSDO HAT's SPI pump and `edf_avar`
  from the whole-repository review.
- Branch `pi`, accepted by the coordinator at d25605330 and pushed; the Linux lead merges
  it into main.
- Merge notes: no conflicts, nothing to fix. The coordinator ran `exfat_test` with
  exfatprogs from a scratch folder: 24 of 24 on linux-gcc and linux-clang.

## Process
- **The hub tests were written before the list of mutants they had to kill.** The first
  mutation run of the hub commit had 36 entries: 25 killed, 9 survived, 2 invalid. No
  survivor was a library defect. They had three causes:
  - *The starting state hid the fault.* A cleared keyboard or notification endpoint
    restarts at DATA0; the tests halted it after an even number of packets, when DATA0 was
    next anyway. The same with a device whose connection change was already pending, so
    that the watcher found it with or without its first look at every port.
  - *The end state was right by another route.* A lost device's port, or one whose device
    the sink refused, was checked by what the watcher reported, not by the port. The model
    now counts port disables (`disables`), and the refusing sink's port is looked at.
  - *Nothing counted.* A change bit left set, or a read longer than a packet, costs extra
    reports and changes no outcome. The tests now count the reports.

  Each is a question to ask of a test before it runs: would this pass if the state had
  never been changed, is the effect itself looked at, and how many steps did it take?
- The exFAT cases failed at first for a reason in the test: they mounted the fixture's own
  disk, whose device keeps a copy of the medium, so it never saw the damage. Every older
  case mounts a copy. I had not read `harness.hpp` before writing them.
- I read exFAT's repair as "delete a cross-linked set" and only described the loss of the
  files after it as a hazard. The coordinator was right to call it a defect: a repair that
  deletes a sound file is not a documented limit.

## Inefficiency
- The release step ran at the end of the batch, though the worker file says to run it after
  each library's first commit. It refused two test file names
  (`tests/<component>_<topic>.cpp`), one from the hub commit. The second gate took 209 s,
  for two renames. `gate NAME --only release` takes 4 s.
- The first closing command named a component that does not exist (`usb-hid`), so the gate
  ended at once and the QEMU tests ran first. `check.py list` before a long command.
- The hub mutation run was estimated at 30 minutes and took under 5.
- `rewrap.py` and the 90-column rule for Markdown cost several small runs, as before.

## Rework
- The mutations above: 16 entries run again (2m9s) after the tests were strengthened.
- The `edf_avar` guard was moved into the existing condition: the header is at its
  recorded size and may not grow by one line. `size_check.py` first, as the worker file
  says, would have shown it.
- The mutation entry for `edf_avar` named `stability_test`; the case is in
  `confidence_test`.

## The work product
- `hub_watcher` has no composition, so its code is proved on a model and one demo image.
- `send_waiting()` over a ring with `peek()` is the shape the SPI pump should have had from
  the start. The UART paths of `rp2350_board.hpp` still have no host test.
- The simulated host's central toggle check (`toggle_mismatches`) found nothing new, but
  every class driver's test now has it for nothing.

## Scripts and tools
- `mutate.py --estimate` was about six times too high for a spec whose oracles share one
  binary.
- `check.py gate` exits 0 through a pipe to `cut`; the verdict has to be read in its text.

## Instructions
- The worker file's "Run the release and lint steps of each component that gained a file
  right after its first commit" was right, and I did not follow it.

## Recommendations
- rule (`tests.md`, "Cases"): before a test of a reset, clear or first look, put the state
  where the untouched code would be wrong (an odd packet, an acknowledged change).
- rule (`tests.md`): when a fault costs only repeated work, the test counts the steps.
- script (`check.py lint`): report a test file name that `check_release.py` would refuse.
