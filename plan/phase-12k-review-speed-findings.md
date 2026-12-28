# Phase 12k: Speed, from the whole-repository review (M6)

**Accepted in M6 on 2026-12-23** (the owner; "The owner's answers" at the end). Proposed
the same day. The owner's words that
day: "in a background thread, have an agent do a read-only, static analysis only, review
of the entire repository as a high quality enthusiast high perf design. the review should
be conducted systematically, every file." The lead session then offered a phase document
for its speed findings, and reports that the owner said yes. Shown a summary of this one
and asked about it, the owner said "push the speed-plan branch". Claude's reading: that is
the document alone. The owner then accepted the phase, its milestone and the split of what
may start before M5. The order inside it, the limits, the stop conditions and the byte
budgets are Claude's estimates, which the lead may change with a reason. The owner, the
same day: "i don't know what size budget you think i accepted. i'm not tracking any size
budget. i'm not personally reviewing these plans." The budgets are check points: work that
goes over one asks the lead.

The review read code and measured nothing. So a finding here is a suspicion with a place
in the code, and each item starts with the measurement that can end it. Lines are those
of main at 9ccb666fb, checked again on the branches `hyperv`, `windows` and `pi` as they
were on 2026-12-23. The review is
[plan/reviews/2026-12-23-whole-repo/](reviews/2026-12-23-whole-repo/README.md); its ids
(`WR-`, an area's letter, a number) stand on the items below that answer them.

**Reached when** every item below is done or ended by its own measurement, the result is
in the README of the component it concerns, a gain that did not appear is recorded like
one that did, and the closing review has nothing open.

## First, what already waits

The largest gains known are measured, built and waiting for the Linux lead. They are not
items here, but they come first, because they change what every item below measures. They
are patches in `plan/briefs/windows-pc-patches/`, and phase 13g has their open items.

| Patch | Measured, large answers |
|---|---|
| web-host-crypto: TLS and QUIC use the CPU's AES | HTTPS on KVM 21 to 157 MB/s |
| linux-nodelay: no Nagle's algorithm on the Linux process | HTTP 97 to 155, then 469 to 488 MB/s |
| h3-send-ring: a long HTTP/3 answer borrows a 32 KiB ring | HTTP/3 on Hyper-V 3.5 to 14.1 MB/s |
| quic-ring-copy: QUIC's rings copied in one or two pieces (WR-N1) | CPU time of the same answers 210 to 310 ms, then 160 to 230 |

**The baseline for this phase is main with these four merged.** Without the first, item 2
would change code that no image runs.

## The order

By the gain to expect for hello-web, against work and risk. "PC" is the Windows PC's
session, "Linux" the lead's; the PC may not edit what `plan/briefs/windows-pc.md` lists.

| Item | What the expected gain rests on | Work | Who | Can start |
|---|---|---|---|---|
| 1. Measurements | Decides the rest | S | PC | Now |
| 2. AES-GCM kernels | Measured limit: HTTPS on KVM at most 157 to 221 MB/s | M | PC | Now |
| 3. Memory functions in images | Measured 3.5 ns a call; calls a request not counted | S | PC | After M5's last line |
| 4. Large answers from an image | Measured +16% on chargen from segmentation | S, M | PC (driver), Linux (host) | Driver now |
| 5. The idle timer write | Measured gap of 12 us a request; this part unknown | S | PC | Now |
| 6. Signing | Measured 422 us a signature; the change by counting | M | PC | Now |
| 7. TLS stream copies | Unknown; larger records gained nothing on KVM | S, M | Linux | After 2 |
| 8. TCP output | Counted instructions, a few percent of an ACK | S | PC | Now |
| 9. Huffman decoding | Measured 391 ns for 72 octets | S | PC | Now |
| 10. Small costs in HTTP and io_uring | Unknown | S | Linux | After 12h's baseline |
| 11. A link-time optimized build | Guess | S to try | PC | After 3 and M5's last line |
| 12. File systems | Moved to 13f (M8), 2026-12-23 | | | |
| 13. Close | | S | Either | Last |

S is under a day of a worker's time, M some days. **Two workers on the PC can start at
once:** one with item 1's crypto cases, then 2 and 6; the other with item 1's image cases,
then 5 and 4's driver part, and 3 once M5's last line has passed. The two share no
component. Measurements wait for a quiet machine, so the other one pauses for them. While
M5 lasts, the PC's second worker takes the tool requests (`plan/briefs/windows-pc-tools.md`)
instead, and 12k runs one worker.

## Items

- [ ] 1. The missing measurements (WR-T1). Benchmarks and their README tables only, no
      product code.
  - **Defect:** the paths that the findings concern are not all timed. `virtio_bench`
    sends and receives one frame at a time
    (`hal/virtio/benchmarks/virtio_bench.cpp:64-78`); nothing counts what a request costs
    an image in device writes and timer writes.
  - [x] `tls_bench`: each AES suite with the CPU's instructions, a full handshake for each
        side, and a resumed one. `crypto_bench`: AES-GCM of 16 KiB, 1,200 and 64 octets,
        and of 16 KiB of additional data with no text, which times GHASH alone. The
        numbers (2026-12-23, the PC) are in both READMEs. A full handshake costs the
        server 532 us, of which an ECDSA signature is 222 to 227 (item 6).
  - [ ] `quic_bench` with the CPU's AES: its `quic` directory is off the PC's limits, so
        the Linux lead takes this case.
  - [x] `virtio_bench`: bursts of 1, 8 and 64 frames each way, with the notifications
        counted (2026-12-23, `hal/virtio/README.md`). A device that handles each
        notification at once is notified for every frame sent, one still busy once for a
        burst of any size, and none is needed for frames received.
  - [x] An image under KVM with one connection and with a large answer: timer writes and
        device notifications, each per request (2026-12-23, the PC, whose KVM runs under
        Hyper-V; the images unmodified, KVM's own counters from QEMU's `info stats vcpu`
        and the web-app image's `/stats`). Before item 5's change:

        | | Timer writes | Notifications | Exits |
        |---|---|---|---|
        | web app, a request, 1 connection | 1.004 | 1.001 | 4.02 |
        | web app, a request, 24 connections | 0.054 | 0.053 | 0.31 |
        | web app, 4 KiB of chargen, with segmentation | 0.27 | 0.25 | 1.26 |
        | the same without: 2.8 frames | 0.33 | 0.30 | 1.49 |
        | hello-web, `/`, 1 connection | not counted | 1.001 | 5.33 |
        | hello-web, `/dashboard.js` (3 frames), 1 connection | not counted | 1.002 | 6.30 |
        | hello-web, `/dashboard.js`, 24 connections | not counted | 0.049 | 0.55 |
        | web app on Hyper-V's synthetic timer, 1 connection | 1.004 | not counted | 4.02 |
  - [x] Calls of `memcpy`, `memmove`, `memset` and `memcmp`, per request (2026-12-28, the
        PC): hello_web on KVM, 4 s of `wrk` for each row, a counter for each return
        address and size in a runtime that is not committed. "Constant" is a size of up to
        16 octets that the compiler knew. `/` is the plain text; `/dashboard.js` has 3.4
        KB, the largest kind of answer tried. In brackets, after item 3's change to
        `charconv`:

        | | All | Up to 8 octets | 9 to 16 | 17 to 64 | Constant |
        |---|---|---|---|---|---|
        | HTTP `/`, 1 connection | 125 (66) | 106 (47) | 3 | 11 | 25 |
        | HTTP `/dashboard.js`, 1 | 165 (103) | 130 (68) | 10 | 13 | 53 |
        | HTTPS `/`, 1 | 162 (101) | 126 (67) | 14 | 11 | 41 |
        | HTTPS `/dashboard.js`, 1 | 208 (145) | 160 (98) | 15 | 14 | 69 |
        | HTTP `/`, 24 connections | 106 (63) | 90 (46) | 3 | 10 | 24 |
        | HTTPS `/dashboard.js`, 24 | 181 (130) | 144 (96) | 12 | 12 | 65 |
        | HTTP `/`, a connection for each | 221 (123) | 187 (93) | 6 | 15 | 74 |
        | HTTPS `/`, a handshake for each | 1202 (975) | 546 (384) | 235 | 307 | 477 |
  - [x] `bench::hide` (`tools/bench/include/vtr/bench/bench.hpp`) hides an input from the
        compiler, which `do_not_optimize` does not: past it `40 + 2` is still 42 at
        compile time, on both compilers (2026-12-23). `virtio_bench`'s bursts use it, and
        `tsc_math_bench`, whose numbers moved: reading the clock takes 12 instructions,
        not 6, and arming a deadline 61, not 127.
  - [ ] The other old cases with a constant input were not tried (WR-T5 names
        `hal/riscv/benchmarks/mtimer_bench.cpp` and
        `hal/cortex_m/benchmarks/time_base_bench.cpp`).
  - A data segment through the stack is missing too: 12h has that item ("`netstack_bench`
    has no benchmark of a data segment"). It is done and ticked there, before item 8.
  - **Regression guard:** each benchmark's own smoke test. **Budget:** nothing in an
    image. **Given up:** nothing.

- [x] 2. AES-GCM on the CPU's instructions hashes four blocks for each reduction, on
      x86-64 and AArch64 (WR-S1).
  - **Landed** (2026-12-23, the PC, `crypto`'s README): GHASH was 72% of a 16 KiB seal, so
    the item went on. A seal of 16 KiB takes 3,427 ns (8,273 before), of 1,200 octets 324
    (658), of 64 octets 86.3 (90.6). hello_web on kvm-x86_64: `x86_ghash` +475 bytes, the
    whole of `aes_x86.cpp` -364; on qemu-aarch64 `aes_arm.cpp` +256. The mutations are in
    `libraries/security/crypto/tests/mutations.json`.
  - The round keys were also copied to the stack and not wiped; they are now read from the
    key. A test searches the stack for them, the key stream and the powers.
  - A cipher eight blocks wide was measured and left out: 3,147 ns for 16 KiB and 301 for
    1,200 octets, but 88.4 and 88.3 (two runs) for 64, and 462 more bytes.
  - Browser processes were alive on the Windows side during the window, outside WSL's load
    average, so differences under about 3% are not shown. That holds for the 64-octet
    cases above all: the new kernel is no slower there, not faster, and the loss with
    eight blocks (2.4%) is likely, not proven.
  - [ ] HTTPS and HTTP/2 large answers on KVM, before and after: no image selects the
        CPU's AES until `web-host-crypto.patch` lands.
  - [ ] The AArch64 path has no number: it has run only under qemu-user. Take one with the
        first Arm board (its cipher still builds each counter block through memory).
  - **Defect (before):** `x86_ghash` multiplied one 16-byte block, stored the product to
    three arrays on the stack, reduced it in general registers and rebuilt the vector
    before the next block could start. The Arm kernel also reduced after each block.
  - **Basis:** with the CPU's AES, KVM gives 157 MB/s of HTTPS and about 221 of HTTP (13g,
    2026-12-23). So all of TLS costs about 1.8 ns an octet there, and 221 is what no
    change to TLS can pass. How much of it is GHASH is not known.
  - **Ends with no change if** GHASH is under a quarter of the time to seal 16 KiB.
  - **Change:** the powers H to H^4, four products added and reduced once, in vector
    registers. From 128 octets on; shorter input keeps today's loop. The powers are made
    for each call, so a connection's keys grow by nothing.
  - **Security stays:** only carry-less multiplies, shuffles, shifts and exclusive-ors: no
    table lookup and no branch on data. The powers are key material and are wiped before
    return, as the key stream is. Opening still checks the tag in constant time before any
    text is released, and lengths are checked where they are today. The portable GHASH is
    not touched. `crypto_ct_test` runs the new path with keys and text marked secret.
  - **Measured by** item 1's cases, then HTTPS and HTTP/2 large answers on KVM.
  - **Budget:** 700 bytes of `.text`; nothing in a build without AES instructions.
  - **Regression guard:** `aes_gcm_test`'s vectors and its comparison with the portable
    path, at every length from 0 to 300 octets, so both sides of the switch and each
    remainder; mutation entries for a wrong power, a wrong reduction and a left-out wipe.
  - **Given up:** a second GHASH loop to maintain. Eight blocks, AVX2 and ciphering and
    hashing in one pass are left until these numbers ask for them.

- [x] 3. Small calls of the memory functions in images are counted and timed; the
      toolchains and the runtimes stay, and `charconv` makes two fewer for each number
      (WR-H16, WR-H4).
  - **Result** (2026-12-28, the PC). Both parts of the defect are real, neither is worth
    its change. (a) Clang 20 makes the calls too: hello_web on kvm-x86_64 has 1,512 call
    sites, 640 of them with a constant size of up to 16 octets. A request makes 24 to 69
    such calls (item 1's table), about 2 ns each. (b) `memset` takes 4.7 ns for no octets,
    8.0 for 16 and 18.2 for 64, `memcpy` 1.9, 1.9 and 2.5 (load 1.0, the fastest of 5
    rounds). But about 30 of the 32 to 35 small `memset`s of a request had
    no octets at all, the empty padding of `charconv`'s `format_decimal`.
  - **What landed:** `format_decimal` writes a number's digits in place, with no `memset`
    and no `memcpy`: 59 to 62 calls fewer for a kept-alive request at one connection, 43
    to 52 at 24. hello_web's `.text` is 32 bytes smaller on kvm-x86_64 and the same on
    qemu-aarch64. One to six `memset`s a request are left, so (b) has nothing to gain.
  - **(a), a forced header, tried in a scratch build:** `memcpy`, `memmove` and `memset`
    over their builtins take 21 to 58 calls from a request, by estimate 0.05 to 0.1 us of
    about 10 at 24 connections; two rounds of requests a second, in turn with main,
    showed no difference beyond the noise. hello_web's `.text` grew by 4,136 bytes, over
    the budget. Such a definition must go through a second inline function: Clang leaves
    out one that calls its own builtin.
  - **The trap:** with `memcmp` in that header, the image was 120 KB smaller and panicked
    at boot (mDNS could not join its group: a comparison had become "different"). Clang
    has no intrinsic for `memcmp`, so `__builtin_memcmp` becomes a call of `memcmp`, which
    is the inline definition itself. Claude's reading: that is no fault of Clang's. Its
    manual says that a freestanding program provides the four functions, which its code
    generation needs. So a `memcmp` written with the builtin calls itself without end,
    which has no defined meaning; Clang's own guard against it sees only the direct form,
    not the one through a second function. Nothing was reported.
  - **Flags instead of a header:** `-fbuiltin` after `-ffreestanding` does nothing in
    Clang (`.text` and call sites the same). In GCC it works: two Cortex-M images change
    by -756 and -228 bytes, two RV32 ones by +148 and +69. Clang as a hosted compiler with
    `__STDC_HOSTED__` set to 0 makes hello_web 32 KB (1.9%) smaller, and `hello_web_qemu`
    passes, but loops become calls: 34 to 78 more a request at one connection.
  - **The other runtimes:** `mps2-an505`, `riscv32-virt` and `rp2350-pico2` work octet by
    octet, chosen for size, and have no start-up cost like `rep stosb`'s; the calls of (a)
    are in their images too. `aarch64-kernel` shares the UEFI runtime's file.
  - [x] `runtime_bench`'s new table (sizes from 0 to 4 KiB, on a cache line and one octet
        past it) is in `platforms/x86_64-uefi/README.md`, from a quiet machine.
  - **Defect, two parts (before).** (a) The freestanding toolchain files compile with
    `-ffreestanding` (`cmake/toolchains/x86_64-freestanding.cmake:18`,
    `aarch64-freestanding.cmake:22`, `cortex-m33-freestanding.cmake:27`,
    `riscv32-freestanding.cmake:33`), which implies `-fno-builtin`. A `std::memcpy` of two
    or six octets should then be a call, not a load and a store. The packet path has many:
    `hal/virtio/include/vtr/virtio/detail/net_impl.hpp:472-475` makes four of two octets.
    This is documented for GCC and not yet seen in Clang's output. (b) `memset` in
    `platforms/uefi-common/src/runtime.cpp` is `rep stosb` at every size, while the
    comment above it says that `rep movsb` takes 13 ns to start; `memcpy` ends octet by
    octet.
  - **Basis:** an 8-octet `memcpy` call takes 3.5 ns in the guest
    (`platforms/x86_64-uefi/README.md`). A request's count of them is not known. No Linux
    benchmark shows either part.
  - **Ends with no change if** (a) one disassembled image shows no such calls, or a
    request makes fewer than 20; (b) `runtime_bench`, given a `memset` table, shows 16 and
    64 octets within 2 ns of `memcpy`'s.
  - **Change:** (a) one header that the freestanding toolchains include first, with inline
    definitions of the four functions over `__builtin_memcpy` and its like. Then no call
    site changes, in the lead's libraries either. If Clang does not take it, inline
    functions in `core`, used first in `hal/virtio`, `ethernet` and `ip`. The runtime's
    own file is left out, or it would call itself. (b) Overlapping moves by size below 64
    octets, words up to where `rep` wins by measurement.
  - **Measured by** `runtime_bench`, item 1's count, and requests a second at one
    connection.
  - **Budget:** hello_web's `.text` must not grow, by `footprint.py diff --symbols`: a
    call is seldom shorter than the move it replaces.
  - **Regression guard:** a check of one object's symbols that a fixed small copy makes no
    call; a test of every length from 0 to 130 at every offset from 0 to 15, with guard
    octets. AArch64 with the MMU off must keep its aligned loops (the file says why).
  - **Given up:** a forced header is hidden from a reader of the code; the toolchain rule
    has to name it. `cmake/toolchains/` is a shared list: one added line in each file.

- [ ] 4. Large answers from an image.
  - **Defect:** (a) a production image does not use segmentation offload, though the
    driver and the stack have it: only the bulk test services call `use_segmentation`
    (`platforms/web-host/uefi/include/vtr/web_host/host_test_services.hpp:22,40`). A
    response buffer of 4 KiB leaves as three frames. (b) The virtio driver decides about a
    notification after every frame, each with a full fence, and after every received frame
    (`net_impl.hpp:277,583-617`; `virtqueue.hpp:92`). The event index already spares some.
  - **Basis:** segmentation gave chargen +16%, 379.5 to 441.1 MB/s, and small answers
    nothing (`hal/virtio/README.md`, 2026-12-11). HTTP was not measured with it. HTTP on
    KVM gives about 221 MB/s; the Linux process over loopback, not a like comparison, 469
    to 488.
  - [ ] (a) For the Linux lead (`platforms/web-host/`): turn it on for hello-web on
        virtio. **Ends if** HTTP and HTTPS large answers both gain under 5%. **Budget:** 2
        KiB of `.text`, no memory at rest (the pool is paged), and the peak under load
        recorded. The boot report and `/metrics` show the pool (WR-H5).
  - [ ] (b) For the PC (`hal/virtio`): notify once for each pass. `poll()` runs in every
        pass, and the loop never idles right after a pass that did something
        (`event_loop.hpp:50-65`). So a transmit can leave its notification to the next
        `poll()`, and the packet-device contract does not change. **Ends if** item 1
        counts under 1.2 notifications for a burst of three frames. **Budget:** 200 bytes
        (WR-H1). **Counted** (2026-12-23, the PC): 1.002 for hello-web's `/dashboard.js`,
        whose answer is three frames, with one connection, and 0.049 with 24; chargen
        without segmentation has one for 9.5 frames. The event index already spares the
        rest. Not built; the PC's worker recommends dropping it, which is the owner's to
        say.
  - **Measured by** `ab.py run` and item 1's bursts, with latency at one connection: (b)
    may delay a lone frame by the rest of a pass, and is refused if the median grows by
    over 2%.
  - **Regression guard:** the packet-device contract suite; a driver test that counts
    notifications for bursts of 1, 8 and 64, and one that a frame sent just before the
    loop idles is notified.
  - **Given up:** (a) frames of up to 64 KiB while an answer goes out. (b) The rule that a
    frame is on its way when `try_transmit` returns. e1000 and NVMe ring for each item too
    (`hal/e1000/include/vtr/e1000/nic.hpp:386`,
    `hal/nvme/include/vtr/nvme/detail/nvme_impl.hpp:374`); they follow only if (b) gains.

- [x] 5. The x86-64 idle source writes its timer's register only for a deadline earlier
      than the tick still armed (WR-H2).
  - **Defect:** `idle_source::wait` (`hal/x86_64/src/machine.cpp`) wrote the
    TSC-deadline register each time the core went idle, although the next deadline is
    usually a timeout many seconds away. In a guest that write can be an exit to the host.
  - **Basis:** at one connection the image takes 38 us a request and the same stack on TAP
    26 (26,285 and 38,693 requests a second, `examples/web-app/README.md`). The 12 us
    between them are the image, its driver and the hypervisor; this write is one part.
  - **Ends with no change if** the write, timed in the guest, times its count a request is
    under 0.4 us (1% of a request).
  - **Change:** remember what is armed. An earlier deadline that has not passed is left
    armed: it wakes the core once too early, the loop finds nothing due and arms the next.
  - **Measured by** requests a second and latency at one connection on KVM.
  - **Budget:** 64 bytes of code, 8 for each core.
  - **Regression guard:** a test over a recording register: a later deadline writes
    nothing, an earlier one writes, a passed one writes again. The soak that found the 100
    s sleep (the comment above the function) is the hazard here: a deadline that has fired
    must not count as armed. `tick_demo` on KVM, and both x86-64 presets.
  - **Given up:** at most one early wake for each timer that moved later.
  - **Landed** (2026-12-23, the PC; `hal/x86_64/include/vtr/x86_64/deadline.hpp`,
    `x86_64_deadline_test`, `tick_demo_qemu`). A request with one connection leaves the
    guest 3.02 times, 4.02 before; with 24 connections 0.26, 0.30 before. Of 170,000
    writes 634 would have remained, 99.6% fewer. The write takes 3.0 to 3.2 us in the
    guest on the PC, whose KVM runs under Hyper-V, so its time says nothing about a KVM on
    the machine itself. +27 bytes of code in `hello_minimal`, 8 for each core. The timer's
    interrupt handler also clears the tick, so a shot that a hypervisor delivers early
    does not count as armed.
  - **The item's own measure was not met:** no gain in requests a second or latency at one
    connection (12,351 a second before, 12,345 after, p50 76 us both), nor at 24 (+1%,
    within the noise): the write comes after the answer has left. Kept by the PC's lead
    for the core time (2026-12-23), at part load 27.8 us a request before and 24.3 after
    with one connection, 2.66 and 2.42 with 24, in ranges that do not overlap (load
    average 2 to 3, nested KVM; the vCPU thread's CPU time less KVM's polling while the
    guest was halted). A core at its limit does not go idle and hardly writes the timer:
    nothing is expected there, and it was not measured. The tables are in
    `hal/x86_64/README.md`.
  - [ ] Not measured: the write's time, and requests a second, on a KVM that is not nested
        (the i7 of the Basis). `runtime_bench`'s first rows time the write.
  - [x] `hal/hyperv`'s idle source (`hal/hyperv/src/timer.cpp`) leaves an earlier synthetic
        timer armed by the same rule (2026-12-23, the PC). On QEMU/KVM, nested, the web app
        takes 3.02 exits a request with one connection (4.02 before) and 25.3 us of core
        time (29.6); with 24 connections 0.23 (0.29) and 2.50 us (2.81). No gain in requests
        a second. On a real Hyper-V a write of the count takes 645 ns and a wait that needs
        none 15 ns; exits and core time a request cannot be read there from the guest. The
        tables are in `hal/hyperv/README.md`.
  - [ ] AArch64's idle source (`hal/aarch64/src/machine.cpp`) writes the compare and control
        registers at every idle, but its timer is level-triggered and stays pending past the
        deadline; whether the write leaves the guest there was not counted.

- [x] 6. A P-256 signature multiplies the generator by a table the compiler makes, and
      SHA-2 wipes its schedule once a call, by words (WR-S5, WR-S4).
  - **Landed** (2026-12-23, the PC, `crypto`'s and `tls`'s READMEs, decision 0045's
    amendment): a signature takes 100.0 us (230.4 before), the server's side of a full
    handshake 410 (550), SHA-256 of 16 KiB 49.3 (56.2). The table is 1,024 bytes, not the
    1,920 planned, and its code 2,043 on kvm-x86_64. hello_web's `.text` shrank by 45,248
    bytes (30,720 on qemu-aarch64), since `wipe` is no longer inlined; hello_minimal is
    unchanged, and a program that only verifies links no table. The mutations are in
    `libraries/security/crypto/tests/signing_mutations.json`.
  - WR-S4 alone was about 1% of a signature or handshake, too little to show there; it is
    11 to 14% of plain SHA-256.
  - A search of the stack (`vtr/testing/own_stack.hpp`) found the nonce, what it is made
    from, its inverse, the DRBG's output, and z and 1/z of k G left after a signature, all
    older than this item. They are wiped now, also in ECDH, X25519 and Ed25519. The wipe
    of z came after the measurement: 1.2% more instructions for a signature, not timed.
  - [ ] RSA-2048 verification takes 147.1 us (139.8 before, 5%). Its product is the same
        instructions, run as often, at another address, so where the linker put it is the
        likely cause; no build with the old alignment was timed.
  - **Defect (before):** a P-256 signature multiplied the fixed generator as if it were any
    point (`weierstrass<C, L>::scalar_mul`): a new table and 256 doublings each time.
    SHA-256 also wiped its schedule octet by octet through a volatile pointer after every
    block.
  - **Basis:** a signature takes 422 us and an X25519 operation 214 (the i7, crypto's
    README). A full handshake needs one and two of them on the server, about 850 us, which
    the first page load of each visitor waits for. By count, 334 point operations become
    about 96. The wipe is 256 stores in a block of some 1,400 to 1,700 cycles (124.7 us
    for 16 KiB), so at most about a sixth of SHA-256.
  - **Ends with no change if** signing is under a quarter of the server's CPU time in
    item 1's handshake.
  - **Change:** a table of the generator's multiples made by the compiler (two combs of
    four teeth, 1,920 bytes), for P-256 only. The schedule is wiped once, after the last
    block, and `wipe` writes words.
  - **Security stays:** each lookup reads the whole table under a mask, as today's does;
    the scalar is recoded without a branch; the arithmetic is the same. Signatures stay
    hedged. Every secret that is wiped today is still wiped before the function returns,
    through volatile. `crypto_ct_test` covers signing and key generation already.
  - **Measured by** `crypto_bench` and the handshake case.
  - **Budget:** 3 KiB in an image that signs, nothing in one that only verifies.
  - **Regression guard:** the published vectors; the new path against `scalar_mul` for
    random scalars, 0, 1, the order and its neighbours; the table against points computed
    at run time; mutation entries for one wrong tooth and a left-out wipe.
  - **Given up:** the bytes. Decision 0045 took the slower arithmetic on purpose; this
    keeps it and amends the record. Session tickets would spare a returning visitor the
    signature. The web host has none (its README) and 12h names them as missing; that is
    the lead's to schedule.

- [ ] 7. Copies in the TLS stream. The PC's brief does not list `tls-stream`, but the
      lead's last TLS batch changed it, so it is the lead's unless they hand it over.
  - **Defect:** `drop_input`
    (`libraries/security/tls-stream/include/vtr/tls_stream/detail/stream_state.hpp:332`)
    moves the rest of the input down after every record. The peer picks the record's size:
    16 KiB of one-octet records are about 700 moves, some megabytes. Outgoing data is
    copied into `plain`, moved again after a short write, sealed, and copied by TCP
    (`:148`, `:364-374`).
  - **Basis:** the first is a bound on what a peer can make the server do, not a gain for
    a browser. For the second there is a warning: with records and buffers of 16 KiB,
    KVM's HTTPS went from 157 to 152 MB/s, and Hyper-V's from 142 to 184 (13g).
  - [ ] A read offset; the rest is moved only when room runs out. **Ends if** a benchmark
        of 16 KiB in one-octet records spends under 10% in the move (WR-S3).
  - [ ] Seal from the caller's buffer when `plain` is empty. **Ends if** the copy is under
        5% of sealing 4 KiB once item 2 is in. 12h's "TLS frames a gather into records" is
        the same code: do both or neither (WR-S2).
  - **Budget:** 150 bytes for the first, 300 for the second; one word a connection.
  - **Regression guard:** `tls-stream`'s tests with records of 1 octet and of the largest
    size, split at every offset; a test that counts the octets moved; its fuzz target.
  - **Given up:** the simple rule that input always starts at the buffer's front.

- [ ] 8. TCP output, from main at bb844ffd4 or later, which has the changes of `hyperv` and
      `windows` to `tcp` and `netstack`.
  - [ ] **Defect:** `flush_conn` (`libraries/net/netstack/src/stack_tcp.cpp:379-407`)
        takes a frame before it asks whether there is anything to send, so every call ends
        by giving one back. **Basis:** a pool's acquire and release take 65 instructions,
        a pure ACK 1,506 (12h). **Ends if** `insn.py` on the pure ACK gains under 2%.
        **Change:** ask first; the comment's reason, never to lose a segment, holds only
        when there is one. **Guard:** a simulated run compares the answer with
        `next_output`'s at each call: a false no would stall a connection. **Budget:** 100
        bytes. **Given up:** a second place that knows when output is due (WR-N3).
  - [ ] **Defect:** a SYN that arrives while eight accepted connections wait is dropped
        (`stack_protocols.cpp:400`), and the client tries again after about a second.
        Decision 0113 keeps the eight as a constant, since it bounds no connection count,
        and does not weigh this. **First:** a twin with 64 and 256 clients connecting at
        once. **Ends if** none is dropped for this reason. **Change:** answer the SYN and
        let the connection wait, as one that completes late already does (decision 0022,
        item 27), up to the connection limit. **Guard:** that twin. **Budget:** 0 bytes.
        **Given up:** early refusal; SYN cookies and the limit still hold (WR-N5).
  - **Evidence for 12h's item** on `tcp_bench`'s slower segments (from WR-N6, which that
    item does not cite): `rack_on_ack` copies up to 16 records to the stack and back for
    each ACK (`tcp_recovery.cpp:186`), and no path is kept for the next expected segment.
    Neither was timed.

- [x] 9. Huffman decoding finds codes of up to 8 bits in a table (WR-N11).
  - **Landed** (2026-12-23, the PC, `field-coding`'s README): 72 octets take 144.8 ns
    (202.5 before), `http2_bench`'s browser blocks 815.7 (1,003.8; the 72 octets alone were
    20% of it, so the item went on). hello_web: 512 bytes of constants, and code +63 on
    kvm-x86_64 and +40 on qemu-aarch64.
  - **Defect (before):** `huffman_decode` tried each code length in turn for every symbol.
  - **Basis:** 72 octets take 391 ns (`field-coding`'s README); HPACK decodes a browser's
    whole block in 2,710 ns (`http2`'s). HTTP/3 uses it too. After a connection's first
    request most fields come from the dynamic table, so the gain is mostly on the first.
  - **Ends with no change if** it is under 10% of decoding a browser's first block.
  - **Change:** a table on the next 8 bits for the short codes; the loop stays for the
    rest.
  - **Budget:** 512 bytes of constants and 150 of code. **Given up:** those bytes.
  - **Regression guard:** `field_coding_test` for every symbol and all padding rules; a
    comparison with today's decoder in the fuzz target; a mutation entry for a wrong
    length.

- [ ] 10. Small costs in HTTP and io_uring, each counted before it is touched. All are in
      directories that are the Linux lead's. Each **ends if** it is under 3% of the round
      trip's instructions, by `insn.py --by-function`.
  - [ ] Each send arms a deadline and links a cancel source
        (`libraries/net/http/include/vtr/http/detail/server_response.hpp:593`), each read
        too. One timer a connection, moved only when it would fire too early. This is
        evidence for 12h's "The round trips are still 5 to 29% slower" (WR-N8).
  - [ ] An HTTP/2 handler that finishes later cancels the pending read to wake the loop,
        which asks for it again
        (`libraries/net/http2/include/vtr/http2/detail/server_tasks.hpp:71`). An event
        beside the read. Count how often hello-web does this first (WR-N9).
  - [ ] An operation's slot clears its whole payload, address and control room included,
        for a plain receive (`libraries/io/async-io/include/vtr/io/op_table.hpp:174`).
        Clear what was used. 12h's "slot payloads per operation kind" is the larger form
        (WR-I2).
  - [ ] A paged pool's release divides twice
        (`libraries/core/pools/include/vtr/pools/detail/paged_buffer_pool_impl.hpp:78-81`);
        `gheap` has the multiplication that replaces it. The check for a foreign pointer
        stays. Time decides, since a division is one instruction (WR-C1).
  - **Budget:** no growth of hello_web in total. **Regression guard:** the existing suites
    and mutation specs of each; for the timer, a twin whose peer stalls in the head, the
    body and the answer, each ended at its own limit. **Given up:** simple scopes that
    disarm themselves.

- [x] 11. A link-time optimized build is tried and measured; it ends without a preset
      (WR-T9).
  - **Defect (before):** no preset has it (`CMakePresets.json:33-157`), and no document
    found says that it was tried. Calls between the small libraries stay calls. **Basis:**
    a guess.
  - **Ends with no change if** hello_web on kvm-x86_64 is under 5% smaller and
    `http_bench` under 5% faster. The numbers are recorded all the same.
  - **Change:** a ThinLTO preset for Linux and one for the image, beside today's.
    **Budget:** no image grows. **Given up:** link time, and more binaries to keep right.
  - **Regression guard:** the image tests and footprint gates on the new presets; the wrap
    of `__cxa_throw`, the unwinder and the memory functions are the known hazards.
  - **Tried** (2026-12-28, the PC; Clang 20, `-flto=thin` in scratch builds):
    - **The image: no preset.** hello_web on kvm-x86_64 is 11.3% larger, not smaller
      (`llvm-size`'s text 1,732,330 to 1,928,889 bytes). With `-import-instr-limit` at 0,
      5, 10 and 30 it is 2.8, 3.0, 4.0 and 1.3% smaller; those four were linked, not
      booted.
    - **What does not link:** `boot_smoke`. `memcpy`, `vtr_panic_handler`, `vtr_cpu_index`
      and `std::terminate` are undefined: LTO makes calls of them after the linker has
      searched the archives. An image needs them kept by name before LTO is tried again.
    - **The hazards, in hello_web's linked image:** 20 calls go to the wrap of
      `__cxa_throw`, as without LTO. `__cxa_throw` and `vtr_exception_take` become weak,
      with one definition each. No memory function calls itself. The image boots, and
      `hello_web_qemu` passes all but HTTP/3, skipped for want of a curl that has it; the
      throw, unwind and interrupt images pass. Four footprint gates fail, since the
      symbols that they require are inlined away.
    - **The Linux process** hello_web is 16.7% smaller (2,561,203 to 2,134,694 bytes). The
      item sets no limit for it.
    - **`http_bench`, instructions:** parsing a browser's request head -5.1 to -7.6%, a
      4 KiB head -2.6%, round trips -2.2 to -5.4%, the scans and chunked decoding 0.
    - **Linux: no preset.** `http_bench`'s median change over its 22 rows is -3.0%, under
      the 5%; that measure was set before the run. A quiet machine (load 1.0 to 1.7), the
      two builds in turn, the fastest of 3 runs, ns for each operation:

      | `http_bench` | Without | ThinLTO | Change |
      |---|---|---|---|
      | parse a 480-byte browser request head | 266.1 | 224.6 | -15.6% |
      | browser head, `head_parser`, split at each offset | 291.3 | 239.9 | -17.6% |
      | browser head, `request_parser`, whole | 260.7 | 237.6 | -8.9% |
      | browser head, `request_parser`, split at each offset | 301.0 | 265.8 | -11.7% |
      | parse a 4 KiB request head | 986.7 | 971.8 | -1.5% |
      | find head end, portable, 4 KiB | 1138.3 | 1124.9 | -1.2% |
      | validate field values, portable, 4 KiB | 2210.9 | 2191.3 | -0.9% |
      | find head end, SSE2, 4 KiB | 152.5 | 148.1 | -2.9% |
      | validate field values, SSE2, 4 KiB | 143.1 | 142.6 | -0.3% |
      | chunked decode, 64 KiB in 4 KiB chunks | 1991.9 | 2023.7 | +1.6% |
      | round trip, four fields added per response | 275.8 | 267.1 | -3.2% |
      | round trip, four fields from a prepared response | 249.4 | 230.9 | -7.4% |
      | round trip, owned body, head in its headroom | 282.0 | 277.2 | -1.7% |
      | round trip, owned body, no room for the head | 373.6 | 360.1 | -3.6% |
      | round trip, eight pipelined GETs per read | 245.2 | 228.8 | -6.7% |
      | static head image copied with the body | 8.1 | 8.2 | +0.1% |
      | static head image borrowed as its own segment | 4.0 | 3.9 | -1.3% |
      | request in memory, minimal GET | 252.7 | 246.4 | -2.5% |
      | request in memory, minimal GET, prepared head | 233.7 | 220.1 | -5.8% |
      | request in memory, 480-byte browser GET | 487.7 | 452.1 | -7.3% |
      | request, arena pages from the heap with a spare | 253.5 | 245.9 | -3.0% |
      | request, arena pages from a `paged_buffer_pool` | 264.8 | 256.7 | -3.1% |

    - **Requests a second of the images** on KVM: no difference beyond the noise between
      main, item 3's change (two rounds each) and ThinLTO (one round; the time ran out in
      its second). At `/` over HTTP with 24 connections: 111,713 and 111,221; 111,139 and
      112,525; 113,454.
    - **Instead of a preset:** `cmake/README.md`, "Link-time optimization", says how
      somebody switches it on for a Linux build of their own, and what it gives.

- [ ] 14. The UDP receive of `iocp` that waits. Not from the review: found on 2026-12-24
      while `rio`'s guide was written. `hal/windows/iocp` alone.
  - **Defect:** a receive that Windows holds when its datagram comes costs far more than one
    that finds the datagram there. Windows' calls without the library, cycles for a
    datagram of 1,200 bytes sent and received in bursts of 32, on a busy machine: `sendto`
    and `recvfrom` 19,448; `WSARecvMsg` after the burst 19,221, before it 27,522;
    `WSARecvFrom` 19,214 and 24,248. Waiting costs about 5,000, and `WSARecvMsg`, which
    `iocp` calls for the address that a datagram was sent to, some 3,300 more. Timer
    samples of uProf fit: of 9.3 µs with 32 receives waiting, 0.8 are in user mode
    (blocking calls: 0.3), 0.35 of them in the library.
  - **Who has it:** no program in the tree keeps more than one receive on a socket. The
    QUIC adapter (`libraries/net/quic/include/vtr/quic/adapter.hpp:260`), the NTP server
    (`libraries/net/ntp/include/vtr/ntp/server.hpp:319`), DNS, DHCP and mDNS each wait
    with one. By reading, 2026-12-24. So the QUIC listener of a Windows host pays once a
    burst; at a low rate, where packets come alone, it pays for each.
  - **What the backend could do.** A non-blocking receive before one is posted gains
    nothing: `WSARecvMsg` that finds its datagram ends at once and costs what `recvfrom`
    does. What may gain: (a) one receive with Windows for a socket, however many
    coroutines wait, the next asked for when it ends; (b) `WSARecvFrom` for a socket whose
    owner does not want the destination, 3,300 cycles for each receive that waits.
  - **Ends with no change if** (b) saves under 5% of a QUIC datagram's cycles on a Windows
    host. (a) helps nobody in the tree today.
  - **Budget:** no field more in a socket that asks for nothing. **Regression guard:** the
    datagram contract, and `rio_server_bench` with 1 and 32 coroutines.

- [ ] 13. Close: an adversarial review in a fresh session, READMEs and CHANGELOGs, and
      item 1's image measurements repeated beside the first ones.

## Findings that other phases already have

They get evidence from the review, not an item. "Open" was checked on 2026-12-23. The
items over there do not cite these ids yet, so the review index counts them as not cited.

| Finding | Ids | Where it is |
|---|---|---|
| Two kernel entries when a pass submits and waits (`ring.cpp:466-497`) | WR-I1 | 12h, the I/O path; the review would take it before its neighbours, since each request at low load pays it |
| A UDP socket's queue of 8; HTTP/2's fixed storage; TLS slots | part of WR-N9 | 12h, R1 to R3 |
| `Date` formatted for each response | part of WR-N8 | 12h, prepared heads |
| No gate on instruction counts | WR-T10 | `plan/tools.md`, "an instruction-count ratchet per benchmark"; worth doing before item 10, to keep the gains |
| Larger response buffers; the cipher suite of a CPU without AES (17 times slower than ChaCha20) | WR-S7 | 13g, "What limits hello-web's large answers" |
| QUIC's driver visits every connection for each datagram | WR-N10 | 11's driver item; 11e if many connections become a goal |
| QPACK's static table searched in a line; no prepared heads in HTTP/3 | WR-N12 | 11, QPACK images |
| Three stream interfaces side by side | WR-I4 | 11b and 13j |
| `default_pool`'s walk of its free list | WR-C4 | 13i |
| Integers written a digit at a time | WR-C8 | 12j, item 2 |
| Percentiles of latency | WR-T2 | 12h, the showcase's numbers |
| FAT and exFAT by the sector | WR-A1 | 13f, item 12 of this phase, moved there |

Fixed since the review, in main at bb844ffd4: the DHCP client that renewed without end
when a server sent T1 = 0; `processor_ids` writing past its span; exFAT's repair deleting
a file whose length was too large; `edf_avar` dividing by zero; and the GPSDO HAT's SPI
bytes out of order.

Fixed: WR-N16, WR-H13, WR-A8, WR-A11, WR-H14; WR-N1 (the quic-ring-copy patch, applied
at 868971133: `libraries/net/quic/src/buffers.cpp` copies in one or two pieces).

## Left out, and why

- **`mfence` in `dma_mb`:** a guess of 10 to 20 cycles each, some 20 ns of a request's 6
  us or more.
- **TCP's copy and checksum in one pass, and checksum offload for IPv6:** 74 ns for a full
  segment (`ip`'s README), 1 to 2% of a 4 KiB write's time on KVM or Hyper-V.
- **Segmentation for NetVSC:** measured in 13g at 2 to 19% of a core that is not busy, and
  recommended against there.
- **A second parse of a pipelined head, and moving its octets:** browsers do not pipeline.
- **ChaCha20 in parallel:** useful on boards without AES, not for hello-web on x86-64.
- **Body routes matched twice, live events written in pieces, JSON strings by the octet:**
  a few hundred nanoseconds on rare requests. 12i changes these files first.
- **xHCI, the Arm vector saves, audio, text drawing, `sqrt`, the Windows clock, cross-core
  lines:** not on hello-web's path on the hosts measured. They stay in the review.
- **What is not speed:** duplicated controllers and runtimes, READMEs behind the code, and
  that no fuzz target reaches an open QUIC connection or checks that a repair keeps the
  data. The last two are gaps in tests, and worth an item in 11 and 13f.

## Risks

- **A measurement ends most of it.** That is a result; the phase is then short.
- **Two sessions on one path.** Items 4, 7 and 10 touch what M5 is changing. The table
  says who; nothing in the lead's directories starts before the lead says so.
- **Numbers from two machines.** The i7 of 2014 and the Ryzen 5950X differ most in fences,
  divisions and AES. Before and after are always from one machine, named with the load.
- **An exit's cost depends on the host.** The PC's KVM runs inside WSL2, itself a guest,
  where Claude expects exits to cost more. So the verdicts of items 4 and 5 are taken on
  the Linux machine, and the PC's numbers only show the direction.

## The owner's answers (2026-12-23)

The lead put two questions with its recommendations; the owner said "i'll go with your
recommendations for phase 12k. merge and edit as you see fit."

1. **Is this phase wanted, and in which milestone?** Yes, in M6 beside 12h, which
   measures the same showcase. Item 12 (FAT and exFAT in runs of sectors) moved to 13f,
   M8, with the drivers.
2. **May the PC start before M5 is declared?** Items 1 (benchmarks only), 2 (AES-GCM), 6
   (signing) and 9 (Huffman decoding) may start now, on a branch the lead merges: they
   touch nothing M5 is changing. Items 3 (memory functions in images) and 11 (a link-time
   optimized build) wait until M5's last-line run has passed: item 3 changes every
   image's code through the toolchain files and item 11 moves every footprint gate, so
   either would change the build that run validates. Item 3 lands with a decision record,
   since it changes the toolchain files. Items 4, 5, 7, 8 and 10 keep the "Can start"
   column's conditions; nothing in the lead's directories starts before the lead says so.
3. **The review's findings go into the tree:** the PC commits the review to
   `plan/reviews/` (plan files stand alone, the owner's rule), and this phase cites it
   there. Done the same day: `plan/reviews/2026-12-23-whole-repo/`.
