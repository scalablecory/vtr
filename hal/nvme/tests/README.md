# nvme tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/nvme/tests/mutations.json`).

## nvme_test

`tests/nvme_test.cpp` against the simulated controller
(`vtr/nvme/testing/sim_controller.hpp`), which checks the driver's own rules (queue and
PRP alignment, entry sizes in CC, doorbell values, transfers within MDTS and the
namespace) and reports any it breaks:

- the geometry and initialization;
- the block contract with a volatile cache, without one (no Flush sent), with 4 KiB
  blocks and a doorbell stride, with a queue of four entries, and with completions held
  and reversed;
- a PRP list from a misaligned start and PRP2 as a page; FUA and Flush on the wire;
- failure statuses; a write-protected namespace;
- forged completions (a tag not in flight, a stale generation, another queue, a repeat);
  a head pointer out of range; the stale phase; a full queue of forged entries; a full
  queue;
- a DMA mapping refused; an abandoned request; shutdown with a request in flight, and a
  program that starts the driver again when the shutdown wakes it;
- a controller that never disables (DMA stopped, a late answer not written); a fatal
  status; a controller that never becomes ready, never answers an admin command (the wait
  reads a register each turn), fails or goes away in one, answers stray ones, fails one,
  is absent or unusable;
- a doorbell stride past an 8 KiB register window and an MDTS below one block refused,
  the bounds themselves accepted;
- the namespace chosen or missing; identify data with metadata, a bad block size or
  format index; a controller left enabled by firmware; the PCI register window; a second
  probe of one object, taken, refused, and under a driver whose DMA is on (a panic).

## nvme_drive_test

`tests/nvme_drive_test.cpp`: `drive` on a simulated PC (`vtr/nvme/testing/sim_pc.hpp`),
whose clock is simulated and whose late answers come only when somebody looks:

- the words, codes and kinds of the errors; the options' bounds;
- a start, one that takes 20 seconds while another task runs, and every way to fail: a
  table of faults, a drive that goes mute or is pulled out after each command of the start,
  no memory, no interrupts. After each, no memory is held, no DMA is on and the next start
  works;
- the limit on requests, which an answer in time moves; the buffers are back and the drive
  writes to none;
- interrupts: a line that never fires, one lost interrupt, two drives on one line, one MSI
  message for many answers, and how often the program wakes with a line and without;
- a drive that is pulled out, reset or breaks while requests are out, and starts again;
- `find_medium()` on one that runs, one that was mute, and with a stop;
- a `flush()` that fails once after unconfirmed writes, across another start too, and not
  without a volatile cache;
- `shutdown()` with requests and in a start, a start whose task is destroyed, and a start
  at another drive.

## nvme_fuzz

Drives identify data (with a doorbell stride and register window from its first byte;
init must keep transfers within MDTS and doorbells mapped) and the controller's answers
with the fuzzer's bytes.

## QEMU

`storage_demo_uefi` (`examples/storage-demo`) runs the block contract on the namespace of
QEMU's emulated controller, formats a FAT volume on it and writes a file that the host
then checks with fsck.fat and reads with mtools.
`guides_nvme_qemu` (`platforms/x86_64-uefi`) boots `examples/nvme_pc.cpp` on two
controllers, one with 4096-byte blocks, and checks that the drives' interrupts woke the
processor and that the first disk is unchanged.

## Equivalent mutants

- The free-tag check in `submit`: the op_table, sized QueueDepth, already refuses a
  request past the depth, and with fewer queue entries the submission-queue check does.
