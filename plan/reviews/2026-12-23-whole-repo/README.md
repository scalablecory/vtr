# vtr, read as a high-performance enthusiast would

Index: ids `WR-`. Subject: The whole repository, read for performance and design; every file, nothing run.

**About this copy.** The review was written outside the tree with short ids: N1, S3, H14.
Here each id has the prefix `WR-` where its finding stands, so that the index can count
it: N1 is WR-N1. References inside the text keep the short form. The headings below under
"Findings by area" list every id. No finding was changed; the places are those of the
commit named below, and [phase 12k](../../phase-12k-review-speed-findings.md) says which
faults were fixed since. [unplaced-findings.md](unplaced-findings.md) checks the findings
that no phase places against the code; placing them waits for the owner. Left out: the
per-file ledger the coverage table was counted from (2 MB of notes), its list of files,
and the rough working notes.

Read on the snapshot of `main` at 397aa2bd4, 2026-12-23. Reading only: nothing was built, run or measured. This is the second edition: the first filtered a third of the code, this one read all of it. A gain is an estimate unless it says "measured in the tree". Finding numbers (N1, S3) point into the files listed below.

## Verdict

The structure is excellent and the inner loops are not there yet. Protocols with no I/O inside, leases that hand buffers over instead of copying them, operation slots that survive cancellation, simulated twins of whole products, and drivers tested against models written from data sheets: few systems projects of any size are built this well, and most of what follows is easy to fix because of it. But the care stops at the boundary of each library. Costs that no single library owns were left: a doorbell and two fences for each frame, a checksum pass after a copy, two parses of the same head, a timer armed for each read and each write. And some innermost loops are plain first versions: QUIC copies a byte at a time with a division, GHASH goes through memory for each block, SHA wipes its scratch byte by byte. The benchmarks do not cover several of these paths, which is probably why they remain; and one cost, that every small copy in an image is a function call, cannot show in any benchmark that runs on Linux. For its stated aim, to match or beat modern frameworks at every load, the design is ready and the hot paths need one focused phase.

## The ten changes with most effect

1. **Batch at the device boundary (I5, H1).** Let the packet device queue frames and publish them once a pass, on both sides. virtio, e1000, NVMe, Cadence and netvsc each ring once per item now; in a guest each ring can be an exit. `libraries/io/async-io/include/vtr/io/concepts.hpp`, `hal/virtio/include/vtr/virtio/virtqueue.hpp:92,140`. Medium. Not planned.
2. **Fix the hardware AES-GCM path (S1).** Multiply four to eight blocks and reduce once, in vector registers. It is under every TLS and QUIC byte. Benchmark it first: none exists. `libraries/security/crypto/src/aes_x86.cpp:80-104`. Medium. Not planned.
3. **Replace QUIC's byte loops with two `memcpy`s (N1).** Four passes a byte, each with a division. The best gain for the least work here. `libraries/net/quic/src/buffers.cpp:10,87,107,137`. Small. Not planned.
4. **Let images copy bytes without a call (H16, H4).** The freestanding toolchains pass `-ffreestanding`, which turns off the compiler's knowledge of `memcpy`, `memset` and `memcmp`. So every 2-, 6- or 16-byte copy on an image's packet path is a call, into a routine that ends byte by byte, or for `memset` into `rep stosb`. The tree measured 3.5 ns for an 8-byte call in the guest. Use the `__builtin_` forms through one small header, then improve the routines. `cmake/toolchains/x86_64-freestanding.cmake:21`, `platforms/uefi-common/src/runtime.cpp:80`. Small to medium. Not planned. New in this edition; confirm it first with one disassembled image.
5. **Rework TLS buffering (S2, S3).** 4 KB records and three copies on send; on receive the leftover input moves after every record, which a peer sending tiny records can exploit. `libraries/security/tls-stream/include/vtr/tls_stream/detail/stream_state.hpp:148,332`. Small for the second, medium for the first.
6. **Make handshakes cheaper (S5, S6, S4).** A compile-time table for the fixed base point, session tickets in the web host, and no byte-wise wipe for each SHA block. Signing takes 422 µs, measured in the tree. `libraries/security/crypto/include/vtr/crypto/detail/weierstrass.hpp:132`, `src/sha2.cpp:139`. Medium.
7. **Cut the fixed cost of a request (N7, N8).** Parse a pipelined head once, keep a read offset instead of moving bytes, one lazy timer a connection, one date a second. `libraries/net/http/include/vtr/http/detail/server_response.hpp:593,637`. Medium.
8. **Cheaper idle and wake-up (H2, H3, I1).** Skip the timer write when the deadline is unchanged; use a cheaper full fence; enter the kernel once instead of twice on Linux (the last is planned, phase 12h). With one connection the image serves 26,285 requests a second against 42,250 on Linux sockets, measured in the tree; at 24 connections they nearly meet. That is the shape of a wake-up cost. `hal/x86_64/src/machine.cpp:488`. Small.
9. **Give HTTP/2 and QUIC structures that scale (N9, N10).** HTTP/2 scans 100 slots several times a frame and cancels its own socket read whenever a handler finishes late. QUIC visits every connection for each datagram, and a default connection takes about 600 KB where its decision record says tens. Medium to large.
10. **Touch sent bytes once (N2, N3, N4, H5).** Copy and checksum together, ask for output before taking a frame, offload IPv6 checksums, and let ordinary images use segmentation (+16% on bulk, measured in the tree). `libraries/net/netstack/src/stack_tcp.cpp:379-412`. Small, in four steps.

Close behind: FAT and exFAT asking for 512 bytes at a time, so that 64 KB takes 128 commands (A1, A2; tenth in the first edition), the division for each buffer returned (C1), clearing every operation slot (I2), the accept queue of 8 that turns a burst into one-second stalls (N5; no plan item found), and one trial of link-time optimization (T9), which no build has and no record mentions.

**Do first:** the missing benchmarks (T1). Items 1, 2, 5 and 6 cannot be judged without them. Then give the instruction counts a gate (T10): the tree's own notes record a head parse that became 102% slower, repaired later, and a TCP segment path 12 to 23% slower with the cause not found.

## Bugs found on the way

The review was about design, but it turned up faults of logic, five of them (H14, N16, A8, A11, H13) only in the second reading. All were found by reading; none was run.

| Finding | What happens | Reach |
|---|---|---|
| H14 | The GPSDO HAT's SPI pump to the Pi reorders and loses bytes in every frame longer than its 8-byte FIFO. No test drives it. | every epoch frame |
| N16 | A DHCP server that sends T1 = 0 makes the client renew without pause. The DHCPv6 client has the floor this one lacks. | a wrong or hostile server on the link |
| A8 | exFAT repair deletes a file whose stated length is too large; its header and README promise to cut the length. | rare, but it loses data |
| S3 | A TLS peer sending tiny records makes the receiver's work grow with the square of the input. | any peer |
| H11 | A quadratic log line whose length the client chooses. | any client, with the event log on |
| A11 | `edf_avar` divides by zero for three points of random-walk FM. | cold |
| H13 | `processor_ids` writes one element past a span of one. | latent: no caller does it |

## A request, from the NIC and back

*Native stack, virtio, HTTP/1.1, plain.*

| Step | Copies | Other cost |
|---|---|---|
| Device writes the frame into a posted buffer; interrupt sets a bit | 0 | wake from idle; the timer register was written on the way in, often a guest exit |
| Driver swaps the full buffer for an empty one | 0 | 2 full fences, sometimes a notify |
| Stack checks IP and TCP; hash lookup of the connection | 0 | one checksum pass, unless the device vouched |
| Payload goes to the waiting reader's buffer (or by the receive ring if none waits) | 1 (or 2) | reader queued; resumed later in the pass |
| HTTP finds the head's end, copies it to the arena, parses it | 1 (head) | 2 to 3 passes over the head; read timer disarmed |
| Router and handler; body written to a response buffer, head put in front | 0 to 1 | date formatted; write timer armed |
| Response into the TCP send ring (skipped when the buffer is handed over) | 1 (or 0) | |
| Segment built in a frame | 1 | a second pass to checksum, unless offloaded; timer heap updated |
| Published to the device | 0 | fence, and perhaps a notify, for each frame |

At best two copies of the payload; at worst four. Queues: device ring, wake list, send ring, device ring. TLS adds, on receive, decryption in place and one copy to the reader; on send, a copy to `plain`, a move into the record, two cipher passes, and the copy to the send ring that owned buffers had avoided. HTTP/3 copies a response body about five times, two of them a byte at a time.

*Linux with io_uring.* The receive has a 16 KB buffer attached while it waits; the kernel copies once. The completion is looked up twice in the slot table, the coroutine resumes, and the same HTTP code runs. The send hands over the buffer; the kernel copies once. The loop then enters the kernel to submit and again to wait. Two copies in all, both the kernel's: this path is close to as short as sockets allow. Provided buffers and a single enter are planned (12h). Zero-copy send exists and is rightly off by default.

## Themes

- **Per item where it could be per batch.** Doorbells, fences, buffer refills, timers, cross-core wake-ups, datagrams, disk sectors. The one place that batches everything, VMBus receive, shows the house style can do it.
- **The same bytes are read again.** Copy then checksum, find then parse, scan then convert, count then format. The parse library was made for this and is not used by the server.
- **The same problem solved several times.** About eleven allocators; three integer writers; three stream interfaces; two sector caches; two HTTP framings' worth of helpers; five hand-made events; four copies of the host wiring; a bus-transaction engine about six times and the freestanding runtime four times (H15). About 90 comments say "mirrored in" or "change both": the authors know, and nothing checks it. Each copy is careful, so the cost is in reach: an improvement lands in one place.
- **Division by run-time constants** on hot paths: buffer pools, rings, slot tables, clocks. Powers of two, or the exact-division trick already in `gheap`.
- **What an image pays is hidden by where it is measured.** Almost every number comes from a Linux process with glibc's memory functions, on a 2014 laptop, at `-O2`. The images' copies, fences, timer writes and exits are seen only as a whole, in the gap at one connection (H16, H4, H2, T3, T9).
- **Lists sized for tens.** Fine for a demo; the intent is thousands. HTTP/2 slots, QUIC connections and the accept queue come first.
- **Single core is well thought out; many cores are only examples.** The rings, flags and steering exist and are tested, but the web host does not use them.

## What is excellent, and should be copied

- **Swapping full buffers for empty ones** on receive (`net_impl.hpp`), and copying straight to a waiting reader. UDP and TLS should do the same.
- **Operation slots with generation numbers**, so that cancelling is never confused with being finished.
- **Pure state machines with `next_due()`**, from TCP and TLS down to the I2C drivers. This is why the tests are so good.
- **Simulated twins and hostile-device fuzzing.** Whole products run in virtual time with faults, and drivers face devices that lie. One contract suite runs over every backend, and the storage tests cut the power at every write.
- **Compile-time checking that helps the user:** the route trie, prepared heads, register access rules, color conversions fused into one matrix, a PIO assembler for the RP2350, GPIO pins that become a single store.
- **The timekeeping libraries.** Exact integer estimators, Q64.64 time, an NTP engine and a GPSDO loop tested against simulated physics, with references computed in exact fractions.
- **Honest records.** Decisions name what was rejected; READMEs say what is missing and keep unfavourable numbers. Several findings here started from them.
- **`gheap`'s page-local lists and exact-division check**, which the older pools should adopt.
- **VMBus ring handling and the Windows datagram path**, the two places that already commit once a batch.

## Findings by area

### [01-core.md](01-core.md): pools, allocators, math, number text, rings, executor

- WR-C1: a division for every buffer given back
- WR-C2: free-list node inside the buffer, and no batch call
- WR-C3: giving pages back walks every free run
- WR-C4: the pool unlinks by walking a global free list
- WR-C5: shared lines in cross-core structures
- WR-C6: about eleven allocators
- WR-C7: square root by integer Newton at run time
- WR-C8: integers one digit per step; doubles through big decimals
- WR-C9: a full fence per message on cross-core rings
- WR-C10: the executor reads the clock every pass

### [02-io.md](02-io.md): io_uring, slots, interfaces

- WR-I1: two kernel entries for each idle pass
- WR-I2: every operation clears a payload sized for the largest one
- WR-I3: growing table indexes by a size that is not a power of two
- WR-I4: three generations of stream interface live together
- WR-I5: the packet device can only be given one frame at a time
- WR-I6: no shared manual-reset event

### [03-net.md](03-net.md): QUIC, TCP, HTTP, router

- WR-N1: QUIC moves every stream byte alone, with a division each
- WR-N2: TCP send copies, then reads it all again to checksum
- WR-N3: each flush takes a frame it does not use
- WR-N4: offloads stop at IPv4
- WR-N5: an accept queue of 8, and SYNs lost in bursts
- WR-N6: no fast path for the expected segment; hot and cold fields mixed
- WR-N7: HTTP/1.1 looks at a head several times
- WR-N8: fixed overhead around each request
- WR-N9: HTTP/2 scans all 100 stream slots several times a frame, and cancels its own read
- WR-N10: QUIC's driver and memory stop at tens of connections
- WR-N11: Huffman decoding searches by code length for each symbol
- WR-N12: finding a static field is a linear search
- WR-N13: body routes are matched twice
- WR-N14: live events go out piece by piece
- WR-N15: http2 and http3 repeat each other
- WR-N16: a DHCP server that sends T1 = 0 makes the client renew in a loop

### [04-platform.md](04-platform.md): drivers, idle, memory functions, hosts, boards

- WR-H1: every driver rings for each item instead of each batch
- WR-H2: the idle path programs the timer every time
- WR-H3: a full fence dearer than needed
- WR-H4: the images' own memory functions
- WR-H5: segmentation offload is off in production images
- WR-H6: Windows clock and sends
- WR-H7: AArch64 saves all 32 vector registers on each interrupt
- WR-H8: netvsc is a bring-up driver
- WR-H9: xHCI
- WR-H10: the host wiring is written once per host
- WR-H11: a quadratic log line a client chooses
- WR-H12: the traffic generator divides for every byte
- WR-H13: `processor_ids` writes past a span of one element
- WR-H14: the GPSDO HAT's SPI frame pump sends bytes out of order and loses bytes
- WR-H15: the bus controllers are one transaction engine written about six times, and the
  freestanding runtime four times
- WR-H16: in every image, each `std::memcpy` of a few bytes is a function call

### [05-security.md](05-security.md): AES, TLS, SHA, curves

- WR-S1: GHASH, one block at a time through memory
- WR-S2: TLS sends 4 KB records and copies three times
- WR-S3: small records make the receive side quadratic
- WR-S4: wiping the message schedule for each block, byte by byte
- WR-S5: signing multiplies the fixed base point as if it were unknown
- WR-S6: session tickets exist but the web host does not use them
- WR-S7: AES is preferred even without AES hardware
- WR-S8: ChaCha20 one block at a time

### [06-storage-formats-apps.md](06-storage-formats-apps.md): file systems, JSON, examples, media

- WR-A1: FAT and exFAT ask for one 512-byte sector at a time
- WR-A2: the sector cache is written twice
- WR-A3: JSON strings are read a byte at a time, keys are searched one by one
- WR-A4: the proxy connects anew for each request
- WR-A5: frames for another core are copied twice
- WR-A6: text drawing stores pixel by pixel
- WR-A7: audio cascade
- WR-A8: exFAT repair deletes a file whose stated length is too large
- WR-A9: a lookup in an exFAT directory does the most expensive work first
- WR-A10: the audio libraries are frame-at-a-time, and check everything again for each frame
- WR-A11: `edf_avar` divides by zero for three points of random-walk FM

### [07-tests-tools.md](07-tests-tools.md): benchmarks, tests, builds, READMEs

- WR-T1: the benchmarks miss the paths that matter most
- WR-T2: averages, not tails
- WR-T3: the reference machine is from 2014
- WR-T4: breadth
- WR-T5: the benchmark harness cannot hide an input from the compiler
- WR-T6: most parsing and formatting benchmarks repeat one input
- WR-T7: the QUIC fuzz target stops at the Initial level; nothing fuzzes an open connection
- WR-T8: the filesystem fuzz targets do not check that repair kept the data
- WR-T9: no build is a release build
- WR-T10: nothing fails when a hot path gets slower
- WR-T11: some READMEs describe an earlier tree

## Coverage

Counted by a script from the review's ledger, one line per file, against the list of files:

| Kind | full | skimmed | listed | total |
|---|---|---|---|---|
| code | 1225 | 0 | 0 | 1225 |
| tests | 784 | 282 | 0 | 1066 |
| scripts | 35 | 501 | 0 | 536 |
| docs | 3 | 169 | 1004 | 1176 |
| corpus | 0 | 0 | 9700 | 9700 |
| other | 0 | 0 | 2817 | 2817 |

What the words mean:

- **Code, full:** the whole text was printed and read, mostly with comments stripped. Of the 806 files marked full in the first edition, a script compared each with what the tools had shown: 799 were shown at 98.5% or more, and the other 7 were read again. The 419 that had only been filtered were then read whole.
- **Tests, full:** every benchmark and fuzz target, and the tests of hot paths and drivers. **Skimmed:** the head comment, the name of every case and the comments, enough to say what the file proves; the bodies were not read.
- **Scripts, skimmed:** the opening text, function names and comments. A bug inside one would have been missed.
- **Docs, skimmed:** the READMEs of all components under `libraries/`, `hal/`, `platforms/` and `examples/`, without their code samples and their sections on files, tests, ownership, allocation and API.
- **Listed: not read.** The plan, most decision records, the research documents and compliance matrices, session reviews, fuzz corpora and other data. Decision records and open plan items were searched where a finding touched them, so "not planned" means that no match was found.

Reading this much in one pass has a limit of its own: a file read whole is not a file proved correct. Five of the seven faults above came only from the second reading, and there will be others.
