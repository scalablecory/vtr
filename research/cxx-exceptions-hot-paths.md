# C++ exceptions on vtr's hot paths: what moving to them would gain, and what it would take

A follow-up to [cxx-exceptions-rtti-noos.md](cxx-exceptions-rtti-noos.md), which measured
the runtime and recommended keeping `-fno-exceptions`. The owner (2026-12-13): "exceptions
can reduce hot path size, and moving this library to one of using exceptions properly is
something i'm interested in exploring." This document tests that claim on vtr's own code,
classifies vtr's errors, designs a runtime that fits the project's rules, and sizes a
migration. Nothing here changes a rule; the rule changes in [Proposals](#proposed-rule-changes)
are drafts for the owner.

- **Observed:** 2026-12-13, tree at `498d85e8`. Compilers: Ubuntu clang 20.1.2 (x86-64,
  AArch64), devkitARM `arm-none-eabi-g++` 16.1.0 (Cortex-M33), xPack
  `riscv-none-elf-g++` 15.2.0 (RV32), each with the exact flags of its preset
  (`kvm-x86_64`, `qemu-aarch64`, `qemu-cortex-m`, `qemu-riscv32`) taken from
  `compile_commands.json`. Stock runtimes for the linked programs as in the first report
  (GCC 14.2.0 `libsupc++`/`libgcc_eh` x86-64, cross GCC 13.3.0 AArch64, devkitARM 16.1.0
  `thumb/v6-m/nofp`, xPack 15.2.0 `rv32imc/ilp32`); host glibc 2.39 and libstdc++ 14 for the
  timing program. QEMU user mode 8.2.2. Web pages as of the date.
- **Sources:**
  - vtr code at `498d85e8`: `libraries/net/http/src/parser.cpp:55-267` (head parser),
    `libraries/net/http2/src/hpack.cpp:64-388` and `include/vtr/http2/hpack.hpp:219-239`
    (HPACK decoder), `libraries/net/tcp/src/tcp.cpp:41-103` (`tcp::parse`),
    `libraries/net/tcp/src/tcp_input.cpp` (segment input), the call sites
    `libraries/net/http/include/vtr/http/detail/server_head.hpp:50-66`,
    `libraries/net/http2/src/connection_headers.cpp:128-130`,
    `libraries/net/netstack/src/stack_protocols.cpp:399-403`,
    `libraries/core/coro/include/vtr/coro/task.hpp:32`, `libraries/io/async-io/include/vtr/io/error.hpp`,
    `libraries/storage/fat/include/vtr/fat/fat.hpp:313-838`, decision
    [0004](../design/decisions/0004-error-handling.md).
  - C++23 [expr.await]/2 (no `co_await` in a handler), [dcl.fct.def.coroutine]/5
    (`unhandled_exception` is called inside the implicit handler), [except.terminate].
  - Itanium C++ ABI exception handling and ARM EHABI (IHI 0038), as in the first report.
  - K. Estell: CppCon 2024 keynote abstract, <https://cppcon.org/2024-keynote-khalil-estell/>
    ("how exceptions compare to functional errors as values"); ACCU 2024 abstract,
    <https://accu.org/video/spring-2024-day-2/estell/> (Cortex-M4, ARM GNU Toolchain,
    "identifying the point where result types become more costly in terms of code size
    than exceptions"); CppCon 2025 abstract,
    <https://isocpp.org/blog/2025/08/cppcon-2025-cutting-cpp-exception-time-by-93.4-khalil-estell>
    ("+90% performance improvement for ARM microcontrollers");
    <https://github.com/libhal/libhal-exceptions> (README: "not ready for production"; no
    numbers published there). The talks' slides and videos were not reviewed: his
    numbers are not quoted here, and none is relied on. The thesis was tested on vtr's
    code instead.
- **Reproduced:** yes, on the development machine (8 cores, other sessions running).
  Sizes and instruction counts do not depend on load. Timings were taken at load 9.4 to
  10.9 and are indicative only (a rerun at load 12 doubled some of them). Probes and
  commands in [`cxx-exceptions-hot-paths/`](cxx-exceptions-hot-paths/README.md):
  `measure.py` (sizes, linked runs, instruction counts under qemu-user) and `bench.sh`
  (x86-64 timing).

## The thesis, and how it was tested

Errors as values cost a test and a branch after every call that can fail, and code to
repackage the error at every layer it crosses (`if (!r) return std::unexpected(r.error())`).
Table-driven unwinding removes both from the code: the error path becomes a throw at the
origin, a handler where it is caught, and tables in between. Estell argues that past some
amount of propagation, the code removed outweighs the tables and the runtime, so firmware
gets smaller, and that the happy path gets faster.

For each path, an exceptions variant was written beside the original, doing the same
validation in the same order (`*_eh.cpp`). Errors that are outcomes rather than failures
stay values in the variants: the HTTP parser's "incomplete" is a `bool`. Each throw goes
through one cold out-of-line helper per file, the smallest form. The call sites are
measured too (`callers.cpp`): the place the error is handled today, written once with a
`switch` or `if (!r)` and once with `try`/`catch`.

| Path | Why it was chosen | What changes in the variant |
|---|---|---|
| HTTP/1.1 head parser | Per request, untrusted, 30 failure sites | `return fail(status, why)` becomes a throw |
| HPACK decoder | Per HTTP/2 header block, untrusted; the deepest synchronous `std::expected` chain on a per-request path (`decode` -> `read_string` -> `decode_integer`, `decode` -> `decode_string` -> `huffman_decode`) | `std::unexpected` becomes a throw; six `if (!r) return std::unexpected(r.error())` lines go |
| TCP segment input | Per packet, untrusted | `tcp::parse` throws instead of returning `std::nullopt`. `connection::on_segment` (`tcp_input.cpp`) has nothing to throw: its 30 early returns are protocol outcomes (drop, challenge ACK, RST), so it is measured unchanged with `-fexceptions` |
| Synthetic chain, 4 layers | The thesis's best case: a failure four non-inlined calls below its handler, each layer doing a little work | `std::expected<uint32_t, err>` per layer, or `uint32_t` and a throw |
| Coroutine chain, 4 layers | The same as lazy coroutines awaiting each other: the shape of vtr's I/O code (`fat.hpp`: read -> sector -> load -> read_blocks) | The promise keeps a `std::exception_ptr`; `await_resume` rethrows |

## Results

### Code and tables

Bytes of the path's functions plus its call site (`measure.py`, from the objects).
"Code" is `.text`; "tables" is the unwind entry (`.eh_frame` FDE, or `.ARM.exidx` on
Cortex-M) plus the LSDA (`.gcc_except_table`, or `.ARM.extab`) of the same functions.

| Target | Path | Values: code | Exceptions: code | Code change | Exceptions: tables | Code + tables change |
|---|---|---|---|---|---|---|
| x86-64 | HTTP head | 6,110 | 6,620 | +8% | 248 | +12% |
| x86-64 | HPACK decode | 3,489 | 2,940 | **-16%** | 280 | **-8%** |
| x86-64 | TCP parse | 1,054 | 1,238 | +17% | 164 | +33% |
| x86-64 | TCP on_segment (unchanged) | 7,088 | 7,088 | 0 | 448 | +6% |
| x86-64 | Chain x4, plain | 229 | 117 | **-49%** | 148 | +16% |
| x86-64 | Chain x4, coroutines | 633 | 1,753 | +177% | 648 | +279% |
| AArch64 | HTTP head | 5,800 | 6,024 | +4% | 200 | +7% |
| AArch64 | HPACK decode | 3,220 | 2,508 | **-22%** | 196 | **-16%** |
| AArch64 | TCP parse | 896 | 984 | +10% | 144 | +26% |
| AArch64 | TCP on_segment (unchanged) | 7,008 | 7,008 | 0 | 236 | +3% |
| AArch64 | Chain x4, plain | 240 | 184 | **-23%** | 172 | +48% |
| AArch64 | Chain x4, coroutines | 644 | 1,824 | +183% | 512 | +263% |
| Cortex-M33 | HTTP head | 2,344 | 2,228 | -5% | 84 | -1% |
| Cortex-M33 | HPACK decode | 1,762 | 1,748 | -1% | 92 | +4% |
| Cortex-M33 | TCP parse | 544 | 494 | -9% | 64 | +3% |
| Cortex-M33 | TCP on_segment (unchanged) | 4,590 | 4,590 | 0 | 144 | +3% |
| Cortex-M33 | Chain x4, plain | 190 | 112 | **-41%** | 120 | +22% |
| Cortex-M33 | Chain x4, coroutines | 1,106 | 1,688 | +53% | 376 | +87% |
| RV32 | HTTP head | 2,834 | 2,754 | -3% | 264 | +6% |
| RV32 | HPACK decode | 1,756 | 1,734 | -1% | 340 | +18% |
| RV32 | TCP parse | 682 | 680 | 0 | 164 | +24% |
| RV32 | TCP on_segment (unchanged) | 5,014 | 5,014 | 0 | 660 | +13% |
| RV32 | Chain x4, plain | 230 | 156 | **-32%** | 164 | +39% |
| RV32 | Chain x4, coroutines | 1,432 | 2,240 | +56% | 680 | +104% |

To these add the runtime, once per image: the linked drivers grew from 18 to 57 KB of
code on x86-64, 16 to 60 KB on AArch64, 9 to 19 KB on Cortex-M33 and 10 to 31 KB on RV32,
with 9, 12, 1.7 and 7 KB of tables (stock GNU runtimes; the first report's in-tree estimate
is 10 to 20 KB of code on 64-bit and 5 to 10 KB on Cortex-M).

### Instructions per operation

Instructions executed by one operation, steady state, counted exactly under qemu-user.
The error column for exceptions includes the throw, the two-phase unwind and the catch in
the stock runtime.

| Target | Path | Happy: values | Happy: exceptions | Error: values | Error: exceptions |
|---|---|---|---|---|---|
| x86-64 | HTTP head (6 fields) | 4,090 | 3,884 (-5%) | 3,067 late / 288 early | 21,442 / 18,786 |
| x86-64 | HPACK decode (9 fields) | 3,327 | 3,418 (+3%) | 2,157 | 20,040 |
| x86-64 | TCP parse (132-byte segment) | 1,022 | 1,061 (+4%) | 911 | 15,420 |
| x86-64 | Chain x4, plain | 78 | 29 (-63%) | 83 | 16,635 |
| x86-64 | Chain x4, coroutines | 125 | 220 (+76%) | 129 | 47,908 |
| AArch64 | HTTP head | 3,841 | 3,792 (-1%) | 2,954 / 295 | 32,494 / 29,838 |
| AArch64 | HPACK decode | 2,917 | 3,019 (+3%) | 1,917 | 31,211 |
| AArch64 | TCP parse | 794 | 819 (+3%) | 692 | 25,570 |
| AArch64 | Chain x4, plain | 61 | 34 (-44%) | 69 | 32,896 |
| AArch64 | Chain x4, coroutines | 145 | 227 (+57%) | 153 | 77,832 |
| Cortex-M33 | HTTP head | 5,647 | 5,658 (0) | 4,803 / 672 | 14,269 / 10,103 |
| Cortex-M33 | HPACK decode | 6,543 | 6,368 (-3%) | 4,934 | 13,498 |
| Cortex-M33 | TCP parse | 1,951 | 2,229 (+14%) | 1,439 | 9,461 |
| Cortex-M33 | Chain x4, plain | 77 | 33 (-57%) | 74 | 12,105 |
| Cortex-M33 | Chain x4, coroutines | 485 | 549 (+13%) | 483 | 36,069 |
| RV32 | HTTP head | 5,402 | 5,383 (0) | 4,703 / 916 | 56,012 / 52,059 |
| RV32 | HPACK decode | 6,910 | 6,342 (-8%) | 4,932 | 59,161 |
| RV32 | TCP parse | 2,342 | 2,617 (+12%) | 1,683 | 44,714 |
| RV32 | Chain x4, plain | 77 | 31 (-60%) | 76 | 58,327 |
| RV32 | Chain x4, coroutines | 505 | 517 (+2%) | 503 | 233,749 |

The first throw in an RV32 image cost 82,238 more instructions than later ones: libgcc
registers `.eh_frame` and sorts every FDE on first use (bare-metal libgcc has no
`.eh_frame_hdr` lookup). The other targets search the linker's table and paid 23 to 153
once. An in-tree runtime would use the linker's sorted table on every target.

### Time on x86-64

`bench.sh`, best of seven runs of 20,000 operations, pinned to one core, hosted runtime
(glibc's `_dl_find_object` path, the fastest of the stock unwinders), load 9.4 to 10.9:

| Case | Values, ns | Exceptions, ns |
|---|---|---|
| HTTP head, ok | 407 | 361 |
| HTTP head, error late / early | 296 / 35 | 2,920 / 2,634 |
| HPACK, ok | 358 | 355 |
| HPACK, error in Huffman | 238 | 2,751 |
| TCP parse, ok | 72.6 | 74.5 |
| TCP parse, bad checksum | 63.9 | 2,034 |
| Chain x4 plain, ok / error | 9.0 / 10.0 | 7.2 / 2,359 |
| Chain x4 coroutines, ok / error | 20.8 / 21.0 | 32.3 / 7,116 |

### Why it came out this way

- **The thesis holds where the propagation is.** The plain four-layer chain lost 23 to 49%
  of its code and 44 to 63% of its happy-path instructions on every target: each layer's
  test, branch and repackaging is gone. HPACK, the one real path with a synchronous
  `std::expected` chain, lost 16 to 22% of its code on the 64-bit targets (code plus
  tables, 8 to 16%), from the decoder no longer carrying the error out of six inlined
  calls. Its happy path ran 3% more instructions on x86-64 and AArch64 and 3 to 8% fewer
  on the GCC targets: no change worth having either way.
- **vtr's hot paths have little propagation to remove.** The HTTP parser and `tcp::parse`
  fail in place: one flat function with 30 (HTTP) or 3 (TCP) failure sites and a caller
  one frame up. A failure site that stores two words and returns is no larger than one
  that passes two words to a throw helper, so there is nothing to compress. The HTTP
  variant grew 4 to 8% on clang because the inliner chose differently (the tree's parser
  keeps `each_list_item` and `trim_ows` out of line, the variant inlines them), which
  also made its happy path 1 to 5% faster: an inlining side effect, the same one the first
  report saw, not the error mechanism. `tcp_input.cpp` has no errors at all, only
  protocol outcomes, and gains nothing but tables (3 to 13%).
- **Call sites get larger, not smaller.** A `try` around a call whose result is used after
  it forces the result out of the `try` scope: `tcp_input` grew from 58 to 225 bytes on
  x86-64 because `segment` had to be default-constructed and assigned. Putting the use
  inside the `try` avoids that but widens what the handler catches.
- **Tables eat the savings on small functions.** With tables counted, only HPACK on the
  64-bit targets and the HTTP parser on Cortex-M33 came out smaller; the plain chain,
  which lost half its code, grew 16 to 48% in total. EHABI on Cortex-M is the compact
  form (8 bytes per function in `.ARM.exidx` when the unwind fits inline); DWARF FDEs on
  RV32 are the largest (the first report: 14 to 22% of code).
- **Coroutines reverse the result.** Standard coroutines catch every exception at every
  frame (`unhandled_exception` runs inside the body's implicit handler) and the awaiter
  must rethrow it. So a failure four coroutines deep is four throws, not one: 47,908
  instructions on x86-64 against 16,635 for the plain chain, 233,749 on RV32. The happy
  path pays too: `await_resume` tests the `exception_ptr` exactly as it tested the
  `expected`, and every frame gains a landing pad, the `exception_ptr` destructor and
  cleanup paths: code grew 53 to 183%, happy-path instructions 2 to 76%. Nearly all of
  vtr's deep propagation is in coroutines (storage, network streams, TLS, HTTP
  connections), so this is the case that decides the whole-tree answer.
- **A throw costs 9,000 to 60,000 instructions** with the stock runtimes (EHABI on
  Cortex-M the cheapest, DWARF on RV32 the dearest), against 70 to 5,000 for the same
  error returned: 3 to 65 times as much as returning the same error. Estell's runtime work
  claims about 90% off on Arm microcontrollers; even a tenfold faster throw stays
  above the cost of the operation it aborts.

### Verdict per target and path

Each cell: code plus tables against values, happy-path instructions, and the error path's
instructions as a multiple of the same error returned.

| Path | x86-64 | AArch64 | Cortex-M33 | RV32 |
|---|---|---|---|---|
| HTTP head parser | No: +12% size, happy path -5% (inlining), error path 7x | No: +7%, -1%, error 11x | Even: -1%, 0, error 3x | No: +6%, 0, error 12x |
| HPACK decoder | **Yes for size**: -8%; happy path +3%; error 9x | **Yes for size**: -16%; +3%; error 16x | No: +4%, -3%, error 3x | No: +18%, -8%, error 12x |
| TCP parse | No: +33%, +4%, error 17x | No: +26%, +3%, error 37x | No: +3%, +14%, error 7x | No: +24%, +12%, error 27x |
| TCP on_segment | No: tables only, +6% | No: +3% | No: +3% | No: +13% |
| Deep plain chain | Code yes (-49%), total no (+16%), happy path -63% | -23%, +48%, -44% | -41%, +22%, -57% | -32%, +39%, -60% |
| Deep coroutine chain | No: +279%, +76%, 4 throws | No: +263%, +57% | No: +87%, +13% | No: +104%, +2% |

The thesis holds for vtr in one place: deep synchronous propagation, where the code
shrinks by a quarter to a half and the happy path gets faster. vtr has little of it on
its hot paths (HPACK is the one example, and it wins only on the 64-bit targets), and
none of it survives the trip through a coroutine, which is where vtr's deep chains are.
Tables cost more than the removed code on every path measured except HPACK (64-bit) and
the HTTP parser (Cortex-M33). And no measured path's error can be a throw at the rate
an attacker can send it (below).

## An error taxonomy for vtr

What the libraries report today (decision 0004: `vtr::io::error`'s 17 values, an `error` enum in 27
library and driver headers, 134 `VTR_ASSERT`/`vtr::panic` sites), classified by who can trigger it, how
often, and how far away it is handled.

| Kind | Examples in vtr | Triggered by | Frequency | Handled | Proposed form |
|---|---|---|---|---|---|
| Contract violation | `VTR_ASSERT`, a frame pool too small (0013), a timer armed from the wrong core | A bug | Never in a correct program | Nowhere: the state is suspect | **Panic**, unchanged. Unwinding through broken invariants runs destructors on corrupt state |
| Resource exhaustion | `io::error::no_buffer_space`, `try_acquire` empty, a full accept queue | Load; an attacker by flooding | Every packet under overload | The immediate caller: drop, back off, count | **Value**. Its cost must stay below the cost of the work it saves, or overload feeds itself |
| Malformed input at line rate | Bad TCP/UDP/IP checksum or framing, a bad DHCP/DNS/mDNS/NTP datagram, an HTTP/1.1 400 | Any peer, per packet or per request | Up to line rate | The parser's caller, one frame up: count and drop, or answer 400 | **Value**. A throw multiplies the cost of each bad input 6 to 60 times (below) |
| Malformed input fatal to a connection | HPACK `COMPRESSION_ERROR`, a TLS fatal alert, an HTTP/2 connection error, a QUIC transport error | A peer, once per connection | At most once per connection, after a handshake that costs far more | The connection's driver, which closes it | **Candidate**: the throw is amortized over a handshake. Only worth it where the path has deep synchronous propagation (HPACK, the TLS handshake parser) |
| Malformed stored input | A corrupt FAT/exFAT volume, partition table, devicetree blob, WAV header | A bad medium; an attacker with physical access | Rare; not at line rate | Far up: mount, open, boot | **Candidate**. Deep propagation (`fat.hpp` has 190 propagation sites), but in coroutines |
| Peer behaviour | `connection_reset`, `connection_refused`, `timed_out`, `host_unreachable` | The network, routinely | Every connection's end; every lost peer | The application's loop: reconnect, retry | **Value**. Expected outcomes; the handler is a branch |
| I/O failure | `io::error::io_failure`, an NVMe or virtio-blk error status, a device that stops answering | Hardware | Rare | Far up, often a whole subsystem | **Candidate**, the best fit for exceptions by frequency and distance, but in coroutine code |
| Cancellation | `io::error::canceled`, a cancel token, a timeout that fires | The program itself | Routine: every timeout and shutdown | The awaiter, which must see it to reclaim buffers ("cancellation is not reclamation") | **Value**. A completion that must be observed is not an exception |

What decides it is the rate an adversary can drive, not how "exceptional" the error
sounds. With the instruction counts above, a bad TCP segment costs 911 instructions as a
value and 15,420 as a throw on x86-64, 1,439 and 9,461 on Cortex-M33, 1,683 and 44,714 on
RV32. At an assumed one instruction per cycle:

| Core | Bad segments per second that saturate it: values | Exceptions | Share of a link's minimum-size frames, exceptions |
|---|---|---|---|
| x86-64 core, 3 GHz | 3.3 million | 195,000 | 13% of 1 Gb/s (1.49 Mpps) |
| Cortex-M33, 150 MHz | 104,000 | 15,900 | 11% of 100 Mb/s (149 kpps) |
| RV32 (Hazard3), 150 MHz | 89,000 | 3,350 | 2% of 100 Mb/s |

So throwing on malformed packets lets a sender using a tenth of a 100 Mb/s link, or an
eighth of a gigabit, occupy a whole core, before the RV32 first-throw sort (82,238
instructions) is counted. As values, the same cores absorb 70% (Cortex-M33) and 60%
(RV32) of a 100 Mb/s link of bad segments, and the x86-64 core twice a gigabit link.
Untrusted input at line rate stays a value.

## A runtime that fits the rules

If the owner proceeds, this is the design the measurements point to. It follows the
first report's scope estimate (about 3,000 lines plus 600 for EHABI) and narrows it.

### Key choices

1. **Opt-in per composition, one mode per image.** A composition selects
   `VTR_EXCEPTIONS`; every library in that image is then built `-fexceptions` for it
   (compositions already build their libraries statically). There are no mixed images:
   the first report showed a throw through a `-fno-exceptions` frame either terminates or
   silently skips that frame's destructors. A post-link check (in `tools/footprint/`)
   proves it: every function in an exceptions image has an unwind entry, except a
   listed set of ISR and entry stubs that must not be unwound through.
2. **Pay-for-use when off.** An image without `VTR_EXCEPTIONS` is today's image: no
   tables (linker scripts keep discarding them), no runtime, no `type_info`. The
   footprint gate checks for the absence of `.eh_frame`, `.ARM.exidx`, `__cxa_*`,
   `_Unwind_*` and `__gxx_personality_v0`. When on, the image carries the runtime (10 to
   20 KB of code on 64-bit, 5 to 10 KB on Cortex-M, estimated) and tables of 3 to 13% of
   code (measured here and in the first report).
3. **In-tree unwinder, one per table format.** DWARF CFI for x86-64, AArch64 and RV32;
   EHABI for Cortex-M (compact, and the cheapest throw measured). The FDE lookup is a
   binary search in the linker's `.eh_frame_hdr` (`--eh-frame-hdr`, found through linker
   symbols) on every target, RV32 included, so nothing is registered or sorted at run
   time and the unwinder has no mutable state: multicore-safe by construction, no 82,000
   instruction first throw.
4. **A closed set of exception types.** Only vtr error types are thrown: `final`,
   trivially copyable, at most 32 bytes, thrown through `vtr::raise<E>(...)`, which
   `static_assert`s it. Catch matching is then `type_info` pointer identity plus
   `catch (...)`: no base-class search (`__do_upcast`), no `std::exception` hierarchy,
   no RTTI (`-fno-rtti` stays; exceptions still emit `type_info` for thrown types).
   `catch` by base class is not supported and the `vtr::raise` helper makes it
   unnecessary. This cuts the first report's 600-line catch-matching estimate to
   under 100.
5. **Exception storage from a per-core bounded pool, no heap.** Each core owns a fixed
   pool (the Itanium header of 128 bytes on 64-bit, about 80 on 32-bit, plus 32 for the
   object; four slots covers a throw from a destructor during unwinding, nested once,
   twice over): about 640 bytes per core on 64-bit. The "caught exceptions" stack of
   `__cxa_get_globals` is per core, indexed by the core number the executors already
   keep (decision 0037); no TLS, because a handler cannot `co_await` ([expr.await]/2)
   and a throw in progress cannot suspend. Exhaustion calls `std::terminate`, which is
   the platform panic.
6. **`noexcept` boundaries.** Interrupt handlers stay built without exceptions and
   without tables; an unwind that reaches one finds no FDE and terminates. Completion
   callbacks, the executor loop, timers' callbacks and everything an ISR calls are
   `noexcept`, enforced by `static_assert(std::is_nothrow_invocable_v<...>)` in the
   concepts that accept them (the amendment the first report proposed, needed either
   way). `coroutine_handle::resume()` is only called from `noexcept` code.
7. **Coroutines are a conversion boundary, not a propagation path.** The measured cost of
   carrying exceptions through `task<T>` (one rethrow per level; code +53 to +183%) is
   what an `exception_ptr` design costs, and no runtime trick removes the per-frame
   implicit handler. So a task's body may throw and catch inside itself, but what leaves
   a task is a value: `task<std::expected<T, E>>`'s `unhandled_exception` rethrows into
   a `catch` of the closed set and stores `E`; anything else panics. Exceptions shorten
   synchronous code between suspensions (parsers, codecs, filesystem metadata
   walking), and the `expected` crosses each `co_await` as today. This also removes the
   first report's ODR hazard: `task<T>`'s layout does not depend on the mode, because no
   `exception_ptr` field exists in either. (The alternative, an `exception_ptr` in the
   promise, would need the field in both modes, or the mode in an ABI inline namespace
   as `tcp` does with `VTR_TCP_ABI`, so mixing fails to link.)
8. **Multicore.** Exceptions never cross cores: a cross-core request completes with a
   value on its home core. Tables are read-only and shared; pools and the caught stack
   are per core. The single-core profile gains no atomics (no reference-counted
   `exception_ptr`).

### Size of the work

| Piece | Lines (estimate) | Size |
|---|---|---|
| DWARF CFI parser and row interpreter (x86-64, AArch64, RV32 register sets) | 900 + 150 assembly | L |
| `.eh_frame_hdr` search, two-phase raise and resume (no forced unwind) | 350 | M |
| EHABI unwinder and `__aeabi_unwind_cpp_pr0/1/2` | 600 | M |
| Personality and LSDA parser | 400 | M |
| `__cxa_*` layer, per-core pool and caught stack, closed-set matching | 350 | M |
| `vtr::raise`, `task` conversion boundary, `noexcept` concept checks | 150 | S |
| Build: `VTR_EXCEPTIONS`, linker scripts, presets, footprint and post-link checks | 200 (CMake, Python) | M |
| Tests (both sides: every CFI opcode the compilers emit, nested throws, pool exhaustion, an ISR frame, a no-table frame, each target under QEMU) and fuzz targets for the CFI and LSDA parsers | 1,500 | L |

About 3,000 lines of runtime and 1,500 of tests: one phase of its own, comparable to the
TLS record layer and handshake together.

## Proposed rule changes

Drafts for the owner; none is applied.

1. **`CLAUDE.md`, "Freestanding profiles":** replace "no exceptions, RTTI, ..." with: "No
   RTTI, general-purpose heap, OS threads or hosted static init. No exceptions unless the
   composition selects `VTR_EXCEPTIONS` (decision NNNN); then only `vtr::raise` throws,
   only error kinds the decision classifies as exceptions, every frame is built with
   exceptions, and ISRs, completion callbacks and the executor loop are `noexcept`."
2. **A decision record superseding decision 0004's second and fourth bullets:** the
   taxonomy above as the rule for which errors may throw (panic for contract violations;
   values for exhaustion, line-rate malformed input, peer behaviour and cancellation;
   exceptions allowed for I/O failure, malformed stored input and connection-fatal
   protocol errors, synchronous code only); "library code never throws" becomes "library
   code throws only in a `VTR_EXCEPTIONS` image, and every public entry point that throws
   has an `expected` form or documents the types it throws"; every test build keeps
   `-fno-exceptions` for the default mode and gains an exceptions build for the libraries
   that throw. Decision 0004's hosted-application allowance gains the first report's
   amendment (callbacks invoked by library code are `noexcept`, checked in the concepts).
3. **`.claude/rules/code.md`:** "No allocation, exceptions, RTTI ..." becomes "No
   allocation, RTTI or hosted static initialization in portable code; exceptions only
   as the decision allows, never for input a peer can send at line rate."
4. **`plan/rules.md` and the `new-library` gates:** a library that throws is gated in
   both modes (tests, freestanding link, footprint off and on), and its fuzz target runs
   in both, treating an escaped exception outside the closed set as a crash.
5. **The from-scratch rule is unchanged:** the runtime is in-tree. (If the owner prefers
   LLVM libunwind and libcxxabi, as the first report asked, the first five rows of the
   work table become porting and shims, M instead of L, at the cost of the heap, TLS and
   static-initializer shims the first report listed.)

## Migration path

Order by where the measurements say exceptions pay, and keep line-rate paths as they are.

- **First, the runtime and the boundaries, with no library throwing:** the measurement
  of what `VTR_EXCEPTIONS` costs an image that throws nothing (the first report's
  "whole-image measurement"), and the `noexcept` checks, which are worth having anyway.
- **Then one synchronous, deep, rarely failing path:** filesystem metadata walking in
  `fat`/`exfat` (directory entries, FAT chains, the boot sector) between `co_await`s,
  behind the coroutine conversion boundary; and the devicetree and partition parsers
  (boot time, stored input). Measure the image before and after; stop if it does not
  shrink.
- **Then connection-fatal decoders, if the first step paid:** the HPACK decoder (the
  one path measured smaller here, on 64-bit), the TLS handshake message parser, QUIC
  frame decoding: each throws inside, converts to the connection error at its entry.
- **Never:** TCP, IP, UDP, ICMP, Ethernet, DHCP, DNS, mDNS, NTP input, the HTTP/1.1 head
  parser, the executors, timers, ISRs and drivers' completion paths.
- **Mixed builds** are avoided by construction (one mode per composition, libraries built
  per composition) and proved by the post-link check that every function has an unwind
  entry. Public headers of a throwing library declare both forms only where a hosted or
  `-fno-exceptions` user needs the `expected` one.
- **Footprint gates** gain an "exceptions off" check (none of the runtime symbols or
  tables) on every existing image, and an "exceptions on" budget per composition.
- **Fuzzing** builds each throwing parser's target in both modes; the exceptions build
  catches the closed set at the entry and treats anything else, or a `std::terminate`,
  as a crash. The fuzzers' executions per second in the two modes are the DoS evidence
  for each parser kept as values.

### Phase plan

One phase, after M5 (it gates nothing in M5 and touches every image's build). S is under
a day, M a few days, L a week or more.

| Item | Size |
|---|---|
| E1. Decision record (taxonomy, closed set, boundaries, one mode per image) and the rule edits above, once the owner accepts | S |
| E2. `noexcept` concept checks for callbacks and handlers in `io`, `executor`, `timer`, `http`, `http2` (useful without exceptions) | S |
| E3. `VTR_EXCEPTIONS` build option, `kvm-x86_64-eh` and `qemu-cortex-m-eh` presets, linker scripts keeping tables, footprint "off" gate on every image | M |
| E4. In-tree DWARF unwinder, `.eh_frame_hdr` search, raise/resume, x86-64 first, then AArch64 and RV32 | L |
| E5. Personality, LSDA, `__cxa_*`, per-core pool, closed-set matching, `vtr::raise` | M |
| E6. EHABI unwinder and personality routines for Cortex-M | M |
| E7. Tests on all five no-OS presets (both sides, nested, exhaustion, ISR and no-table frames) and fuzz targets for the CFI and LSDA parsers | L |
| E8. Post-link "every function has an unwind entry" check; whole-image measurement of the M1 composition with exceptions on and nothing throwing | M |
| E9. `task` conversion boundary (`unhandled_exception` to `expected`), tests | S |
| E10. `fat`/`exfat` metadata paths and the devicetree parser throwing inside, values at their entries; image size before and after; go/no-go for E11 | M |
| E11. HPACK and TLS handshake decoders, if E10 showed a gain | M |

## Open questions for the owner

1. Given these numbers (the thesis holds for deep synchronous propagation, not for vtr's
   per-packet paths or its coroutines), proceed with the phase above, or record the
   result and stay with values?
2. Accept the taxonomy as the rule: line-rate untrusted input, exhaustion, peer
   behaviour and cancellation always stay values?
3. Accept "coroutines are a conversion boundary" (no exception crosses `co_await`), which
   gives up propagation through tasks to keep their code size and avoid one rethrow per
   level?
4. Accept the closed set of exception types (no `std::exception`, no catch by base),
   which keeps RTTI out and the runtime small, but means third-party C++ that throws
   standard exceptions cannot run in a vtr image?
5. Is the runtime in-tree (L), or does the from-scratch rule get an exception for LLVM's
   libunwind and libcxxabi (M plus shims)?
6. Which presets get an exceptions twin: all five no-OS presets, or x86-64 and Cortex-M33
   first (the cheapest throw, and the profile Estell's work targets)?
