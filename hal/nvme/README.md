# nvme

Status: experimental (0.1.0). Decision 0051.

An NVMe driver (NVM Express Base 2.0, NVM Command Set 1.0) for one namespace of a
controller: `nvme::device<Registers, Dma, QueueDepth = 32>` is an `io::block_device` and
an `io::event_source`, polled, over one I/O queue pair. It reaches the controller through
the `nvme::registers` concept (32-bit register reads and writes, and turning the
controller's bus mastering on and off) and maps buffers through a `machine::dma_domain`.

- `vtr/nvme/nvme.hpp`: the driver; `nvme::pci_registers<C>` (BAR0 of a PCI function of
  class 01h/08h/02h, mapped through a `pci::host_bridge`, at most 64 KiB, accesses past
  it reading all ones); `parse_cap`, `parse_identify_controller`,
  `parse_identify_namespace` and `decode_completion`, the parsers of what the controller
  writes.

Example: `examples/nvme_example.cpp` (the driver over the simulated controller). On QEMU:
`examples/storage-demo`, which drives QEMU's `-device nvme` with it.

Untrusted input: what the controller writes (completion entries, identify data, register values), fuzzed by `nvme_fuzz`
Footprint gate: `nvme_footprint`, `m1_footprint_uefi`

## Initialization

`init(regs, dma, memory, config)`: CAP is read (all ones: `absent`; no NVM command set,
or a minimum page size above 4 KiB, or MQES 0, refused; a doorbell stride that puts the
I/O queue's doorbells past the registers mapped, `registers::mapped()`, is refused with
`doorbells_unmapped`, since a write there would be dropped and every command would wait
for ever); the controller is disabled (CC.EN
cleared, CSTS.RDY awaited 0: a controller firmware left running is taken over), the
admin queues set (8 entries each), and it is enabled with 64-byte and 16-byte entries
and 4 KiB pages (CSTS.RDY awaited 1; CSTS.CFS fails with `controller_fatal`). Then, one
admin command at a time: Identify Controller (the entry sizes it supports must include
64 and 16 bytes), the active namespace list unless `config::nsid` names one, Identify
Namespace (an inactive namespace, a format with metadata, a block size outside 512 B to
64 KiB or a format index past the table is refused), Set Features Number of Queues (one
pair), Create I/O Completion Queue (no interrupts) and Create I/O Submission Queue, both
physically contiguous. Every wait is bounded by a poll count (`config::ready_polls`,
`admin_polls`, `shutdown_polls`; seconds at a hypervisor's MMIO exit cost), and every
failure after enabling disables the controller and stops its DMA before the memory is
released.

The geometry: the namespace's block size and count; `max_transfer_blocks` from
`config::max_transfer_bytes` (128 KiB by default, at most 256 KiB), MDTS and NLB's 16
bits (an MDTS smaller than one block is refused with `transfer_too_small`, so every
request stays within MDTS); `buffer_alignment` 4 (PRP1 must be dword aligned); `queue_depth` min(QueueDepth,
queue entries - 1), the queue entries min(the next power of two above QueueDepth, MQES +
1); `read_only` from the namespace's write protection; `volatile_cache` from VWC;
`native_fua` true.

## Ownership and lifetime

The DMA memory given to init (`memory_needed` bytes, 4 KiB aligned: the four queues, an
identify page and one PRP list of 64 entries per command) is mapped once and kept until
`shutdown()`. Each request is an `io::op_table` slot: the lease is mapped for its
direction when the command is submitted and unmapped when its completion arrives, so a
request whose awaiter is gone still owns its buffer until the controller answers.
`shutdown()` (also the destructor) and `check_device()` shut the controller down (CC.SHN,
so it writes back its cache; bounded), disable it (bounded) and then always stop its DMA
(`registers::stop_dma`: PCI bus mastering off) before failing the requests in flight
(`closed`, `io_failure`) and giving their buffers back: a controller that never disables
still cannot write a buffer after it is returned.

## Completions

Taken by phase tag from the head of the completion queue, at most one queue's worth per
`poll()`, the head doorbell written before the command's waiter is resumed. The command
identifier is the command's tag and a per-tag generation, so an entry naming a tag not in
flight, a stale generation or a repeated completion is counted (`bad_cid`) and ignored;
an entry for another submission queue is ignored (`bad_sq_id`); a submission-queue head
pointer that is not between the old head and the tail is not taken (`bad_sq_head`), so
it cannot make the driver overwrite commands the controller has not fetched. A status
other than success fails the request: Invalid Command Opcode and Namespace Is Write
Protected as `unsupported`, any other as `io_failure`. An entry written with the stale
phase is not new and is not taken.

## Cancellation

Not forwarded (no Abort): a canceled request completes when the controller answers, as
the contract allows. A controller that stops answering is recovered with `shutdown()`.

## Limits and frames

QueueDepth commands in flight (32 by default, at most 1023); one namespace per
`device` (a second needs a second device on another controller, or a shared queue pair,
which is not supported); 256 KiB per transfer. No allocation; no coroutine frames of its
own (the awaiters are `io::slot_awaiter`s in the caller's frame).

## Known hazards

- **A lost completion is not timed out**: a request whose completion never comes waits
  until the composition calls `shutdown()` or `check_device()` finds the controller
  failed; the driver has no clock. Compositions that need a bound put a deadline on
  the request and shut the controller down when it passes (Abort is not issued).
- **Polled only**: no MSI-X or pin interrupts; a composition polls `poll()` from its
  event loop, which costs a memory read per poll when idle.

## Not supported

Interrupts (MSI-X), several I/O queue pairs (one per core), Abort, namespaces with
metadata or protection information, scatter-gather lists (SGLs), Dataset Management
(trim), Write Zeroes, Compare, reservations, zoned namespaces, controller memory buffers,
host memory buffers, namespace management, firmware update, and the asynchronous event
request (a namespace or controller change is noticed only by `check_device()`).

## Verification
Mutation specs: `tests/mutations.json` (`tools/mutate.py --spec`; the DMA barriers).

`nvme_test` against the simulated controller (`tests/sim_controller.hpp`), which checks
the driver's own rules (queue and PRP alignment, entry sizes in CC, doorbell values,
transfers within MDTS and the namespace) and reports any it breaks: the geometry and
initialization; the block contract with a volatile cache, without one (no Flush sent),
with 4 KiB blocks and a doorbell stride, with a queue of four entries, and with
completions held and reversed; a PRP list from a misaligned start and PRP2 as a page;
FUA and Flush on the wire; failure statuses; a write-protected namespace; forged
completions (a tag not in flight, a stale generation, another queue, a repeat); a head
pointer out of range; the stale phase; a full queue of forged entries; a full queue;
a DMA mapping refused; an abandoned request; shutdown with a request in flight; a
controller that never disables (DMA stopped, a late answer not written); a fatal status;
a controller that never becomes ready, never answers an admin command, answers stray
ones, fails one, is absent or unusable; a doorbell stride past an 8 KiB register window
and an MDTS below one block refused (P12S-23, P12S-24), the bounds themselves accepted;
the namespace chosen or missing; identify data
with metadata, a bad block size or format index; a controller left enabled by firmware;
the PCI register window. `nvme_fuzz` drives identify data (with a doorbell stride and
register window from its first byte; init must keep transfers within MDTS and doorbells
mapped) and the controller's answers with the fuzzer's bytes. On QEMU: `storage_demo_uefi` runs the block contract on the
namespace of QEMU's emulated controller, formats a FAT volume on it and writes a file
that the host then checks with fsck.fat and reads with mtools.

Mutations (`tools/mutate.py FILE --from A --to B nvme_test`, on `nvme.hpp`), each
killed: the generation check on the command identifier; completions for another queue
ignored; the head pointer bounded by the tail; the phase tag deciding what is new, and
its flip at the wrap; `stop_dma` before buffers return; the FUA bit; a PRP list past two
pages; no Flush without a volatile cache; metadata formats and a format index past
NLBAF refused; CSTS.CFS at enable; the unsupported status mapping; the shutdown
notification; stray admin completions skipped; `check_device` finding CFS; the disable
before taking over an enabled controller; the doorbell-window and MDTS refusals at init
(P12S-23, P12S-24). One survives as an equivalent mutant: the
free-tag check in `submit` (the op_table, sized QueueDepth, already refuses a request
past the depth, and with fewer queue entries the submission-queue check does).
