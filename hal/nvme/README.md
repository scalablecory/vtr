# nvme

Status: experimental (0.1.0). Decisions 0051, 0246.

Names: target `vtr::nvme`, include `<vtr/nvme/...>`, namespace `vtr::nvme`.

An NVMe driver (NVM Express Base 2.0, NVM Command Set 1.0) for one namespace of a
controller, over one I/O queue pair. `nvme::drive` is a PC's drive as one object: it
starts in one call, sleeps until the drive interrupts, and ends each request within a
limit. `nvme::device<Registers, Dma, QueueDepth = 32>` is the driver below it, polled,
without a clock and without memory of its own. Both are an `io::block_device` and an
`io::event_source`. `device` reaches the controller through the `nvme::registers` concept
(32-bit register reads and writes, and turning the controller's bus mastering on and off)
and maps buffers through a `machine::dma_domain`. [USAGE.md](USAGE.md) shows both in use.

API: `vtr/nvme/drive.hpp` (`drive`, `is_drive`, `drive_options`); `vtr/nvme/nvme.hpp`
(`device`, `pci_registers`, and the parsers of what the controller writes: `parse_cap`,
`parse_identify_controller`, `parse_identify_namespace`, `decode_completion`); the
contracts are in its comments. `vtr/nvme/legacy.hpp`: `legacy::device`, the driver in the
old form (every failure a code) for callers not yet converted.

Untrusted input: what the controller writes (completion entries, identify data, register values), fuzzed by `nvme_fuzz`
Footprint gate: `nvme_footprint`, `m1_footprint_uefi`

## Files

- `include/vtr/nvme/nvme.hpp`: `device`, its configuration and errors, `pci_registers`,
  and the parsers of what the controller writes; `include/vtr/nvme/detail/nvme_impl.hpp`
  has the driver's bodies.
- `include/vtr/nvme/drive.hpp`: `drive`, its options and errors, and `is_drive`;
  `include/vtr/nvme/detail/drive_impl.hpp` has its bodies and its watch over the requests.
- `include/vtr/nvme/legacy.hpp`: `legacy::device`, with its failures as codes.
- `include/vtr/nvme/testing/sim_pc.hpp`: a simulated PC with drives, for the tests of a
  program that uses `drive`.
- `include/vtr/nvme/testing/sim_controller.hpp`: the register model of a controller, for
  this library's tests and a program's own;
  `include/vtr/nvme/testing/detail/sim_controller_impl.hpp` has its bodies.

## Ownership, cancellation, allocation

`drive` takes `memory_needed` bytes (45 KB at the default depth) from the page heap in
`start()` and gives them back in `shutdown()`, after the function's DMA has ended. A start
that throws holds no memory and leaves no DMA on. The PCI host and the timers outlive it.
`shutdown()` ends a start that runs, and the destructor asks that none does. What follows
is `device`'s, and `drive`'s below its start.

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

`drive.start()` goes through the same steps, looks once a millisecond and sleeps between
two looks. It waits for CSTS.RDY as long as the controller says that it needs (CAP.TO) and
for each admin command up to `drive_options::time_limit`. With an interrupt line it
programs vector 0 by MSI-X, or by MSI, and refuses a drive that has neither.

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

`drive.start()` throws, and is whole or did nothing: `io_failure` with `not_connected`
(no place, nobody there, or pulled out meanwhile), `timed_out` (not ready, or no answer)
or `io_failure` (broken); `invalid_argument` (`unsupported`) for a drive that cannot be
used, or not with interrupts; `out_of_space` (`no_space`) without memory; `state_conflict`
(`closed` after a `shutdown()` meanwhile, `no_buffer_space` while another start runs).
`what()` says it in words. A request on a `drive` throws as on a `device`, and also
`io_failure` (`timed_out`) at the limit; after either end of the drive the later ones are
`state_conflict` (`closed`). `find_medium()` gives the start's codes as values, because a
missing medium is an outcome for the callers of a block device.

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
which is not supported); 256 KiB per transfer. Requests take no coroutine frames of their
own (the awaiters are `io::slot_awaiter`s in the caller's frame) and allocate nothing.
`drive.start()` and `find_medium()` take two frames each while they run; the limit of a
request is a day at most.

## Known hazards

- **One lost answer ends every request of a `drive`.** At `drive_options::time_limit` the
  drive is switched off, and the requests that it would have answered end too (Abort is
  not issued). Some drives stop for seconds to clean up: a short limit loses their work.
- **An interrupt line that never fires is a slow drive.** Every answer is then found by
  the look at the drive once a second. Nothing is lost and nothing says so.
- **`drive.shutdown()` waits busily** for the drive to write its cache back, seconds at
  most, and so does the destructor.
- **A drive that was pulled out and is back may be out of reach.** Its registers get their
  old address again. An MSI-X table in another BAR than the registers' does not, and then
  `find_medium()` says `unsupported`, or the drive uses MSI if it can.
- **A lost completion is not timed out by `device`**: the request waits until the
  composition calls `shutdown()` or `check_device()` finds the controller failed; `device`
  has no clock.
- **`device` is polled only**: a composition polls `poll()` from its event loop, which
  costs a memory read per poll when idle.
- **`device` does not use the controller's own time limit** (CAP.TO): one that takes
  longer to get ready than `config::ready_polls` register reads is refused with
  `ready_timeout`.
- **Old and odd controllers**: an NVMe 1.0 controller has no list of its active namespaces
  and needs `config::nsid = 1`. From memory, not checked for this driver: Linux waits
  about 2 s before it reads the status of a few models after CC.EN changes. One that reads
  as all ones meanwhile is `absent` here, and a second `init` may do.
- **No real controller yet**: only the model and QEMU's emulated one have run it.

## Not supported

Pin interrupts, several I/O queue pairs (one per core), Abort, namespaces with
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
- `nvme_drive_test`, 27 cases on a simulated PC (`vtr/nvme/testing/sim_pc.hpp`): a start
  with nobody there, one that fails, goes mute or is pulled out at each step, what it
  leaves behind; the limit; a line that never fires, that loses one interrupt, that two
  drives share; MSI and MSI-X; a drive that is pulled out, reset or broken at work; what a
  flush says after a loss; a shutdown in each state.
- `nvme_fuzz`: identify data and the controller's answers from the fuzzer's bytes.
- QEMU: `storage_demo_uefi` runs the block contract on QEMU's emulated controller and
  writes a FAT volume the host checks with fsck.fat and mtools; `guides_nvme_qemu` boots
  the guide's PC example, with `drive` and its interrupts, on two drives, and leaves the
  first one's bytes as they were.

Per-test evidence is in `tests/README.md`, the mutation specs in `tests/mutations.json`.
