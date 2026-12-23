# The review's findings that no phase places (2026-12-23)

Placing them waits for the owner: this file recommends and decides nothing.

Each was checked by reading the code of that day at the place the review cites, on branch
`speed` (main at 14cd00668 plus phase 12k's batches). Nothing here was measured unless the
row says so. Ids are the review's short form: A2 is WR-A2. S is under a day, M some days.
"Holds" means that the code still is as the review says.

| Id | What | Today's code | Verdict | Where, size |
|---|---|---|---|---|
| A2 | exFAT, FAT: sector cache twice; free clusters looked for bit by bit | Holds: `bit_peek` maps one cluster to its sector and tests one bit for each call | Item, with A9: a word at a time inside a bitmap sector. The shared, ordered cache apart, and only if a write benchmark asks for it | 13f (12k's item 12 went there), S and M |
| A3 | JSON strings by the octet, keys one by one | Holds: `read_string` tests each octet four times | Item, after 12i settles these files (12k's "Left out" says why it waits) | 12i's follow-up, S |
| A4 | The example proxy connects for each request | Holds: `stream` starts with `connect_upstream` | Item, when the client's connection pool (11e) exists: the example then uses it | 12f, S |
| A5 | Frames for another core copied twice | Holds | Not worth doing: only when the NIC's steering and the stack's disagree, in an example | - |
| A6 | Text drawn pixel by pixel | Holds: four nested loops, one store a pixel | Item, small: matters on a VM's slow framebuffer when the on-screen log scrolls. Measure one screen first | 13g or 13k, S |
| A7 | Audio channels could share vector registers | Not checked beyond the shape | Not now: a guess, no user waits for it | - |
| A9 | exFAT lookup does its dearest work for every entry passed | Holds: `finish_set` sums the set, up-cases for the hash and makes UTF-8 before any comparison. The stored length is read and not used to reject | Item: compare the length first. The review's own reading, "length-first alone removes most of the work", fits the code | 13f, S |
| A10 | Audio checks everything again for each frame | Read in part: the frame-at-a-time interface is there | Item only with a budget to meet; none is written | 13d, M |
| C2 | The free list's node is in the buffer; no batch call | Holds: `free_ = n->next` reads the buffer's first line | Measure first (receive on virtio, with a cache-cold pool). On x86 the device writes into the cache, so the miss may not exist | 12h, M |
| C3 | Giving pages back walks every free run | Holds: `give_back` takes and walks all stacks, then asks `chunk != current` | Item: the cheap test first. Few callers, no number | 13i, S |
| C5 | Shared cache lines in cross-core structures | Holds: `owner` beside `used`, `carved`, `live` | Not now: only with many cores that free each other's memory; single core comes first | with multicore work, S |
| C6 | About eleven allocators; `core-cache` superseded | `core-cache` has no user outside itself (its test, benchmark and example) | Item: remove `core-cache`. The others each have users | upkeep, S |
| C7 | `sqrt` by integer Newton at run time | Holds: the 128-bit method in both evaluations. About 40 calls in libraries and hal | Item, small: `if !consteval` and the instruction. The invariant "constant evaluation agrees with run time" holds, both being correctly rounded; the tests must show it | 13 (its Cholesky, quantiles), S |
| C9 | A full fence for each message on a ring | Holds: `should_ring` starts with `A::fence()` | Document "push all, then ask once"; the header's example shows one push. No code | upkeep, S |
| C10 | The executor reads the clock each pass | Holds: `fire_timers` calls `now()` before it looks at the heap | Item: skip it with an empty heap. Not measured; dearer on Windows (H6) | 12h, S |
| H3 | `mfence` where a locked add would do | Holds | Not worth doing: 12k's "Left out" has the number, some 20 ns of 6 us | - |
| H6 | The Windows clock asks for the frequency and divides three times; RIO streams commit each send | Both hold: `port.cpp:57-64`; `stream.cpp:280` passes flags 0, `datagram.cpp:343` defers | Item, both parts. The clock is read by every pass and timer; the scale is in the time library | 11c or the Windows host's phase, S |
| H7 | AArch64 saves 32 vector registers on each interrupt | Holds: 816 bytes of frame | Item when a board runs it for real: QEMU does not show the time | 15d to 15g, S |
| H8 | NetVSC is a bring-up driver | Holds; its README says so | Partly answered: segmentation was measured in 13g and recommended against. The send buffer for small frames is still open | 14 (Azure), M |
| H9 | xHCI: two register reads a pass | Holds: `rd(iman)`, `rd(usbsts)` before the event ring | Item when USB networking runs on a board; on QEMU each read is an exit, so it can be measured there first | 15f, 15g, M |
| H10 | Host wiring once per host; the Linux host single-threaded | Not checked line by line | Answered in part by 12i, which redraws the hosts. Ask again after it | 12i, M |
| H11 | A quadratic log line a client chooses | Softer than the review says: the loop ends once the prefix fills the line's columns, so its work is bounded by the line's width squared, not by the target's length | Not worth an item; a running count if the file is open anyway | - |
| H12 | chargen divides for each byte | Holds: `(line + column) % 95` for each octet | Item before the next bulk measurement: the sender may be what is measured (its own speed has no number yet) | 12h, S |
| H15 | Bus controllers written six times, the freestanding runtime four | Holds: four `runtime.cpp` files | Item: the runtime's part goes with 12k's item 3, which changes `mem*`. The controllers before the boards that use them | 13h, M |
| I3 | A division for each lookup in the growing table | Holds: `index / per_chunk`; per_chunk is a constant, so it is a multiplication, not a division | Not worth doing alone: a few cycles beside a system call | - |
| I5 | The packet device takes one frame at a time | Holds: `try_transmit(lease)` only | Answered by 12k's item 4, driver part (one notification for a burst), which needs no new interface. Header and payload apart is a larger design | 12k item 4; later 12h, M |
| I6 | No shared manual-reset event | Holds: `sync` has `rings.hpp` and `sync.hpp`, no event | Item: five copies of one subtle thing. Correctness, not speed | 13h, S |
| N1 | QUIC's rings copied by the octet | Holds in the tree (`buffers.cpp:10`) | Answered: the waiting patch quic-ring-copy | none |
| N2 | TCP copies, then reads again for the checksum | Holds | Left out by 12k with a number: 74 ns a segment, 1 to 2% | - |
| N4 | Checksum offload for IPv4 only | Holds: `mark_checksum` returns unless the type is 0800 | Left out by 12k with the same number. A matter of evenness: S if virtio is open anyway | - |
| N7 | HTTP/1.1 looks at a head several times | Holds | Left out by 12k: browsers do not pipeline. 12h has the one-pass parser's numbers | - |
| N13 | Body routes matched twice | Holds, and documented (`router.hpp:399`) | Left out by 12k; 12i changes the file | 12i, S |
| N14 | Live events in pieces | Holds: one awaited write a piece | Left out by 12k; 12i changes the file | 12i, S |
| N15 | http2 and http3 repeat each other | Holds in part: the prefix integers, strings and Huffman code moved to `field-coding`; `fields.hpp`, `server_impl.hpp` and `server_stream.hpp` exist twice | Item, after the lead's work in both: a bug fixed once stays in the other | 13h, M |
| S6 | Session tickets are not used by the web host | Holds (`platforms/web-host/README.md`, "TLS session tickets") | Item, but smaller than the review thought: with 12k's item 6 a resumed handshake is 325 us on the server against 410 (measured, tls's README), since X25519 stays. It also spares the client a chain and a verification, 1.14 ms against 0.30 | 12h, which asks for `--tickets`, S to M |
| S8 | ChaCha20 one block at a time | Holds | Left out by 12k: for boards without AES. Take it with the first of them | 15b, 15c, M |
| T3 | The reference machine is of 2014 | Partly answered: crypto, tls and field-coding now have 5950X numbers beside | Item of habit, not of work: a second machine's table when a README is next measured | upkeep, S |
| T4 | A lot of script tests | Not judged by the review either | Not a finding to act on | - |
| T6 | Benchmarks repeat one input | Holds: `opaque("1234567")` each time | Item before 12j or 12h chooses between designs by such a number | 12j, S |
| T7 | No fuzz target reaches an open QUIC connection or the HTTP/3 server | Holds: `sink_tls::complete()` returns false, so no 1-RTT keys. The README's line says more than that | Item, the first of all: a client that finishes a handshake sends exactly this | 11, M |
| T8 | The exFAT and FAT targets do not check that repair keeps the data | Holds: exFAT now bounds how many sets a repair removes, which is not the same | Item: files whose entries and chains were not touched must survive | 13f, M |
| T11 | READMEs behind the tree | Six of the READMEs named still have their line: http2 8, web-host 658 (a second TLS server; 308 says one), fat 150, ntp 175 and udp 30 (no IPv6), http 438 (HTTP/2 and 3 as future) | Item: correct them. No tool will find the next ones | upkeep, S |

## What to take first

1. **T7**, a fuzz target for an open QUIC connection and HTTP/3. It is the only one that may
   hide a hole a remote client can reach, and the pattern (a TLS stub with fixed keys, a
   null AEAD) is in the tree already. M.
2. **T8**, the repair targets keep untouched files. The review found one repair that lost
   data (A8) by reading; the fuzz target cannot see the next. M.
3. **A9 with A2's bit scan**, exFAT's lookup by length first and its free search by words.
   Certain from the code, small, and on the path of every open. S.
4. **H6 with C10**, the clock: one scale instead of three divisions and a call on Windows,
   and no reading at all when no timer is armed. S.
5. **T11**, the READMEs that contradict the tree. An hour, and readers believe them. S.
6. **S6**, tickets: worth most to the client, since item 6 has already taken much of what
   it was to give the server. S to M.
