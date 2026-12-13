# net application protocols (http, http2, quic, dns, mdns, dhcp, dhcp6, ntp): agent-workability notes

Checkout `/home/cory/.worktrees/vtr/agent-workability` at 730e3108. Paths below are relative
to `libraries/net/` unless they start with another top-level directory. Nothing was built
or run; every count is from `rg`/`awk` over the tree.

## Coverage

Read in full:
- `dhcp/README.md`, `dhcp/include/vtr/dhcp/dhcp.hpp` (952 lines)
- `http/include/vtr/http/server.hpp` (592), `http/include/vtr/http/parser.hpp` (383)
- `quic/include/vtr/quic/connection.hpp` (723)
- `plan/reviews/2026-12-11-navigability.md`, the docs part of `.claude/skills/new-library/SKILL.md`

Read in substantial part:
- `mdns/include/vtr/mdns/responder.hpp`: lines 1-470, 576-602, 900-1230, 1530-1650, plus a
  function outline of the rest (about 60% of the file)
- `http/include/vtr/http/pipeline.hpp` 1-330; `http/README.md` 1-150; `http/src/parser.cpp`
  (function outline, the two trailer parsers)
- `quic/src/connection.cpp` 1-130 and 262-581, function-length outline of it and
  `send.cpp`; `quic/README.md` 1-135; `quic/tests/harness.hpp` head
- `dhcp6/include/vtr/dhcp6/dhcp6.hpp` 1-130 and 320-549; `dns/include/vtr/dns/resolver.hpp`
  1-70 and 165-349; `ntp/include/vtr/ntp/engine.hpp` 1-130, `client.hpp` 1-135, `ntp.hpp`
- `dhcp/tests/dhcp_test.cpp` 1-60 and 205-334; `mdns/tests/mdns_test.cpp` 128-277; the
  helper blocks at the top of `mdns6_test.cpp`, `mdns_sd_test.cpp`, `dhcp6_test.cpp`,
  `ntp_test.cpp` 726-745
- `http2/README.md` 1-30, the header comment and type outline of `http2/connection.hpp`,
  the file headers of `http2/src/connection*.cpp`
- Every component's `CMakeLists.txt` registrations and README heading list

Outline or grep only: `http/client.hpp`, `http/detail/*.hpp`, `http/prepared.hpp`,
`http2/server.hpp`, `http2/client.hpp`, `http2/hpack.*`, `quic/src/send.cpp`,
`quic/adapter.hpp`, `quic/endpoint.*`, `dns/message.hpp`, `ntp/{filter,select,discipline,
server,full_client}.hpp`, all fuzz targets and benchmarks (type lists only).

Not opened: `quic/{frame,packet,protection,recovery,transport_params,buffers}.cpp`,
`quic/tls_adapter.hpp`, every example, every CHANGELOG, `http/tests/*` bodies,
`quic/tests/*` bodies, `http2/tests/*` bodies, `dns/tests/dns_test.cpp` body.

## Summary

The slice is in better shape than its size suggests. File-header comments are essays that
state input, output, ownership and failure (pipeline.hpp, quic and http2 connection.hpp);
RFC sections are cited at the line that implements them; test names state behaviour; CMake
registration is the same eight lines everywhere. The cost to an agent is concentrated in
four places:

1. Three different answers to "where is the state machine", so knowledge of one component
   does not transfer: sans-I/O class plus driver (quic, http2, ntp), state machine inside
   coroutines of a socket template (dhcp, dhcp6, dns, mdns), parsers plus coroutine
   connection (http).
2. Header-only templates where API and bodies interleave (mdns: a 290-line coroutine,
   49 `if constexpr` branches; dhcp, dhcp6, dns, pipeline) against declaration headers
   that read as an index (quic, http2, http server.hpp with its `detail/` parts).
3. Small conventions that drifted per session: who owns statistics, whether config is
   copied or pointed to (and the pointer cases do not say it must outlive), accessor
   names, error result shape, fixture names, four copies of the same test allocator.
4. READMEs: the skill names `dhcp/README.md` as the shape to copy, and it contradicts the
   skill's own rules (one 16-line opening paragraph, no feature list, review ids and
   dates in the text). None of the eight has `## Files` (known, on `FILES_PENDING`).

Worst single item: `mdns/responder.hpp`. Best: `http2` (split sources that name each
other, README that maps them) and `quic/connection.hpp`.

## Findings

### 1. Three placements of the protocol state machine (high)

- **A, sans-I/O class plus coroutine driver:** `quic/connection.hpp:357` (`receive`, `send`,
  `next_timeout`, `on_timeout`) with `quic/adapter.hpp` `driver`; `http2/connection.hpp:183`
  with `http2/server.hpp`; `ntp/engine.hpp:94` with `ntp/full_client.hpp`;
  `ntp/client.hpp:73` `judge_reply`.
- **B, pure codec functions plus a state machine written as coroutines of a
  `client<Socket, Timers, ...>` template:** `dhcp/dhcp.hpp:474`, `dhcp6/dhcp6.hpp:402`,
  `dns/resolver.hpp:251`, `mdns/responder.hpp:174`.
- **C, sans-I/O parsers plus coroutine connection:** `http/parser.hpp` with `server.hpp`,
  `client.hpp`, `pipeline.hpp`.

Consequences seen in the tree: B cannot be driven without sockets and timers, so
`mdns/fuzz/responder_fuzz.cpp:33,120` builds its own `fake_timers` and `stub_socket`, and
`dhcp_test`, `dhcp6_test`, `mdns*_test`, `dns_test` link `netstack executor simulation`
and include `sim_network.hpp` from netstack's tests (`dhcp/tests/dhcp_test.cpp:8`), while
quic and http2 connection tests link only their own library (`quic/CMakeLists.txt:15`,
`http2/CMakeLists.txt:19`). An agent changing a retransmission rule in dhcp must reason
about cancellation tokens and frame allocators; in quic it edits a function of `(state,
now)`.

Recommendation: make A the stated rule for anything with timers and retransmission, in
the `new-library` skill, with `ntp/engine.hpp` as the small example. Do not rewrite B
wholesale; when one of the four is next touched for a feature, lift its decisions
(what to send next, what a reply means) into plain functions first, as
`ntp::judge_reply` does.

### 2. `mdns/responder.hpp` is a whole library in one class template (high)

1,650 lines, one class from line 174 to 1648. Verified:
- `handle()` is one coroutine from line 1136 to 1426 (290 lines).
- `rg -c 'if constexpr \(with_services\)'` = 34, `'if constexpr \(dual_stack\)'` = 15,
  and 9 `else { (void)a, (void)b; }` arms that exist only to silence unused parameters
  (e.g. 1047-1050, 1100-1103, 1126-1128).
- Two bit-mask vocabularies with unnamed layouts: `mask` (uint8, `a_bit = 1`,
  `aaaa_bits = 0x1e`, line 427) and `svc_mask` (uint32, four bits per service,
  `svc_shared = 0x99999999u`, `svc_ptrs = 0x11111111u`, line 437). `static_assert
  (MaxServices <= 8)` at 176 is the only guard that ties them.
- The public section (178-398) contains `set_services` and a 130-line `run()` body, so
  the API cannot be read without scrolling past implementation.
- Much of it does not depend on `Socket` or `Timers`: `valid_type` (607), `valid_txt`
  (627), `build_instance` (658), `rename_service` (669), `proposed_less`/`rival_wins`
  (983-1013), `canonical_rdata` (1017), `answer_counts` (942). They are static members of
  the template, so they cannot be tested or fuzzed alone.

Recommendation: split by the pattern `http/server.hpp` already uses (declaration header
plus `detail/` definition headers, see exemplar 1): `mdns/names.hpp` (label, instance
name, validators; non-template), `mdns/tiebreak.hpp` (RFC 6762 8.2; non-template),
`mdns/detail/answer.hpp` (plans, masks, writers), `mdns/detail/handle.hpp` with `handle()`
cut into response handling (1157-1214) and query handling (1215-1426). Give the two masks
named accessors instead of hex constants.

### 3. Statistics and config ownership differ per component, and borrowed configs do not say so (high)

Statistics, three variants (`rg -n 'stats\(\) const|statistics\(\) const|_stats& stats'`):
- owned by the object, `stats()`: dhcp:486, dhcp6:420, mdns:251, dns:276, ntp engine:307
- owned by the object, `statistics()`: quic connection.hpp:418, endpoint.hpp:68
- owned by the caller, passed to the constructor: http server.hpp:342, client.hpp:92,
  pipeline.hpp:215; http2 connection.hpp:185, server.hpp:97, client.hpp:68; ntp
  client.hpp:124, server.hpp:82, full_client.hpp:41; quic adapter.hpp:74

Config, two variants (`rg -n 'cfg_\(&|cfg_\(c\)|cfg_ = cfg'`):
- copied: dhcp:480, dhcp6:409, mdns:410, dns:264, ntp engine:99, quic connection.cpp:81
- pointer kept: http server.hpp:343, client.hpp:94, pipeline.hpp:216; http2
  connection.cpp:11, server.hpp:98, client.hpp:69; ntp client.hpp:126, server.hpp:83

Of the pointer cases only `quic/tls_adapter.hpp:144,186` says "`c` must outlive the
session". `http/server.hpp:477` says it for `stats` and is silent on `cfg`, three
parameters to its left. A temporary `server_config{}` passed to `serve()` compiles and
dangles. `quic::config` is copied but holds a `std::span<const std::byte, 32> static_key`
and an `entropy_ref` (connection.hpp:48-51): borrowed through a copy, also unstated.

Recommendation: one rule in the skill: "config is copied; statistics are owned and read
through `stats()`; if either is borrowed, the constructor comment says `must outlive`".
Rename `statistics()` to `stats()` in quic. Add the lifetime sentence to the eight
pointer constructors.

### 4. The README template contradicts the skill that points to it (medium)

`.claude/skills/new-library/SKILL.md:173-182` asks for "an opening of two to four
sentences ... then a short feature list (one line each, no file paths), not one long
sentence" and `## Files`, then says "Copy the shape of `libraries/net/dhcp/README.md`".
That file opens with a 5-line sentence and a 12-line paragraph of states (lines 5-22),
has no feature list in the asked form, no `## Files`, and carries history: "decided by
Claude under the delegation, 2026-12-11, review P9A-7" (line 34), "before 2026-12-08 each
pass broadcast a DISCOVER" (line 91). An agent told to copy it reproduces what the skill
forbids.

Section names also drift (`rg -n '^## ' */README.md`): "Ownership and lifetime" (http)
against "Ownership, cancellation, allocation" (the other seven); "Fixed limits" (http),
"Limits" (quic), "Limits and frames" (the other six); section order differs (Benchmarks
is third in http, last elsewhere; "Not supported" precedes or follows "Ownership").
`http/README.md` bullets run 25 to 50 lines each (lines 47-70, 71-96), mixing API,
behaviour, limits and decision numbers; line 128 is a single unwrapped 239-character line.

Recommendation: rewrite `dhcp/README.md` to the skill's rule and make it pass a check
(heading set and order, no `P\d+[A-Z]+-\d+`, no ISO dates outside "Benchmarks"); or point
the skill at `http2/README.md`, which is closest today. Move "decided by ... review ..."
sentences to the CHANGELOG.

### 5. Comments placed above the wrong declaration (medium)

Three verified, all the same mechanism (a declaration was inserted between a comment and
its subject):
- `dhcp/dhcp.hpp:323` "Builds a client message into `out` (at least 548 bytes); returns
  its size." sits above `struct request_fields`; `build()` at 335 has none. (And the 548
  is not checked: line 336 clears 300 bytes of whatever span it is given. dhcp6 fixed
  this with `max_request_size`, dhcp6.hpp:265, checked at 547.)
- `dhcp/dhcp.hpp:709` "INIT -> SELECTING -> REQUESTING; ends in PROBING (ACK) or back in
  INIT." sits above `using state_frames`; `do_init` at 712 has none.
- `mdns/responder.hpp:576` "label_ = hostname, or hostname-(n+1) after n conflicts" sits
  above `set_state`; `set_label` is at 584.
- `http/server.hpp:474-477` "Accept loop. ..." sits above `concept spawner`; `serve()` is
  at 485.

An agent that reads a declaration and the comment directly above it gets the wrong
contract or none. Recommendation: a lint that flags a `//` block followed by `using`,
`struct` or `concept` when the comment's first word is a verb in third person
("Builds", "Parses", "Runs") is cheap; otherwise fix these four by hand.

### 6. Hidden time in `quic::connection` (medium)

The header presents time as an argument (`receive(..., now)`, `send(out, now)`,
`on_timeout(now)`). `close()`, `migrate()` and internal `fail()` take none and use a
stored `now_` (connection.hpp:714; set at connection.cpp:83, 270, 1668 and send.cpp:122;
used at connection.cpp:1084, 1584, 1599). So `close(code)` computes the closing period
from the time of the last `receive`/`send`/`on_timeout`, which can be arbitrarily old on
an idle connection. Nothing in the header says so. This is a contract an agent cannot
see from the signature. Recommendation: either pass `now` to `close` and `migrate`, or
state at `close()`: "time is that of the last receive/send/on_timeout".

### 7. Names that mislead or collide (medium)

- `quic/connection.hpp:417` `close_reason()` returns `close_` (a `close_info`); the
  member `close_reason_` (line 712) is the reason phrase bytes, a different thing. The
  header comment (line 17) and the enum comment (line 139) both call the accessor
  `close_info()`, which does not exist.
- `dhcp6/dhcp6.hpp:324` `struct lease` (an address lease) in a file that also uses
  `vtr::lease` (a buffer lease, line 546). dhcp calls the same concept `lease_info`
  (dhcp.hpp:50). Accessors: `lease()` (dhcp:485) against `current_lease()` (dhcp6:414).
- `hex()` parses hex to bytes in `quic/tests/util.hpp:12` and formats bytes to hex in
  `http2/tests/hpack_test.cpp:27` (where parsing is `unhex`, line 20).
- State accessor: `current()` (dhcp, dhcp6, mdns) against `state()` (quic:415).
- `http/pipeline.hpp:178` `std::uint8_t stage = 0; // free, writing, finished` is typed
  by an unscoped enum declared elsewhere (`enum stage`, line 197) with the same name as
  the field.
- `dhcp/dhcp.hpp:331` `request_fields::broadcast = true` by default, but the only
  producer `make_fields` (916-925) always sets it false and two callers set false again
  (569, 887). The default is dead and suggests the opposite of what is sent.

### 8. Silent limits and magic numbers without a name (medium)

- `mdns/responder.hpp:586`: `cfg_.hostname` is truncated to 50 bytes with no error;
  `config::hostname` (line 57) and README "Limits and frames" (110-116) do not mention it.
- `quic/src/send.cpp:69` and `:364`: `cfg_.max_datagram_size - 64` written twice, and a
  third time in `quic/README.md:70`. Lines 155 and 883 use another bare `64`.
- `quic/src/connection.cpp:285`: `((d[0] >> 4) & 3) == 0` decodes "Initial" inline;
  `0x04`, `0x0c`, `0x18` at 467 and 488 are header bits with a comment but no constant.
- `quic/connection.hpp:543-546`: `choose_path_cid` returns `peer_cids_.size()` or
  `peer_cids_.size() + 1` as two distinct sentinels (documented, but an index type
  carrying two error codes; 8 uses of such sentinels in `src/`).
- `dhcp/dhcp.hpp`: option codes as literals (53, 54, 50, 51, 58, 59, 26, 121, 52, 55,
  57, 61, 12, 3, 6, 1) throughout `parse` and `build`; dhcp6 has `namespace option`
  (dhcp6.hpp:41-46).
- `http/parser.hpp:24` `limits::max_fields = 64` and `:30` `max_fields_storage = 64` are
  two constants that the parser reconciles at run time (`parser.cpp:177, 438, 583, 668`);
  a `limits.max_fields` above 64 is silently capped. Not stated at `limits`.

### 9. Mirrored values and cross-file couplings (medium)

Found, each needing a change in two places with no check tying them:
- README frame counts and the test that asserts them: `dhcp/README.md:82-85` and
  `dhcp/tests/dhcp_test.cpp:327-331`; `mdns/README.md:120-123` and its test. These are
  cross-referenced in both directions, which is the right way; keep it.
- `http/README.md:83` "the head's 512 bytes" and `http/server.hpp:267`
  `header_room = 512`; `http/README.md:42` "`max_request_head` (1024)" and
  `client.hpp:70`; `quic/README.md:93-101` six limits and `connection.hpp:38-43`. I
  checked these and they agree today.
- `http/parser.hpp:291` `reason_phrase`: a status the server starts to answer with must
  be added here or it is sent as "Status" (the default, line 334). Nothing near
  `send_error` says so.
- `http/server.hpp:385` and `http2/server.hpp:107` declare the identical
  `enum class read_result { data, eof, timeout, failed }` privately in each.
- Six test files in four components of this slice include `"sim_network.hpp"`, a header
  in netstack's test directory (`rg -l '"sim_network.hpp"'`: dhcp_test, dhcp6_test,
  dns_test, mdns_test, mdns6_test, mdns_sd_test), so a change to that fixture reaches
  them. Not traced: the include path that makes it visible.

### 10. Tests: boolean-accumulating scenarios and copied fixtures (medium)

- `mdns/tests/mdns_test.cpp:173-246`: eight cases are arms of one `switch` in a
  coroutine that computes `*ok = a && b && c && d` (lines 186-233); the `TEST_CASE`
  bodies are `CHECK(basic_rule_holds(rule_x))` (251-272). A failure reports `false` with
  no indication of which of up to seven conditions failed. `rg -c '\*ok = '` gives 33 in
  this file. dhcp does it better: the scenario records what it saw into the fixture and
  the `TEST_CASE` checks fields one by one (`dhcp_test.cpp:312-319`).
- Fixture names for the same thing: `setup` (dhcp), `lab` (dns, dhcp6, mdns_sd, mdns6),
  `net3` (mdns), `fixture`/`fixture_t`/`basic_fixture` (http, quic adapter, ntp), `env`
  (pipeline), `rig` (quic endpoint, ntp xleave), `sim_fixture` (ntp), `world` (ntp twin,
  quic fuzz), `harness` (quic, http2).
- Test substrates: dhcp, dhcp6, dns, mdns run on the native stack over `sim_network`;
  http, http2, quic adapter, ntp run on `sim::` sockets; quic and http2 cores on their own
  in-memory harness.

### 11. Stale umbrella header in ntp (low)

`ntp/include/vtr/ntp/ntp.hpp:7-10`: "Full NTP (clock filtering, selection, discipline) is
phase 13. This header includes all three". The directory holds `engine.hpp`,
`filter.hpp`, `select.hpp`, `discipline.hpp`, `full_client.hpp`, and the umbrella still
includes only `client.hpp`, `packet.hpp`, `server.hpp`. An agent that opens `ntp.hpp` to
orient concludes the full client does not exist. `ntp/README.md:5` repeats "SNTP ... in
`vtr/ntp/ntp.hpp`" and reaches the full client only at line 47.

### 12. `quic/src/connection.cpp`: 1,330 lines under one banner (low)

Banners: "Setup" (18), "Receiving" (238), "Closing and timers" (1572). Everything from
238 to 1572 is under "Receiving", including connection IDs (833-1000), paths and
migration (around 1067), and the public stream API (`open_stream` at 1342, `poll_event`
at 1516). The file header (line 1) lists "streams" as a part, but there is no banner.
Functions themselves are short (longest: `process_packet` 140 lines, `process_frames`
103, `receive` 102). Recommendation: move streams and connection IDs/paths to
`streams.cpp` and `paths.cpp`, as http2 did; a pure move.

### 13. Plan and review ids in code (low, mostly handled well)

`rg 'P[0-9]+[A-Z]+-[0-9]+|review ...|dates|phase N'` over non-test code in the slice: 23
lines. Almost all follow a comment that already says the reason, e.g.
`quic/connection.hpp:670-672`, so the id is a harmless suffix. Exceptions where the id
or date is part of the meaning: `ntp/engine.hpp:480` "(review P13T-1: B6 then failed on 7
of 12 seeds, B3 with a liar on one)" (B6 and B3 are scenario names defined elsewhere);
`http/pipeline.hpp:130` "The note's twelve boundaries" (which note?); `http/README.md:4`
"HTTP/3 in Phase 11"; `quic/README.md:69` "Write options (phase 11)". READMEs carry more
(13 such lines in http's).

## Wrong or stale comments and docs

| path:line | says | code does |
|---|---|---|
| `http/include/vtr/http/parser.hpp:78` | "`status` is the HTTP status to answer with when `ok` is false" | `parse_error` has `status` and `reason` only; no `ok` anywhere. Failure is `head_state::failed` or `result.failed` |
| `http/include/vtr/http/parser.hpp:1` | "HTTP/1.1 request parsing" | file also holds `response_parser`, `response_head`, `reason_phrase`, `format_http_date`, `iequal`, `is_tchar` (lines 146-381) |
| `quic/include/vtr/quic/connection.hpp:17` and `:139` | "the reason is in `close_info()`"; "counted in `stats`" | accessors are `close_reason()` (417) and `statistics()` (418); `close_info` is a type |
| `ntp/include/vtr/ntp/ntp.hpp:7-10` | "Full NTP ... is phase 13"; "includes all three" | full client exists in five sibling headers; eight headers in the directory |
| `dhcp/include/vtr/dhcp/dhcp.hpp:323` | (above `request_fields`) "Builds a client message into `out` (at least 548 bytes)" | describes `build()` twelve lines below; nothing enforces 548 (`memset(out.data(), 0, 300)` at 336) |
| `dhcp/include/vtr/dhcp/dhcp.hpp:709` | (above `using state_frames`) "INIT -> SELECTING -> REQUESTING ..." | describes `do_init` at 712 |
| `mdns/include/vtr/mdns/responder.hpp:576` | (above `set_state`) "label_ = hostname, or hostname-(n+1) ..." | describes `set_label` at 584 |
| `http/include/vtr/http/server.hpp:474` | (above `concept spawner`) "Accept loop. ..." | describes `serve()` at 485 |
| `mdns/include/vtr/mdns/responder.hpp:97` | "one empty string (6.1)" | RFC 6763 6.1; the file header's "(6.1)" at line 11 is RFC 6762 6.1. Bare section numbers are ambiguous in a file that implements both RFCs (other bare ones: "(8.2)" at 386, "(9)" at 379, "(6)" at 1158) |
| `.claude/skills/new-library/SKILL.md:182` | "Copy the shape of `libraries/net/dhcp/README.md`" | that README breaks the rules stated in lines 173-181 (finding 4) |
| `quic/README.md:47` | "`src/connection.cpp` receives, `src/send.cpp` sends and recovers" | true as far as it goes; `on_ack` (declared under "Receiving" in the header, line 525) lives in `send.cpp:740`; `buffers.cpp`, `endpoint.cpp` and five codec sources are not mapped |

Checked and correct: quic README limits against `connection.hpp:38-43`; dhcp README
timings against `config`; http README 512 and 1024; `http/server.hpp:26-29` description
of the three `detail/` headers; `quic/connection.cpp:1-2`.

## Public-API comment coverage

Estimates by reading, counting public types, free functions, and public members.

| Component | Has a comment | Of those, usable without the body | Basis and gaps |
|---|---|---|---|
| `dhcp/dhcp.hpp` | about 65% | about 85% | 13 types, 11 functions. Uncommented: constructor (socket must be bound to port 68 is only in the file header), `current`, `lease`, `stats`, `prefix_from_mask`, first 14 counters of `client_stats`. Whether `run()` may be called twice: unstated |
| `mdns/responder.hpp` | about 85% | about 80% | small public surface (config, service, observer, 2 constructors, 8 members). `run()` has no comment of its own; 18 of 22 counters unexplained; `address_fn`/`ctx` threading rules unstated |
| `http/server.hpp` | about 90% | about 90% | best of the slice. Gaps: `cfg` lifetime, `concept handler`, 7 counters, the positional order of two `buffer_pool&` in `serve()` (swap compiles) |
| `http/parser.hpp` | about 75% | about 80% | `feed` contracts are good ("must start at the same place"). `parse_error` comment wrong; `chunked_decoder::feed` re-entry rule (what the caller does with `consumed`/`produced` between calls) is thin |
| `http/pipeline.hpp` | about 60% per member | about 95% with the header essay | lines 1-67 carry the contract; members are one-liners |
| `quic/connection.hpp` public | about 80% | about 85% | gaps: `receive` `local` parameter, `datagram::local`, hidden `now_` (finding 6), borrowed `static_key`/`entropy` |
| `quic/connection.hpp` private | about 15% of 75 member functions; about 60% of 100 fields | n/a | grouped by `// Setup.` `// Receiving.` etc., which helps; the `on_*` family has none |

## Inconsistencies between components

| Job | Variants (examples) | Suggested standard |
|---|---|---|
| State machine placement | sans-I/O class + driver (quic, http2, ntp engine); coroutine template (dhcp, dhcp6, dns, mdns); parsers + coroutine connection (http) | sans-I/O class + driver |
| Source layout | compiled `src/` (http parser, http2, quic); header-only single file (dhcp 952, dhcp6 904, mdns 1650); header-only several files (ntp, dns); declaration header + `detail/` bodies (http server) | compiled where not a template; declaration + `detail/<concern>.hpp` where it is |
| Statistics | owned + `stats()`; owned + `statistics()`; caller-owned reference (finding 3) | owned + `stats()` |
| Config | copied; pointer kept without a lifetime note (finding 3) | copied |
| Config naming | `config` (dhcp, dhcp6, dns, mdns, quic, http2); `<role>_config` (http, ntp, http2 server/client) | `config` when the namespace has one, `<role>_config` otherwise (already nearly so) |
| Entropy | `random::key seed` field, generator built inside (dhcp:420, dhcp6:359, dns:227, mdns:56, ntp client:25, engine:48, server:42); `random::entropy_ref entropy` + `static_key` span (quic connection.hpp:48-51) with a `dummy_entropy_` static to default-construct `cfg_` (615, 716-720) | `seed` for non-cryptographic uses; document why quic differs (CIDs need fresh entropy) at the field |
| Time source | `timers_->now()` from `io::timer_service` (dhcp, dhcp6, dns, mdns, http); `now` argument (quic, ntp engine); `Clock` template parameter (ntp `tai_clock`, pipeline `Clock = void`); handler member `unix_time()` (http server.hpp:22) | argument in sans-I/O cores, timer service in drivers; keep `Clock` only for wall/TAI time |
| Parse result | `std::optional<message>` (dhcp:267); enum + `error()` (http `head_state`, parser.hpp:84-93); `bool failed` in a result struct (parser.hpp:117); `transport_error` return (quic `parse_frame`); `std::expected` (quic streams, http2 hpack, ntp `query`) | `std::expected<T, E>` with a component `error` enum, as CLAUDE.md states |
| Operation result enum name | `status` (dns:173, dhcp6:48 for a wire field), `outcome` (dns:342, http2 client:42), `verdict` (mdns:928, ntp client:67, select:37), `query_error`, `stream_error`, `send_error`, `*_result` (pipeline:148, server:385) | `<thing>_error` for failures, `event` for what happened |
| "Timer could not be armed" | dhcp: suppress sends and yield (`untimed_`, dhcp.hpp:611, README hazard); dhcp6: `stalled()` and `run()` returns (dhcp6.hpp:416-418); ntp: `query_error::no_timer` / `full_client_end::no_timer`; mdns, http: count `timer_failures` and continue | one documented policy in `plan/rules.md`; the counter name `timer_failures` is already uniform |
| Counter names | `receive_no_buffer` (dhcp) / `no_buffer` (ntp, http, dns); `receive_errors` (dhcp, mdns) / `socket_errors` (ntp) / `send_failures` (mdns) | `no_buffer`, `receive_errors`, `send_errors` |
| Random delay helper | `random_between(lo, hi)` with guard (dhcp:813), without guard (mdns:1611); `random_below(d)` + `jitter` (dhcp6:499-505) | one helper on `random::generator` taking durations |
| Fuzz corpus directory | `fuzz/corpus` (dhcp, dhcp6, dns, mdns, ntp, quic, http parser); `fuzz/<target>_corpus` (http x4, http2 x2) | `fuzz/<target>_corpus` always (a second target then needs no rename) |
| Test target name | `<lib>_test` (dhcp, http, dns); `<lib>_<part>_test` (http2, quic); `mdns6_test` | `<lib>_<part>_test`; `<lib>_test` only when there is one |
| README sections | finding 4 | the skill's list, checked |

Consistent and worth keeping: `Frames` template parameter with the same comment and
`coroutine_frame_allocator()` in every coroutine class; `link_changed(bool)` in dhcp,
dhcp6 and mdns; `run(io::cancel_token stop)`; `seed` with "no default, so a composition
that forgets it does not compile"; `vtr_library/test/fuzz/benchmark/example` lines.

## Duplicated helpers

| Helper | Copies |
|---|---|
| `test_frames` / counting frame allocator (same body, drifting: global counter, member counter, none) | `mdns/tests/mdns_test.cpp:33-46`, `dhcp/tests/dhcp_test.cpp:194-210`, `dhcp6/tests/dhcp6_test.cpp:309-320`, `ntp/tests/ntp_test.cpp:730-740`; `frame_set` alias repeated at mdns_test:28, dhcp_test:192, dhcp6_test:307 |
| Captured-message model `rec`, `message`, `out_rec`, `crafted`, `listener`, `lab`, `bytes_of` | `mdns/tests/mdns6_test.cpp:42-131` and `mdns/tests/mdns_sd_test.cpp:41-159`; a third model `wire_msg`/`dns_msg`/`rr_spec` in `mdns/tests/mdns_test.cpp:1171-1235` |
| Fake timer services | `mdns/fuzz/responder_fuzz.cpp:33`, `http/benchmarks/http_bench.cpp:143` (`still_timers`), `dhcp6/tests/dhcp6_test.cpp:963` (`full_timers`), `http/tests/http_test.cpp:1853` (`full_timer_heap`) |
| `still_clock` | `http/fuzz/pipeline_fuzz.cpp:24`, `http/benchmarks/pipeline_bench.cpp:96` |
| `mem_stream` | `http/benchmarks/http_bench.cpp:116`, `http/benchmarks/pipeline_bench.cpp:85` |
| Echo handler | `http/tests/client_test.cpp:21`, `http/tests/pipeline_test.cpp:1229`, `http/tests/http_test.cpp:222`, `http2/tests/adapter_test.cpp:26` |
| Hex helpers (and opposite meanings of `hex`) | `quic/tests/util.hpp:12`, `http2/tests/hpack_test.cpp:20,27` |
| Trailer-section parser, 41 lines each, differing in head type | `http/src/parser.cpp:406` and `:636` |
| Decimal suffix formatting | `mdns/responder.hpp:588-596` (`set_label`) and `:669-692` (`rename_service`); also `http/server.hpp:280-290` `write_number` |
| Type-then-bytes comparator | `mdns/responder.hpp:983-988` (`proposed_less`) and `:1079-1084` (lambda `less`) |
| `enum class read_result` | `http/server.hpp:385`, `http2/server.hpp:107` |
| `server_script` (scripted protocol server) | `dhcp/tests/dhcp_test.cpp:25`, `dhcp6/tests/dhcp6_test.cpp:95`, `dns/tests/dns_test.cpp:48` (same idea, separate code; acceptable, but a common base for "log every message with its time" would shrink each) |

`libraries/io/async-io/include/vtr/io/testing/` already holds shared `failing.hpp` and
`scripted_stream.hpp`. A `frames.hpp` (the counting allocator) and a `timers.hpp` (a
still and a full timer service) there would remove the first, third and fourth rows.

## Good exemplars

1. `http/include/vtr/http/server.hpp:26-29, 378-434, 450-452`: a template class whose
   header is declarations grouped under comments that name the `detail/` header holding
   each body, with the includes at the end. An agent finds "response sending" from the
   class declaration without opening the 671-line body file. This is the pattern for
   every header-only template.
2. `http2/src/connection.cpp:1-3` with `http2/README.md:24-26`: each split source names
   its siblings and what they hold; the README maps all four. After the split recorded
   in `plan/upkeep.md`, this is the model for `quic/src` and for the pending `## Files`
   sections.
3. `http/include/vtr/http/pipeline.hpp:1-67` and `quic/include/vtr/quic/connection.hpp:
   1-17`, `http2/include/vtr/http2/connection.hpp:1-26`: header essays organised by
   Input / Output / Errors / Failure, stating borrowed lifetimes ("valid until the next
   receive()") and who sends. They replace reading the bodies.
4. `dhcp/tests/dhcp_test.cpp:1-7`: a test file that lists its sections in order and
   tells the reader how to find a case (`tools/check.py list "dhcp: <words>"`).
5. Test names as specifications: `mdns/tests/mdns_test.cpp:251-270` ("a record is
   multicast at most once a second (RFC 6762 6)"), `quic/tests/misbehaviour_test.cpp:
   120-271` ("... is FLOW_CONTROL_ERROR"). Name states trigger, expected result and the
   clause.
6. `dhcp6/dhcp6.hpp:343-353` and `dhcp/dhcp.hpp:384-391`: a concept whose every
   requirement carries a trailing comment saying what the host must do and when; and
   `dhcp/dhcp.hpp:416-420`: a config field whose comment says where the value comes from
   and what happens if it is forgotten.
7. `quic/include/vtr/quic/connection.hpp:86-107`: statistics where every drop counter
   says the condition that increments it. Compare `mdns/responder.hpp:110-113`, eighteen
   bare names.

## Suggested rules or checks

For `.claude/skills/new-library/SKILL.md` (and one line in CLAUDE.md pointing to it):

1. **State machines are sans-I/O.** A protocol with timers or retransmission is a class
   of `(input, now) -> output` functions plus a coroutine driver. Cite `ntp/engine.hpp`
   and `quic/connection.hpp`.
2. **A header over 600 lines is declarations.** Template bodies go to
   `include/vtr/<name>/detail/<concern>.hpp`, included at the end, named in a comment at
   the declaration (the `http/server.hpp` pattern). Non-template helpers do not live as
   static members of a template.
3. **Object conventions:** config is copied; statistics are owned and read by `stats()`;
   state by `state()`; anything borrowed says "must outlive" at the constructor; every
   counter has a trailing comment saying what increments it.
4. **Time:** sans-I/O functions take `now`; a function that needs time and takes none is
   a defect.
5. **Limits are named constants and are refused, not truncated.** A literal that also
   appears in the README is a named constant the README cites by name.
6. **RFC citations carry the RFC number** when the file implements more than one.
7. **A comment sits directly above what it describes**; when inserting a declaration,
   check the comment above the insertion point.
8. **Tests:** a `TEST_CASE` checks observable fields with `CHECK_EQ`; a scenario
   coroutine records, it does not reduce to one `bool`. Fakes used by a second component
   move to `vtr/io/testing/` (or the library's own `testing/` header) before the copy is
   made. Fixture type is named `fixture`.
9. **README:** fix the template (`dhcp/README.md`) before pointing at it; no review ids
   or dates outside Benchmarks and CHANGELOG.

Checks that could be mechanical (in `tools/check.py lint` or `check_release.py`):
- README heading set and order; forbid `P\d+[A-Z]+-\d+` and "phase \d+" in READMEs and
  public headers.
- `const \w*config\* cfg_` in a header with no "outlive" within 15 lines of the
  constructor.
- Soft size line (already proposed in the earlier review): add "one function over 150
  lines" (hits here: `mdns` `handle` 290, `http/src/parser.cpp:116` `head_parser::parse`
  152) and "class body over 800 lines in a header" (hits: mdns, pipeline).
- Duplicate-definition scan over `tests/`, `fuzz/`, `benchmarks/`: the same `struct`
  name defined in three or more components (today: `test_frames`, `lab`, `rec`,
  `message`, `echo`, `still_clock`, `mem_stream`).

## Verified against suspected

Verified by reading the lines cited: every row of the wrong/stale table, findings 2, 3,
5, 6, 7, 8, 11, 12, the duplicated-helper rows for `test_frames`, the mdns test models,
the trailer parsers (first seven lines of each compared, not the whole bodies) and
`read_result`.

Suspected, not traced: that a temporary `server_config` actually dangles in a real
composition (finding 3; the compositions were outside this slice); how
`sim_network.hpp` reaches dhcp's include path (finding 9); that the four fake timer
services and the four echo handlers are close enough to share (names and roles
compared, bodies not diffed); coverage percentages are estimates from one reading.
