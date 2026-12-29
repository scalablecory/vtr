# Phase 12k: Speed, from the whole-repository review: what is done

Moved word for word from [the open file](../phase-12k-review-speed-findings.md).

## Items

- Under "1. The missing measurements":
  - [x] `tls_bench`: each AES suite with the CPU's instructions, a full handshake for each
        side, and a resumed one. `crypto_bench`: AES-GCM of 16 KiB, 1,200 and 64 octets,
        and of 16 KiB of additional data with no text, which times GHASH alone. The
        numbers (2026-12-23, the PC) are in both READMEs. A full handshake costs the
        server 532 us, of which an ECDSA signature is 222 to 227 (item 6).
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
  - [x] `hal/hyperv`'s idle source (`hal/hyperv/src/timer.cpp`) leaves an earlier synthetic
        timer armed by the same rule (2026-12-23, the PC). On QEMU/KVM, nested, the web app
        takes 3.02 exits a request with one connection (4.02 before) and 25.3 us of core
        time (29.6); with 24 connections 0.23 (0.29) and 2.50 us (2.81). No gain in requests
        a second. On a real Hyper-V a write of the count takes 645 ns and a wait that needs
        none 15 ns; exits and core time a request cannot be read there from the guest. The
        tables are in `hal/hyperv/README.md`.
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

## The I/O path (from phase 12h)

- Under "Incremental buffer rings (IOU_PBUF_RING_INC, the adjacent refill: the installed kernel header lacks the flag) and multishot receive are not used":
  - [x] Reject completed off-main adjacent source adoption (decision 0119 item 6).
        Source1e559745 and matched benchmark653752e8 remain on
        `codex/m5-adjacent`; the
        [self-review](../self-reviews/2026-12-20-11b-adjacent-receive.md) records
        passing selected ownership/reader/HTTP proofs, full gates and unchanged
        unselected allocated sizes. Tiny instructions rose 3.59% versus adapter;
        ring calls did not fall. Per-fd groups add a mapped page and initial/warm
        root retention. These results do not waive the acceptance criteria.
  - [x] Reject adoption with the experiment's remaining boundaries (decision 0119):
        shared-group ordering/progress and universal kernel/source support are
        unproved, as are exhaustive state-heap/mmap/unregister fault injection,
        adjacent record-endpoint coverage, actual HTTP coroutine-frame allocation
        and universal copy totals. Existing carry/append record tests and reader
        counter subsets do not establish those claims. Decision 0119 rejects this
        mechanism without claiming those missing proofs.
- Under "Parts counting in buffer_pool and lease::split_front, benchmarked against basic_slice and std::shared_ptr":
  - [x] Reject tested constructor/raw API migration at the verdict (decision 0119).
    The completed `codex/m5-parts` experiment remains off main:
    ordinary pools need opt-in, and ring/arena-growth sources lack retaining
    operations. See the
    [counted-parts self-review](../self-reviews/2026-12-20-m5-counted-parts.md).
  - [x] Reject the tested representation for failed strict unselected-cost criteria
    (decision 0119): versus runtime 71d4405d, KVM adds 16 data/24 unwind/24 relocation bytes;
    AArch64 adds 2048 text/16 data/24 relocation bytes; ordinary object ownership adds
    4 instructions. The unchanged ordinary local pair rises 93.1→150.1 instructions
    versus pre-query prototype fd1fab7d. These are off-main experiment observations,
    not regressions claimed against current main or criteria waived by smaller text.
- Under "The default carry io::reader window is at most one source buffer":
  - [x] A caller-supplied bounded append window (2026-12-19), compatible with
    main's token/outcome contract. It retains storage across consume/take, joins
    held remainders without an extra read, and bounds need/until by supplied
    capacity. `async_io_test` passes 76 cases on GCC, Clang and ASan; simulation's
    existing reader caller passes 20 cases on GCC and Clang. The async-io gate
    passes all steps, including its five freestanding link probes. Closing
    mutations: 87 built, 46 clean baseline oracles, 84 killed and three existing
    expected survivors; all four new append mutants killed, none invalid.
    No production image instantiates the reader; no opt-in image footprint claim.
    No runtime members were added to the default carry reader.
  - [x] Closed without the change (the lead, 2026-12-23, on the PC's numbers below): the
    executor reads the clock on every pass (WR-C10, S), and skipping the read only helps
    a program with no timer armed, which hello-web never is; the alternative, keeping it
    for a timer-free program, waits for one to exist. `fire_timers`
    (`libraries/io/executor/include/vtr/exec/executor.hpp`) calls `now()` before it
    looks at the timer heap. Skip the read when the heap is empty. The read is dearer on
    Windows (13g's item on the Windows clock).
    - [x] Built, measured and taken out (2026-12-23): it buys nothing in hello-web. An
      idle pass with no timer armed goes from 46.1 to 12.1 instructions, one with a timer
      from 50.1 to 52.1 (`insn.py`, linux-clang), and in hello-web's twin 3 of 387,351
      passes had none armed (the NTP client's next poll is always one). It also adds 16
      bytes to each image. On x86-64 the clock is one `rdtsc` and a scaling, which KVM
      does not intercept, so no exit is saved (from the code, not measured). A program
      with no timers at all would gain; close this, or keep it for one.

## HTTP and routing (from phase 12h)

  - [x] `web`'s routing as fast as hand-written dispatch (the owner, 2026-12-16): the
        generated router takes 1.035 (Clang 20) and 1.026 (GCC 14) of the instructions of a
        hand-written dispatcher of the same 14 routes with the same duties (README
        "Benchmarks"; it took 1.07 and 1.08, and 1.25 against the bare twin), and an
        `accepts` group rates the Accept field once per request; hello_web's images shrank.
- Under "web's routing as fast as hand-written dispatch (the owner, 2026-12-16)":
  - [x] The analysis: `plan/reviews/2026-12-16-web-routing-perf.md`, where the time goes
        per request (callgrind, both compilers) and the changes ranked, each prototyped
        in a scratch copy and measured; the items measured and not proposed are WRP-7.
        Given the router's duties, the twin is already 1.03 (Clang) and 1.09 (GCC) of the
        router in instructions; WRP-1 to 5 together take the router from 931 to 689
        instructions a request (Clang) and 927 to 715 (GCC).
  - [x] The changes the owner picks from it, with `web_bench` instruction numbers.
        Picked (the owner, 2026-12-16): WRP-1 to WRP-4 and WRP-6, the goal being
        compile-time routing that comes close to hand-written routing. Done when, against
        WRP-6's twin with the same duties, the router is within a few percent of its
        instructions on both compilers and hello_web's images do not grow.
    - [x] WRP-1: an Accept value rates a negotiated group's types in one pass, once per
          request (`match_accepts`; `match_accept` its one-type case, the error page's two
          types one call, tchar a bit table). Instructions per request: Clang 1,064 to 922
          (the twin with duties 994 to 853), GCC 1,032 to 934 (955 to 855); the Accept
          requests 2,728 to 1,866 and 5,316 to 3,231 (Clang). hello_web -264 B on
          kvm-x86_64 and -116 on qemu-aarch64; hello_minimal unchanged. Equal to main's
          `match_accept` on two million random values (a scratch run), and to the
          reference on 20,000 in `web_accept_reference_test`.
    - [x] WRP-2: the router compares field names, a Content-Type's media type and a Host
          against its constants a word at a time (`equals_lower`: the constant's words and
          letter mask built while compiling; the predicates already refuse a capital in a
          constant, and `lower_text` makes one a compile error). Instructions per request:
          Clang 922 to 873 (the twin, given the same compare, 853 to 801), GCC 934 to 881
          (855 to 803); a JSON POST 717 (Clang). With WRP-1, hello_web -400 B on
          kvm-x86_64 and -228 on qemu-aarch64 against main; hello_minimal unchanged.
    - [x] WRP-3: the matcher's and binder's fold lambdas are inlined where called
          (`VTR_WEB_FOLD`, always_inline). Instructions per request: Clang 873 to 845, GCC
          881 to 841 (the twin unchanged, 801 / 803). `compile_time.py` at 200 routes,
          before and after (load 2 to 4): GCC 12.5 to 12.2 s, `.text` 104,884 to 98,338
          B; Clang 14.5 to 13.7 s, 91,974 to 89,586 B. hello_web against main with WRP-1
          and 2: -655 B on kvm-x86_64, -396 on qemu-aarch64; hello_minimal unchanged.
    - [x] WRP-6: `web_bench` has a second hand-written twin with the router's duties (the
          501, the '%' scan, a counter per refusal checked against the router's, a
          prepared head for every status), and routes and requests for a `query_is`, a
          `host` and a repeated Accept field (14 routes, 38 requests). Instructions per
          request: Clang 1,064 against 994 (1.07; the bare twin 859, 1.24), GCC 1,032
          against 955 (1.08; bare 824, 1.25).
- Under "The changes the owner picks from it, with web_bench instruction numbers":
  - [x] WRP-4: the prepared heads list the handlers' statuses first (`head_code_set`),
        so `use_text_head` finds a 200 first. Instructions per request: Clang 845 to
        829, GCC 841 to 824 (the twin 801 / 803: 1.035 and 1.026); `GET /` 423 against
        387 (Clang). hello_web and hello_minimal unchanged by it on both images.
    - [x] The order is guarded: `web_heads_test`'s "a plain table lists its handlers'
          200 before the router's refusals" checks the first prepared head (a
          constexpr value checked at run time, so the mutant builds), and the
          reordering mutant is killed (`libraries/net/web/tests/mutations.json`).
- Under "The generated dispatcher is not yet equivalent to the hand-written one in web_bench":
  - [x] `Allow` strings for each trie leaf's method set as constants
        (`detail/allow.hpp`); a table where one path can reach two leaves still builds
        their union in the arena. Callgrind: Clang 953 to 928 instructions per request
        (1.25 to 1.22 times the twin's), GCC 967 to 944; hello_minimal on kvm-x86_64
        415 bytes smaller (`write_allow` no longer linked).
  - [x] Its wall time on a quiet machine (`web_bench`, both dispatchers, before and
        after), for the README's provisional table. Measured by the lead in a quiet
        window (load 0.96): generated 121.8 to 117.8 ns per request, hand-written 92.6
        to 91.1 (ratio 1.32 to 1.29); the README's Benchmarks.
- Under "Responses use prepared heads (the owner, 2026-12-15; decisions 0028 and 0048)":
  - [x] per (handler, outcome), a `constexpr` `http::prepare_response` image (status
        line, `Content-Type`, `Server` when the name is a constant, the host's always
        fields) and its `http2::prepare_response` HPACK image, one shared image per
        distinct (status, content type, fields) across the table: the router prepares
        one text head (status line and the default `Content-Type`) per status its
        routes declare (`web/detail/heads.hpp`), lists them as `prepared_heads`, and
        HTTP/2 sends a listed head as its HPACK image (`http2::head_pairs`);
        `web_heads_test`, `web_serve_test`, `web_h2_test`, `http_heads_test`,
        `http2_heads_test`.
  - [x] at run time only what varies: `Date` (formatted once a second and shared),
        `Content-Length` (through `charconv`), per-request fields such as
        `Retry-After`, and the body; the built-in refusals (400, 404, 405 with `Allow`
        for the path's routes, 406, 415, 501) prepared the same way: the router's
        400, 404, 405, 413, 415, 500 and 501, each predicate's failure status (406
        for `accepts`) and its OPTIONS 200 use their heads; `Allow` and `Retry-After`
        stay added fields; http's run-time head now writes `Content-Type` before
        `Server`, so a prepared head is the same bytes.
- Under "evidence: http_bench/web benchmark requests per second and bytes written per head before and after, on a quiet machine; footprint.py diff --symbols on hello_web and hello_web_https (the read-only images against the head-building code removed); the twin and curl tests unchanged byte for byte on the wire":
  - [x] `footprint.py diff --symbols --base main` on kvm-x86_64: hello_web (which is
        the HTTPS and HTTP/2 image) +2951 bytes (`.rodata` +3168: ten HTTP/1.1 and
        ten HPACK images and the pair table; `.text` +1408: the router's `invoke`
        inlined twice, +842, and HTTP/2's lookup in `write_head`, +329), no
        head-building code removed (the run-time path stays for the heads not
        prepared); hello_minimal +677 (the gap above). The twin (60 cases) and
        `hello_web_linux` pass unchanged; the HTTP/1.1 wire order of `Server` and
        `Content-Type` changed (`Content-Type` first), which neither checks.
  - [x] prepared heads: http_bench before/after on a quiet machine, under the lock
        (`http_bench` "minimal GET, keep-alive, prepared head" against "minimal GET,
        keep-alive"; the lock did not grant at load about 11 while two workers
        built, and the run was stopped). Measured by the lead in a quiet window (load
        0.97 to 1.34, `collect.py --ab`, Clang 20): minimal GET keep-alive 471.9 ns
        before the change and 474.9 after with a run-time head, 445.5 with the
        prepared head (6.2% less per request); the other rows within 2%. In the http
        README's Benchmarks.
  - [x] A kernel of any lookahead reads an input the same at every cut (`parse_cuts_test`,
        `parse_seam_fuzz`). With more than two bytes it panicked at some cuts, found while
        its guide was written. No kernel in the tree could reach that: `http`'s waits only
        at a CR or a version, and takes no span from there (5.0 million runs over 32,767
        short heads, every two cuts near the end and one byte at a time, before and after
        the fix). Instructions on the pointer path are unchanged (`insn.py`, Clang 20).
