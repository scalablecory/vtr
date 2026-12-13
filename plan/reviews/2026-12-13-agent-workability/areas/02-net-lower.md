# Lower network libraries (tcp, netstack, ip, ethernet, udp, phy): agent-workability notes

Checkout: `/home/cory/.worktrees/vtr/agent-workability` at 730e3108. Paths below are relative to
it. Nothing was built or run; every claim is from reading and `rg`.

## Coverage

Read in full:
- `libraries/net/tcp/README.md`, `include/vtr/tcp/tcp.hpp` (1,094 lines), `tests/tcp_test.hpp`
- `libraries/net/netstack/include/vtr/net/detail/stack_internal.hpp`
- `libraries/net/ip/include/vtr/ip/ipv4.hpp`, `libraries/net/udp/include/vtr/udp/udp.hpp`,
  `libraries/net/ethernet/include/vtr/ethernet/ethernet.hpp`

Read in substantial part:
- tcp: `src/tcp_input.cpp` 1-530 of 686, `src/tcp_output.cpp` 1-300 of 571, `src/tcp_timers.cpp`
  36-186, `src/tcp.cpp` 296-425, `src/tcp_recovery.cpp` 136-186, `tests/tcp_test_peers.cpp` 1-150,
  `CMakeLists.txt` 20-44
- netstack: `include/vtr/net/stack.hpp` 1-335 and 655-1643 (the handle classes at 335-655 only by
  outline), `README.md` 1-210, `src/stack_tcp.cpp` 1-425, `src/stack_tcp6.cpp` 1-100 and 200-440,
  `src/stack_protocols.cpp` 326-462, `src/stack.cpp` 1-12 and 225-271, `tests/ipv6_test.hpp` 1-330,
  `tests/ipv4_test.hpp` 1-200, `tests/sim_network.hpp` 1-130, `tests/ipv6_test_tcp.cpp` 1-150
- `libraries/net/ip/README.md` 1-82, `libraries/net/phy/README.md` 1-50
- `research/protocols/compliance/rfc9293.md` (header, rows 1-22, 84-85), its `README.md` 1-60,
  `tools/compliance/compliance.py` 1-50

By outline or grep only: the other 11 `netstack/src/stack_*.cpp` files (first comment and the
list of functions each defines), `ip/ipv6.hpp`, `ip/icmp6.hpp`, `ip/reassembly.hpp`,
`phy/phy.hpp`, `phy/mdio.hpp`, `netstack/detail/ipv6_tables.hpp`, the other test files.

Not opened: `ethernet`, `udp` and `phy` READMEs past their headings (phy's first 50 lines
excepted), `steering.hpp`, `segmentation.hpp`, `device.hpp`, `host_adapters.hpp`, every
benchmark, example and fuzz target, `phy_test.cpp`, `sim_phy.hpp`, CHANGELOGs past tcp's first
14 lines.

## Summary

The earlier survey's size problem is fixed here: `tcp.cpp` is five files (the largest 686 lines),
the three giant tests are 8, 6 and 7 files, each with a header that maps sections to files. Within
a file, tcp is the best code in the slice to work from a window: every step function of
`next_output` and `process_ack` carries a comment that says what it does, who calls it and which
RFC clause it implements, and field groups in `connection` carry their invariants. A 200-line
window of `tcp_input.cpp` or `tcp_output.cpp` is enough to change one step.

netstack is where an agent still pays. `class stack` is one 870-line declaration with about 200
private members, most IPv4 internals uncommented, and the two contracts everything depends on
(`flush_conn` then `after_change` after any touch of a connection; the `conn_slot` lifecycle
flags) written nowhere. TCP over IPv4 and over IPv6 are parallel copies in different files with
a one-way cross-reference. The README is 180 lines of unsectioned prose before its first heading.

Compliance matrices are followable from matrix to code and test (and machine-checked), and nearly
not at all from code to matrix: no source file or README in tcp or netstack names a matrix file.

The main thing degrading: comments, section banners and test names that point at reviews and
phases ("P9R-17", "phase 7 review", "M4RR-2") instead of saying the behaviour, and file pointers
left stale by the splits.

## Findings

### 1. The `flush_conn` / `after_change` protocol and the `conn_slot` lifecycle are unwritten (high)

Every place the stack touches a `tcp::connection` must then call `flush_conn(c)` and
`after_change(c)`, in that order, and must not use `c` afterwards without checking `c.in_use`
(`after_change` may release the slot). The pair appears 16 times
(`rg -c -U "flush_conn\(\*?[a-z>.-]+\);\n\s*(s\.)?after_change" libraries/net/netstack/src`:
stack_tcp6.cpp 6, stack_protocols.cpp 5, stack_tcp.cpp 3, stack.cpp 2), plus the awaiters in
`stack_streams.cpp`. Neither has a declaration comment (`stack.hpp:1299-1300`), and
`after_change` has none at its definition (`src/stack_tcp.cpp:336`), though it does five jobs:
returns lent leases, wakes reader, writer and connector, completes a pending write, queues to the
accept backlog, releases a dead slot. `flush_conn`'s definition comment
(`src/stack_tcp.cpp:255-259`) explains frame-before-segment, not when to call it. Only two call
sites hint at the hazard (`src/stack.cpp:262` `if (!c.in_use) continue;`,
`src/stack_tcp.cpp:131-132`).

The slot flags `in_use`, `attached`, `queued`, `connecting`, `listener`, `indexed`,
`output_blocked` (`stack.hpp:910-937`) each have a one-line comment, but which combinations are
legal and who clears each is only deducible from `alloc_conn`, `after_change`, `detach_conn` and
`release_conn`. `opened` changes meaning ("once closed, when closed", `stack.hpp:915`; set in
`detach_conn`, relied on at `src/stack_tcp.cpp:103,114`).

Recommendation: a block comment above `conn_slot` with the lifecycle (free, half-open, queued,
attached, orphaned, released; who moves it) and a contract comment on `flush_conn` and
`after_change` ("call both after any call that changes `c.c`; `c` may be released on return").
Consider one `touched(c)` wrapper so the pair cannot be half-done.

### 2. IPv4 and IPv6 TCP paths are parallel copies with a one-way cross-reference (high)

| IPv4 | IPv6 |
|---|---|
| `src/stack_protocols.cpp:395` `on_tcp` | `src/stack_tcp6.cpp:256` `on_tcp6` |
| `src/stack_protocols.cpp:330` `send_reset` | `src/stack_tcp6.cpp:330` `send_reset6` |
| `src/stack_protocols.cpp:353,371` `send_cookie`, `accept_cookie` | `src/stack_tcp6.cpp:203,228` |
| `src/stack_tcp.cpp:260` `flush_conn` | `src/stack_tcp6.cpp:358` `flush_conn6` |
| `src/stack_tcp.cpp:10` `tcp_config_for` | `src/stack_tcp6.cpp:35` `tcp_config_for6` |
| `src/stack_tcp.cpp:177` `make_isn` | inline at `src/stack_tcp6.cpp:310-314` |

The bodies are the same shape line for line (listener scan, backlog check, cookie fallback,
`open_passive`). Only the IPv6 side points back ("As flush_conn, over IPv6",
`stack_tcp6.cpp:357`; "As tcp_config_for", `:36`). An agent told to change SYN handling finds
`on_tcp` and has no signal that `on_tcp6` exists; `rg -n "on_tcp6|stack_tcp6" src/stack_protocols.cpp src/stack_tcp.cpp`
finds nothing but the hook dispatch. They have already diverged in small ways an agent cannot
tell from intent: `on_tcp6` gives a reachability hint (`:278-283`), `accept_cookie6` inlines the
check `check_cookie` does for IPv4, the ISN clock divisor `4000` is repeated
(`stack_tcp.cpp:183`, `stack_tcp6.cpp:313`).

IPv4 TCP is also spread over four files by the old `stack.cpp` section order (timers in
`stack.cpp:235`, input and cookies in `stack_protocols.cpp`, slots and output in `stack_tcp.cpp`,
handles in `stack_streams.cpp`; `make_cookie` and `check_cookie` in `stack_tcp.cpp` but
`send_cookie` and `accept_cookie` in `stack_protocols.cpp`), while IPv6 TCP is one file.

Recommendation: a "keep in step with `on_tcp6` (stack_tcp6.cpp)" line on each IPv4 twin now;
later, one templated or address-family-parameterized body for the listener/cookie logic, and
move `on_tcp`, `send_reset`, the cookie functions and `service_connections` into `stack_tcp.cpp`.

### 3. The transport codecs are IPv4-typed; IPv6 callers work around them with magic (medium)

`tcp::parse` and `tcp::write` take `io::ipv4_address` (`tcp.hpp:156,180`); `udp::parse`,
`finish`, `write_header` likewise (`udp.hpp:25,44,62`). IPv6 code calls
`tcp::write(seg, r, {}, {}, true)`, using the `offload` flag to mean "do not checksum", then
patches the checksum at a literal offset (`seal_tcp6`, `stack_tcp6.cpp:18-26`), and
`tcp::parse(seg, {}, {}, false)` after checking the checksum by hand (`stack_tcp6.cpp:259-267`).
Counts: 12 `tcp::write(..., {}, {}, ...)` and 3 `tcp::parse(..., {}, {}, ...)` call sites;
31 `data() + 16` checksum pokes in netstack, tcp and `tests/`
(`rg -n "data\(\) \+ 16, " libraries/net/netstack tests libraries/net/tcp`). UDP over IPv6
writes its header by hand twice (`stack_udp6.cpp:148-152`, `:167-171`) and again in the test
header (`tests/ipv6_test.hpp:284-297`).

Related hidden contract: `connection::set_path_mtu(mtu)` assumes 40 bytes of headers
(`tcp.hpp:709-714`), so every IPv6 caller passes `path_mtu - 20` (4 sites:
`stack_tcp6.cpp:70,80,112` and the advice hook), explained only at `:68-69`. Nothing in `tcp.hpp`
warns an IPv6 caller.

Recommendation: give `tcp::write`/`parse` and the udp functions a pseudo-header-sum overload
(`std::uint32_t pseudo`, or a small `checksum_mode` enum in place of `bool offload`), a named
`tcp::checksum_offset`, and say "IPv6 callers subtract 20" on `set_path_mtu` or take the header
size as a parameter.

### 4. `class stack` is one declaration holding everything; private IPv4 internals are thin on comments (high)

`stack.hpp:656-1523`. Public part: about 75 declarations, well commented. Private part
(`:1129-1523`): about 200 methods and 55 fields. The IPv6 methods mostly have a line each; the
IPv4 core often has none: `on_arp`, `on_ipv4`, `deliver`, `on_fragment`, `on_icmp`, `on_udp`,
`on_tcp`, `send_reset`, `conn`, `flush_conn`, `after_change`, `release_conn`, `detach_conn`,
`lose_address`, `block_output`, `retry_blocked_output`, `wake`, `register_waiter`
(`:1144-1148`, `:1163-1166`, `:1183-1197`, `:1298-1308`). Fields without a comment include
`rng_`, `pool_`, `ip_id_`, `port_counter_`, `probing_`, `heap_size_`, `icmp_refill_`,
`last_defense_`, `defended_once_`, `tcp_memory_` (`:1464-1522`).

The declaration says which `.cpp` holds a method only for four groups ("stack_tcp6.cpp" `:1214`,
"stack_reasm6.cpp" `:1260`, "stack.cpp" `:1347`, "stack_ipv6.cpp" `:1368`), and two of those are
wrong (see the stale table). This is the upkeep item already open ("`class stack` ... into
per-protocol parts"); what it needs beyond a split is a `// defined in stack_frames.cpp` line per
group and a comment per IPv4 method.

Adding one thing touches many mirrored places, none listed:
- a table: `stack_limits` field, `conn`-style slot struct, `tables` member (`:991`), `storage<L>`
  array (`:1531`), `storage::view()` initializer order (`:1548-1551`, positional), a span member,
  the constructor;
- a protocol hook: `protocol_hooks` member (`:1007`), a `static hook_*` declaration, the
  `hooks_for` assignment (`:1555`), the definition;
- a TCP counter: `tcp::connection_stats`, `stack_stats` (`:132-136`), `add_tcp`
  (`src/stack_tcp.cpp:386-397`) and the ten-line copy in `stack::stats()` (`:402-411`). The
  per-build counters (`paws_rejected`, `sack_retransmissions`, `rack_*`, `tlp_*`, `ecn_*`) are
  not summed at all, which nothing says is deliberate.

### 5. Code to compliance matrix does not resolve; matrix to code resolves coarsely (medium)

Matrix to code and test works: rows name a symbol and quote test names, and
`tools/compliance/compliance.py check` reports `missing-test` and `missing-name`. I checked every
backticked identifier in the Code column of 21 matrices of this slice against the tree with `rg`
and found none missing (a loose check: the word exists somewhere).

Weak points:
- Granularity went stale with the split. 16 rows of `rfc9293.md` cite `tcp: next_output`
  (`rg -c next_output research/protocols/compliance/rfc9293.md`), now an 80-line dispatcher; the
  logic the rows mean is in `output_new_data`, `nagle_holds`, `output_window_probe`,
  `output_fin` (e.g. row 5 "`next_output` (PSH when `n == avail`)" is `tcp_output.cpp:360`; row
  11 "`next_output` (`usable`)" is `:298`). The checker passes because the name exists.
- Code to matrix: no file under `libraries/net/tcp` or `libraries/net/netstack` (source, test,
  README) contains "compliance/" or a matrix file name
  (`rg -n -i "complian|matri" libraries/net/{tcp,netstack,ip,ethernet,udp,phy}` gives three
  CHANGELOG lines and "the matrices list the rest" in netstack's README). dhcp, dns, http,
  mdns, ntp, quic READMEs all link theirs. RFC 9293 requirement ids appear in source 9 times in
  all (`MUST-nn` in tcp src 1, tcp.hpp 2, netstack src 6); the code cites RFC sections instead
  (86 `RFC nnnn` cites in tcp src, about 150 in netstack src), which is good for reading the
  RFC but gives no path to the row whose Status, Code and Test cells must be updated when the
  behaviour changes.
- Test names in the matrix omit the `tcp: ` / `netstack-ipv4: ` prefix, and about 150 test
  names in the slice are wrapped over two string literals by clang-format
  (`rg -c 'TEST_CASE\("[^"]*"$' libraries/net/tcp/tests libraries/net/netstack/tests`), so a
  plain `rg` for a matrix's quoted name can miss. `tools/check.py list` handles both
  (`tools/check.py:725-734`); the matrix README does not say to use it.

Recommendation: a `## Compliance` line in tcp and netstack READMEs listing the matrices
(9293, 1122, 5681, 6298, 6582, 5961, 7323, 2018, 3168, 8985, 9438 and 791, 792, 826, 768, 2236,
8200, 4443, 4861, 4862, 3810); a standing rule that a change to a function named in a Code cell
updates the row; re-point the 16 `next_output` rows at the step functions; in the matrix README,
"find a quoted test with `tools/check.py list`".

### 6. Review and phase ids in comments, banners and test names (medium, spreading)

`rg -n "\b(P[0-9]+[A-Z]*-[0-9]+|M[0-9][A-Z]+-[0-9]+)\b" libraries/net/{tcp,netstack,ip,ethernet,udp,phy} -g '*.{cpp,hpp}'`
gives 30 hits; "phase N" or a date another 19. Most cost little because the sentence also says
the thing (`tcp_input.cpp:484-486`). The costly ones:
- tests grouped by the review that asked for them, not by behaviour:
  `tcp/tests/tcp_test_peers.cpp:492` "phase 7 review: pushes, FINs and probes at a closed
  window", `tcp/tests/tcp_test_rfc9293.cpp:181` "Appendix B rows without a test before phase 6c
  section 6", `netstack/tests/ipv4_test_tcp.cpp:897` "the M4 re-review", the whole file
  `netstack/tests/ipv6_test_groups.cpp` ("phase 9 review"), `phy/tests/phy_test.cpp:502`
  "review 2026-12-12". An agent looking for the zero-window FIN tests will not look in "peers";
- test names that carry ids: `ipv4_test_tcp.cpp:996,1018,1132` ("(M4RR-1, decision 0065)",
  "(M4RR-2)", "(RFC 9293 MUST-37, M4RR-3)"), `ipv4_test_pmtu.cpp:128` "(review P9A-7)";
- a public header: `stack.hpp:67` "(P9R-6; ...)", `:1467` "(review P9R-17)";
- file headers that narrate the split: "(split from stack.cpp)" in 6 netstack sources;
  `ipv4_test.hpp:1` "the IPv4 layer added in phase 6b".

Decision numbers (`decision 0042`) are a different case and fine: they resolve to a file.

Recommendation: rule "a comment says the behaviour and the spec clause; review ids go in the
commit message and the plan". Rename the five review-named sections by behaviour.

### 7. `netstack/README.md` cannot orient a cold agent (high for orientation)

Lines 7-173 are one unbroken prose block before the first `##` heading (`## Benchmarks`, line
180): IPv4, SYN cookies, TSO, sizing, pay-for-use, ping, flow labels and all of IPv6, with
sentences over 100 words. No `## Files` section for 16 source files and 6 headers (known open in
`plan/upkeep.md`, `FILES_PENDING`); tcp's README also has none for 5 sources. The file headers
of each `stack_*.cpp` are good and would make that section in ten minutes; `src/stack.cpp:1-5`
tries to be the index but lists 6 of the 15 other files. `ip/README.md:20-45` and
`phy/README.md:42-49` show the target shape.

### 8. Names that mislead (medium)

- `connection::peer_mss()` (`tcp.hpp:816`) returns `mss_`, the effective send MSS after path,
  link and timestamp-option deductions, not the peer's MSS: `tcp_test_options.cpp:143` checks
  `peer_mss() == 988` for a peer that sent 1000. The peer's value is `mss_negotiated_`.
- `constexpr std::uint16_t min_mss = 536` local to `on_timer` (`tcp_timers.cpp:92`) beside
  `config::min_mss = 64` (`tcp.hpp:506`): two different floors with one name. The literal `64`
  floor is also repeated outside the config (`tcp.cpp:399`, `tcp_output.cpp:26`), so changing
  `config::min_mss` does not change them.
- Two `v6` namespaces: `vtr::ip::v6` (codecs) and `vtr::net::v6` (stack tables). `stack.hpp`
  writes `v6::address_slot` meaning `net::v6`; `tests/ipv6_test.hpp:39` aliases
  `namespace v6 = vtr::ip::v6` and so must write `net::v6::address_slot` (`:241`).
- Three homes for netstack internals: `net::detail` (in the public `stack.hpp:241`),
  `net::internal` (`detail/stack_internal.hpp:10`) and `net::v6` in
  `detail/ipv6_tables.hpp`, whose types the public API returns (`stack.hpp:748,764-766,787`).
  Two constants named `path_mtu_age`, both 600 s (`stack.hpp:246`, `detail/ipv6_tables.hpp:166`).
- `conn_slot::opened` (finding 1). `stack_config::reassembly_timeout` (30 s, IPv4, configurable)
  beside `net::v6::reassembly_timeout` (60 s, fixed).

### 9. The driver contract of `tcp::connection` is shown by example, not stated (medium)

The header says "the caller feeds parsed segments and time in, and pulls segments to transmit
out" (`tcp.hpp:1-2`) and `next_output` says "call repeatedly until nullopt" (`:734`). Not stated
anywhere: that `next_output` must be drained after every `on_segment`, `on_timer`, `write`,
`shutdown_write`, `abort`, `set_path_mtu`; that `next_deadline()` must be re-read after each;
that `not_sent` is valid only for the last output; that `copy_payload` must precede the next
input. `tests/tcp_test.hpp:126-226` and `src/stack_tcp.cpp:260-310` are the only specification.
There is no state-transition summary: `state_` is assigned in 14 places over two files
(`rg -c "state_ = state::" libraries/net/tcp/src`: tcp_input.cpp 8, tcp.cpp 6) and the `state`
enum (`tcp.hpp:579-590`) has no comment. The pending-output flags (`ack_now_`, `rst_now_`,
`retransmit_one_`, `probe_now_`, `keepalive_now_`, `tlp_now_`, `push_now_`) are the real
interface between input, timers and output; `ack_now_` is written in four files. They sit under
"// pending output" (`tcp.hpp:1053`) with one of seven commented, and `in_recovery_`,
`recover_`, `dup_acks_`, `established_once_`, `orphaned_` follow under the same heading though
they are not pending output.

Also unwritten: a new `seq` member must be seeded from the ISS in both `open_active`
(`tcp.cpp:316-334`) and `open_passive` (`:343-372`), because comparisons are modular (the
comments there say why for each existing field, not that it is a rule). `reset()` re-constructs
the object in place (`tcp.cpp:300-301`), which is why no field needs clearing; worth one line in
the header.

Recommendation: 15 lines at the top of `class connection`: the call protocol, and a table of
"flag, set by, consumed by". A transition list beside the `state` enum.

### 10. Test scaffolding: good headers, duplicated between the two families, and shared by path (medium)

- `raw_peer`, `capture` and `advance` exist twice with different members
  (`tests/ipv4_test.hpp:39-77,125` counts frames by raw offsets; `tests/ipv6_test.hpp:85-123,109`
  decodes), and `raw_peer` a third time in `tests/netstack_test.cpp:396`. Both headers put them
  in an anonymous namespace, so an agent editing one sees no sign of the other.
- `tests/sim_network.hpp` is the simulated-host fixture for 19 files in 7 components and 7
  examples (`rg -l sim_network.hpp`), reached by
  `target_include_directories(... ${VTR_ROOT}/libraries/net/netstack/tests)`
  (`libraries/net/dhcp/CMakeLists.txt:8`). A change to it for a netstack test rebuilds and can
  break dhcp, dns, mdns, the interoperability test and the examples, and `tools/ci.sh inner
  netstack` will not show it. `phy/tests/sim_phy.hpp` is shared with cadence the same way.
- `basic_sim_host` takes ten positional parameters including two adjacent `std::uint32_t` and a
  `bool` (`sim_network.hpp:91-94`), repeated in `config()` (`:121-124`).
- tcp has two fixtures: `harness` (two connections and a wire, `tcp_test.hpp:97`) and
  `scripted` (one connection, hand-fed, `tcp_test_peers.cpp:25-114`). `scripted` is the better
  tool for a single-behaviour test but lives in a `.cpp`, so the other seven files build
  segments by hand (26 `tcp::segment x;` in the test sources) or go through `peer_ack`.
- tcp tests compile in six feature builds; `test_config()` turns timestamps, RACK and pacing off
  and says why (`tcp_test.hpp:64-80`). That comment is the only place a new test's author
  learns it, and it is enough.

Recommendation: move `sim_network.hpp` and `sim_phy.hpp` to a `testing/` include directory with
a target (`vtr::netstack_testing`), as `vtr/io/testing/stream_contract.hpp` already is; one
`raw_peer` in it; `scripted` into `tcp_test.hpp`; a config struct for `basic_sim_host`.

### 11. Fixed sizes outside `stack_limits` (low)

`sized_stack<stack_limits>` is the sizing story, but `ethernet::neighbor_cache<16>` is a literal
in three places (`stack.hpp:85,1476`, `src/stack.cpp:35`), `detail::udp_queue` and
`accept_backlog` are 8 (`stack.hpp:242-243`), `tcp_r1 = 3` (`:1477`), and the persist cap of
60 s is a literal independent of `rto_max` (`tcp_timers.cpp:167`). `internal::frame_headroom =
0` (`detail/stack_internal.hpp:12`) is a named zero used twice.

## Wrong or stale comments and docs

| path:line | says | code does |
|---|---|---|
| `libraries/net/tcp/include/vtr/tcp/tcp.hpp:954-955` | transmission log: "when full the oldest goes" | merges the two adjoining records sent closest together; the oldest goes only if none adjoin (`src/tcp_recovery.cpp:163-180`; the README line 126-127 is right) |
| `libraries/net/tcp/include/vtr/tcp/tcp.hpp:922` | `mss_`: "effective: min(negotiated, path)" | also bounded by `mss_link_` and reduced by 12 with timestamps (`src/tcp.cpp:392-405`) |
| `libraries/net/tcp/README.md:35` | delayed ACK "at most 200 ms" | `config::delayed_ack` is 40 ms (`tcp.hpp:531-533`, with the reason 200 ms was dropped) |
| `libraries/net/netstack/include/vtr/net/stack.hpp:1` | "The native IPv4 stack for one interface" | the class is dual-stack (`:743-792`, `:811-815`) |
| `libraries/net/netstack/include/vtr/net/stack.hpp:1206-1209` | one comment for two `alloc_conn` overloads, three unrelated sentences; "`for_syn`: none while connections are draining (stack.cpp)" | `alloc_conn` is in `src/stack_tcp.cpp:28,36`; the peer/on-link sentence applies to the first overload only |
| `libraries/net/netstack/include/vtr/net/stack.hpp:1347` | "The hook entries (stack.cpp)" | `hook_tcp_path_mtu` and `hook_tcp_icmp_error` are in `stack_protocols.cpp`, `hook_tcp_stats` in `stack_tcp.cpp`, the v6 hooks in `stack_ipv6.cpp`, `stack_tcp6.cpp`, `stack_reasm6.cpp` |
| `libraries/net/netstack/src/stack.cpp:1-5` | "The rest is split by section:" six files | fifteen other source files; none of the IPv6 files or `stack_echo.cpp` is listed |
| `libraries/net/netstack/include/vtr/net/stack.hpp:45-48` | the secret keys ISNs, ephemeral ports and table hashing | also SYN cookies, the generator and IPv6 flow labels (`detail/stack_internal.hpp:16-18`, `stack.hpp:1419-1420`) |
| `libraries/net/ethernet/include/vtr/ethernet/ethernet.hpp:172-173` | two comments on `resolved()`; the first ("has an entry, complete or not") | describes `known()` at `:180`, which has no comment |
| `libraries/net/netstack/tests/ipv4_test.hpp:1-3` | "tests for the IPv4 layer added in phase 6b: option handling, fragment reassembly, ICMP ..." | the target now also holds SYN eviction, cookies, offload, backlogs, path MTU, config (its own list at `:8-14`) |
| `research/protocols/compliance/rfc9293.md` rows 5, 11 (and 14 more) | Code: `next_output` (`usable`), (PSH when `n == avail`) | those lines are in `output_new_data` (`src/tcp_output.cpp:298,360`) |

Unverified claim (suspect, not checked): `tcp/README.md:28` "`connection` is 848 bytes (1488 by
default)". I found no `static_assert` or test on `sizeof(tcp::connection)` in the tcp directory;
if only the footprint gate knows it, the README number will drift.

## Public-API comment coverage

Estimates from reading the headers, counting declarations a caller sees.

| Component | Has a comment saying what it does | Of those, usable without the body | Basis and gaps |
|---|---|---|---|
| tcp (`tcp.hpp`) | about 70% of public functions; 85% of `config` fields; every stats counter that is not self-evident | about 85% | `connection` has about 52 public functions; uncommented: `read`, `write` (partial writes? 0 when?), `shutdown_write`, `copy_payload`, `next_deadline`, `on_timer` (one phrase), `error` (sticky? when set?), `can_write`, `eof`, `finished`, `current`, the window accessors. `state` and `byte_ring::push/consume` bare. Private steps: about 90%, the best in the slice |
| netstack (`stack.hpp`) | `stack` public: about 80%; `stack_config`, `stack_limits`: about 90%; handles (`tcp_stream` read in full): about 60% | about 90% | `read`, `shutdown_write`, `peer_endpoint`, `attach`, `poll` rely on the file header and the async-io concepts. Private methods about 55%, fields about 40% (finding 4) |
| ip (`ipv4.hpp`) | about 75% | about 90% | `checksum_add`'s comment (`:16-22`) is a model contract (overflow bound, even-length rule, fold before compare). `parse`, `header` bare but plain |
| ethernet | about 70% | about 80% | `known` uncommented, `resolved` double-commented; `neighbor_cache::entry` states not said to be exclusive |
| udp | 3 of 3 functions | 100% | IPv4-only not stated |
| phy | not read in depth | | README lists the API by header; not estimated |

## Inconsistencies between components

| Job | Variants | Suggested standard |
|---|---|---|
| Parse failure of untrusted input | `std::optional<T>` with no reason (`tcp::parse`, `udp::parse`, `ethernet::parse`, all of `icmp6.hpp`); `std::optional<T>` plus `parse_error* err` out-parameter (`ip::parse` `ipv4.hpp:76`, `v6::parse`, `v6::walk` with `chain_error*`); `std::expected<T, error>` (`phy.hpp:196...`); result enum (`reassembly.hpp:21`) | `std::expected<T, component::parse_error>` (CLAUDE.md's stated error type); the stack already counts by reason |
| Operation errors | `io::result<T>` / `io::error` (netstack sockets); `std::optional<io::error> error()` polled (`tcp.hpp:807`); `bool` (`join_group`, `add_ipv6_address`, `on_icmp_error`); component enum (`phy::error`, `phy::mdio_error`) | `io::result` where a caller acts on the reason; `bool` only for yes/no questions |
| Counters | `const connection_stats& stats()` (tcp); `const stack_stats& stats()` computed into a `mutable` member (`stack.hpp:1521`); `const v6::stats* ipv6_stats()` nullable pointer (`:764`); public mutable fields (`challenge_limiter::allowed`, `tcp.hpp:478`; `offload_port` in the test fixture) | `const X_stats& stats() const`; an absent feature returns zeros, not null |
| Build-time feature choice | macros and an ABI inline namespace (`VTR_TCP_*`, `tcp.hpp:36-80`); NTTP limits and `if constexpr` hooks (`sized_stack<stack_limits>`) | both are justified and documented; say in `new-library` which to use when (layout-changing protocol feature: macro + ABI namespace; table size: NTTP) |
| Internal namespace | `tcp::detail` (`tcp.hpp:337`), `net::detail`, `net::internal`, `net::v6` in `detail/` | `detail` only; types the public API returns do not live under `detail/` |
| Family suffix | `tcp6_stream`, `udp6_bind`, `find_conn6`, `flush_conn6` (suffix) vs `v6_next_hop`, `v6_join`, `ipv6_addresses`, `ipv6_path_mtu` (prefix) vs `on_ns`, `send_rs` (none), all in one class | public: `ipv6_` prefix for interface state, `6` suffix on socket types (as now); private: `v6_` prefix throughout |
| Fuzz corpus directory | `fuzz/corpus` (tcp, phy, netstack), `fuzz/corpus6`, `fuzz/corpus-segmentation`, `fuzz/corpus-steering` (netstack), `fuzz/checksum_corpus`, `fuzz/ipv6_corpus` (ip) | `fuzz/<target>_corpus/` |
| Test fixture | `harness` and `scripted` (tcp); `sim_network` + `raw_peer` + `lab` (netstack); file-local structs per test (`stream6_fixture`, `ipv6_test_tcp.cpp:15`) | one shared header per target with every fixture, as `tcp_test.hpp` almost is |
| README shape | `## Files` + fixed headings (ip, phy); fixed headings, no Files (ethernet, udp); topic headings, no Files (tcp); 180-line preamble (netstack) | phy's |
| Test-only public API | "Diagnostics for tests" in the public class: `connection_for`, `isn_for`, `next_ephemeral_port` (`stack.hpp:887-894`) | a `stack_test_access` friend in the testing header |

## Duplicated helpers

| What | Copies |
|---|---|
| `raw_peer` (capturing peer on the segment) | `libraries/net/netstack/tests/ipv4_test.hpp:39`, `tests/ipv6_test.hpp:85`, `tests/netstack_test.cpp:396` |
| `capture(raw_peer&)` coroutine | `tests/ipv4_test.hpp:69`, `tests/ipv6_test.hpp:115` |
| `advance(network, duration)` | `netstack/tests/ipv4_test.hpp:125`, `netstack/tests/ipv6_test.hpp:109`, `libraries/net/dns/tests/dns_test.cpp:363`, `libraries/net/mdns/tests/mdns_sd_test.cpp:192`, `mdns6_test.cpp:192` |
| `pattern(n, seed)` byte filler | `libraries/net/tcp/tests/tcp_test.hpp:253`, `libraries/net/ip/tests/ip_test.cpp:104` (and quic, fat, exfat outside the slice) |
| UDP header and checksum over an IPv6 pseudo-header | `netstack/src/stack_udp6.cpp:148-152`, `:167-171`, `netstack/tests/ipv6_test.hpp:284-297`; IPv4 form `udp/include/vtr/udp/udp.hpp:44-58` |
| TCP checksum over an IPv6 pseudo-header | `netstack/src/stack_tcp6.cpp:18-26` (`seal_tcp6`), `:260-263`, `netstack/tests/ipv6_test_tcp.cpp:73-78` |
| RST for a segment with no connection | `netstack/src/stack_protocols.cpp:330-351`, `netstack/src/stack_tcp6.cpp:330-355` |
| Listener SYN handling and cookie accept | `stack_protocols.cpp:371-460`, `stack_tcp6.cpp:228-328` |
| TCP output loop | `netstack/src/stack_tcp.cpp:266-309`, `stack_tcp6.cpp:373-423` |
| ISN = hash + 4 µs clock | `stack_tcp.cpp:183`, `stack_tcp6.cpp:313` |
| Cookie period `now.ns / cookie_period_ns & 31` | `stack_tcp.cpp:188`, `stack_tcp6.cpp:207`, `detail/stack_internal.hpp:48` |
| Four-tuple hash words built by hand | `stack_tcp.cpp:180-181`, `:195-196`, `:216-217` |
| Reno pieces repeated in CUBIC (`on_partial_ack`, `on_mss_decrease`'s `scale`, `grow`) | `tcp/include/vtr/tcp/tcp.hpp:294-299` / `:413-418`, `:312-319` / `:428-437`, `:328-331` / `:455-458` |
| Prefix `mask()` | `ip/include/vtr/ip/ipv4.hpp:179`, `:192` |
| Backlog enqueue | `stack_tcp.cpp:356-366` (`after_change`), `:370-383` (`refill_backlog`) |
| `path_mtu_age` = 600 s | `netstack/include/vtr/net/stack.hpp:246`, `detail/ipv6_tables.hpp:166` |

## Good exemplars

- `libraries/net/tcp/src/tcp_output.cpp:189-190, 233-235, 285-287` and
  `src/tcp_input.cpp:350-352, 400-401, 432-434, 476-477`: each step function opens with what it
  does, its caller in parentheses, and the meaning of each parameter. With
  `tcp.hpp:844-846` ("next_output's steps, in its order; each returns the segment to send, or
  nothing to go on to the next") this is what makes a 200-line window sufficient.
- `libraries/net/tcp/include/vtr/tcp/tcp.hpp:930-934, 941-943, 954-958, 980-982, 992-994,
  1010-1011`: field groups with their invariants ("sorted and disjoint", "least recently updated
  first", "spent once SND.NXT passes push_end_ by any path").
- `libraries/net/tcp/src/tcp_output.cpp:179-183` and `src/tcp_input.cpp:137-139`: comments that
  give the failure the line prevents, not what the line does.
- `libraries/net/tcp/tests/tcp_test.hpp:1-20` and `netstack/tests/ipv6_test.hpp:1-20`: a header
  that maps sections to files and names the lookup tool. `tcp_test_peers.cpp:8-21`: a table of
  exchange by peer behaviour whose cells are the test names; a missing case is visible.
- `libraries/net/tcp/tests/tcp_test_peers.cpp:25-114` (`scripted`): setup helpers whose comments
  state the resulting sequence numbers ("Established by our active open: SND.NXT 1001, RCV.NXT
  5001").
- `libraries/net/ip/include/vtr/ip/ipv4.hpp:16-22` (`checksum_add`): a complete contract in six
  lines. `libraries/net/ip/README.md:20-45` and `phy/README.md`: bullets first, `## Files`.
- `libraries/net/netstack/src/stack_tcp.cpp:57-157` (`alloc_conn`): a long policy function where
  each stage's comment says the rule, the reason and the decision record.
- `tcp.hpp:501-577` (`config`): defaults with the number's source ("Linux's tcp_min_snd_mss is
  48", "7 retransmissions ... about 183 s: MUST-23 asks for at least 3 minutes").
- `tools/compliance/compliance.py check`: the matrix's test and symbol names are verified.

## Suggested rules or checks

1. `plan/rules.md` / CLAUDE.md: "A comment states behaviour, contract or spec clause. Review
   ids, phase numbers and dates go in the commit and the plan, not in code, test names or
   section banners." Lint: warn on `\b(P\d+[A-Z]*-\d+|M\d[A-Z]+-\d+)\b` and `phase \d` in
   `*.cpp`/`*.hpp` (30 + 19 hits in this slice to clear first).
2. `new-library` skill, README template: a `## Compliance` line naming the matrices; finish the
   `## Files` backlog for tcp and netstack first, since they are the most-read components.
3. `compliance.py check`: also fail when a Code cell names a function whose body is under some
   size and only dispatches (or simpler: when a row's symbol is not in the file the row names),
   and add a reverse report: for a changed function, the rows that cite it
   (`compliance.py rows-for next_output`). Tell agents in CLAUDE.md to run it before finishing a
   change to tcp or netstack.
4. Rule for parallel implementations: "a function with a twin (`on_tcp`/`on_tcp6`) names the
   twin in its comment, both ways". Check: for every `stack::X6` there is an `X` whose comment
   contains `X6`.
5. Rule for mirrored lists: where a struct, a table and a copy loop must change together, a
   comment at each names the others, or a `static_assert` ties them (as
   `detail/stack_internal.hpp:28` does for the ephemeral range). Candidates:
   `connection_stats` / `stack_stats` / `add_tcp` / `stats()`; `stack_limits` / `tables` /
   `storage::view()`; `protocol_hooks` / `hooks_for`.
6. Class-level contract comment required for any sans-I/O state machine: the call protocol
   (what to call after what), and for any slot-table owner the slot lifecycle.
7. Shared test fixtures live in a `testing` include directory with a target; a `tests/`
   directory is never on another component's include path (check in `check_deps.py`: 1 hit for
   netstack today, used by 6 other components and 7 examples).
8. No `bool` parameter that changes what an output means across call sites (`tcp::write`'s
   `offload` used as "skip checksum"); no raw header offsets outside the codec that owns the
   header (lint on `data() + 16` style pokes is too broad; a named constant per codec is enough).
9. After a file split, grep the old file name in comments in the same commit
   (`rg "stack\.cpp" include/` would have caught three of the stale pointers above).
