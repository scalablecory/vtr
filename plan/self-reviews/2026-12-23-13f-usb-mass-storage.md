# Self-review: USB mass storage

## 1. Header

- 2026-12-23. Phase 13f, "USB classes": `usb::msc::disk`, decision 0232, and the stick's
  row of 13k's check sheet.
- Branch `pi`, a95e89873 to cea0871b1, then the fixes from 2ac5e87f5 on. Reviewed on the
  branch by this PC's lead before its push; not merged into main when this was written.
- The lead's notes: two faults. The stick demo would have overwritten sticks with data on
  them, and the sheet called it safe. A stick with 8-byte bulk packets could not work.

## 2. Process

- The transport was built well: a strict model first, the block contract over three
  controllers, and QEMU as the second opinion.
- The demo was treated as an accessory of the driver. It is the only part that writes to
  something the owner may value, and it got no review of its own. I would now write down
  what a demo may destroy, and how it knows that it may, before its first write.
- **Why the blank test looked safe.** I asked what a used stick has in its first block,
  and thought of what I knew: partition tables, FAT and exFAT, which all have a signature
  there. So "zeros" read as "nothing". I did not ask the opposite question, what can leave
  the block zero. ext4 does, and so do LVM and btrfs.
- **The tests could not show it.** Every disk in them was either empty or write-protected.
  No case had data that had to survive.
- **What would have caught it:** one test with a disk that must not change, made by the
  tool an owner would use (`mkfs.ext4` on the whole image takes a second). Or the SD demo
  beside it, which writes only to a card of its own test pattern: I had read it, and took
  the weaker rule because a blank stick is easier to make.

## 3. Inefficiency

- The nine writing and reading QEMU tests cost under 2 s each. Time was no reason to leave
  the unchanged-disk cases out.
- A measurement pause came between writing the second fix and building it. The edits sat
  unbuilt meanwhile, and one of the four new tests was wrong (section 4).

## 4. Rework

- **The rule for writing** (the lead's finding): now a text that the owner puts there,
  with zeros after it to 64 KiB, so that an old mark does not count once the stick is in
  use.
- **The status's room** (the lead's finding). `start()` accepts packets from 8 bytes and
  `status()` had room for one packet. The tests took each speed's usual size, not each
  size that the code accepts.
- **A third fault, which the 8-byte cases found:** packets under 64 bytes made the driver
  lend parts of a cache line. The simulated host's `check_dma_lines` reported it at once.
- **A test that injected nothing.** QEMU's `blkdebug` raises `read_aio` only from formats
  such as qcow2. On a raw image the event is `none` with `iotype=read`. The test failed
  because it also asks for the image to be unchanged and for the error's text.
- **A comment that was not true.** I wrote that fdisk keeps the text at the start of the
  disk. Tried on an image, fdisk and `mkfs.ext4` both cleared it. The comment now names
  mdadm and ZFS, from their documented layouts; neither tool is installed here.
- Two mutants survived in the first run (a phase error, a residue with all the data
  moved), and the release step refused a test's file name after all entries named it.

## 5. The work product

- `packets_for` returns the lease itself, so room and cache lines are decided in one
  place. The first version should have had it: ECM and the hub watcher have the same two
  rules, each written out on its own. Sharing it would touch working code for no gain now.
- The mark's text is in three places (the demo, its CMake file, the sheet), named in a
  comment. A test that read the sheet would be more than it is worth.
- The model now sends a command and a status in as many packets as they need. It accepted
  only whole ones before, so no test could have shown the fault, whatever sizes it ran.

## 6. Scripts and tools

- `qemu_run.py` gained `--disk-text` and `--disk-unchanged`. The second belongs to any
  demo that has a disk image; the SD demo's card image could take the same check.
- `footprint.py diff` takes one target at a time (plan/tools.md D1 has it).
- `mutate.py --estimate` still says about five times what a run takes.

## 7. Instructions

- `.claude/rules/drivers.md` says "what the model cannot do, no test or fuzz run says
  anything about". It fits the small packets exactly, and I had read it.
- No rule speaks of what a demo may destroy on real hardware.
- The brief for a paused worker says to reply and end the turn. This harness then asks for
  the final report at once, so the pause cost an interim report.

## 8. Recommendations

- **Rule** (`drivers.md`): a demo that writes to a medium needs an explicit mark on it, is
  tested on one that it must leave alone, and never concludes from emptiness.
- **Rule** (`tests.md`): where code accepts a range (packet sizes, block sizes), a test
  runs at the smallest accepted value, not only at the usual ones.
- **Rule** (`tests.md`): a test that injects a fault also checks something that only the
  fault can cause.
- **Prompt:** a review of a hardware check sheet asks of each command and each row what it
  can destroy.
- **Code:** ask the same of the other demos that write to a medium
  (`platforms/x86_64-uefi/demo/hyperv_devices_demo.cpp`, `examples/storage-demo`).
