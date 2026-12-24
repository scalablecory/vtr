# 0217: One TLS server type for TCP and QUIC (with_quic_option)

- Status: accepted (decided by Claude under the owner's 2026-12-22 delegation: "make the
  best decisions for these three questions"; its acceptance condition met by
  tls_stream_bench on 2026-12-23)
- Date: 2026-12-22
- Phase: 11
- Governs: `libraries/net/quic/`, `libraries/security/tls/`, `libraries/security/tls-stream/`,
  `platforms/web-host/`

## Context
Decision 0075 made QUIC mode a compile-time mode of the TLS state machines
(`tls::with_quic<P>`), every QUIC branch an `if constexpr`. A program that serves TLS over
TCP and HTTP/3 (hello_web with `web::h3`) therefore instantiated the server twice:
`tls::server<P, Signer>` for TCP and `tls::server<with_quic<P>, Signer>` for QUIC's
`tls_server_session`. On kvm-x86_64 the second copy was at least 51.5 KB of .text
(`finish` +12,052, `answer` +23,232 over three, `derive_handshake_secrets` +6,547,
`send_ticket` +6,015, `choose_psk` +3,676). What QUIC changes is how the handshake's bytes
leave (whole messages per encryption level, RFC 9001 4) and where the secrets go (5),
not the negotiation or the cryptography, which are the bulk of the code.

## Alternatives
- **A. A per-connection transport in one server type, selected by a provider wrapper
  `tls::with_quic_option<P>`.** The connection holds `quic_state` (handler, transport
  parameters, levels: 32 bytes on a 64-bit target) and decides at run time, by whether
  `set_quic()` gave it a handler, at each of the places a `with_quic<P>` branch stands:
  record framing, alerts, the message hand-off, key installation, KeyUpdate, the
  ClientHello's transport checks, EncryptedExtensions. A provider without the wrapper
  compiles none of it (the branches stay `if constexpr`), so a TCP-only or QUIC-only
  program is unchanged.
- B. A transport policy as a template parameter of a thin outer layer, the state machine
  instantiated over `P, Signer` only, the policy reached through a function-pointer table.
  The state machine's output path (`emit`, `close_record`, `set_write_key`) runs inside
  every handshake step, so every TLS user would pay an indirect call per message and the
  erased table, or the core would need the same compile-time choice as A to avoid it; and
  it restructures the code a TCP-only program links.
- C. Keep two instances. Simple, but every image with HTTP/3 carries a second copy of
  the largest part of TLS.

## Decision
A.
- **1. The wrapper**: `tls::with_quic_option<P>` sets `quic_optional`; `has_quic_option<P>`
  and `quic_capable<P>` (`is_quic<P> || has_quic_option<P>`) name it in code. It refuses
  `record_size_limit` (as `with_quic` does, decision 0075 amendment 1) and `with_quic`
  underneath it. A client does not take it (`static_assert`); `with_quic` over it is QUIC
  only.
- **2. The mode**: a connection is QUIC's once `set_quic()` gives it a handler before its
  first input (`over_quic()` says which); a `set_quic()` after a record arrived is ignored.
  On a QUIC connection `receive` fails with internal_error, and `write`, `update_key`
  and `close` return internal_error; on a stream's, `provide` returns internal_error;
  neither refusal changes the other transport's behaviour.
- **3. QUIC's adapter**: `tls_server_session<P, Signer>` runs over `P` itself when
  `quic_capable<P>`, so a composition giving both sides `with_quic_option<P>` has one
  `tls::server` type.
- **4. The web host**: with `web::h3` the HTTPS part's `https_server` and `h3_service`
  both use `web_host::tls_quic_provider` (`tls_provider_for<true>`); without it the TLS
  server keeps `tls::default_provider` and carries no QUIC state.

## Consequences
- hello_web's .text falls by the second copy (Evidence); each of its TCP connections
  carries `quic_state` and a run-time branch at each QUIC difference.
- Decision 0075's "every QUIC branch is `if constexpr`" holds for `with_quic<P>` and for
  providers without QUIC; under `with_quic_option<P>` those branches test the handler.
- The ClientHello's transport checks (RFC 9001 8.1, 8.2, 8.4) of a QUIC-capable server are
  in `server::check_quic_hello`.
- Revisit if a client ever needs both transports in one type.

## Acceptance condition
The owner ranks CPU above bytes ("compile-time abstraction wins over run-time abstraction",
`plan/adhoc/anti-monkeys-paw.md`), so the size gained does not settle this alone.
Claude's reading, under the owner's delegation of 2026-12-22:
- A `tls_stream_bench` case measures the record path (`receive`, `write`) of
  `with_quic_option<P>` against `P` on a quiet machine, under the measure skill.
- Within the benchmark's noise: the status becomes accepted.
- Measurably slower: the record path is made compile-time again before acceptance, with
  typed stream and QUIC handles so `receive` and `write` test nothing. The other way, two
  instances (Alternatives, C), costs about 50 KB again in every image with HTTP/3. The
  handshake's per-message tests stay either way.

Met on 2026-12-23: `tls_stream_bench` at ed58edc2a, under `tools/perf/lock.py`, clang
20.1.2, Intel i7-4810MQ pinned to CPU 2, median of 9 runs, load 0.73 to 0.86 at the
start (`--iterations 2000` at 16 KiB, 20000 at 256 B). In ns/op, every pair is within 1%,
and `with_quic_option<P>` is never the slower:

| Case (the server) | `P` | `with_quic_option<P>` |
|---|---|---|
| receives 16 KiB | 1,750,603 | 1,748,069 |
| writes 16 KiB | 1,758,116 | 1,741,543 |
| receives 256 B | 40,327 | 40,293 |
| writes 256 B | 40,220 | 40,099 |

## Evidence
- `tools/footprint/footprint.py diff --symbols --base 53cb8b8a2 hello_web -p kvm-x86_64`
  (2026-12-22): .text 1,362,826 -> 1,295,882 (-66,944), .rodata 130,172 -> 130,540 (+368);
  hello_web_events (kvm-x86_64, linux-gcc) and hello_minimal (kvm-x86_64) +0.
