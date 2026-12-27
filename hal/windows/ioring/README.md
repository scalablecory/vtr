# ioring

Status: experimental (0.1.0). Windows only.

Names: target `vtr::ioring`, include `<vtr/ioring/...>`, namespace `vtr::ioring`.

Files on a Windows I/O ring, as the async-io block device (decision 0212). The ring is
attached to an `iocp::port`, so one thread waits for its files and its sockets together.
A file is a block device: it is opened, or made with a size, and it can grow. There are no
directory operations.

- `ring`: the queues, their submission in one call per pass of the port, and cancellation.
- `block_file` (`io::block_device`): reads, writes, flush and durable writes, through the
  system cache or past it. `create` never overwrites a file, and leaves none behind when
  it fails. A name is a path, wide text or UTF-8.
- `error`: why a file could not be opened or made, a code and a sentence each.
- Registered memory: a pool's memory named once to the ring, which transfers then use.

API: `vtr/ioring/ring.hpp` (`ring`, `ring_options`), `vtr/ioring/block.hpp` (`block_file`,
`block_options`, `create_options`, `error`). [USAGE.md](USAGE.md) shows it in use.

It needs a Windows whose I/O rings write files: interface version 3, which the SDK's
headers tie to Windows 11 22H2. That limit was read there and not run: the test machine is
newer. On an older Windows a program that links this library starts, and making the ring
throws `invalid_argument` (`unsupported`).

Untrusted input: none (Windows reads the disk; a block's content is not interpreted)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/ioring/ring.hpp`: `ring`, its options and counters, `op_payload` (what an
  operation keeps).
- `include/vtr/ioring/block.hpp`: `block_file`, its options and `error`, `file_name` (an
  argument), `file_handle` (a file and its operations under way), and the operations'
  policies.
- `src/system.hpp`: Windows' ring functions, found when the first ring is made.
- `src/ring.cpp`: the queues, registered memory, the completions, the flushes and the
  ring's end.
- `src/block.cpp`: opening, making and growing, the operations, and a file's close.

## Ownership, cancellation, allocation

An operation's lease is in the ring's slot until the terminal completion, even when the
coroutine that waited is gone. Decision 0212 lists each promise with what ends it and its
test.

A cancel (a token, or destroying the awaiter) asks Windows, and the operation still
completes, from a later pass of the port. A transfer from a disk usually ends with its
result all the same: the disk does not give it back. A network file's does. A flush cannot
be canceled. Closing a file ends its operations as `closed`, or with the result that came
first, and Windows' handle is closed after the last. A file may be moved with operations
under way.

**The ring's destructor blocks** until every operation has ended, since Windows goes on
writing into the buffers of a ring that is closed. The port outlives its rings, and a ring
its files. A ring is not destroyed from a coroutine that the port is resuming.

A ring belongs to its port's thread. Its slots come from `alloc::pages`. Its queues have a
fixed size: at most `ring::entries()` transfers are under way, for all its files together,
and each keeps a place for its own cancel. One more fails at once with `no_buffer_space`.
The operations are awaiters with no frame.

**Registered memory** (`ring::register_memory`) outlives the ring, and Windows keeps it in
RAM as long. Any memory will do: the array under a `buffer_pool`, or a region that rio's
engine registered too. A transfer uses the registration when its whole buffer lies in one
region; every other buffer works as before. The list of regions comes from the heap.
`registered_bytes()` and the counters `registered` and `refusals` say what became of it.

### Errors

- `ring`'s constructor throws `invalid_argument` (`invalid_argument` for a queue size out
  of range, `unsupported` for a Windows without rings that write) and `io_failure`.
- `ring::register_memory` throws `std::bad_alloc`, with nothing registered. A refusal by
  Windows is no error: the memory is used unregistered.
- `block_file::open` and `create` throw, with the codes of `ioring::error`,
  `state_conflict` (`not_found`, `in_use`, `exists`), `invalid_argument` (`directory`,
  `too_small`) and `io_failure` (`not_allowed`). Besides, `invalid_argument`
  (`invalid_argument` for options and names that they refuse, `unsupported` for what is
  not a file on a disk, and for `direct` on a network share), `state_conflict`
  (`read_only`: a file marked read-only or on a write-protected volume, unless it is
  opened `read_only`), `out_of_space` (`no_space`), `io_failure` and `std::bad_alloc`. The
  file is closed first, and one that `create` made is removed.
- `block_file::grow` throws `invalid_argument`, `out_of_space`, `state_conflict`
  (`read_only`, `closed`) and `io_failure`, with the file as it was.
- Reads, writes and flushes throw `invalid_argument` (a request outside the geometry),
  `state_conflict` (`read_only`; `closed`: a file closed before or during the operation),
  `out_of_space` (`no_space`) and `io_failure`, a short transfer included. Values: the
  bytes moved, `canceled`, and `no_buffer_space` for full queues or a Windows short of
  memory.

A lease goes back to its pool before the throw. After a write that threw or was canceled,
its blocks hold the old bytes, the new ones or some of each. The file stays usable.

## Known hazards

- **A cached write is not durable** until a flush. `block_write::fua` on a cached file
  costs a flush of the whole file; on an unbuffered one it is written through.
- **Unbuffered reads and writes of a file wait while that file is flushed**, about 2.5 ms
  on the test machine. Cached reads go on.
- **Cached transfers copy on the port's thread**, and a cached read that misses the cache
  may hold it longer.
- **Writing a part of a file that was never written holds the thread**: Windows writes the
  zeros before it first. `create` and `grow` leave their blocks so: fill them in order.
- **Two programs that make one file longer at the same moment** (`grow`, or `create` with
  `or_open` and another size) can cut off what the other added: Windows sets a size, and
  has no call that only lengthens.
- **A refused registration holds the thread** until the transfers under way in registered
  memory have ended. A process held there cannot be ended either, not by Task Manager: a
  probe whose transfer never ended stayed until the machine restarts. The files here end
  each transfer in time, but a pipe or another device may not, so transfer nothing else in
  registered memory. Register a pool's memory before the first transfer.

## Not supported

- Files that are not made of blocks: reads and writes at any byte.
- Making a file shorter, removing one, and folders: `std::filesystem` does these.
- A path of 260 characters or more, unless the program's manifest declares it long path
  aware.
- Taking memory back before the ring's end, and registered files (decision 0212).
- A pool that registers memory as it grows, as rio's does.
- A pass that submits part of what is queued.

## Verification

All run on Windows (decision 0210 item 5), in the `windows-clang` preset, on files of
their own in the user's temporary folder. Mutations: `tests/mutations.json`; those of the
port's side are in iocp's.

- `ioring_block_test` (15 cases): the block contract of `vtr/io/testing/`, cached,
  unbuffered and on a network file; offsets, durable writes, short reads, refusals, a full
  disk, a write-protected volume, a network file's cancel, and flushes beside the loop.
  The network and write-protected files are WSL's, so those three cases are skipped where
  the program does not start from WSL's file system.
- `ioring_open_test` (10 cases): names in each form, each refusal with its sentence,
  making a file, growing one, and what a failure leaves behind.
- `ioring_ring_test` (19 cases): the promises of decision 0212, full queues, and a wait
  shared with sockets. They read a pipe, whose reads stay under way for as long as the
  test wants.
- `ioring_registered_test` (8 cases): the block contract with registered buffers, which
  buffers count as registered, regions added beside transfers, and refusals.
- **By injection only**: a Windows without I/O rings, one short of memory for a
  submission, one that registers no memory, and one with no thread for a flush. Versions 1
  and 2 are real rings, asked for by number.
- **Not tested**: a file server other than WSL's, a power cut after a durable write, and a
  local disk's cancel (the disk of the test machine never granted one).

## Benchmarks

`ioring_bench` compares `block_file` with the same transfers as plain overlapped calls on
a completion port, without awaiters. 2026-12-22 on a Ryzen 9 5950X (32 threads) with
Windows 11 build 26300 and the "High performance" power plan; WSL shares the CPU with
Windows, its load was at most 0.26, and Windows' CPU use before each run at most 5.9%.
Nanoseconds for a transfer of 4 KiB, median of 5 runs, range in brackets:

| | completion port | `ioring` |
|---|---|---|
| unbuffered read, 1 under way | 81,165 (80,203-83,420) | 83,262 (82,645-84,340) |
| unbuffered read, 32 under way | 7,607 (7,543-7,824) | 7,450 (7,403-7,580) |
| unbuffered write, 32 under way | 9,879 (9,814-9,896) | 9,246 (9,174-9,259) |
| cached read, 32 under way | 4,143 (4,075-4,541) | 3,806 (3,775-3,860) |

The ring saves 2 to 8% with many transfers under way, and costs 3% with one.

**How many calls** depends on how the transfers come back. 256 reads of 4 KiB, 32 under way,
took 8 submissions from a cached file, whose reads end together (`examples/ioring_cost.cpp`),
and 222 to 225 from the same file unbuffered, which the disk returns one by one (three runs,
2026-12-24).

**Registered buffers show no gain here.** 2026-12-23, the same machine, 32 under way, WSL's
load at most 0.58, Windows' CPU use before each run at most 4.8%:

| | completion port | `ioring` | `ioring`, registered buffers |
|---|---|---|---|
| unbuffered write | 7,966 (7,814-10,975) | 7,547 (7,404-13,300) | 7,561 (7,270-15,470) |
| cached read | 4,106 (4,054-5,259) | 3,826 (3,790-5,827) | 3,987 (3,935-5,012) |

Unbuffered reads have no numbers from a quiet machine that compare the three. With other
work on the machine (load 6 to 7) their medians were 7,166, 7,313 and 6,821, closer than the
runs of one case.

**A file just made is slow to read unbuffered.** For about a second (0.5 to 1.2 s) after the
file was made, this machine served such reads one at a time: 85 to 100 us each with 32
under way, against 7 us afterwards. The ring, registered buffers and plain overlapped calls
on a completion port are all the same in this, and flushing the file does not help. Why is
not known. The benchmark waits three seconds first.
