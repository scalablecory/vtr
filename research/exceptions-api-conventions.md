# Exceptions in vtr's APIs: the error-site survey and the conventions for phase 13j

Groundwork for item E1 of [phase 13j](../plan/phase-13j-exceptions.md): the decision
record that supersedes [decision 0004](../design/decisions/0004-error-handling.md) and the
API conventions it carries. Phase 13j's decisions 1 to 8 are taken as given (exceptions
and RTTI on in every build, propagation through coroutines, cancellation a value, the
taxonomy of decision 4). This note surveys every component's error sites against that
taxonomy, drafts the conventions, says what the I/O contract suites change, drafts the
rule text of decision 7, and lists the risks with a recommended answer each. Nothing here
changes a rule or a header.

- **Observed:** 2026-12-13, tree at `baabb5c7`. No compiler was run: the survey is of the
  source text.
- **Sources:**
  - [plan/phase-13j-exceptions.md](../plan/phase-13j-exceptions.md), decisions 1 to 8 and
    items E1 to E11.
  - [cxx-exceptions-hot-paths.md](cxx-exceptions-hot-paths.md), "Results", "An error
    taxonomy for vtr" and "Proposed rule changes"; [cxx-exceptions-rtti-noos.md](cxx-exceptions-rtti-noos.md),
    "Mixing with libraries built without exceptions", "Coroutines, interrupts and cores"
    and "Images and linker scripts".
  - Decisions [0004](../design/decisions/0004-error-handling.md) (whole),
    [0011](../design/decisions/0011-native-io-api-shape.md) (completions return the
    buffer), 0013 (frame exhaustion is fatal), 0093 (arming cannot fail).
  - vtr code at `baabb5c7`: `libraries/io/async-io/include/vtr/io/error.hpp` (the 17
    `io::error` values), `io/completion.hpp`, `io/concepts.hpp:59-193` (the I/O
    concepts), `io/testing/*_contract.hpp` and `failing.hpp`;
    `libraries/core/coro/include/vtr/coro/task.hpp:48`, `detached.hpp:29`,
    `when_all.hpp:41` (each promise panics in `unhandled_exception`);
    `libraries/storage/fat/include/vtr/fat/fat.hpp:313-664`;
    `libraries/security/tls/include/vtr/tls/alert.hpp:51`, `connection.hpp:98-117,348,722-744`,
    `client.hpp:354-739`; `libraries/security/tls-stream/include/vtr/tls_stream/stream.hpp:228-330`;
    `libraries/net/http/include/vtr/http/client.hpp:109-366`;
    `libraries/net/http2/include/vtr/http2/hpack.hpp:391`;
    `libraries/media/audio-process/include/vtr/audio_process/cascade.hpp:45-61`.
  - The rule text decision 7 changes: `CLAUDE.md` "Freestanding profiles";
    `plan/rules.md:41-42,134-139,172-175`; `.claude/rules/code.md:20-21,92`;
    `.claude/skills/new-library/conventions.md` (rows "Errors", "Configuration
    validation"), `readme-template.md` ("Ownership, cancellation, allocation"),
    `SKILL.md` (sections 3 and 4); `design/requirements.md` REQ-S5; `ARCHITECTURE.md`
    "What is absent".
  - C++23 [expr.await]/2 (no `co_await` in a handler), [dcl.fct.def.coroutine]/5
    (`unhandled_exception` runs inside the body's implicit handler), [except.spec] (an
    exception leaving a `noexcept` function calls `std::terminate`).
- **Reproduced:** yes. [`exceptions-api-conventions/survey.py`](exceptions-api-conventions/survey.py)
  prints the per-component counts (`survey.py counts .`) and every error-like enum with
  its values (`survey.py enums .`). Counts are regular-expression matches, good for sizing
  work and not exact: an origin may be a `std::unexpected` built for a value outcome, and
  a header's `result<` count includes bodies. The `noexcept` counts below are
  `grep -ow noexcept` over the same files. The classification of each error is by
  reading its enum and the comments at its declaration, plus the call sites named in
  the sources for the deeper libraries; the call depths are estimates from the code
  structure, stated as such.

## 1. The survey

### How each error is classified

Decision 4, applied as an ordered test; the first that holds decides:

1. **A bug in the program** (a broken invariant, a sizing error the tests find): **panic**,
   as today. No error that is a value today becomes a panic in the conversion (risk R10).
2. **An outcome the caller's normal control flow handles**: would-block, end of stream,
   an incomplete parse, a lookup that found nothing, a refused optional request, a
   predicate's "no", a single datagram exchange with no answer: **value, outcome
   (V-out)**.
3. **Input a peer can send at line rate** (per packet, per request, per stream, per
   sample), rejected by a parser whose caller counts and drops: **value, line rate
   (V-line)**.
4. **Exhaustion the caller can wait out or retry** (a pool, a ring, a queue): **value,
   exhaustion (V-exh)**.
5. **Cancellation**: **value (V-cancel)**, `io::error::canceled`.
6. Otherwise the operation could not do what it promised: **throw**, of one of the kinds
   in section 2.2: `io` (device, firmware, kernel), `conn` (the peer or the network ended
   or refused the connection), `proto` (the peer broke the protocol; fatal to the
   connection), `malformed` (stored, firmware or device input is corrupt), `auth` (the
   peer or the data could not be authenticated), `state` (the object's state does not
   allow the operation), `arg` (an argument or configuration is refused), `space` (a
   bound the caller cannot wait out).

An operation that retries internally and exhausts its retries (a resolver that asked every
server) throws `conn`; the single exchange inside it (one query, one timeout) is V-out to
its loop. Decision 4 lists "a reset or timed-out connection" as a throw; that holds for a
connection's stream. For a stream of datagrams, an ICMP-derived error stays V-line: an
off-path sender can forge it at line rate.

### Columns

R: mentions of an `expected`/`result` type in `include/` and `src/`. O: failure origins.
P: propagation lines (`return std::unexpected(r.error())`), what exceptions remove.
A: panic and assert sites (unchanged). N: `noexcept` (each on a path that will throw must
go, or the throw terminates: risk R4). Depth: frames from the failure's origin to the
code that handles it, `s` synchronous, `c` coroutine, estimated from the structure.

Totals over 99 components: R 1,031, O 2,210, P 445, A 183, N 8,252.

### Layer 1: core and io (16 components; R 53, O 56, P 2, A 88, N 1,046)

| Component | R / O / P / N | Error types | Throw | Value | Depth |
|---|---|---|---|---|---|
| `allocators` | 3 / 6 / 0 / 208 | `alloc_error` (3) | `bad_alignment`, `bad_size`: arg | `out_of_memory`: V-exh (the provider is the "try" primitive pools build on; `plan/rules.md` "Exhaustion, by layer"). 13i's `operator new` throws `std::bad_alloc` on top | 1s |
| `buffer`, `pools` | 0 / 0 / 0 / 94 | empty lease | none | empty lease: V-exh | 1s |
| `core` | 0 / 0 / 0 / 43 | `panic.hpp` | none; gains the root type (section 2.2) | none | - |
| `coro` | 0 / 0 / 0 / 69 | three promises panic in `unhandled_exception` | E7's work: `task` stores and rethrows | - | - |
| `sync` | 3 / 3 / 0 / 82 | `io::result<void>` from waits | none | `canceled`: V-cancel | 1c |
| `async-io` | 19 / 26 / 2 / 156 | `io::error` (17), `completion<T>`, `after_failed_accept` | `connection_reset`, `connection_refused`, `connection_aborted` (on an established stream), `timed_out`, `network_unreachable`, `host_unreachable` (streams): conn. `not_connected`, `already_connected`, `closed`: state. `address_in_use`, `address_unavailable`, `message_too_long`, `invalid_argument`, `unsupported`: arg. `io_failure`: io | `canceled`: V-cancel. `no_buffer_space`: V-exh. `connection_aborted` before accept, ICMP-derived datagram errors: V-line. End of stream (0 bytes): V-out | 1c to 4c |
| `executor` | 3 / 3 / 0 / 65 | `io::result<void>` from sleeps | none | `canceled`: V-cancel | 1c |
| `simulation` | 25 / 18 / 0 / 57 | `io::result` in device and link models | none of its own: models keep injecting codes; the implementations they back throw (E8) | injected codes | - |
| `core-cache`, `fmath`, `linalg`, `random`, `telemetry`, `time`, `wide` | 0 / 0 / 0 / 272 | none | none | none | - |

Layer total to convert: about 15 throw sites (`async-io`'s helpers and `allocators`),
plus the `completion<T>` redesign (section 3) and E7's promises. The work here is the
types, not the sites.

### Layer 2: storage and the devicetree (6 components; R 206, O 456, P 172, A 6, N 296)

| Component | R / O / P / N | Error types | Throw | Value | Depth |
|---|---|---|---|---|---|
| `block` | 7 / 8 / 2 / 56 | `io::result<bool>` submit, completions | slice out of range: arg | `submit` false (queue full): V-exh; `canceled` | 1c |
| `fat` | 76 / 156 / 73 / 66 | `fat::error` (15) | `io`: io. `not_fat`, `corrupt`: malformed. `unsupported`, `invalid_name`, `invalid_argument`: arg. `exists`, `not_dir`, `is_dir`, `not_empty`, `read_only`, `needs_repair`: state. `no_space`, `too_large`: space | `not_found` from `stat` and the end of `next(dir_cursor&)`: V-out (`std::optional`). `open` of a missing path without `create`: throws state (`not_found` is a code of the state kind; risk R9) | 4c (`read_blocks` completion, `load`, `sector`, the walk, the public operation) |
| `exfat` | 88 / 180 / 79 / 70 | `exfat::error` (15, the same values) | as `fat` | as `fat` | 4c |
| `partition` | 7 / 31 / 4 / 24 | `partition::error` (9) | `too_short`, `bad_revision`, `bad_size`, `bad_crc`, `bad_lba`, `bad_entry`, `loop`: malformed. `io`: io | `no_signature` (not a partitioned disk): V-out | 1s + 1c |
| `sd` | 26 / 62 / 13 / 31 | `io::result` | card initialisation and command failures (timeouts, card status errors): io; a card that is gone: conn | a command retried inside the driver after a CRC error: V-out to its loop | 3c |
| `devicetree` | 2 / 19 / 1 / 49 | `devicetree::error` (8) | all eight: malformed, at open | 25 lookups returning `std::optional`: V-out | 2s to 3s |

The largest gain in the tree: 152 of `fat`'s and `exfat`'s 336 origins pass the error on
unchanged (P), all inside coroutines, so they become one rethrow per frame (decision 5's
cost, measured in E7). Sites to convert: about 360.

### Layer 3: security (5 components; R 257, O 395, P 79, A 5, N 717)

| Component | R / O / P / N | Error types | Throw | Value | Depth |
|---|---|---|---|---|---|
| `crypto` | 30 / 18 / 5 / 290 | `crypto::error` (6) | `entropy_failure`, `retries_exhausted`: io. `request_too_large`: arg | `invalid_public_key`, `invalid_private_key`, `zero_shared_secret`: V-out (a check's "no", mapped to an alert one frame up by `tls`) | 1s |
| `tls` | 138 / 193 / 55 / 400 | `tls::result<T> = std::expected<T, alert>` | every alert in the handshake and record layers: proto (decryption failures, `bad_record_mac`: auth), thrown inside the core and caught once at each public entry (`receive`, `start`, `write`, `close`, `update_key`, `provide`, `export_keying_material`) | the entries keep `step` with `event::failed` and the alert written into `out` (section 2.7): the core is a conversion boundary because the alert record must still be sent | 5s to 6s (extension parser, message parser, `on_*`, `on_handshake_message`, `drain`, `receive`) |
| `tls-stream` | 10 / 34 / 1 / 26 | `io::result`, `completion<T>` | a failed handshake: proto (or auth), with the alert and its sender; truncation without `close_notify`: conn; reads and writes on a failed or unstarted stream: state; the transport's exceptions pass through | `close_notify`: end of stream, V-out. `canceled`: V-cancel | 1c to 2c |
| `x509` | 79 / 150 / 18 / 0 | `x509::error` (40) | 23 parse values (`truncated` to `too_many_subtrees`): malformed. 17 path values (`expired` to `bad_reference_identity`): auth, except `search_budget`, `chain_too_long`, `too_many_certificates`: space | none | 3s to 5s (DER primitive, field, certificate, path search) |
| `x509-crypto` | 0 / 0 / 0 / 1 | none | none | none | - |

`tls` and `x509` are the deep synchronous chains the hot-path note measured smaller with
exceptions (HPACK's shape): 73 propagation lines go, and none crosses a `co_await`. Sites:
about 360. `x509` has no `noexcept` at all, so it can throw without edits beyond the
throw sites; `tls` has 400, nearly every one on a path that will throw.

### Layer 4: net, without HTTP (12 components; R 64, O 121, P 11, A 11, N 1,872)

| Component | R / O / P / N | Error types | Throw | Value | Depth |
|---|---|---|---|---|---|
| `ethernet`, `ip`, `udp`, `tcp` | 0 / 0 / 0 / 363 | `ip::parse_error` (5 and 3), `std::optional` parsers | none | every parse failure: V-line. TCP's protocol outcomes (drop, challenge ACK, RST): V-out | 1s |
| `dhcp`, `dhcp6`, `mdns` | 0 / 0 / 0 / 128 | `std::optional` parsers; `dhcp6::status` (wire codes) | none: a socket's io failure reaching `run()` is caught there, which suspends and retries (section 2.6) | parse failures: V-line; a server's status code: V-out | 1c to 2c |
| `dns` | 2 / 0 / 0 / 47 | `dns::status` (9), `rcode`, `outcome` | `server_failure`, `timed_out`, `no_servers` after every server was asked: conn. `bad_name`: arg | `no_such_name`, `no_data`: V-out. `no_resources`: V-exh. `canceled`. One query's timeout inside the loop: V-out | 2c |
| `netstack` | 23 / 58 / 4 / 717 | `io::error` through the socket awaiters | as `async-io`'s table, at each awaiter's `await_resume` | as `async-io`'s table | 1c at the awaiter, 2c to 4c to the application |
| `ntp` | 2 / 12 / 0 / 123 | `ntp::query_error` (11) | `io`: io. `invalid_config`: arg | `timeout` of one query, `kiss_*`, `unsynchronized`, `no_time`: V-out. `no_buffer`: V-exh. `canceled` | 1c |
| `phy` | 27 / 25 / 7 / 36 | `phy::error` (4), `mdio_error` (2) | `bus`, `reset_timeout`, MDIO `timeout`, `bad_frame`: io. `unsupported`: arg | `absent` while probing addresses: V-out | 2s |
| `quic` | 10 / 26 / 0 / 458 | `transport_error` (18), `header_status`, `stream_error` (7) | transport errors: proto, thrown in the frame decoders and caught at the connection's input entry, which emits CONNECTION_CLOSE (section 2.7). `unknown_stream`, `wrong_direction`, `finished`: state. `connection_closed`: conn | `header_status::malformed`, `fixed_bit`: V-line. `stream_error::limit`: V-exh. `reset` (a peer's RESET_STREAM), `not_ready`: V-out | 3s to 4s |

The line-rate layer: almost nothing throws. Sites: about 60, most in `netstack`'s
awaiters. The work is in `noexcept` (1,872, `netstack` 717 alone) on the paths from an
awaiter to the application, and in `quic`'s decoders.

### Layer 5: HTTP (2 components; R 39, O 97, P 15, A 0, N 507)

| Component | R / O / P / N | Error types | Throw | Value | Depth |
|---|---|---|---|---|---|
| `http` | 24 / 57 / 6 / 272 | `prepare_error` (5), `io::result`, `bool` from the client's writes | server: a write to a reset peer: conn, caught by the connection loop. Client: an invalid method, target, host or field: arg; a field that no longer fits, `too_many`, `no_room`: space; a call in the wrong phase: state; a malformed response: proto; the stream ending inside a head: conn. `prepare_error::invalid_field`, `owned_field`, `bad_status`: arg | server: a malformed request is a 400, V-line, as today. Client: no buffer for the response: V-exh | 1s (parser) + 1c to 3c |
| `http2` | 15 / 40 / 9 / 235 | `hpack::error` (5), `error_code` (14, wire), `send_error` (5), client `outcome` (6) | HPACK errors: proto (COMPRESSION_ERROR), thrown in the decoder and caught at the connection's input entry, which sends GOAWAY. Connection errors: proto, likewise. `send_error::invalid_field`: arg; `failed`: conn | stream errors (RST_STREAM from either side, `refused`): V-out, so a peer resetting streams at line rate (the rapid-reset pattern) never pays a throw. `send_error::no_room`: V-exh; `not_writable` (flow control): V-out | 3s (`decode_integer`, `read_string`, `decode`) + 2s + 1c |
| `http3` | - | does not exist yet | written exception-first | - | - |

Sites: about 90.

### Layer 6: time, media and platform (34 components; R 210, O 536, P 69, A 25, N 1,815)

| Component | R / O / P / N | Error types | Throw | Value | Depth |
|---|---|---|---|---|---|
| `audio-dynamics`, `audio-meter`, `audio-process`, `audio-transition`, `audio-sample` | 28 / 88 / 6 / 95 | per library `error` (7 to 11) | setup errors from `requirements`, `bind`, `validate` and constructors (`invalid_parameter`, `invalid_channels`, `invalid_groups`, `invalid_coefficients`, `invalid_format`, `invalid_policy`, `design`, `size_overflow`, `storage`, `short_storage`, `short_output`, `alias`): arg | per-frame errors from `process` (`malformed_frame`, `malformed_view`, `nonfinite_input`, `nonfinite`, `out_of_range`, `arithmetic_overflow`, `output_overflow`, `count_overflow`, `overflow`, `stage_failure`, `bank_failure`, `busy`, `not_ready`, `unbound`, `invalid_state`): V-line. `process` is the data plane, `noexcept`, possibly in a DMA completion | 1s to 2s |
| `contour`, `filter-design`, `gain-curve`, `signal-envelope` | 14 / 36 / 2 / 27 | `error` (2 to 5) | `invalid_*`, `unrepresentable`: arg (design time) | `signal-envelope`'s `invalid_input`, `overflow` on samples: V-line | 1s |
| `signal-filter` | 3 / 10 / 2 / 6 | `section_error` (6) | `nonfinite_coefficients`, `unstable_poles`: arg | `nonfinite_input`, `nonfinite_state`, `nonfinite_history`, `arithmetic_overflow`: V-line | 1s |
| `wav` | 6 / 19 / 1 / 18 | `wav::error` (10) | `signature`, `truncated`, `chunk_bounds`, `missing_format`, `duplicate_format`, `malformed_format`, `malformed_data`, `size_overflow`: malformed. `unsupported`, `short_output`: arg | none | 1s to 2s |
| `color` | 0 / 0 / 0 / 81 | none | none | none | - |
| `gpsdo` | 4 / 10 / 0 / 167 | `capture_error` (8) | `bad_window`: arg | the rest (a capture rejected): V-out | 1s |
| `hatproto`, `nmea` | 8 / 120 / 13 / 238 | `hatproto::error` (8), `nmea::errc`, `reject`, `write_error` | writer: `invalid_character`, `bad_address`, `bad_start`, `bad_value`: arg | every parse and framing failure: V-line (a serial line at line rate). `no_room`, `no_space`: V-exh | 1s |
| `stability` | 34 / 64 / 8 / 140 | `stability::error` (4) | `invalid_m`, `history_too_small`: arg | `too_few_samples`, `overflow`: V-out | 1s to 2s |
| `timebase` | 1 / 7 / 0 / 76 | `time_error` (4) | leap table `bad_entry`: malformed; `table_full`: space | `before_1972`, `out_of_range` on a converted time (it may come from a peer): V-out | 1s |
| `servo` | 0 / 0 / 0 / 66 | `two_dac_status` | none | saturation is a status, V-out | - |
| `clocksim`, `estimation`, `oscillator`, `robust` | 0 / 0 / 0 / 209 | none | none | none | - |
| `gpio`, `i2c`, `i2s`, `pwm`, `spi` | 72 / 76 / 7 / 330 | `error` (7 to 12 each) | `fault`, `timeout`, `bus_stuck`, `arbitration_lost`, `clock_stretch_timeout`, `nack_data`, `nack_address` in a transfer: io. `invalid_argument`, `unsupported`: arg. `in_use`: state | `canceled`. `no_buffer_space`, `busy`: V-exh. `superseded`, `stopped`, `disarmed`, `not_armed`: V-out. `nack_address` from a probe: V-out | 1c to 2c |
| `machine` | 5 / 1 / 0 / 9 | `dma_error` (2) | `unaddressable`: arg | `exhausted`: V-exh | 1s |
| `serial-bus` | 2 / 4 / 0 / 42 | `bus_error` (5), `device_error` (13) | `nak_*`, `arbitration`, `timeout`, `fault`, `verify_failed`: io. `wrong_id`, `bad_value`: malformed. `unsupported`, `out_of_range`: arg. `sequence`: state | `not_ready`, `empty`: V-out | 2s to 3s |
| `usb` | 33 / 101 / 30 / 127 | `io::result` | a malformed descriptor at enumeration: malformed. A stalled or timed-out transfer: io. A detached device: conn | `canceled`. A full transmit ring: V-exh | 3c (transfer, enumeration step, enumerate or bind) |
| `acpi`, `pci`, `regs`, `topology` | 0 / 0 / 0 / 184 | `std::optional` lookups | none today (a malformed ACPI table would be malformed when one is parsed) | lookups: V-out | - |

Sites: about 290, `usb` (101) and `stability` (64) the largest. The media libraries split
cleanly in two: what is configured throws, what is processed per frame stays a value.

### Layer 7: hal (24 components; R 202, O 549, P 97, A 48, N 1,999)

| Component | R / O / P / N | Error types | Throw | Value | Depth |
|---|---|---|---|---|---|
| `virtio`, `e1000`, `cadence`, `xhci`, `dwc2`, `sdhci`, `nvme` | 39 / 153 / 5 / 527 | `init_error` per driver (3 to 16 values); `nvme::namespace_error` | at initialisation: timeouts, `controller_fatal`, `admin_failed`, `features_rejected`, `queue_unavailable`: io. `no_device`, `absent`, `not_gem`: io (the composition named a device that is not there). `bad_config`, `unsupported*`, `no_version_1`: arg. `no_memory`, `no_buffers`: space. `bad_geometry`, `bad_format`, `bad_capabilities`, `config_unstable`: malformed | completions (ISR and polled) deliver values: `noexcept` per decision 6. The awaiter turns a failed completion into a throw in `await_resume` | init: 2s to 3s; I/O: 1c at the awaiter |
| `bcm2835` | 55 / 103 / 19 / 337 | `clock_error`, `dma_error`, `fb_error`, `mailbox_error`, `property_error`, `thermal_error` | mailbox `no_answer`, `abandoned`, `bad_answer`; property `not_answered`, `bad_layout`, `no_tag`, `tag_unanswered`, `short_value`; `fb_error::firmware`, `not_as_asked`, `bad_layout`, `overlaps_arm_memory`: io or malformed (firmware answers). `invalid_argument`, `unsupported`, `misaligned`, `no_room`, `out_of_range`, `no_source`: arg. `no_memory`: space. DMA `fault`, `timeout`: io at the awaiter | `busy`, DMA `no_buffer_space`, `in_use`: V-exh. `canceled`. `thermal_error::not_valid`: V-out | 2s to 3s |
| `rp2350` | 16 / 64 / 0 / 204 | `clock_error` (8), `dma_error` (6), `pio_error` (5), `asm_error` (8) | clock bring-up (`reset_stuck`, `xosc_not_stable`, `pll_*_no_lock`, ...): io at boot. `pio_error`, `asm_error`, `bad_plan`, DMA `bad_config`: arg (in constant evaluation, the PIO assembler's throw is a compile error). DMA `read_error`, `write_error`, `stuck`, `overrun`: io at the awaiter | DMA `busy`: V-exh | 1s to 3s |
| `uefi` | 2 / 6 / 0 / 12 | `map_error` (6) | all: malformed (the firmware's memory map), at boot | none | 2s |
| `lan95xx` | 20 / 40 / 19 / 42 | `io::result` | initialisation and control transfers: io | `try_transmit` `no_buffer_space`: V-exh; `canceled` | 2c to 3c |
| `uring` (Linux) | 65 / 107 / 23 / 208 | `io::result`, errno mapped | as `async-io`'s table, at each awaiter | as `async-io`'s table; `submit` false (ring full): V-exh | 1c at the awaiter |
| `arm` (PL011 stream) | 3 / 3 / 0 / 83 | `io::result` | as the stream contract | as the stream contract | 1c |
| `skyworks`, `ti`, `sciosense` | 0 / 69 / 31 / 87 | `serial-bus` `device_error` | as `serial-bus` | as `serial-bus` | 2s to 3s |
| `allocators-hosted` | 2 / 4 / 0 / 7 | `alloc_error` | as `allocators` | as `allocators` | 1s |
| `x86_64`, `aarch64`, `riscv`, `cortex_m`, `barrier`, `random-linux`, `topology-linux` | 0 / 0 / 0 / 492 | panics (39) | none: ISRs, trap entry and the executor loop are `noexcept` boundaries (decision 6) | - | - |

Sites: about 420; the drivers' throws are almost all at initialisation, where the handler
is the composition (E10) and the call depth is shallow.

### Sizes for E9's sub-items

| E9 sub-item | Components | Throw sites to write (approx.) | Propagation lines removed | `noexcept` to review | Character |
|---|---|---|---|---|---|
| core and io | 16 | 15 | 2 | 1,046 | types: the root, `completion<T>`, the concepts (with E7 and E8) |
| storage and devicetree | 6 | 360 | 172 | 296 | deep coroutine chains; the most removed code |
| security | 5 | 360 | 79 | 717 | deep synchronous chains; a conversion boundary in each sans-I/O core |
| net | 12 | 60 | 11 | 1,872 | mostly values; awaiters throw; `quic`'s decoders |
| http, http2, HPACK | 2 | 90 | 15 | 507 | HPACK and connection errors throw; requests and streams stay values |
| time, media, platform | 34 | 290 | 69 | 1,815 | setup throws, data plane stays values; `usb` |
| hal | 24 | 420 | 97 | 1,999 | initialisation throws; completions stay `noexcept` values |

Platforms and examples (E10): `platforms/` has 5 result mentions and 410 `noexcept`;
`examples/` 28 result mentions, 59 origins (the web app's handlers) and 166 `noexcept`.

## 2. API conventions (draft for E1)

### 2.1 Which form an operation has

An operation has one signature. Its return type carries only the outcomes that are values
for it (section 1's test); every failure it can meet is thrown. There is no pair of
throwing and non-throwing forms of one operation, except where the value form already
exists for a different contract: `try_acquire`, `try_transmit` and a memory provider's
`allocate` (the non-blocking forms whose "no" is exhaustion, V-exh), beside 13i's
`operator new`, which throws. The `try_` prefix keeps that meaning: it never means "the
variant that returns the error".

| What the operation can end with | Signature |
|---|---|
| A result, or a failure | `T f(...)` / `task<T>`; throws |
| A result, an outcome that is not a failure, or a failure | `std::optional<T>` (one outcome), an outcome enum, or `std::expected<T, O>` where `O` holds only outcomes; throws for failures |
| Only results and outcomes (a line-rate parser, a predicate, a data-plane `process`) | a value, `noexcept` |
| A buffer-owning I/O operation | `io::completion<T>`: its status holds `canceled`, end of stream and the V-exh codes; failures throw after the buffer was released (section 3) |

`io::result<T>` keeps its definition but changes meaning: in a converted library it holds
only value-class codes (`canceled`, `no_buffer_space`, the V-line codes of a datagram
socket). A debug assertion in the awaiters that build it checks the code's class.
Recommended (risk R2): rename it `io::outcome<T>` during E9, so that every remaining
`io::result` is a site not yet converted and progress is a grep.

### 2.2 The exception hierarchy

One root and eight kinds, by kind of failure, not by library (decision 3). All live in
`libraries/core/core` (`vtr/core/failure.hpp`), so that a library that does not depend on
`async-io` (every media library, `devicetree`, `x509`) can throw them; `io::error` moves
there too as `vtr::errc`, and `async-io` keeps `namespace vtr::io { using error =
vtr::errc; }` (risk R1).

```cpp
namespace vtr {
// A domain names a library's detail codes, for messages and for matching.
struct error_domain {
  const char* name;                                // "fat", "tls", "x509"
  const char* (*describe)(std::uint16_t) noexcept; // static strings only
};

// The root: what failed (errc), and the library's own code for it.
class failure : public std::exception {
public:
  errc code() const noexcept;
  const error_domain* domain() const noexcept;     // nullptr: errc says it all
  std::uint16_t detail() const noexcept;
  template <class E> bool is(E e) const noexcept;  // domain_of<E> and the value match
  const char* what() const noexcept override;      // domain->describe(detail) or errc's
};
class io_failure final : public failure {};          // device, firmware, kernel
class connection_failure final : public failure {};  // reset, refused, aborted, timed out, unreachable
class protocol_failure final : public failure {};    // the peer broke the protocol (detail: the wire code)
class malformed_data final : public failure {};      // stored, firmware or device input is corrupt
class authentication_failure final : public failure {}; // signature, MAC, chain, name
class state_conflict final : public failure {};      // exists, not empty, read-only, closed, not connected
class invalid_argument final : public failure {};    // an argument or configuration refused; unsupported
class out_of_space final : public failure {};        // a bound the caller cannot wait out
} // namespace vtr
```

- **Size:** a vtable pointer, a domain pointer, `errc` and a 16-bit detail: 24 bytes on
  64-bit, 12 on 32-bit, inside decision 2's pool slot. The rule: a vtr exception is
  trivially copyable and at most 32 bytes, so its copy and destruction can never fail or
  touch a pool. It holds no lease, no string and no pointer into a frame being unwound.
- **`errc` gains** the codes the kinds need and `io::error` lacks: `malformed`,
  `protocol_violation`, `authentication`, `not_found`, `exists`, `not_empty`,
  `read_only`, `no_space`, `out_of_range`. Each library's enum maps onto one `errc` and
  one kind; the mapping is the library's table, kept beside its enum and tested.
- **Deriving from `std::exception`** costs one vtable and `type_info` (RTTI is on), and
  lets an application's `catch (const std::exception&)` see vtr failures beside
  `std::bad_alloc` (13i).
- **The kinds are `final`.** A library never derives its own exception; what it adds is
  its domain and detail. Matching on a library's code is `catch (const
  vtr::state_conflict& e) { if (e.is(fat::error::exists)) ... }`. Catching by kind uses
  the base-class matching E4b implements; no handler needs `dynamic_cast`.
- **Thrown through one helper:** `vtr::raise<Kind>(E e)` (and `raise<Kind>(errc)`), an
  out-of-line `[[noreturn, gnu::cold]]` function, the smallest form the hot-path note
  measured ("each throw goes through one cold out-of-line helper per file"). A
  `static_assert` in it holds the size rule. A bare `throw` is allowed in tests only.
- **What is not a vtr kind:** `std::bad_alloc` (13i's heap), the standard library's
  `std::__throw_*` exceptions (risk R8), and cancellation, which is never thrown.

### 2.3 Naming and documenting a throwing function

- **The plain name throws.** `open`, `read`, `handshake`, `receive`, `bind`. No
  `_or_throw` suffix: throwing is the default form (decision 1).
- **Its comment ends with a `Throws:` line**, kind by kind, each with the codes and the
  condition, and the values it returns instead: "Throws: `state_conflict`
  (`exists`) when `exclusive` and the path exists; `out_of_space` (`no_space`) ...;
  `io_failure` from the device. A missing path is `std::nullopt`, not a throw." A
  function that passes through its callee's exceptions says so by name ("and what
  `D::read_blocks` throws"). A template generic over an I/O concept says "and what the
  stream throws".
- **The README's `### Errors` subsection** (under "Ownership, cancellation, allocation",
  section 2.4) lists, per public operation, the kinds it throws and the values it returns, and
  names the line-rate inputs that stay values with the reason ("a peer chooses how
  often").
- **`source_lint.py`** can check the first part: a public function whose body or callee
  set contains `raise<` and whose comment has no `Throws:` (a ratchet, like
  `header-comment`). Recommended for E1's gates.

### 2.4 Exception safety in the README

The heading "Ownership, cancellation, allocation" (a driver's "Ownership, interrupts,
allocation") stays: it is `HEADINGS` in `tools/check-release/readme_checks.py:28` and
in every README, and renaming it buys nothing. It gains a `### Errors` subsection (a
topic under the nearest heading, as `.claude/rules/readme.md` allows), which states,
per operation that can throw:

- **The guarantee**: strong (a throw leaves the object and the medium as before the
  call), basic (the object is valid and usable, its contents as stated), or "the object
  is broken" (every later call throws `state_conflict` with `closed`, and only `close()`
  and destruction are allowed). `noexcept` operations need no line.
- **Buffers:** a lease held by the operation is released to its pool during unwinding,
  never returned to the caller with the exception; a borrowed span is not touched after
  the throw.
- **Partial effects outside the object:** bytes already sent, blocks already written,
  an alert already queued.
- **What the destructor does instead of I/O:** a destructor never awaits and never
  throws, so a cleanup that needs I/O (`fat::volume::unmount`, TLS `close_notify`) is an
  explicit call; after a throw the object is closed abortively (no `close_notify`, a
  TCP RST), and the README says so.

### 2.5 `noexcept`

- **Required** (decision 6): interrupt handlers, completion and timer callbacks, the
  executor loop, everything an ISR calls, destructors, move constructors and move
  assignments, `swap`, `close()`, an awaiter's `await_ready` and `await_suspend`, a
  promise's `unhandled_exception`, `final_suspend` and its awaiter. The concepts that
  accept a callback `static_assert(std::is_nothrow_invocable_v<...>)` (13h's D23).
- **Allowed and expected**: a function that can only return values (a line-rate parser,
  a predicate, a data-plane `process`, an accessor), when it calls nothing that throws and
  does not allocate from 13i's heap.
- **Forbidden**: a function that calls anything that may throw, unless it is a decision 6
  boundary and the throw is a bug (a panic is then the right outcome, and
  `std::terminate` is the platform panic). Removing `noexcept` from such paths is most of
  E9's mechanical work (8,252 in library code today; risk R4).
- **Conditional `noexcept`** (`noexcept(noexcept(s.read(...)))`) in templates generic
  over a concept, where the concept's implementations differ.
- Narrow contracts may still be `noexcept`: vtr's assertions panic rather than throw, so
  the Lakos rule's reason (testing a precondition by throwing) does not apply.

### 2.6 Coroutines

- **`task<T>` propagates** (decision 5): `unhandled_exception()` stores
  `std::current_exception()` in the promise, and the awaiter's `await_resume` rethrows it.
  `task<T>` adds one `std::exception_ptr` to every frame (risk R7).
- **Cancellation is a value.** A canceled operation completes with `canceled` in its
  `io::completion` or `io::result`; it is never thrown, because its awaiter must see it to
  reclaim the buffer ("cancellation is not reclamation"). A coroutine that observes
  `canceled` returns its own value form (`co_return std::nullopt`, a status), or, if its
  contract is to produce a result and cancellation was not requested by its caller,
  throws `state_conflict` (`canceled`): rare, and documented.
- **`when_all` and `task_scope`:** the first child to throw requests cancellation of the
  others through their tokens, the join waits for every child's terminal completion (no
  buffer is reclaimed early), then rethrows the first exception; later ones are counted
  and dropped.
- **Detached tasks:** an exception escaping one is a panic naming the task (decision 6).
  A service loop (`dhcp::client::run`, `ntp::client::run`, an accept loop, the HTTP
  server's connection loop) is therefore written to catch `vtr::failure` at its top.
- **Retry after a failure, outside the handler.** No `co_await` may appear in a handler
  ([expr.await]/2), so a retry loop records the failure and suspends after the `catch`
  (CLAUDE.md, "Failures are not timeouts"):

  ```cpp
  for (;;) {
    bool failed = false;
    try {
      auto s = co_await listener.accept(stop);
      if (!s) { /* canceled or exhausted: a value */ ... }
      spawn(serve(std::move(*s)));
    } catch (const vtr::failure& e) {
      ++stats.accept_failures;
      failed = true;
    }
    if (failed)
      co_await io::pause_until(timers, timers.now() + backoff, stop);
  }
  ```
- **Across cores** nothing is thrown: a cross-core request completes on its home core
  with a value (`errc` and the detail), and the requesting side may rethrow it as the
  same kind. `exception_ptr` never crosses a core (risk R6).

### 2.7 Conversion boundaries

A place where a thrown failure becomes a value. Each is named in its README:

- **Sans-I/O protocol cores** whose failure must still produce output: `tls`'s
  `connection::receive` (the alert record goes into `out`; `step::what` is `failed`),
  `quic`'s connection input (CONNECTION_CLOSE), `http2`'s connection input (GOAWAY).
  Inside the core, the deep chain throws (`raise<protocol_failure>(alert::decode_error)`);
  one `try` at each entry turns it into the step. The driver (`tls-stream`, the QUIC and
  HTTP/2 drivers) sends the output, then throws the same failure to its caller.
- **Line-rate parsers' callers** do not need one: those parsers never throw.
- **Cross-core completions** (section 2.6).
- **Fuzz entries** (decision 8): the target catches exactly the kinds its entry documents;
  any other exception, `std::terminate` or a panic is a crash.

### 2.8 Examples from three real APIs

**Storage: `fat::volume`** (`libraries/storage/fat/include/vtr/fat/fat.hpp:460-664`).

Today:
```cpp
task<result<entry_info>> stat(std::string_view path);
task<result<file>> open(std::string_view path, open_mode m = {});
task<result<entry_info>> next(dir_cursor& c);          // not_found at the end
task<std::pair<result<std::size_t>, vtr::lease>> read(file& f, std::uint64_t offset, vtr::lease l);
task<result<void>> truncate(file& f, std::uint64_t size);
```
Converted:
```cpp
// The entry at `path`, or nullopt when there is none.
// Throws: state_conflict (not_dir) when a component is a file; invalid_argument
// (invalid_name); malformed_data (corrupt); io_failure from the device.
task<std::optional<entry_info>> stat(std::string_view path);

// Throws: state_conflict (not_found without create; exists with exclusive; is_dir;
// read_only; needs_repair); out_of_space (no_space) when creating; invalid_argument
// (invalid_name); malformed_data (corrupt); io_failure.
task<file> open(std::string_view path, open_mode m = {});

// The next entry, or nullopt at the end of the directory. Throws as stat().
task<std::optional<entry_info>> next(dir_cursor& c);

// Appends up to lease.tailroom() bytes from `offset` (0 at or past the end) and gives
// the lease back. Throws: state_conflict (is_dir); malformed_data (corrupt);
// io_failure. On a throw the lease is released to its pool.
task<std::pair<std::size_t, vtr::lease>> read(file& f, std::uint64_t offset, vtr::lease l);

// Strong for out_of_space (every cluster is allocated before a byte is written);
// basic for io_failure (the volume stays mounted, the file's size is the old or the
// new one). Throws: as open(), less invalid_name.
task<void> truncate(file& f, std::uint64_t size);
```
Inside, `sector()`, `load()`, `fat_get()` and `victim()` return `task<std::byte*>`,
`task<void>`, `task<std::uint32_t>`, `task<std::size_t>`, and the 73 `if (!r) co_return
std::unexpected(r.error())` lines go. README, `### Errors`: "Every
operation gives the basic guarantee; `write` and `truncate` give the strong one for
`no_space`. After `io_failure` the volume stays mounted and dirty sectors stay cached:
`sync()` retries them. Not cancellable, as today."

**TLS: `tls_stream::stream::handshake` and `tls::connection::receive`**
(`tls-stream/include/vtr/tls_stream/stream.hpp:228-274`, `tls/include/vtr/tls/connection.hpp:348`).

Today `handshake` returns `task<io::result<void>>`: `connection_aborted` when our alert
ended it (the alert in `failure()`), `connection_reset` when the peer's did, the
transport's error, `canceled`, `invalid_argument` when called twice. Converted:
```cpp
// Runs the handshake. Returns false when `t` canceled it, true when it completed.
// Throws: protocol_failure (detail: the alert; from_peer() says whose) when an alert
// ended it, after ours was sent; authentication_failure (detail: the alert) for a
// certificate, signature or Finished that did not verify; connection_failure when the
// transport ended first; state_conflict (already_connected) on a second call; and what
// the transport throws.
vtr::task<bool> handshake(io::cancel_token t = {});
```
Inside `tls`, `result<bool> on_server_hello(...) noexcept` becomes `bool
on_server_hello(...)` throwing `raise<protocol_failure>(alert::illegal_parameter)`,
and the 55 propagation lines go. `connection::receive(in, out) -> step` keeps its
signature and stays `noexcept`: it is the conversion boundary (section 2.7), with one
`try` that writes the alert record and returns `event::failed`. The cancellation result
is a `bool`, not an `optional<void>`; a `[[nodiscard]]` on it keeps it from being
dropped.

**HTTP: `http::client`** (`libraries/net/http/include/vtr/http/client.hpp:109-366`)
and the HPACK decoder (`libraries/net/http2/include/vtr/http2/hpack.hpp:391`).

Today a write returns `task<bool>` (false loses the reason), `receive` returns
`task<io::result<const response_head*>>` with `invalid_argument`, `no_buffer_space`,
`io_failure` (a malformed head) or the stream's error. Converted:
```cpp
// Throws: invalid_argument for a method, target or host that is not valid;
// state_conflict (busy) while a response is unread.
void begin(std::string_view method, std::string_view target, std::string_view host);
// Throws: invalid_argument for a field that is not valid or that the connection owns;
// out_of_space when the head would no longer fit max_request_head.
void add_field(std::string_view name, std::string_view value);
// Throws: state_conflict (closed) once the client is broken; invalid_argument, and the
// client broken, past a declared Content-Length; and what the stream throws.
vtr::task<void> write(std::span<const std::byte> data);
// The response head, 1xx skipped; nullopt when no buffer was free (nothing was read:
// call again). Throws: protocol_failure for a malformed head (the client is broken;
// error() says why); connection_failure when the stream ends inside the head;
// state_conflict when no request was finished; and what the stream throws.
vtr::task<std::optional<const response_head*>> receive();
```
The server side does not change shape: `parser::feed` returns `head_state`, a malformed
request is a 400 (V-line), and the parser stays `noexcept`. HPACK's
`std::expected<decoded, error> decode(...)` becomes `decoded decode(...)` throwing
`protocol_failure` (detail: the `hpack::error`), and `connection_headers.cpp` catches it
at the connection's input entry and sends GOAWAY with COMPRESSION_ERROR: the deep
synchronous chain the hot-path note measured 8 to 16% smaller on the 64-bit targets.

## 3. The contract suites under decision 4

What changes in `libraries/io/async-io/include/vtr/io/testing/`:

- **`report.hpp`** gains `VTR_CONTRACT_THROWS(r, expr, Kind, code)`. The `co_await` sits
  in the `try` block (allowed), the check after it. Every suite's existing value checks
  stay where the outcome stays a value.
- **Every suite** gains three cases: a thrown operation releases its lease (the fixture's
  pool count returns to where it was); the object after a throw is in the state its
  README promises (usable, or broken and closeable); `close()` and the destructor do not
  throw (`static_assert(noexcept(...))`).
- **`stream_contract.hpp`** (516 lines): reads and writes keep `completion<size_t>`; end of
  stream stays 0 bytes, `canceled` stays a value with the lease back (line 407). A write
  after `flush_and_shutdown_write` (lines 351, 357) throws `state_conflict` (`closed`)
  instead of `invalid_argument`. A peer reset (line 451 accepts EOF or
  `connection_reset`) throws `connection_failure`. `shutdown_write()` returns `void` and
  throws. A read into a lease with no tailroom throws `invalid_argument`.
- **`stream_source_contract.hpp`, `socket_source_contract.hpp`:** `connection_refused`
  (line 52) throws `connection_failure`; `canceled` (line 62) stays a value.
  `after_failed_accept(error)` in `error.hpp` is replaced by the loop pattern of section
  2.6; the accept awaiter returns `canceled`, `closed` (the listener's end, V-out) and
  `no_buffer_space` as values and throws the rest.
- **`datagram_contract.hpp`:** `canceled` (line 85) stays. New: an ICMP-derived error
  (`host_unreachable`, `connection_refused`) on a datagram socket is a value on the
  next receive or send, never a throw; `message_too_long` throws `invalid_argument`;
  `no_buffer_space` is a value.
- **`packet_contract.hpp`:** `canceled` (line 83) stays; `try_transmit`'s
  `no_buffer_space` stays a value; a device that has failed (a broken virtqueue, a
  removed USB NIC) throws `io_failure` from `receive`, tested with the models' fault
  switches.
- **`segmentation_contract.hpp`:** the refusal at line 188 (`invalid_argument` for a
  segment the device cannot take) throws `invalid_argument`.
- **`block_contract.hpp`** (371 lines): the refusal cases (lines 170 to 186, "refused with
  invalid_argument and the lease comes back as it went in") change most: a malformed
  request throws `invalid_argument`, and the case checks the lease went back to its pool
  and the device still serves the next request. `canceled` (lines 289 to 305) is
  unchanged. `flush` returns `task<void>`. A device fault (the fixtures' injected
  `io_failure`) throws `io_failure`; the durability cases are unchanged.
- **`clock_contract.hpp`** (29 lines): no error path. It gains
  `static_assert(noexcept(c.now()))`: a clock is read from ISRs and completion callbacks.
- **`failing.hpp`:** the always-failing objects throw `io_failure` (and the exhausted
  one keeps returning `no_buffer_space`); the "a failure is not a timeout" tests then
  count attempts per span of virtual time through a loop that catches, as section 2.6.
- **`scripted_stream.hpp`:** `fail_write(e)` and `fail_reads(e)` inject the throw of
  `e`'s kind; `canceled` stays a value.
- **The memory provider** (`allocators`, no suite file yet): `allocate`'s `std::expected` stays a value;
  the heap's `operator new` throws `std::bad_alloc`; both are tested in 13i's suite.

## 4. Rule changes (drafts of decision 7's edits)

Quoted drafts for E1's commit; none is applied here. NNNN is E1's record.

**`CLAUDE.md`, "Freestanding profiles"** (replacing the bullet):

> - **Freestanding profiles:** no OS threads or hosted static init. Exceptions and RTTI
>   are on in every build, through the toolchain's runtime when hosted and the in-tree
>   runtime in an image (decision NNNN); 13i's heap is the general-purpose heap. A failure
>   throws one of `vtr/core/failure.hpp`'s kinds; outcomes, line-rate input, exhaustion
>   the caller can wait out and cancellation stay values; contract violations panic.
>   Interrupt handlers, completion callbacks and the executor loop are `noexcept`.
>   Coroutine frames support caller-provided or bounded storage. Checked:
>   `freestanding_link_probe` (the in-tree runtime linked, a throw caught), the post-link
>   unwind-entry check (E2), and the `noexcept` concept checks.

**`plan/rules.md`, "Library obligations"** (lines 41-42):

> - Freestanding-capable libraries build with exceptions and RTTI through the in-tree
>   runtime, without OS threads (decision NNNN). Each public operation documents what it
>   throws and what it returns instead; a parser of input a peer sends at line rate never
>   throws.

**`plan/rules.md`, "Resource policies", "Exhaustion, by layer"** (lines 134-139), first
sentences:

> - **Exhaustion, by layer.** Where the caller can wait or retry, exhaustion is a value:
>   a pool returns an empty lease, a memory provider's `allocate` its error, an I/O
>   operation `no_buffer_space`, a bounded container's `push` `false`. Where it cannot
>   (a full volume, a table that must hold what was loaded), the operation throws
>   `out_of_space`; 13i's `operator new` throws `std::bad_alloc`. Panic only where the
>   bound is a sizing error the tests find (coroutine frame storage, the exception pool).

**`plan/rules.md`, "The owner's standing directions"** (lines 172-175), replacing the
"open direction" bullet:

> - **C++ exceptions and RTTI** (2026-12-13): on everywhere, used where decision NNNN's
>   taxonomy says a failure throws; phase 13j converts the tree, and code written after
>   it starts is exception-first.

**`.claude/rules/code.md`, "Correctness rules reviews keep catching"** (lines 20-21):

> - No allocation outside 13i's heap and the composition's pools, and no hosted static
>   initialization, in portable code. Failures throw a `vtr` kind through `vtr::raise`
>   (decision NNNN); a parser of line-rate input, a predicate and a data-plane `process`
>   return values and are `noexcept`. Nothing throws across a decision 6 boundary.
> - No `co_await` in a handler: record the failure, leave the `catch`, then suspend.
> - A `noexcept` function calls nothing that throws (`clang-tidy-20`
>   `bugprone-exception-escape`).

and in "Outputs" (line 92): "Return results by value (`T`, `std::optional`, an outcome
enum, `io::completion`); failures are thrown, not returned."

**`.claude/skills/new-library/conventions.md`**, row "Errors":

> | Errors | Failures throw one of `vtr/core/failure.hpp`'s kinds through `vtr::raise`, with the library's `enum class error` as the detail (its domain and its mapping to `errc` and the kind beside it, tested). Outcomes are `std::optional`, an outcome enum or `std::expected` over outcomes only. Each public function's comment ends with `Throws:`. |

and row "Configuration validation": "the constructor or `start()` throws
`invalid_argument` for an invalid one".

**`.claude/skills/new-library/readme-template.md`:** under "## Ownership, cancellation,
allocation" (the heading unchanged), a subsection:

> ### Errors
> <Per public operation: the kinds it throws and the values it returns instead; the
> guarantee after a throw (strong, basic, or broken: then only `close()`); what is
> already done outside the object (bytes sent, blocks written); that leases are released
> to their pools. The inputs that stay values, and why ("a peer chooses how often").>

`check_release.py` can then require `### Errors` in a library that calls `vtr::raise`
(a ratchet in `tools/check-release/ratchet.json`).

**`.claude/skills/new-library/SKILL.md`, section 3 (tests):** "a test for each kind and
code each public operation documents, and for the state after it (the README's
guarantee)"; **section 4 (gates):** "the fuzz target catches only the kinds its entry
documents (anything else, `std::terminate` or a panic is a crash), and the README records
its executions per second (decision 8)"; the freestanding link line: "links with the
in-tree runtime on all five no-OS presets, and a probe throws and catches through the
library's entry".

**`freestanding_link_probe`:** today it proves the library links without the runtime; it
becomes "links with the in-tree runtime, and a throw from the library's documented entry
is caught in `main`", built on the five presets `tools/check.py` lists (lines 695-699).

Outside decision 7's list, the same commit must also change (they state the old rule):
`design/requirements.md` REQ-S5 ("build with `-ffreestanding -fno-exceptions -fno-rtti`
and no heap"), `ARCHITECTURE.md` "What is absent" ("No exceptions or RTTI in library
code, in any profile"), decision 0011 (its completions carry every error; now only the
value-class ones) by a note pointing to NNNN, and the comments that cite 0004:
`libraries/io/async-io/include/vtr/io/error.hpp:1`, `libraries/core/core/include/vtr/core/panic.hpp`,
`libraries/core/core/README.md`.

## 5. Risks and open questions, each with a recommendation

- **R1. Where the root lives.** Decision 3 has the root carry `io::error`, which is in
  `async-io`; `devicetree` depends on nothing and the media libraries on `core` only.
  **Recommend:** the root, the kinds and the code enum in `core` (`vtr::errc`), with
  `io::error` an alias. `devicetree` gains a dependency on `core`.
- **R2. Renaming `io::result`.** Keeping the name hides which sites are converted.
  **Recommend:** `io::outcome<T>` for the value-class form during E9; `io::result` is
  removed when E9 ends, and the grep for it is E9's progress measure.
- **R3. Throws at connection rate.** Decision 4 throws on a reset or timed-out connection
  and on a TLS or HTTP/2 connection error; the research's taxonomy kept peer behaviour a
  value. A peer opening and resetting connections makes the server pay a throw (9,000 to
  60,000 instructions with the stock runtimes) per connection, after the TCP handshake
  the server already paid for. **Recommend:** keep decision 4 (the cost is bounded by
  the connection rate, which the accept path already limits), keep the accept path's
  failures and every per-stream reset values, and add a connection-churn benchmark to
  E9's net and http sub-items: connections per second with a reset each, before and
  after, on the M1 composition.
- **R4. `noexcept` everywhere.** 8,252 `noexcept` in library code, nearly all on
  functions that will call throwing ones after E9; a throw through one terminates, at run
  time only. **Recommend:** E9's gate per component runs `clang-tidy-20` with
  `bugprone-exception-escape` on the converted component (it reports a `noexcept`
  function that can throw), and its tests cover each documented throw, so a stray
  `noexcept` terminates in ctest rather than in an image.
- **R5. Interrupt and entry frames.** ISR files are built `-mgeneral-regs-only` without
  libstdc++ headers and have no unwind entries; an unwind reaching them terminates.
  **Recommend:** keep them as they are (decision 6), list them in E2's post-link check
  as the frames allowed to lack an entry, and add an E6 test that a throw inside a
  completion callback panics with a message.
- **R6. `exception_ptr`'s reference count.** libstdc++'s `exception_ptr` counts
  references atomically; the single-core profile allows no atomics beyond the interrupt
  handoff. **Recommend:** the in-tree runtime counts without atomics, and an
  `exception_ptr` never crosses a core (cross-core results are values, section 2.6).
  Hosted builds keep the toolchain's runtime.
- **R7. Frame size.** `task<T>` gains an `exception_ptr` (8 bytes on 64-bit) per frame, and
  each frame a landing pad; the frame pools the compositions size, and the frame counts
  their tests assert, change. **Recommend:** E7 re-measures `sizeof` of the promise and
  each M1 composition's peak frame bytes, and re-sizes the pools in the same commit.
- **R8. Standard-library throws.** With exceptions on, `std::expected::value()`,
  `optional::value()` and `std::get` throw instead of aborting, and libstdc++'s
  `std::__throw_*` helpers live in `libstdc++.a` (`functexcept.cc`), not `libsupc++`.
  There are 22 `.value()` calls in library code. **Recommend:** E4 provides the
  `std::__throw_*` helpers in the in-tree runtime (each throws the standard type); a lint
  rule refuses `.value()` in library code (use `*` after the check), so a standard
  exception never stands in for a vtr kind.
- **R9. "A lookup that found nothing" against "open a missing file".** `fat::open`
  without `create` is a request to act, not a question. **Recommend:** a function whose
  purpose is to find (`stat`, `next`, `find`, a devicetree lookup) returns
  `std::optional`; a function whose purpose is to act on the target (`open`, `remove`)
  throws `state_conflict` (`not_found`). Each README says which.
- **R10. Values that are misuse today.** Writing after `shutdown_write`, `handshake`
  called twice, `read` on an unconnected stream return `invalid_argument` or
  `not_connected` today. Decision 4 makes contract violations panics, but these are
  values now and some are reachable by races between tasks on one object.
  **Recommend:** they throw `state_conflict` or `invalid_argument`; none becomes a
  panic in E9 (a new panic needs its own review).
- **R11. Media data plane.** `process` runs per frame, possibly from a DMA completion
  (a decision 6 boundary). **Recommend:** it stays a `noexcept` value API in every media
  library; only configuration throws.
- **R12. Exhaustion of the exception pool** is a panic (decision 2). A failure thrown
  while another is being handled (a destructor that throws is already forbidden; a
  `catch` that calls a throwing function) nests. **Recommend:** a pool of four slots per
  core, a test of nesting to the limit (E6), and the rule that handlers in libraries do
  no I/O (they cannot `co_await` anyway).
- **R13. `catch (...)`.** It hides unknown kinds and the runtime's own state.
  **Recommend:** allowed only at a conversion boundary that rethrows or panics, at a
  detached task's top (which panics), and in fuzz targets; refused elsewhere by a lint
  rule.
- **R14. Fuzzing throughput.** Decision 8 records executions per second before and
  after. **Recommend:** a parser whose rate drops by more than half is reviewed against
  section 1's test (it may be a line-rate parser that should not throw).
- **R15. Peer-key checks in `crypto`.** A bad peer public key is connection-fatal in TLS
  but `crypto` is a primitive library. **Recommend:** `crypto`'s checks stay values (a
  check's "no"), and `tls` raises the alert one frame up; `crypto` throws only for its
  own failures (entropy).
- **R16. `http3`** is listed in E9 but does not exist. **Recommend:** drop it from E9's
  sub-item and require it to be written exception-first when its phase starts.

## What E1 needs from the owner

- Acceptance of the record (it is `proposed` until then), including R3's reading of
  decision 4 (connection-level failures throw; accept failures and per-stream resets
  stay values) and R10 (no value becomes a panic in E9).
- The REQ-S5 change in `design/requirements.md`, a requirement rather than a rule
  decision 7 named.

Everything else in this note is a design choice under the delegation in
`plan/rules.md` and can be decided in E1.
