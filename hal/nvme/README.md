# nvme

Status: experimental (0.1.0). Decision 0051.

Names: target `vtr::nvme`, include `<vtr/nvme/...>`, namespace `vtr::nvme`.

An NVMe driver (NVM Express Base 2.0, NVM Command Set 1.0) for one namespace of a
controller: `nvme::device<Registers, Dma, QueueDepth = 32>` is an `io::block_device` and
an `io::event_source`, polled, over one I/O queue pair. It reaches the controller through
the `nvme::registers` concept (32-bit register reads and writes, and turning the
controller's bus mastering on and off) and maps buffers through a `machine::dma_domain`.
[USAGE.md](USAGE.md) shows it in use.

API: `vtr/nvme/nvme.hpp` (`device`, `pci_registers`, and the parsers of what the
controller writes: `parse_cap`, `parse_identify_controller`, `parse_identify_namespace`,
`decode_completion`); the contracts are in its comments. `vtr/nvme/legacy.hpp`:
`legacy::device`, the driver in the old form (every failure a code) for callers not yet
converted.

Untrusted input: what the controller writes (completion entries, identify data, register values), fuzzed by `nvme_fuzz`
Footprint gate: `nvme_footprint`, `m1_footprint_uefi`

## Files

- `include/vtr/nvme/nvme.hpp`: `device`, its configuration and errors, `pci_registers`,
  and the parsers of what the controller writes; `include/vtr/nvme/detail/nvme_impl.hpp`
  has the driver's bodies.
- `include/vtr/nvme/legacy.hpp`: `legacy::device`, with its failures as codes.
- `include/vtr/nvme/testing/sim_controller.hpp`: the register model of a controller, for
  this library's tests and a program's own;
  `include/vtr/nvme/testing/detail/sim_controller_impl.hpp` has its bodies.

## Ownership, cancellation, allocation

The DMA memory given to init (`memory_needed` bytes, 4 KiB aligned: the four queues, an
identify page and one PRP list of 64 entries per command) is mapped once and kept until
`shutdown()`. Each request is an `io::op_table` slot: the lease is mapped for its
direction when the command is submitted and unmapped when its completion arrives, so a
request whose awaiter is gone still owns its buffer until the controller answers.
`shutdown()` (also the destructor) and `check_device()` shut the controller down (CC.SHN,
so it writes back its cache; bounded), disable it (bounded) and then always stop its DMA
(`registers::stop_dma`: PCI bus mastering off) before failing the requests in flight
(`closed`, `io_failure`) and giving their buffers back: a controller that never disables
still cannot write a buffer after it is returned. Nothing is allocated.

Cancellation is not forwarded (no Abort): a canceled request completes when the
controller answers, as the contract allows. A controller that stops answering is
recovered with `shutdown()`.

`pci_registers` may probe function after function. Each probe forgets the last one, and a
refused one leaves no controller. The driver works through this object, so a probe between
`start_dma` and `stop_dma` panics: the shutdown would stop the new controller and leave
the old one writing.

### Initialization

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
physically contiguous. Every wait is bounded by a count of register reads
(`config::ready_polls`, `admin_polls`, `shutdown_polls`: seconds, by an estimate in
`config`'s comment) and ends at once when the controller is gone (`absent`) or, during
init, reports a failure (`controller_fatal`). Every failure after enabling disables the
controller and stops its DMA before the memory is released.

The geometry: the namespace's block size and count; `max_transfer_blocks` from
`config::max_transfer_bytes` (128 KiB by default, at most 256 KiB), MDTS and NLB's 16
bits (an MDTS smaller than one block is refused with `transfer_too_small`, so every
request stays within MDTS); `buffer_alignment` 4 (PRP1 must be dword aligned);
`queue_depth` min(QueueDepth, queue entries - 1), the queue entries min(the next power of
two above QueueDepth, MQES + 1); `read_only` from the namespace's write protection;
`volatile_cache` from VWC; `native_fua` true.

### Errors

`device` is converted (decision 0096; `io::block_device`'s comment): read, write and
flush throw from the awaiter's `await_resume`, never from `poll()`, `check_device()` or
`shutdown()` (all `noexcept`), with the lease back in its pool first: `io_failure` for a
failure status and a fatal or vanished controller; `invalid_argument` (`unsupported`)
for Invalid Command Opcode; `state_conflict` (`read_only`) for Namespace Is Write
Protected and a write to a namespace that was write-protected at init;
`invalid_argument` (`invalid_argument`) for a request the checks refuse; `state_conflict`
(`closed`) once the controller was stopped. A failed request leaves the driver serving
the next one. Values: the bytes moved, `canceled`, and `no_buffer_space` for a full
queue or a lease the DMA domain cannot map (the caller waits for a completion). `init()`
keeps its `std::expected<void, init_error>` until 13j's E9. `legacy::device` is the
conversion boundary for FAT on the namespace (the storage demo) until then.

### Completions

Taken by phase tag from the head of the completion queue, at most one queue's worth per
`poll()`, the head doorbell written before the command's waiter is resumed. The command
identifier is the command's tag and a per-tag generation, so an entry naming a tag not in
flight, a stale generation or a repeated completion is counted (`bad_cid`) and ignored;
an entry for another submission queue is ignored (`bad_sq_id`); a submission-queue head
pointer that is not between the old head and the tail is not taken (`bad_sq_head`), so
it cannot make the driver overwrite commands the controller has not fetched. A status
other than success fails the request: Invalid Command Opcode as `unsupported`, Namespace
Is Write Protected as `read_only` (both counted in `unsupported`), any other as
`io_failure`. An entry written with the stale phase is not new and is not taken.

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
- **The controller's own time limit is not used** (CAP.TO): one that takes longer to get
  ready than `config::ready_polls` register reads is refused with `ready_timeout`.
- **Old and odd controllers**: an NVMe 1.0 controller has no list of its active namespaces
  and needs `config::nsid = 1`. From memory, not checked for this driver: Linux waits about
  2 s before it reads the status of a few models after CC.EN changes. One that reads as
  all ones meanwhile is `absent` here, and a second `init` may do.
- **No real controller yet**: only the model and QEMU's emulated one have run it.

## Not supported

Interrupts (MSI-X), several I/O queue pairs (one per core), Abort, namespaces with
metadata or protection information, scatter-gather lists (SGLs), Dataset Management
(trim), Write Zeroes, Compare, reservations, zoned namespaces, controller memory buffers,
host memory buffers, namespace management, firmware update, and the asynchronous event
request (a namespace or controller change is noticed only by `check_device()`).

## Verification
- `nvme_test` against the simulated controller (`vtr/nvme/testing/sim_controller.hpp`),
  which reports any rule of the driver's it breaks (alignment, entry sizes, doorbell
  values, transfers within MDTS and the namespace): initialization and its every failure,
  the block contract in several geometries and with completions reordered, PRP lists, FUA
  and Flush, failure statuses, forged completions, a full queue, DMA refusals, shutdown
  with a request in flight, and controllers that never disable, never become ready, are
  fatal, absent or left enabled by firmware.
- `nvme_fuzz`: identify data and the controller's answers from the fuzzer's bytes.
- QEMU: `storage_demo_uefi` runs the block contract on QEMU's emulated controller and
  writes a FAT volume the host checks with fsck.fat and mtools; `guides_nvme_qemu` boots
  the guide's PC example on two drives and leaves the first one's bytes as they were.

Per-test evidence is in `tests/README.md`, the mutation specs in `tests/mutations.json`.
