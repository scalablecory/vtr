# 5. Separation of concerns: are concerns separated clearly?

**Short answer.** Between components, yes, and a tool holds the line. Inside the large
components and between siblings written in parallel, less so. The recurring failure is
not a layering leak. It is that a second thing was built by copying the first, and the
shared part was never pulled out. Each such pair is a place where an agent fixes one
copy and has no signal that the other exists.

## What works

- **Layering is checked.** `check-deps` passes, portable code names no OS or device, and
  `platforms/` is the only composition root. No reviewer found a protocol library that
  knows about a device or a composition.
- **Sans-I/O cores where it was done on purpose.** `tcp::connection`, `quic::connection`,
  `http2::connection`, `ntp::engine` and `tls` take input and time and return output.
  Their tests link only their own library, and an agent changing a retransmission rule
  edits a function of state and time ([notes 3](areas/03-net-app.md), finding 1).
- **Contracts as shared test suites.** `vtr/io/testing/*_contract.hpp` gives every
  backend the same cases with stated fixture requirements.
- **Composition shared with its twin, once.** `examples/web-app/rpi_app.hpp` is one class
  used by the Pi image and by its simulated twin, "so that both run this code rather
  than two copies of it".
- **Small libraries in `media`.** The whole bass-dynamics path is six files and about
  600 lines. The twelve-way split costs satellite files (AW-3) but gives small contexts,
  and the reviewer's recommendation is to keep it.

## Findings

### AW-17. Second implementations are forks of the first (high)

| Pair | What is shared by copying | Divergence already present |
|---|---|---|
| `exfat` from `fat` | About 150 lines of sector cache, the UTF-8/UTF-16 converters, six value types, the whole test fixture; 48 function names in common | exfat's `sector()` has a bounds check fat's lacks; both headers grew past their recorded size since the size rule |
| IPv6 TCP from IPv4 TCP in `netstack` | `on_tcp`/`on_tcp6`, `send_reset`/`6`, the cookie functions, `flush_conn`/`6`, `tcp_config_for`/`6`, in different files | `on_tcp6` gives a reachability hint; the cookie check is inlined on one side; only the IPv6 side points back |
| `lan95xx` from `usb::ecm_device` | The transmit slot, discard and link-bounce skeleton, with identical comment text | The ECM transmit deadline is absent from lan95xx (not verified whether by decision) |
| Web-app entry files | 100 to 150 lines each of pools, the `env` struct, console hooks, counter dump and stack bring-up in `uefi.cpp`, `kernel.cpp`, `linux_tap.cpp`, `rpi_app.hpp` and the twins | Pool sizes differ by board with no table; the twin's NIC counter lists are shorter than the image's |
| `hal/cadence` `gem` and `hal/e1000` `nic` | 36 shared windows in the drivers, 53 in their tests | |
| `platform/i2c` and `platform/spi` | `sim.hpp` (43 windows), the contract suite, the header | |
| `mps2-an505` and `riscv32-virt` | `runtime.cpp` (71 of 72 lines), the demo (82 of 89), the benchmark (41 of 41) | |
| `hal/x86_64` and `hal/aarch64` consoles | `console_hold`, verbatim but for the pause instruction | |
| `uring/tap.cpp` and `virtio/net.hpp` | The virtio_net_hdr builder, a parser of Ethernet, IP and TCP headers | Different byte helpers; the comment says the two must take the same frames |

(Notes [2](areas/02-net-lower.md) finding 2, [4](areas/04-security-storage.md) finding 1,
[6](areas/06-platform-hal.md) findings 6, 7 and 13, [7](areas/07-composition-build.md)
finding 3; [chapter 2](02-measurements.md), section 2.4.)

The measured exact duplication is low (2.9% of non-test code). The point is where it
sits: in the pairs an agent is most likely to be asked to change, and with fixes
already landing on one side. This is the pattern the research predicts for
agent-written code: duplication in place of reuse, because an agent copies what is
nearby and a worker in its own worktree does not see the sibling being written
([chapter 1](01-research.md), degradation mode 2).

*Recommendation.* Two steps. Now: a "mirrored in `<path>`, change both" comment at each
copied block, which costs minutes and removes the hazard. Then, as upkeep items in order
of risk: a `sector_cache` shared by fat and exfat; one address-family-parameterized
listener and cookie path in netstack; a USB bulk packet-device core with framing as a
policy; a `native_composition` class generalizing `rpi_app.hpp` for every board; one
offload-header helper. And a rule in the `new-library` skill: before writing the second
library of a family, list what the first already has and extract it first.

### AW-18. Abstractions were shaped by their first implementation and not revised for the second (high)

- **`usb/host.hpp` is DWC2's contract.** It says the controller updates `toggle`; xHCI
  does not use it. It defines `timed_out`; xHCI never returns it. xHCI also acts on the
  standard control requests the core sends (SET_ADDRESS, SET_CONFIGURATION and four
  more), which an agent changing the enumeration sequence in the usb library cannot see.
  All of this is written only in `hal/xhci` ([notes 6](areas/06-platform-hal.md), finding 5).
- **The transport codecs are IPv4-typed.** `tcp::write` and `tcp::parse` take IPv4
  addresses. IPv6 callers pass `{}, {}, true`, using the `offload` flag to mean "do not
  checksum", then patch the checksum at a literal offset: 12 such calls and 31
  `data() + 16` pokes ([notes 2](areas/02-net-lower.md), finding 3).
- **Two DMA-barrier idioms contradict each other.** `hal/cadence/gem.hpp:240-282` argues
  that a C++ fence does not order for a bus-master device on AArch64 and uses
  `dmb osh*`; xhci, nvme, e1000 and virtio use `std::atomic_thread_fence` for the same
  job, and `regs.hpp` says barriers are the bus's policy, which neither follows. Which
  is right was not determined. The next driver author will copy whichever is nearer
  ([notes 6](areas/06-platform-hal.md), finding 4).
- **The shared contract suites do not check the rule the concept leads with.**
  "Destroying a suspended awaiter abandons the operation" has no case in the stream,
  datagram or packet suites. A backend can pass "the contract" without the lifetime
  rule `CLAUDE.md` calls easy to break ([notes 1](areas/01-core-io.md), finding 3).

`CLAUDE.md` already holds the principle: "an abstraction with one implementation is a
guess". What is missing is the step after the second implementation arrives.

*Recommendation.* A rule in `plan/rules.md` and the `new-library` skill: the commit that
adds a second implementation of a concept updates the concept's header (what holds for
all, what is implementation-specific) and its contract suite. Fix the four cases above;
the DMA one needs a decision record because it may be a correctness question.

### AW-19. A few headers are whole libraries, and one class holds a subsystem (high)

Fourteen public headers in `hal` exceed 500 lines, and the largest files in the tree
are single class templates:

| File | Lines | Shape |
|---|---|---|
| `storage/exfat/exfat.hpp` | 2,040 | one header; grew past its size exception |
| `storage/fat/fat.hpp` | 1,783 | the same |
| `hal/xhci/xhci.hpp` | 1,720 | one driver class; endpoint state is 13 booleans |
| `net/mdns/responder.hpp` | 1,651 | one class template from line 174 to 1,648; a 290-line coroutine; 49 `if constexpr` branches; non-template helpers as static members |
| `net/netstack/stack.hpp` | 1,644 | `class stack` is one 870-line declaration with about 200 private members |
| `net/http/pipeline.hpp` | 1,458 | |
| `hal/virtio/net.hpp` | 1,111 | |

These are the files that cost the most context in the transcripts
([chapter 8](08-sessions.md)). The tree contains the fix as a pattern:
`http/server.hpp` is a template class whose header is declarations, grouped under
comments that name the `detail/` header holding each body, with the includes at the
end. An agent finds "response sending" from the declaration without opening the
671-line body file ([notes 3](areas/03-net-app.md), exemplar 1).

*Recommendation.* Make that pattern the rule for a header-only template over about 600
lines, and apply it to `mdns` (split out the non-template name and tie-break code,
which then becomes testable and fuzzable alone), `xhci`, `fat`, `exfat` and `class stack`
(the open upkeep item; it also needs a "defined in `stack_x.cpp`" line per group and a
comment per IPv4 method).

### AW-20. The protocol state machine lives in three different places (high for transfer of knowledge)

- Sans-I/O class plus coroutine driver: `quic`, `http2`, `ntp`, `tcp`, `tls`.
- State machine written as coroutines of a `client<Socket, Timers>` template: `dhcp`,
  `dhcp6`, `dns`, `mdns`.
- Parsers plus a coroutine connection: `http`.

The second kind cannot be driven without sockets and timers, so its fuzz target builds
its own fake timers and socket, its tests link `netstack`, `executor` and `simulation`,
and changing a retransmission rule means reasoning about cancellation tokens and frame
allocators ([notes 3](areas/03-net-app.md), finding 1). The skill already says
"Protocol cores are sans-I/O" in one line; the four early libraries predate it and
three of them are what the skill tells a new author to copy.

*Recommendation.* State the rule with a small example (`ntp/engine.hpp`). Do not rewrite
the four; when one is next opened for a feature, lift its decisions ("what to send
next", "what this reply means") into plain functions first, as `ntp::judge_reply` does.

### AW-21. Two components do one job, and nothing says which is live (medium)

| Job | Candidates | Which is used |
|---|---|---|
| Map X.509 signature algorithms onto crypto | `x509-crypto/verifier.hpp`; `tls/provider.hpp:129-300` | Production TLS uses the second; the one named for the job is used only by x509's tests |
| Hold a wiped secret | `crypto::secret<N>` (copyable); `tls::secret_bytes<N>` (move-only) | Both |
| SPI and I2C abstraction | `serial-bus` (synchronous); `spi`, `i2c` (asynchronous) | Every real driver uses `serial-bus`; nothing outside themselves uses `spi`, `i2c`, `gpio`, `pwm` or `i2s`, and `hal/rp2350` has its own `gpio` |
| Write an NMEA sentence | `nmea/writer.hpp`; `hatproto/text.hpp` | Both |
| Decode a DER ECDSA signature | `crypto/detail/ec.hpp`; `x509/src/certificate.cpp` | The second is called only by tests and fuzz |
| Big-endian load and store | `core/endian.hpp`; `crypto/bytes.hpp`; local loaders in 14 more files | |

(Notes [4](areas/04-security-storage.md) findings 2 and 3, [5](areas/05-time-media.md)
finding 14, [6](areas/06-platform-hal.md) finding 9.)

An agent told to change certificate signature checking greps "x509" and "verifier",
lands in `x509-crypto`, changes it, passes x509's tests, and HTTPS is unchanged.

*Recommendation.* For each row, either merge or put one sentence in both file headers
saying which is used where and why. The SPI/I2C row needs a paragraph in
`libraries/README.md` and the skill, because the next driver author must choose.

### AW-22. Compile-time variant macros are an undeclared configuration language (high in compositions)

Eighteen `VTR_WEB_APP_*` macros with about 240 uses select between builds, set from
three CMake files. No file lists them or their legal combinations. Two prefixes select
a board (`_NIC_*` in the image, `_SIM_*` in the twin). `VTR_WEB_APP_TLS` changes
constants in shared headers (`native_connections` 32 or 48), so a translation unit
compiled without the macro silently gets the other table size. `uefi.cpp` has 50
preprocessor lines inside one 170-line `app_main`. The platform demos use the same
device: one source, N images by `-D` ([notes 7](areas/07-composition-build.md), finding 4).
In `core`, `allocators/pool.hpp` interleaves three build shapes under `#if` at nine
places, and the freestanding path is compiled only by the QEMU presets
([notes 1](areas/01-core-io.md), finding 10).

`CLAUDE.md` prefers "separate targets and static composition (concepts, `if constexpr`)
over runtime flags". Preprocessor variants are neither: they hide which code a build
runs from an agent reading one file, and from the compiler when the variant is not
built.

*Recommendation.* Declare each variant macro in one place with who sets it and what it
selects. A macro may not change a constant in a shared header: pass it as a template
parameter or a config struct, so a mismatch is a compile error. Split `uefi.cpp`'s NIC
discovery into per-NIC headers chosen by one include.

### AW-23. Internals are public, and one `detail` class is the API (medium)

`tls::detail::core` carries the public members `receive`, `write`, `close`,
`update_key`; client and server reach into about ten of its fields through `this->`.
`datagram_network::impl()` returns a `detail::` pointer publicly;
`executor::mutable_stats()` exists for `event_loop`; `bucket_pool::push`/`pop` are
public for `default_pool`. None is marked as internal
(notes [1](areas/01-core-io.md) finding 9, [4](areas/04-security-storage.md) finding 5).
An agent cannot tell API from plumbing, and will call the plumbing.

*Recommendation.* A one-line convention, `// For event_loop only.`, or friendship. A
class the README documents as API does not live in `detail`.

### AW-24. Tests are coupled across components through include paths (medium)

Covered in AW-4 for where the files live. The separation cost: six network libraries'
tests depend on netstack's `tests/sim_network.hpp`; `tls-stream` on `tls/examples`;
`platforms/rpi-3b` on `hal/sdhci/tests`; `rp2350-gpsdo-hat` on two drivers' `tests/`.
None of these dependencies is declared in a `DEPS` line, so `check-deps` does not see
them and the owning component cannot know.

*Recommendation.* `check-deps` refuses an include path into another component's
`tests/`, `examples/` or `fuzz/`. A shared fake moves to `include/vtr/<name>/testing/`
and becomes a declared dependency.

## Verdict on the question

Concerns are separated clearly where a rule and a tool exist (layers, areas, the
component shape). They are not where the only guard is an agent noticing a sibling:
forks, first-implementation abstractions, and two answers to one job. Parallel workers
in separate worktrees make this structural, not accidental, so the fix is in the
process ([chapter 10](10-degradation.md)) as much as in the code.
