# Phase 12g: The hello-web showcase (M5)

Added on 2026-12-14 (the owner; `plan/reviews/2026-12-14-plan-reorganization.md`,
change 1): one example with every HTTP version, NTP time, JSON in and out, IPv6 and
mDNS, a self-signed certificate, the event log on the console and display, and the
error page with async frames. It is first in `PLAN.md`'s order and is M5's main phase,
with 11 and 11b (since 2026-12-17: M5 closes with part (i), the live dashboard; the
items M5 takes from 12d and 13j are in "What hello-web needs from other phases" at the
end, and the pool, arena and cost items moved to 12h, M6). The
items moved here word for word from phase 12d's `web` item; `compress`, `json` and
`web` the library stay in 12d, and each dependency stays in its own phase, run right
before the showcase step that needs it (`PLAN.md`, "Ordering").

Goal: (f) holds, one `hello.cpp` with every part (80 lines in the owner's layout once
JSON is in, accepted by the owner on 2026-12-15; what is left, h3, should add about a
line), each part's absence still proven by a footprint gate.

## Items

- [ ] hello-web, the full demo (the owner, 2026-12-14): every HTTP version, time from
  NTP, and JSON in and out, all in the same one-screen `hello.cpp` (count its lines in
  the README; the owner accepted 80 lines in their layout, 2026-12-15). Each part opts in with an
  argument to `web::run`, as `web::https` and `web::mdns` do, so `hello_web`'s
  existing footprint gates still say what each part costs, and an application that
  asks for none of it pays nothing. The decision record for the parts is decision 0108,
  `design/decisions/0108-hello-web-full-demo.md`, accepted 2026-12-14 with amendments
  A1 to A3. The plan's order stands, and
  hello-web grows incrementally (the owner, 2026-12-14): each part, and each step
  within (c), lands in hello.cpp as soon as what it needs is finished, without waiting
  for the others. In practice (b) and (c)'s h1, TLS and h2 come first; (a) follows
  `json`; h3 follows phase 11. Parts:
  - [x] (a) JSON in and out. It needs 12d's `json` (its reader and writer). Then
    `web`'s JSON binding, in the adapter target `vtr::web-json` (decision 0108,
    items 1 to 7: a parameter is a bare described type; a 400 body is RFC
    9457 `application/problem+json` naming the first bad member by an RFC 6901 JSON
    Pointer):
    - A type says how it maps to JSON without reflection (C++23 has none), in a
      single declaration beside its members: a constexpr list of names and member
      pointers. The record compares that with aggregate decomposition plus names,
      and with a macro, and picks one.
    - A handler that returns such a type answers 200 with `application/json`,
      written straight into the response's lease with no intermediate document.
    - A handler parameter of such a type is read from the request body.
      `Content-Type` other than JSON is 415. A body that isn't JSON, or doesn't match
      the type (a missing member, a wrong type, an unknown member when the type
      refuses them, a number out of range), is 400 with the path of the first bad
      member. Too large a body is 413. These are values, not exceptions (decision
      0096: input a peer sends).
    - Nested types, arrays (`std::span` out, bounded containers in), optional
      members, strings with escapes and surrogate pairs, and integers and doubles that
      survive a round trip.
    - hello.cpp: `GET /items/{id}` returns an `item` object (`{"id":1,"name":"serve"}`),
      and `POST /items` reads one and answers 201 with it. Its state stays bounded
      (a fixed number of slots; full is 507). The twin tests the round trip and each
      400, 413 and 415.
    - Untrusted input: the binding's fuzz target (`web_json_fuzz`), plus JSONTestSuite
      through `json` (the external-evidence item below).
    - Landed 2026-12-15: decision 0110 (proposed: names and member pointers),
      `json::fields`, `json::read` and `json::write`, `json::bounded`, and the adapter
      `vtr::web-json`; hello.cpp grew from 64 to 80 lines for it, which the owner
      accepted (2026-12-15).
    - [x] The adversarial review of `web-json` and `json`'s binding (`fields.hpp`,
      `bind.hpp`): `plan/reviews/2026-12-15-web-json.md` (repros in its `.patch` and
      `-mutations.json`).
    - [x] WJR-1: `json::fields` accepts one member under two names, so a body naming
      both sets it twice without `duplicate_member`: refuse a repeated member pointer at
      compile time (`json_fields_refused_4` in the review's patch).
    - [x] WJR-2: `json::fields()` with no members does not compile (only with
      `refuse_unknown`): make an empty description compile (`json_fields_refused_3`).
    - [x] WJR-3: a request `Content-Encoding` is ignored and the coded body read as JSON:
      refuse a coding other than `identity` with 415 (RFC 9110 8.4, 15.5.16).
    - [x] WJR-4: the media type check splits parameters at a `;` inside a quoted string
      (a false 415): skip quoted strings (RFC 9110 5.6.4).
    - [x] WJR-5: the branches the review's mutation spec shows no test kills: add the
      killing cases and move the entries into `json`'s and `web-json`'s specs.
    - [x] WJR-6: the wrong comments and README lines in the review's table (500 for a
      result that is not UTF-8, the doubles hazard, `router_stats`' `bad_request` and
      `refused`, decision 0110 item 2).
    - [x] `web::json_limit<N>`, a body limit per route (decision 0108 item 5): the
      server's `max_body` is the only limit. A route option in `web` (`predicates.hpp`):
      a declared length over it 413 before a byte is read, a body without one as soon as
      the bytes read pass it; HTTP/1.1 discards the rest (at most `max_body`) and keeps
      the connection, HTTP/2 resets the stream with NO_ERROR after the 413. Two on a
      route, or one on a route that binds no body, do not compile; a table without one
      has none of its code (`web_pull_test`, `web_serve_test`, `web_h2_test`,
      `web_refused_16` and `_17`).
    - [x] `web_json_bench`'s first numbers, on a quiet machine (the `measure` skill): a GET
      347 ns, a POST 868 ns, under the lock at load 0.92 to 1.06 (2026-12-16), in the
      README.
    - [x] `json_bench_smoke` takes 112 s, and timed out at its 120 s limit, in the -O0
      standalone build (`gate web-json`'s standalone step): a test over a minute is a
      defect; shrink or split it. Its `--quick` run makes 10 passes over the same
      documents instead of 1000: 1.1 s in the -O0 standalone build.
    - [x] A body cut off right after a member's value (`{"name":"a"`) is refused with that
      member's pointer (`/name`) rather than the empty pointer: `json::read`'s failure
      takes the reader's path as it stands at the error. The reader's path after an error
      where a `,` or close is due (the end, or a wrong byte) names the container;
      `json_reader_test`, `json_fields_test` (views into longer buffers and exact-size
      copies) and `web_json_test`'s 400 table check it. The fuzz oracles check only that
      the path formats, so they needed no change.
  - [x] (b) Time from NTP, not from an upstream HTTP server (ticked by the lead,
    2026-12-24: every sub-item below is done or closed). The host runs an NTP sync loop as
    a service (`web::ntp("pool.ntp.org")`, the server's name resolved through the host's
    resolver, polled on RFC 5905's schedule with the discipline in `libraries/net/ntp`). A
    handler takes `web::wall_clock&`, which reads the disciplined time, or reports "not
    synchronized" before the first good sample. `web::wall_clock` is a class (decision
    0108, items 8 to 12).
    - [x] The existing concept named `web::wall_clock` (the Date source) is renamed
      `web::date_source`, with its callers: `router.hpp`, the Linux host's
      `realtime_clock`, and the web-app's `front`; a source returning `std::optional`
      sends no Date while it is empty (0108 item 10). `http`'s `dated_handler` and
      `date_field`, `http_date_test`; the web-app's own `has_wall_clock` never named it.
    - [x] A1: a pool name as independent sources, in the `ntp` library (replacement
      of unreachable, DENY/RSTR and falseticker sources; one association per address;
      the twin's rotating-pool DNS cases). `ntp::pool`, `dns::named_pool`, the dns
      testing server's `answer_max` and `rotate`; `ntp_full_client_test`'s pool cases,
      `hello_web_twin`'s.
    - [x] A2: an `/ntp` page with the time's quality (offset, jitter, frequency,
      stratum, root delay/dispersion, per-source reach/offset/delay/selection state),
      from `ntp`'s statistics as a value type. `ntp/snapshot.hpp`,
      `web::time_status_page` (text), `web_time_page_test`.
    - [x] `web::wall_clock` the class, `web::ntp` on the sim, UEFI and Linux hosts
      (`ntp_service.hpp`, a `host_ntp.hpp` per host), hello.cpp's `/now` (503 with
      `Retry-After` before the clock is set) and `/ntp`; `hello_web_qemu` and
      `hello_web_linux` against chronyd named pool.ntp.org; DENY, RSTR, unreachable,
      falseticker and step-then-slew cases in the twin with three lossy seeds;
      `hello_web_footprint_ntp`, `web_footprint_unused` forbids the clock.
    - [x] The NTP part learns of a lease through `address_changed()` (and with web::ipv6,
      `ipv6_changed()`), not by polling every 250 ms for a DNS server (the owner,
      2026-12-15): `run` waits on a signal the hooks set, so an idle part takes no timer
      wakeups before the first lease and starts the pool's upkeep within the lease's turn;
      the same on every host with a `host_ntp.hpp`, tested in the twin (no wakeups before
      the lease, the pool started after it, a lease given up and bound again).
      `web_host::hook_signal`; the UEFI and sim parts start the client with the pool (its
      one-second wait for a server went too); the Linux part has no lease and starts at
      once. The twin's lease is `environment::address_changed`; `hello_web_twin`'s "before
      its lease NTP takes no timer wakeups".
      - [x] The fetcher's resolver following the twin's lease runs: `hello_web_events_twin`
        "the fetcher's resolver follows the lease's DNS server" (given up: `/fetch` 502;
        bound again: 200), its mutant killed; the count of servers given on a lease given
        up is an expected survivor (a query to 0.0.0.0 fails too).
      - [x] The sim part without web::ipv6 runs in `hello_web_twin`'s
        `sim/twin_ntp4.cpp`: no timer wakeups before the lease, the pool starts in the
        hook's turn, NTP synchronizes through the lease's DNS server, and queries stop
        after lease loss and follow a replacement DNS server on rebinding.
      - [x] On UEFI each hook alone gets a test: `hello_web_qemu`'s lab gives both the
        lease's and DHCPv6's DNS server, so removing either hook's notify survives (two
        `"expect": "survives"` entries in `examples/hello-web/tests/mutations.json`); a
        run of the image with web::ntp and without web::ipv6 (or a lab without DHCPv6)
        would prove the IPv4 one. Landed: `hello_web_qemu_dns6` does not kill the IPv6
        one (DHCPv6 answers before the lease binds, so the address hook starts NTP);
        `hello_web_qemu_dns4` (an IPv4-only lab) and `hello_web_qemu_dns6_late` (RA and
        DHCPv6 only after the routes) each kill one; both entries are now killed.
    - [x] mDNS logs why it probes and announces again (the owner, 2026-12-15): on
      `address_changed()` (and `ipv6_changed()`) the responder's event says the address
      changed, naming the new address (or "address lost"), before its "probing" line, so the
      event log shows the cause of a second announcement; in the twin's and
      `hello_web_qemu`'s line checks, and in the retaken event-log GIF.
      - Landed: the responder tells an observer of each change of its records'
        addresses, before the state change it causes, and the host logs it before the
        "probing" line; the observer and the line took their present form in the
        sub-item below ("The line reads as if ..."), with its checks.
      - [x] In the retaken event-log GIF: the retake waits for a quiet machine (the
        retake sub-item under (g)). Retaken (c01d6a36).
      - [x] The line reads as if the new address replaced the old (the owner, 2026-12-15:
        "the 'address changed' announcement makes it seem like the AAAA record is
        replaced. make it more clearly report the new 'total list of advertised
        addresses'"): after each change the observer gets the whole set the responder
        now advertises, and the host logs it with what changed, e.g. "I mdns vtr.local
        advertises 192.168.100.79, fe80::5054:ff:fe12:3456 (192.168.100.79 added)", and
        at warning when an address is lost ("... (192.168.100.79 lost)"; "advertises no
        address" when none is left). One line within the console's 100 columns: the
        addresses in the responder's order (A first, then AAAA), then "and N more" when
        they do not fit, the change always shown. The twin's, twin_ipv6's and
        `hello_web_qemu`'s line checks, mdns6_test for the observer, and the next GIF
        retake (in a quiet window).
        - Landed (the one-line form below is superseded by the line-per-address form
          of the last sub-item; the observer is unchanged): the observer's
          `addresses_changed(change, hostname)` gets
          `mdns::address_change` (the set now, the addresses gained and lost; a new IPv4
          address is both), checked by mdns6_test "an observer is told the whole set of
          addresses after each change, with those gained and lost, before the state it
          causes"; the host logs "vtr.local advertises ... (X added)" at info, "(X lost)" or
          "(X added, Y lost)" at warning (`event_log.hpp`), fitted by `address_line.hpp`:
          the change first, then the set with the columns left ("and N more", or "N
          addresses" when not one fits). Checked by hello_web_events_twin's three "mDNS
          address line" cases (four long IPv6 addresses, the 43-column edge, added and
          lost, no address), the twin's "mDNS logs every address it advertises after each
          change", twin_ipv6's two mDNS cases, and `hello_web_qemu`'s MDNS and IPV6
          patterns. The owner's example line is 103 columns with its 20-column prefix, so
          on the console it reads "advertises 192.168.100.79 and 1 more (192.168.100.79
          added)"; in the twin, two IPv6 addresses gained at once read "(2 addresses
          added)".
        - [x] In the next event-log GIF retake (the lead's quiet window): retaken
          2026-12-16 at load 0.56, "vtr.local advertises 192.168.100.79 and 1 more
          (192.168.100.79 added)" on the display.
        - [x] The log gives the whole set after every change (the owner wants the "total
          list of advertised addresses", 2026-12-15, and wants the shortened forms "and N
          more" and "(2 addresses added)" fixed, 2026-12-22, in
          `plan/adhoc/anti-monkeys-paw.md`; the 100-column fit was an agent's addition).
          Claude's reading: a line per address of the set, numbered "k of n", each gained
          one marked "added", then a line per address lost, all at one level, e.g. "W mdns
          vtr.local advertises 192.168.100.79 (1 of 2)", "W mdns vtr.local advertises
          fd00::1 (2 of 2, added)", "W mdns vtr.local no longer advertises fd00::2";
          "advertises no address" when none is left. Each address is a typed field of its
          own record (log's ipv4 and ipv6 fields), so `log::text_capacity` cuts none
          whatever the hostname, and every sink (the console, the display, `/log`, the
          dashboard's feed) shows each line whole. The lines are one group: the new
          `log::logger::room()` and `refuse(count)` log them whole or count them all as
          drops, and with the hosts' one ring nothing comes between them.
          `address_line.hpp` is deleted. Checked by hello_web_events_twin's six "mDNS
          address lines" cases (four long IPv6 addresses each named once after a gain, a
          loss and a mixed change; whole or not at all at the ring's edge; a 63-byte
          hostname; no address left), log_test's and log_cores_test's group cases, the
          twin's "mDNS logs every address it advertises", twin_ipv6's two mDNS cases, and
          `hello_web_qemu`'s MDNS pattern and `address_sets` (each set numbered with no
          line missing, the ULA marked added, the last set every address the image has).
          hello_web: .text -2,560 B on kvm-x86_64, -2,048 B on qemu-aarch64; +0 on
          hello_minimal and hello_web_events (no mDNS).
    - [x] The HTTP server's event lines name the peer's address (the owner, 2026-12-15):
      `web_host::logged_handler`'s request line carries the connection's remote address
      (IPv4 dotted, IPv6 compressed, a mapped IPv4 shown as IPv4), on HTTP/1.1 and HTTP/2
      alike, on every host; a line still fits the console's 100 columns with an IPv6
      address (the path shortened first). In the twin's, `hello_web_linux`'s and
      `hello_web_qemu`'s line checks, and in the retaken GIF.
      - Landed: `vtr/http/peer.hpp` (`peer_handler`, `peer_stream`): both servers call a
        handler that asks as `h(rq, rs, peer)` when the stream has `peer_endpoint()`
        (`tls::stream` forwards its transport's); `logged_handler` asks, and
        `host_events` writes "{peer} {method} {target} {version} {status} {took}", a
        method over 16 columns and then the path cut with "..." to fit 80 columns of
        message (`request_line.hpp`, counting the log's escapes). Tests: http_peer_test,
        http2_peer_test, the twins (10.0.0.4 in every line; an IPv6 peer compressed and a
        mapped one as IPv4; a long path of backslashes cut; a long method cut),
        `hello_web_linux` (127.0.0.1), `hello_web_qemu` (the lab's addresses).
      - [x] A pulling HTTP/2 handler that asks for the peer gets it: `http2_peer_test`'s
        "a pulling handler that asks for the peer gets its address", which kills the
        former expected survivor in `libraries/net/http2/tests/mutations.json`.
      - [x] In the retaken GIF: retaken 2026-12-16 at load 0.56, each request line names
        192.168.100.1.
    - [x] `/now`'s offset and time since the last sync: `/now` is a JSON object (the
      time, its quality, and from NTP the stratum, `offset_s` and `since_sync_s`), and
      `/ntp` answers `web::time_status` as JSON to a client that prefers it, the text
      page otherwise, with `Vary: Accept` (web-json's `time_json.hpp`; web's router adds
      Vary to every negotiated answer and its 406). hello_web grows 9.8 KB on kvm-x86_64
      (/now's JSON about 1.5 KB, /ntp's about 3.5 KB, the negotiated pair 1.6 KB, member
      names 3 KB); `hello_minimal` and `web_json_example` are unchanged.
      - [x] The `/ntp` text page shows neither a source's poll nor its kisses, so a source
        a RATE kiss slowed looks like the others there; the JSON has both
        (`poll_log2_s`, `kisses`). Landed: "poll" and "kisses" columns;
        `web_time_page_test`'s columns case and a case with every row at its widest
        within `time_page_max`; `hello_web_twin`'s RATE case reads the kissed source's
        row (its longer poll, its one kiss) and the pool case every row's.
      - [x] On the Linux host, which has no RTC seed, `/now`'s `offset_s` after NTP's
        first step is the whole step from the raw clock's epoch (313,132,452 s in
        `hello_web_linux`), as `wall_time::offset` defines it (the last adjustment's), and
        the system's `synchronized` is false until the discipline's first update, though
        the clock's quality is `synchronized`. A reader takes the offset for an error
        estimate; `hello_web_linux` bounds it by the time since 1970 alone. Landed as
        decision 0108 amendment A5 (proposed, awaiting the owner): the offset is what the
        last adjustment left (a step's residual, about zero, never the step), as the
        status line already showed; `/ntp`'s JSON `system` says synchronized, stratum and
        leap as the text page does (`web::clock_system`). `hello_web_twin` "as on the
        Linux host, right after a first step from no time" (one server, no RTC, before
        the discipline's first update); `hello_web_linux` and `hello_web_qemu` bound
        `offset_s` by the 2 s slack and Linux checks the JSON's `synchronized`.
    - [x] A RATE kiss in the twin: a server limiting its clients (16 s minimum interval,
      no burst) kisses the twin's burst once, which ends the burst (two requests over the
      limit, none after); the source stays, polls slower than the
      others, is logged once as `W ntp ... sent the kiss RATE` and counted in `/ntp`'s
      JSON (`twin_test.cpp`, "a RATE kiss slows its source's polls").
    - [x] `hello_web_qemu` on qemu-aarch64: passes (27 s), the NTP status line read
      back from ramfb's screendump.
    - [x] The coroutine-handler paths hello.cpp's old `/now` exercised, back under test
      on the hosts: `hello_web_events` (`examples/hello-web/tests/events_app.cpp`, a
      test program on the Linux and simulated hosts with an awaited route that
      fetches, one that throws after its await, and no `web::ntp`).
      `hello_web_events_twin` kills the two `request_log.hpp` mutations and
      `hello_web_events_linux` the realtime Date one (`linux/src/main.cpp`), none
      kept as survivors now.
      - [x] Native UEFI `hello_web_events_qemu` on x86-64 and AArch64: leased DNS,
        plain HTTP fetch copying the upstream Date, awaited throw logged once,
        upstream refusal and DNS failure giving 502 then recovering, event streams
        and incoming credentialed TLS. Without NTP, UEFI sends no Date header.
        Three native wiring/copy mutations killed in `tests/mutations.json`.
      - [x] Closed without the change (the lead, 2026-12-24): its outgoing fetch is plain
        HTTP, because `web::fetcher` (`fetch.hpp`) has no HTTPS. The earlier text said
        "the HTTPS fetch stays covered by `web`'s and the web-app's tests only", but no
        such fetch exists: the web-app's sims use `tls::client` only as a test peer, and
        its gate forbids it in the image. (b) asks for time from NTP, not from an
        upstream, so nothing in the demo needs an outbound HTTPS client. The alternative
        was an HTTPS fetcher as a compile-time choice (plain-HTTP images keep no TLS
        client), a feature with its own design (the API, where an image's trust anchors
        come from). It belongs with the application framework's client work if an app asks
        for it.
    - [x] The adversarial review of `ntp::pool`, the snapshot and `ntp_service`
      (new-library skill): `plan/reviews/2026-12-15-ntp.md`, repros in its `.patch`.
      - [x] NTPR-1: `ntp::pool` polls a DENY or RSTR server again once `hold_out` ends
            (RFC 5905 7.4 MUST): hold a refused address for the pool's life; the
            patch's DENY case, and matrix row 4 back to `met` for the pool. Landed: a
            hold table apart from the `replaced()` ring, refusals held for the pool's
            life (a table all refusals stops the pool adding: `refusals_full()`).
      - [x] NTPR-2: `hold_out` holds only the last `Held` replacements: an address
            returns within the hour after eight more are replaced; don't overwrite an
            entry still inside `hold_out` (the patch's held case). Landed: a full table
            counts `unheld` rather than overwrite a live hold; matrix row 17c `met`.
      - [x] NTPR-3: `ntp_service` gives `wall_clock` stratum 1 (the default
            `server_status`) at the first step, before the discipline's first update;
            guard it as the report path does, and fix the comment that blames the step
            for clearing the associations. NTPR-7 (`/ntp` "synchronized no" while `/now`
            answers until the first slew) is decided with it. Landed: before the first
            update the clock's stratum is the system peer's plus one (none, 16, with no
            peer); `/ntp`'s "synchronized" line is the clock's, so it says yes exactly
            while `/now` answers, with the clock's stratum and leap until the system's
            first update; the Linux test's comment corrected.
      - [x] NTPR-4: a step leaves the filters' times and `event_` on the old time, so
            after the Linux host's first step of years every source reads `unfit` until
            its next reply (an event-log line each): move them with the step. Landed:
            `clock_filter::move_times`, `event_`, `updated_` and an in-flight `t1`.
        - [x] No case kills the mutant that leaves `event_` on the old time: it shows
              only as the frequency correction over a later step's span, which needs a
              learned frequency error before a step (an engine rig case). Landed:
              `ntp_full_test` "after a step the frequency correction runs from the step,
              not over it" (a server drifting 20 ppm, a 100 s step, three polls
              unanswered); its entry in ntp's `tests/mutations.json` killed.
      - [x] NTPR-5: `/now`'s Retry-After is 1 s while the pool has no source (DNS
            failing, backing off to 1024 s): answer the pool's next lookup instead.
            Landed: `ntp::pool::next_lookup()`, which Retry-After follows with no source.
      - [x] NTPR-6: the snapshot stays synchronized while every source is unreachable
            (`have_peer_` cleared only by a removal or a reply's selection). Landed: the
            system peer is dropped at the request that empties its reach register.
      - [x] NTPR-8: `time_status::sources` and `web::ntp::max_servers` agree only by
            value (a `static_assert`); `web::ntp`'s name check accepts empty and 64-byte
            labels; `/now` and `/ntp` answer 200 empty when the arena is full. Landed:
            the `static_assert` in `ntp_service`; `web_host::pool_name_problem` (labels
            of 1 to 63 letters, digits and inner hyphens, names to 253 bytes); a full
            arena throws `out_of_space` (500).
        - [x] web's `tests/mutations.json` entry #138 (the version-refusal mutant of
              `detail/invoke.hpp`, `false && (...) ||`) does not build under GCC
              (`-Werror=parentheses`): parenthesize its `to` and rerun it. Landed: its
              `to` was parenthesized in the async-frames commit (now #136, 0-based);
              rerun on linux-gcc with #137, both killed.
        - [x] `platforms/web-host` has no gate (`check.py gate web-host`: no component
              under the paths it searches), so its headers' README, release and lint
              checks run only through hello-web's tests: give the host a gate or a
              `ci.sh inner` entry. Landed: a header set in `cmake/registry.json`
              (`header_sets`, its directory and `tested_by: hello-web`, read through
              `tools/registry.py`); `check.py gate web-host` runs lint, deps,
              hello-web's tests on linux-gcc and linux-clang, and `check_release.py`'s
              header-set check (README sections, `Names:`, `Untrusted input:` and
              `Footprint gate:` lines, the scans); the README gained those lines.
      - [x] NTPR-9: cases for six surviving mutants (`2026-12-15-ntp-mutations.json`):
            the pool's "in a row", `added_at`, two replacements in the ring, a
            snapshot's RATE-floored poll and `kisses`, `unreachable` only after
            `unreach_polls`. Five killed; the RATE floor is unreachable outside a burst
            and stays in `tests/mutations.json` as an expected survivor, with why.
    - `/now` answers the time with its offset and the time since the last sync (as
      JSON once (a) lands). Before synchronization it answers 503 with `Retry-After`.
    - It works on every host: the UEFI images and the twin (`sim_network`, a scripted
      NTP server with a set offset) on the native stack, and the Linux process on
      io_uring UDP.
    - Kiss-o'-Death (RATE, DENY), unreachable servers, a falseticker among several
      addresses, and a step against a slew are tested in the twin, with fixed seeds
      and loss.
    - `hello_web_qemu` runs chronyd in the netns lab as the upstream, and checks
      `/now` against it.
    - The upstream-HTTP example it replaces (`web::fetcher`) stays tested in `web`'s
      own tests and the web-app; hello.cpp no longer uses it.
  - [x] (c) Every HTTP version from one route table: HTTP/1.1 cleartext on 80;
    HTTP/1.1 and HTTP/2 over TLS on 443 (ALPN `http/1.1` and `h2`); HTTP/3 over QUIC on
    UDP 443 (ALPN `h3`). Ticked by the lead (2026-12-24): every sub-item below is done or
    closed. HTTP/2's run-time memory moved to 12h (M6), and the HTTP/2 client's request
    API is phase 11's open item.
    - A handler is the same function whichever version carries the request: the
      router's request and response types are version-neutral, and a handler that
      names a version doesn't compile.
    - Discovery: responses on 443/TCP carry `Alt-Svc: h3=":443"; ma=...` (RFC 7838).
      Neither the plain-text upgrade to HTTP/2 nor `Upgrade: h2c` is offered (RFC
      9113 deprecates it). Cleartext 80 serves HTTP/1.1 only, and announces 443 in
      `Alt-Svc` too (RFC 7838 section 2.1).
    - Self-signed certificate: the host makes it at boot. That means a P-256 key from
      the entropy source and an X.509 v3 certificate signed with it, its subject
      alternative names the host name (`vtr.local` with mDNS) and the leased
      addresses. This needs an X.509 DER writer in `x509` (fuzzed through a
      write-then-parse round trip), which doesn't exist yet. The serial console and
      `/cert` print the certificate's SHA-256 fingerprint, so a client can pin it.
      `web::https{}` with no credentials asks for this; given credentials, it uses
      them. The test credentials stay for the web-app.
    - Tests:
      - the twin over every version (with HTTP/3 on the simulated UDP);
      - `hello_web_qemu`: curl `--http1.1`, `--http2` and `--http3-only` (where the
        lab's curl has HTTP/3; otherwise aioquic's client, as `quic_interop` uses),
        each pinning the certificate's fingerprint;
      - a client that follows `Alt-Svc` from h2 to h3 (curl's `--alt-svc` cache).
    - Depends on: the HTTP/2 sub-item of the host's HTTPS above (ALPN h2 on
      `web_host::https_server`); phase 11's HTTP/3 with QPACK, which waits for 11b's
      verdict (the owner's order, 2026-12-13); phase 11's Alt-Svc item. So h1, TLS
      and h2 land first, and h3 follows phase 11.
    - [x] The options `web::h2{}` (ALPN `h2` on TCP 443) and `web::h3{}` (QUIC on UDP
      443, ALPN `h3`), each requiring `web::https` (decision 0108, items 14
      and 15); `https_server` dispatches on `alpn()`. `web::h2{}` landed on every host
      (`https_h2.hpp`'s `h1_h2`: ALPN `h2` then `http/1.1`, `http2`'s server on the
      same handler, its frame pool inside the server); `hello_web_footprint_no_h2`
      proves its absence.
      - [x] `web::h3{}` (QUIC on UDP at the HTTPS port, ALPN `h3`) on the Linux, UEFI
        and simulated hosts, requiring `web::https` (a static assertion on each);
        `hello_web_footprint_h3` and `hello_minimal_footprint_no_h3` hold its presence
        and absence. Its gaps are phase 11's `web::h3{}` sub-items.
    - [x] Self-signed certificate (0108 items 18 and 19): `web::https{}` without
      credentials makes a P-256 key from the host's entropy and a v3 leaf
      (`web_host::self_signed`): commonName the mDNS label or `vtr`, dNSName
      `<label>.local` with `web::mdns`, the host's IPv4 address (the lease on UEFI,
      reissued after each lease; the stack's in the twin; 127.0.0.1 on Linux). Each host
      prints its SHA-256 fingerprint and key pin; `hello_web_https` serves them at
      `/cert`. The web-app keeps its test credentials.
      - [x] IPv6 addresses in the leaf ((e); tested end to end since (f)).
      - [x] The leaf follows the name the mDNS responder takes after a conflict (RFC 6762
        9, `vtr-2`): each host's mDNS part, with a self-signed `web::https`, gives the
        label at each state change to a `web_host::name_watch` that the set (UEFI, twin)
        or `run_with` (Linux) points at the HTTPS part's `named`, which reissues through
        `self_signed::rename` when the label is new (and prints the fingerprint on UEFI
        and Linux). `hello_web_twin`: another host announces vtr.local first, and a client
        resolves vtr-2.local by mDNS and verifies the leaf by that name (the old name
        refused); `self_signed::rename` unit case.
        - [x] End-to-end conflict tests on UEFI (QEMU) and the Linux host, the twin's
          oracle (`tests/mdns_rival.py`: a Python responder holding vtr.local first, which
          has no probe or tie-break to lose, unlike avahi, whose answers on Linux would
          come from the host's own address): `hello_web_qemu_mdns_conflict` (kvm-x86_64 and
          qemu-aarch64; the rival holds the A record, so the rename after the lease is the
          image's last reissue) and `hello_web_mdns_linux_conflict` (the rival on a second
          address of eth0, beside avahi): vtr-2.local resolved by mDNS, the leaf last
          printed is served and names vtr-2.local alone, TLS with SNI vtr-2.local verifies
          it by name, vtr.local refused and left to the rival. Mutations on each host's
          `named` wiring in `examples/hello-web/tests/mutations.json`.
        - [x] The hosts' mDNS ready line follows a rename: the first comes at the first
          serving state, and a fresh one whenever a serving state names another name
          (`ready: vtr-2.local ...` on UEFI, `serving on http://vtr-2.local:8080/` and the
          HTTPS line on Linux), never twice for one name. `print_ready`
          (`platforms/web-host/uefi/src/host.cpp`) and Linux's `mdns_ready_line`
          (`host_mdns.hpp`) keep the last name printed in place of their once-only flags;
          the web-app's ready lines (`examples/web-app/rpi_app.hpp`, `kernel.cpp`) had the
          same defect and take the same rule. `hello_web_qemu_mdns_conflict` waits for
          `ready: vtr-2.local` (the event log's renamed line no longer read) and checks one
          ready line per name served; `hello_web_qemu` checks one ready line by vtr.local
          after the lease's and the addresses' probes; `hello_web_mdns_linux_conflict`
          starts the rival after the ready lines by vtr.local and takes the default route
          away and back, so the rename comes after the first serve and the fresh lines by
          vtr-2.local are what it waits for; `hello_web_mdns_linux` checks no ready line
          after the first ones once the moved address is served again, and `m1_uefi` one
          ready line after the link's return is served again. Two mutations per host on the
          name comparison: once only (`examples/hello-web/tests/mutations.json`, the
          conflict tests) and every serving state (`hello_web_mdns_linux`; on UEFI
          `m1_uefi`, in `examples/web-app/tests/mutations.json`: in `hello_web_qemu` the
          addresses all come before the first serving state, so nothing serves twice).
          - [x] The UEFI ready line comes before any IPv4 address. Decided (the lead,
                2026-12-16): it stays at the first serving state, since a client on the
                link reaches the name at its IPv6 link-local address then; the fix above
                prints a fresh line on each rename, and the README's ready line says so.
      - [x] An image given credentials links none of the self-signed path: the choice is
        the option's type (`web::https<Credentials>`; `web::https{}` deduces
        `https<self_signed_credentials>`, `web::https{.credentials = ...}`
        `https<tls_credentials>`), and each host's part given credentials holds and calls
        nothing of `web_host::self_signed`. It was 9,420 bytes loaded and 4,096 of .bss
        of `web_app_uefi_tls_test` on kvm-x86_64, 8,316 loaded on qemu-aarch64. Evidence:
        `m1_footprint_uefi_tls`, `m1_footprint_uefi_tls_test` and
        `hello_web_footprint_given_credentials` forbid it; `hello_web_footprint_https`
        requires it; the twin case "web::https{} and web::https{.credentials} are
        different types".
    - [x] Tests without HTTP/3: `hello_web_https_twin` over HTTP, HTTPS/1.1 and
      HTTPS/2 (the client pinning the key; a wrong pin and an `h3`-only client refused;
      link faults), `hello_web_https_qemu` and `hello_web_https_linux` with curl
      `--http1.1` and `--http2` each `--pinnedpubkey`, the printed fingerprint checked
      against the served certificate.
      - [x] HTTP/3 in the twin (`hello_web_h3_twin`, 6 cases: pages, Alt-Svc, the
        awaited and streaming routes, link faults at three seeds, refusals answered at
        once) and in `hello_web_qemu --h3` (kvm-x86_64 and qemu-aarch64) and
        `hello_web_linux --h3`; a client that follows `Alt-Svc` from h2 to h3
        (`tests/h3_fetch.py`: curl's HTTP/2 answer, then aioquic at the announced port).
        - [x] curl `--http3-only` (and curl's `--alt-svc` cache) on QEMU and Linux:
          decision 0222's curl 8.24.0 (ngtcp2, `~/.local/opt/curl-8.24.0`) runs in
          `hello_web_linux` and, after aioquic's checks, in `hello_web_qemu --h3`
          (`tests/h3_fetch.py`'s `check_curl`: the pages over `--http3-only` on one QUIC
          connection, each `%{http_version}` 3, from the IPv4 and the SLAAC address, then
          the follow from HTTPS over TCP to HTTP/3 by `--alt-svc`). Without that curl the
          QEMU test is skipped, as Linux's is. aioquic stays for what curl cannot do (the
          ALTSVC frame on h2, `/metrics` and the dashboard on one connection).
    - [x] `http2`'s server gains `http`'s awaited handler kind (decision 0102): each
      stream's handler a child task of the connection, at most
      `SETTINGS_MAX_CONCURRENT_STREAMS` at once, with 13j's per-stream failure table
      (0108 item 16). The task's frame comes from the default pool, not the request's
      arena as item 16 says: a handler may give the arena back while its task runs.
    - [x] `server_config::always_fields` in `http` and `http2` (the plan's
      `server_settings` is `server_config` in both): a prepared field set appended to
      every response, error answers included, which carries the host's `Alt-Svc` (0108
      item 17; no Alt-Svc parser).
      - [x] A host sets it with `web::h3{}` (`web_host::announced_handler`): 443's
        `h3=":443"; ma=86400`, port 80's every TLS alternative, none when HTTP/3 is not
        served (its slots refused), so a client is never sent to a version the host does
        not serve.
        - [x] A host with `web::h2` and no `web::h3` announces `h2=":443"; ma=86400` on
          port 80 and nothing on the HTTPS port (e7f56b78e, phase 11's Alt-Svc item:
          `web_host::h2_alt_svc`, `serve_announcing_h2` on every host);
          `hello_web_events_h2_twin` checks port 80's line on a page and an error answer,
          none on HTTPS, and no ALTSVC frame.
      - [x] Pay-for-use: `always_fields` is a run-time check in `http`, so hello_web
        (which sets none) grew 173 bytes on kvm-x86_64 (`connection::format_head` +64,
        `serve_with` +47, `connection::run` +35, `option_services` +27). Make it a
        compile-time choice (a config type or `if constexpr`), so a server without
        always-fields gains 0 bytes; prove it with `footprint.py diff --symbols --same`.
        Now the handler's `always_fields()` member (`http::fielded_handler`, both
        servers); hello_web against main before it: +0, 0 names differ.
      - [x] The HTTP/2 frame pool: `https_server` reserves `2 * max_https_connections + 16`
        frames of 16,393 bytes, about 1 MB of .bss in hello_web_https. Size it from what
        a connection needs at once (the frames in flight per stream at the advertised
        `SETTINGS_MAX_FRAME_SIZE` and concurrency, with the root README's buffers line
        updated), measured under the twin's and curl's load; a pool that runs dry is
        back-pressure, not a failure. Now `h2_connections` (4) times
        `h2_buffers_per_connection` (2 frames + `h2_request_buffers`): 16 frames.
        hello_web_https on kvm-x86_64 is 789,504 bytes smaller. Peaks are checked by
        `hello_web_https_twin` (2) and `hello_web_https_linux` under curl (3). Since 11b's
        L1 (decision 0124) a connection that finds no pair is closed at once, counted in
        `no_buffer` (`detail/server_impl.hpp`'s `run`; `http2_pool_test`, "a connection
        that finds the pool dry is closed at once").
      - [x] No fixed cache of frame buffers (the owner, 2026-12-15): HTTP/2 takes its memory
        from the same pools, buffer pools and arenas as the rest of the server, each
        where it fits, so it scales with the load instead of reserving a count of
        16 KiB frames per connection:
        - [x] Frames read and written in the host's shared connection pool's buffers,
          which need not hold a frame: `connection::receive(in, in_full)` takes a frame
          longer than a full input in pieces (DATA as several data events, field blocks
          gathered, SETTINGS entry by entry; `http2_pieces_test`, the fuzz target's
          capped-input mode), so the server needs `min_full_input` (64) octets of input
          and `response_room` + 64 of output (`http2_pool_test`'s 4,160-octet buffers).
          The output buffer goes back to the pool while a read waits with nothing to
          send; an idle connection holds its input buffer alone, a busy one its output
          and a body's per request (`http2_pool_test`, `server_stats::buffers_peak`).
        - [x] Running dry is answered at once (decision 0124, 11b's L1, which removed the
          waits this line first described): a connection or a request that finds no
          output buffer is closed (`no_buffer`), a body that finds none is refused,
          retryable (REFUSED_STREAM, `refused_no_buffer`), or a streamed one answered 503
          (`http2_pool_test`'s three "at once" cases, `http2_streaming_test`'s "a body
          that finds the pool dry is answered 503 at once").
        - [x] `https_server`'s `h2_buffers`, `h2_connections` and `h2_request_buffers` are
          gone (with `h2_buffer_size`, the body clamp to it, and the h2-only pool): HTTP/2
          serves from the host's connection pool. The twin checks one idle-to-busy
          connection's peak (2 with no body), hello_web_linux curl's (3 to 6, with the
          pool's peak). hello_web on kvm-x86_64 against main: .bss -262,144, .text
          +7,968 (the pieces and the waits, with the event log's version change beside
          them), .rodata +112.
        - [x] A frame larger than one buffer is taken in pieces, not as a `buffer::chain`,
          and a body is no longer bounded by a buffer's size: since 11b's L4 a buffered
          or awaited body that outgrows the stream's buffer is gathered into the stream's
          arena up to `limits.max_body` (`detail/server_impl.hpp`'s `gather`, doubling;
          `http2_bodies_test`'s 60 KiB body through 16 KiB buffers, its memory refused
          answered 503), and a streamed one is read through `body_buffers` (the owner's
          streaming item below). What is left of the per-request buffer is the item "A
          request's body in its request arena" below.
        - [x] Request bodies stream (the owner, 2026-12-15: "An HTTP/2 request's body must
          not be limited by a connection buffer. It should be streamed, so we don't need
          to buffer the full request unless we want to"). An h2 stream's DATA goes to
          the handler as it arrives, through the same streaming handler shape HTTP/1.1
          has (`http::server`'s `stream(head, body, out)` with a `body_reader`), one
          handler for both versions. Flow control is the back-pressure: the stream's
          receive window is reopened (WINDOW_UPDATE) only as the handler consumes, so a
          slow handler holds at most one window per stream, never the whole body, and
          other streams keep going (this removes the "a body's buffer wait stalls the
          connection" hazard). Buffering the whole body is the handler's choice, not the
          server's: `web`'s typed body parameters (JSON, form) read through the stream
          into the request arena up to `limits.max_body`, and a handler that takes the
          body reader sees it unbuffered. Tests: a body many times the connection buffer
          streamed through on h2 and HTTP/1.1 (twin and curl on QEMU), a slow reader
          whose window stays closed while a second stream on the same connection
          completes, `max_body` refused with 413 mid-stream, RST_STREAM and a peer
          closing mid-body, the h2spec flow-control cases. The HTTP/1.1 side gets the
          same body-larger-than-a-buffer test if it lacks one. Landed: http2's server
          runs a streaming handler (`stream(head, body, out)`, its `body_reader` and
          `response_stream`) and a pulling one (`pulls_body`: http's new kind, the body
          through `request::streamed_body()`), each body in at most `body_buffers` (4)
          plus one connection buffers per stream, the connection window returned on
          arrival and the stream's only as the handler reads (`http2_streaming_test`:
          a 300,000-octet body through a 16 KB buffer, a held reader's window closed
          while two other streams complete in a pinned order, 413 mid-stream, RST_STREAM,
          the peer closing, 408, DATA parked before the SETTINGS ack and its CANCEL; h2spec
          against `http2_stream_hello`). HTTP/1.1's pulling kind is `http_pulled_test`.
          `web::router` with a body route pulls (`web_pull_test`), the body gathered into
          the request's arena up to `limits.max_body` (the hosts' arenas grow by it);
          web's trait is renamed `web::body_parameter` (http's `body_reader` kept). A
          60,000-octet JSON item POSTed over HTTP/1.1 and HTTP/2 in the twin, and by curl
          on Linux and QEMU.
          - [x] A streaming handler's response trailers are sent on HTTP/2 as on HTTP/1.1:
            after the body, one HEADERS frame with END_STREAM (RFC 9113 8.1), copied
            into the response's memory with no count limit; a section over
            `response_room` resets the stream (`oversized_heads`); dropped for HEAD.
            `http2_streaming_test`'s four trailer cases, eight mutations killed. Sent for
            every handler, as HTTP/1.1 sends them (decided without the owner, the lead's
            choice of sending always over an opt-in trait).
            - [x] The trailers' hot-path cost is gone: a response holding more than its
              buffer (further buffers or trailers) is written by one cold `write_more`,
              so `fill_output` tests one pointer for it, and `take_posts` hands the end to
              `keep_trailers`, which tests the writer's memory. hello_web (kvm-x86_64,
              against b24fee319, `footprint.py diff --symbols --base b24fee319 --match`):
              `fill_output` 1124 -> 1016 (-108, below the pre-trailer base),
              `take_posts` 916 -> 953 (+37, was +53), `take_head` +9 (unchanged), cold
              `write_more` 603 and `keep_trailers` 34 for `end_with_more` 393 and
              `keep_trailers` 21. hello_minimal +0.
              - [x] Closed without the change (the lead, 2026-12-24): the hot paths are
                below the pre-trailer base, and what is left is cold code that a response
                of more than one buffer or with trailers needs, which any hello_web
                handler can return. The owner: "Not paying for what you don't use is more
                about CPU usage". The alternative was a per-handler opt-in trait for
                trailers, against the earlier choice to send them always, as HTTP/1.1
                does. The trailer code in all still costs hello_web +575 bytes against
                b24fee319 (+508 when it landed): the hot paths' share went from +94 to
                -62, the cold part from +414 to +637 (`write_more` takes the further
                buffers' handling `fill_output` had, about 140 bytes of it). Tried: one
                `write_data` call site in `write_more` (626 -> 603), the `holds()` test
                moved into `keep_trailers` (take_posts +53 -> +37, the total -3).
            - [x] A streaming response on HTTP/2 takes `add_field` past `inline_fields`:
              `response_stream` is built over the response's memory (resp_pool's
              buffers, the stream's arena memory), as `http::response` is
              (`http2_streaming_test` "a streamed response takes more added fields than
              inline_fields", twelve fields and a trailer; its mutation killed).
          - [x] Buffered and awaited handlers get a body past the connection buffer
            gathered into the stream's arena, bounded by `limits.max_body` alone (11b's
            L4: `gather`; `http2_bodies_test`'s 60 KiB body through 16 KiB buffers to a
            buffered handler and, after a suspension, to an awaited one; a mutation handing
            the awaited one the emptied buffer instead, killed).
          - [x] `http2_bench` before and after (`connection::consume` now calls its two
            halves): `tools/bench/collect.py --ab` at load 0.98 to 1.06 (2026-12-16),
            every case within 2% (the connection case 3,553 to 3,496 ns), in the README.
        - [x] HTTP/2 requests share one connection in the host tests (the owner,
          2026-12-15). Today only the twin's helper sends several streams on one
          connection; on QEMU and Linux the route checks run one curl per request (a TLS
          handshake each), and the `--parallel` and POST runs in
          `examples/hello-web/tests/self_signed_check.py` check each answer but not that
          one connection carried them. Assert it: the eight parallel GETs and the POSTs
          each produce exactly one "tls handshake, ALPN h2" line and one accepted
          connection in the server's counters; QEMU's HTTP/2 route checks run as one curl
          invocation over every URL, on one connection. Plus a test with streams
          interleaved: a slow request (a large body, a slow read) stays open while fast
          ones complete on the same connection, the twin pinning the completion order.
          Landed: `self_signed_check.py` runs the HTTP/2 route checks as one curl over
          every path and asserts curl's `%{num_connects}` sums to 1 for it and for each
          `h2_load` run; hello_web_linux checks the event log's two "handshake, ALPN h2"
          lines and eleven HTTP/2 request lines for the load, and the host's exit line
          "h2 connections: N" against the count of curl's HTTP/2 runs. The twin POSTs a
          60,000-octet body beside two GETs on one connection (one handshake);
          `http2_streaming_test` pins a held stream staying open while two others
          complete in order on its connection. The `curl --http2` POST logged as
          HTTP/1.1 went to plain `http://` (curl's h2c upgrade, which the server does not
          do): over HTTPS both versions are logged as such, now asserted on QEMU
          (`HTTPS_LOG_LINES`: `POST /items HTTP/2 201` and `HTTP/1.1 201`).
          - [x] hello_web_twin's HTTP/2 client reports each response's completion order
            (`http2::client_response::order`), and the twin's 60,000-octet POST beside
            two GETs pins it through hello.cpp's table: the GETs complete first, the POST
            third. A client that sends one request at a time, and one reporting no order,
            are both killed (`examples/hello-web/tests/mutations.json`). No server-side
            mutant serializes the streams while keeping every response: the host's
            stream limit at 1 refuses the GETs instead.
        - [x] examples/https keeps its own `h2_request_buffers` and a pool sized by it
          (`examples/https/https_h2.hpp`): move it onto the shared connection pool as
          web-host did, or say in its README why it stays. Moved: `h2_request_buffers`,
          `h2_conn_buffers`, `h2_config` and the HTTP/2-only pools are gone; `h2_server`
          serves from the context's pools with http2's default config, and the HTTP/2
          build's pool is one buffer per slot plus 8 spare ones (a dry pool is answered at
          once since decision 0124). `https_h2_sim`'s uploader holds `max_request_buffers`
          bodies and the next connection is served with no buffer wait.
        - [x] A test for the flush before a body wait: a response written but unsent when
          a body starts waiting reaches the peer during the wait. `take_body_buffer` and
          its expected survivor are gone (11b's L1: no buffer waits); the wait that is
          left is DATA parked on its stream's own `body_buffers` window
          (`detail/server_impl.hpp`'s `run`: `wait_parked` after the `out_.size() > 0`
          flush; `server_stream.hpp`'s `store_data` parks it). `http2_streaming_test`, "a
          response written while another stream's DATA is parked reaches the peer during
          the park": `/read-hold`'s DATA parked while its handler, mid-read, holds; `/late`
          answers 50 ms in and arrives within a second of virtual time (read_timeout 5 s),
          the park still holding. The mutation that skips the flush while DATA is parked
          (`&& parked_.stream == 0`) is killed.
    - [x] A handler naming a version does not compile: `web`'s parameter check refuses a
      type derived from `http::request` or `http::response` (`web_version_refused_*`),
      and `web_h2_test` serves one table's plain and coroutine routes over HTTP/2.
    - [x] A3: HTTP/2 ALTSVC frames (RFC 7838 section 4): the server sends one on
      stream 0 with `web::h3{}`. Done: a handler with `alt_svc()`
      (`http2::alt_svc_handler`) has its value sent once per connection in an ALTSVC
      frame on stream 0 before the response's HEADERS, for the origin `https://` and the
      first request's `:authority` (lower case, port 443 dropped; an empty, over-long or
      userinfo-bearing authority skipped for the next request's; none over the peer's
      frame size or without room for a response head after it). The web host's TCP side
      at the HTTPS port gives it (`h3_announced_handler`) only when HTTP/3 is served, so
      the plain port (no h2c there) and a host with `web::h2` and no `web::h3` send none;
      the Alt-Svc field stays. Tests: `http2_altsvc_test` (7 cases); twins
      `hello_web_h3_twin` (the frame, and none when HTTP/3's slots are refused) and
      `hello_web_events_h2_twin` (none); `hello_web_linux` and `hello_web_qemu` read the
      frame raw at each address (`tests/h2_altsvc.py`). curl 8.5.0 (nghttp2 1.59.0) does
      not read it: libcurl does not enable nghttp2's ALTSVC extension
      (`nghttp2_option_set_builtin_recv_extension_type` is not among its imports), so it
      drops the frame and follows the Alt-Svc field; nghttp is not installed here.
      Firefox and Chromium read ALTSVC frames (from their sources; not run here). Code
      size (kvm-x86_64, against the commit before it): hello_web symbols +786 (.text
      +784; `announce` +405, `write_altsvc` inlined), hello_minimal +0. 18 mutations
      killed (http2 and hello-web specs).
    - [x] Verify before relying on it: 0108 item 18 says reissuing the certificate on
      an address change is safe because a handshake reads the chain only inside one
      synchronous write; read `tls::server` to confirm (its author did not), or keep
      the old chain alive until every handshake that took it completes. Confirmed:
      each connection copies its `server_config` (the chain's span, not the bytes) and
      reads the certificates only in the step that answers a ClientHello
      (`detail/server_impl.hpp`'s `answer`), which copies them into the connection's
      output buffer and the transcript hash before it returns; nothing keeps a view
      across a suspension. So a reissue between tasks on the host's core is safe, as
      long as the array of spans the config names stays where it is (the host
      rewrites its element to the other buffer).
  - [x] (d) A color-coded, scrolling event log (the owner, 2026-12-14). It shows on
    the QEMU display at whatever size the host gives, and on the console on Linux.
    Typical events: a DHCP lease, DNS queries and answers, NTP syncs and steps, each
    request (method, path, version, status, duration), TLS handshakes and failures.
    It needs nothing the other parts wait for, so it can land first. A decision
    record first, as part of the record above or its own. Ticked (the lead,
    2026-12-24): every sub-item below is done or closed.
    - [x] A `log` library (libraries/core/log, standalone, freestanding):
      - A record holds the time, a level, a category (`dhcp`, `dns`, `ntp`, `http`,
        `tls`, the application's own) and a message with typed fields. It is
        formatted by the sink, not at the call site, so a sink that sends structure
        (JSON, syslog's structured data) gets the fields, not a string.
      - A `log::sink` concept, so a sink can be:
        - the console (serial, or stderr on Linux with ANSI colors when it is a
          terminal, honoring `NO_COLOR`);
        - the display;
        - a file (12's `fat`, or a file on Linux);
        - later, remote ones: 12b's syslog, and an Azure Application Insights or
          OpenTelemetry (OTLP/HTTP) exporter, which need `json` and the HTTPS client.
          These are future capabilities of the library, in 12b; hello-web uses none
          of them (the owner, 2026-12-14). The concept only has to admit them.
      - Logging never blocks and never fails the caller. A slow sink (a display, the
        network) drains asynchronously from a bounded per-core ring, counts what it
        drops and says so in the log. Logging is `noexcept` (decision 0096: a log
        failure is not the caller's failure).
      - Pay-for-use: no sink, or a level or category compiled out, costs no code and
        no formatting at the call sites (a footprint gate). Several sinks at once
        (a fan-out) is static composition.
      - The libraries' events go through it, not their own printing: the hosts'
        DHCP, DNS, NTP, HTTP and TLS hooks in `platforms/web-host`, without adding a
        dependency on `log` to `dns`, `http` or `tls` (they report through the hooks
        they have).
      - Tests: the ring's bounds and drops, every sink against a recording fake, the
        ordering across cores, and a fuzz target if it parses anything.
      - [x] The hosts' events through it (the bullet above): `platforms/web-host`'s
        DHCP, DNS, NTP, HTTP and TLS hooks, and the image's serial console as a
        `console_sink` output, are the wiring part of (d). Landed as `web::event_log`
        (`platforms/web-host/README.md`, "The event log"): each request
        (`logged_handler`), each DNS answer (`reported_resolver`, `lease_resolver`),
        TLS handshakes and failures, the UEFI lease and carrier. Each reporting part
        takes a static `Reports` parameter (`reports.hpp`: `no_reports` or
        `events_reports`), set by its host once the parts are built, so `dns`, `http`,
        `ntp`, `mdns` and `tls` gained no dependency. `hello_web_twin`,
        `hello_web_events_twin`, `hello_web_linux`, `hello_web_events_linux`,
        `hello_web_qemu`.
        - [x] NTP syncs and steps: `ntp_service` reports `full_client`'s adjustments and
              association events and the pool's changes to `host_events` (decision 0108
              A2's levels: a step, a selection, a pool addition at info; a replacement a
              notice; a kiss, a refused or unreachable source a warning; a slew debug);
              the status line shows "ntp not synchronized", then the last adjustment's
              stratum (once known), offset and age. `hello_web_twin` (three cases),
              `hello_web_linux` and `hello_web_qemu` (the added and step lines, the
              status line read back from the screendump).
              - [x] The status line's offset is the last adjustment's size, so after the
                    first step it reads "offset 314104570.269 s" (seen on kvm-x86_64,
                    2026-12-15): it shows the clock's current offset (the selected
                    sources' combined offset from `ntp::snapshot`, near zero after a
                    step), and the step's size stays in the log line only. Landed: a
                    step leaves `ntp::engine`'s system offset at what it left (the
                    snapshot's too), which `ntp_service` reports for the line;
                    `ntp_full_client_test` (the offset after a step), `hello_web_twin`
                    (under a millisecond after the step), `hello_web_qemu`'s
                    `STATUS_LINE` bounded under a second.
              - [x] The UEFI hosts start the wall clock about ten years from real time
                    (the first step is 314,104,570 s): seed it at boot from the
                    firmware's RTC (UEFI `GetTime`, before ExitBootServices) so the
                    first NTP adjustment is small, with the RTC's reading logged and
                    `/now` still 503 until NTP sets the clock (an RTC is not a time
                    source the demo trusts). Landed after ExitBootServices instead, at
                    no cost to an image that does not call it: `platform::rtc_seconds()`
                    (x86_64-uefi: GetTime through the runtime services it keeps mapped;
                    aarch64-uefi, which does not map them: the device tree's PL031,
                    `hal/arm` `pl031.hpp`), `wall_clock::seed`, `web_host::seed_clock`,
                    the "clock seeded from the RTC" line (a warning when it fails or is
                    implausible). `uefi_rtc_test`, `uefi_rtc_fuzz`, `arm_pl031_test`,
                    `web_wall_clock_test`, `hello_web_twin` (slow, right, failing and
                    implausible RTCs), `hello_web_qemu` (the seed line, a step under 3 s).
        - [x] mDNS events: `native_mdns` reports each responder state change ("vtr.local
              probing", "announcing", "serving"; a warning when a conflict renamed it).
              - [x] Tested: hello.cpp passes both `web::mdns` and `web::event_log`;
                    `hello_web_twin` (`twin_ipv6.cpp`) checks the lines in order (probing,
                    announcing, again for the SLAAC address, serving) and
                    `hello_web_qemu` finds each on the console and the screen.
        - [x] TLS handshake lines tested end to end: `hello_web_events_twin` (a
              handshake, a refused name's alert) and `hello_web_events_linux` (the line
              on stderr), on the `hello_web_events` test program.
              - [x] On QEMU since (f): `hello_web_qemu` requires the `handshake, ALPN h2`
                    and `ALPN http/1.1` lines.
        - [x] The DNS and TLS hooks are static: `reports.hpp`'s program-wide globals are
              gone; `hello_web_mdns` is 57 bytes and `hello_web_https` 239 bytes smaller
              on kvm-x86_64 than with the hooks (`footprint.py diff --symbols --base
              main`), and with the one report call left deleted by hand both are equal
              symbol for symbol (zero cost without the log); `hello_web_https_footprint`
              and `hello_web_mdns_footprint` forbid `events_reports`.
      - [x] The adversarial review of `log` and `log-linux` (new-library skill):
        `plan/reviews/2026-12-15-log.md`, repros in its `.patch`.
        - [x] LOG-1: the Linux web host does not ignore SIGPIPE, so `hello_web 2>&1 |
              head` kills the server at its next log line (`fd_out`'s EPIPE is never
              reached); ignore it at start, with a `hello_web_linux` case. Landed: both
              Linux hosts' `install_signals` ignore SIGPIPE; `hello_web_linux` step 11
              (stderr's reader closed: requests answered, SIGTERM exits 0).
        - [x] LOG-2: a stderr nobody reads stops the Linux web server (1,631 requests,
              then none): the drain's blocking `write(2)` runs on the server's only
              executor. A console that never blocks the core (an awaited io_uring write,
              or a non-blocking descriptor that drops), and the "the drain, not the call
              site, waits" lines corrected. Landed: `fd_out::never_blocking` (a
              non-blocking description of its own from `/proc/self/fd`; `send` with
              `MSG_DONTWAIT` on a socket), dropped lines counted and noted before the next
              line written; the Linux host's log uses it; `hello_web_linux` step 10 (a
              one-page pipe nobody reads: 300 requests answered, then the notice).
        - [x] LOG-3: the images' serial console polls the UART per byte, about 9 ms a
              line and 70 ms a drain batch at 115,200 baud on hardware: state it in the
              hazards now; an interrupt-driven transmit or a byte budget per resumption
              before phase 15. Landed: `log::paced_console`, a sending sink that writes
              what the UART's FIFO takes (`write_some` on COM1's 16550 and the PL011) and
              suspends a FIFO drain time while it is full; a line the UART does not take
              for `stall_drains` drain times, or that a print ends, is cut, counted and
              noted. No interrupt-driven transmit: x86-64 has no I/O APIC driver, and a
              THRE interrupt would come at the paced timer's rate. `log_paced_test`;
              `hello_web_serial_stall_qemu` (a stopped serial reader: requests answered
              as fast as with it running; the polled console answered nothing for 20 s).
              Cost to hello_web: kvm-x86_64 .text +3,488, .rodata +640; qemu-aarch64
              .text +4,676, .rodata +592 (the lead, against the merge's first parent);
              hello_minimal +16 and +12 bytes.
        - [x] LOG-4: `fd_out` drops the rest of a piece, not of the line, so a line can
              lose its middle and its SGR reset. Landed: the rest of the line is
              dropped, and a line cut after some of it went out still ends (a colour
              reset first on a terminal).
        - [x] LOG-5: escaping writes `\` as is, so a peer's literal `\x1b` reads like an
              escaped control: escape the backslash (`\x5c`).
        - [x] LOG-6: drops at the end of a burst, with no later record from that core,
              are never written to the log. Landed: each record stamps its ring's drop
              total; the drain reports unreported drops once every ring is empty.
        - [x] LOG-7: cases for four surviving mutants (`2026-12-15-log-mutations.json`):
              the waker taken back when a stopped drain's frame ends (under ASan), a
              reused slot's text area, a sequence cut by the end of the text, an
              instant before 1970 on the console.
      - [x] Their benchmark numbers in the READMEs, taken on a quiet machine (the
        `measure` skill): `log_bench`, `log_linux_bench` and `text_grid_bench` under the
        lock at load 0.92 to 1.06 (2026-12-16).
      - [x] Decision 0108 item 31's `hello_minimal_footprint_no_log` gate, once an image
        selects the log (and `_no_display` for the screen).
    - [x] The display sink (ticked by the lead, 2026-12-24: every sub-item is done or
      closed):
      - On the UEFI hosts: the Graphics Output Protocol's linear framebuffer, kept
        after ExitBootServices, in the mode the firmware chose. That is the QEMU
        window's size: q35's VGA, `xres`/`yres` as given, and `ramfb` or
        virtio-gpu's GOP on AArch64's `virt`. If no GOP exists, the console sink
        alone is used, with no error.
      - [x] A bitmap font made in-tree: generated by a script from a source we own,
        covering ASCII and the box and arrow characters the log uses. The record
        names its size and license origin. Landed (decision 0108 item 27): vtr-8x16,
        117 original glyphs in `libraries/media/text-grid/font/vtr-8x16.txt`;
        `tools/font/gen_font.py` validates it and writes
        `libraries/media/text-grid/include/vtr/text_grid/font_8x16.hpp` (`--check` in
        `ci.sh deps`, `--preview`); `tools/tests/test_gen_font.py` (22 tests),
        `tools/tests/gen_font_mutations.json` (25, all killed).
        - [x] `±` and `×` for the log's NTP offsets and sizes: drawn (U+00B1, U+00D7),
              checked in the preview at scale 4.
        - [x] Any other symbol the event log's formats print: the host's formats print
              `→` (U+2192, in the font) and ASCII otherwise (durations as `us`).
      - [x] The GOP framebuffer (decision 0108 item 28): `hal/uefi`'s gop.hpp finds it
        before ExitBootServices in the firmware's mode; `platform::display()` on both
        UEFI platforms maps it write-combining (x86 PAT entry 4) or Normal
        Non-cacheable (AArch64), behind the opt-in `vtr::platform-display` (an image
        without it is unchanged: `display_footprint_absent`,
        `a64_display_footprint_absent`). No GOP, or a Blt-only one, is no display and
        no error. On QEMU: q35 VGA at 1024x768 and 1280x800 (OVMF honours
        `xres`/`yres`), AArch64 `virt` with `ramfb` (AAVMF gives 800x600; its
        virtio-gpu GOP is PixelBltOnly), each screendump equal pixel for pixel to
        `tools/test-runner/screen_text.py`'s rendering of the serial log
        (`display_*_qemu`, `a64_display_*_qemu`). `uefi_gop_test`, `uefi_gop_fuzz`,
        `hal/uefi/tests/mutations.json`.
      - [x] A text grid of the framebuffer's columns and rows, each row colored by
        level and category, with a status line: `libraries/media/text-grid`
        (decision 0108 item 26). The record decides the scroll, and differs from this
        item's "moving pixel rows": a ring of cell rows in RAM, repainted write-only,
        dirty rows only, never reading the framebuffer. Colours are per cell.
        `text_grid_test`, `text_grid_pixels_test` (against an independent reference
        renderer), `text_grid_render_fuzz`, `tests/mutations.json` (42, all killed),
        `text_grid_bench`.
        - [x] The status line's contents (address, uptime, request count, last NTP
              sync) and the colours of each level and category: the sink adapter's,
              with the `log` library. `web_host::format_status` and the console's
              colours (`log::level_color`, each category's `color`), drawn as the
              console's line (`text_grid_log_test`).
          - [x] The last NTP sync: the line gives the last adjustment's age, offset,
                stratum and server ("synced 12 s ago from 10.0.0.10": the system peer
                last selected), "ntp not synchronized" before the first, and a kiss
                ("kiss DENY from 10.0.0.10") while not synchronized or for
                `status_kiss_shown` after it came; the server and the kiss only where the
                grid's columns hold them, never cut. Kept only by a host with `web::ntp`
                (`host_events`' Rtc). `hello_web_twin` (three new cases and the status
                case), `hello_web_events_twin` (the kiss's timing on a set clock),
                `hello_web_qemu`'s screendump (the server required on q35's VGA),
                `examples/hello-web/tests/mutations.json`.
        - [x] The display sink adapter over `log`'s sink concept, painting at most
              once per 50 ms (item 26): `text_grid::log_sink` and its `paint` task,
              the status refreshed every second (`text_grid_log_test`, 11 cases;
              `tests/mutations.json`, 13 killed and one that survives).
        - [x] Adversarial review of `text-grid` and the GOP path:
              `plan/reviews/2026-12-15-text-grid.md`.
          - [x] TG-1: a scroll repaints every pixel in one synchronous `paint()` on the
                network's core (1.2 ms at 800x600, 1.9 ms at 1024x768, 5.2 ms at
                1920x1080, 10.7 ms at 3840x2160, once per 50 ms while the log scrolls):
                bound the rows a pass paints and yield between passes, with a test that
                bounds one step. Landed: `grid::paint_pass` draws at most
                `paint_pass_pixels` (2^17; one row when a row is more), the first paint's
                background too; the paint task yields after each pass. Measured with the
                review's probe (load 7): the longest pass 0.21, 0.22, 0.22, 0.10 and
                0.18 ms at 800x600, 1024x768, 1920x1080, 2560x1440 s2 and 3840x2160 s3,
                where the whole repaint is 0.75 to 6.8 ms.
            - [x] The text-grid README's Benchmarks record maximum observed individual
                  passes at five framebuffer sizes, taken under the measurement lock
                  at load 0.24 (2026-12-18, `text_grid_bench --paint-passes`): scroll
                  maxima 185.123, 261.694, 255.459, 115.515 and 184.138 us at 800x600,
                  1024x768, 1920x1080, 2560x1440 and 3840x2160 respectively; initial
                  painting sampled separately. Ordinary RAM, clock overhead included;
                  observed maxima over twenty scroll repaints, not upper bounds.
          - [x] TG-2: no host calls `set_utc_offset` on the console or the display
                sink, so lines show uptime after NTP has set the clock: call it on the
                first adjustment, or drop the promise from `log_sink.hpp` and
                `console.hpp`. Landed: the NTP service reports the clock's UTC after
                each adjustment (`ntp_wall_time`), the event log sets every sink's
                offset (console, display), and the status line shows `HH:MM:SS UTC` in
                place of the uptime; checked by the twin, `hello_web_linux` and
                `hello_web_qemu`'s screen.
          - [x] TG-3: AArch64's framebuffer mapping cleans and invalidates the lines
                the firmware wrote through write-back: `aarch64::map_write_combining`
                runs `clean_invalidate_dcache` (`DC CIVAC`, then DSB SY) over the range
                after mapping it Normal Non-cacheable, before the first paint; the
                assumption is recorded in the `hal/aarch64` and `aarch64-uefi` READMEs.
            - [x] Unverified on hardware (phase 15): TCG models no caches, so no QEMU
                  test sees the difference (the call's mutant survives
                  `a64_display_*_qemu` and `hello_web_qemu`). Closed without the
                  change (the lead, 2026-12-24): the assumption is recorded in
                  `hal/aarch64/README.md` (lines 80 to 83), whose hardware list the
                  bring-up phase walks; no QEMU test can check it. The alternative was
                  keeping an item open that no work before phase 15 can close.
          - [x] TG-4: `display()` maps and `reserve_framebuffer` reserves the firmware's
                FrameBufferSize, not the span the view draws (a whole-BAR size wastes
                page tables or leaves no display, and `base + size` can wrap): map and
                reserve the span. Landed: `read_mode` sets `size` to the span, which
                both use.
          - [x] TG-5: a GOP handle with a null Mode reports `no_gop`, not `no_mode` as
                `gop.hpp`'s enum says: fix the code or the comment, and `uefi_gop_test`.
          - [x] TG-6: cases for five surviving mutants: storage not blank before the
                constructor, a status line set after a log row before one paint, the
                glyph search's bound (under ASan, or an `expect: survives` entry), a
                ninth GOP handle. The glyph bound is an expected survivor (only ASan
                sees the read).
          - [x] TG-7: `text_grid_render_fuzz` never reaches a scale of 2 or more: let a
                seed byte choose the scale. Landed: a bit of the fourth byte picks scale
                2 (a 2560 by 1440 view and up), seed `scale_two`.
        - [x] `text_grid_bench`'s numbers in the README retaken on a quiet machine
              under the `measure` skill: load 0.92 to 1.06 (2026-12-16), within 2% of
              the first ones.
      - [x] A fixed palette that reads in every pixel format GOP offers (RGB, BGR, a
        bit mask up to 8 bits a channel, 1 to 4 bytes a pixel): `text_grid::palette`.
      - Its library home is decided by the record: the framebuffer access is `hal/`,
        the text grid and font portable. Decision 0108 places them: the
        `log` library in libraries/core/log, the grid and font in
        libraries/media/text-grid, and the framebuffer in `hal/uefi`'s gop.hpp (items
        20, 26 and 28).
    - [x] `ntp::full_client` gains an `on_event` callback for association events,
      shaped as `on_adjust` (decision 0108, item 24: the one library
      change the log needs). `run(on_adjust, on_event, ctx, stop)` with
      `association_event`; the web hosts count them in `ntp_events` (into the log:
      the event log's open sub-item above).
    - [x] hello-web logs through it: the console and display sinks on the images,
      the colored console on Linux, and a recording sink in the twin. hello.cpp
      gains at most a line (a sink is the host's choice, an argument to `web::run`
      or the host's default). `web::run<api>(store{}, web::error_page{},
      web::event_log{})` and its include: the call wraps at 100 columns, so hello.cpp
      grew 3 lines (43 to 46). `vtr_app(... EVENT_LOG DISPLAY)`;
      `hello_web_footprint_event_log` requires the log, `hello_web_https_footprint`
      and `hello_web_mdns_footprint` forbid it. kvm-x86_64 `hello_web`: +68,098
      bytes of symbols (`footprint.py diff --symbols --base main`), 12.9 KB of it the
      set's static object (the logger's ring), the rest the log, console, grid, font
      and sink code.
    - Tests:
      - unit tests of the grid: scrolling, wrapping, colors and pixel formats,
        checked against images rendered from expected text;
      - `hello_web_qemu` at two display sizes (`-device VGA,xres=...,yres=...` and
        AArch64's `ramfb`): it boots, serves requests, takes a QMP `screendump`, and
        checks the grid's dimensions and that each event's colored line is there,
        matched against the same rendering of the serial log's text. Landed on q35's
        `VGA,xres=1280,yres=800` and `ramfb` (800x600): the screendump (through the
        monitor's `screendump`) equals pixel for pixel `screen_text.py --console`'s
        rendering of the console's coloured log lines, the status line read back from
        the pixels and matched; `--save-screen`. The display mirrors the console's
        line, so the serial log is the replay, with no `screen:` echo;
      - the Linux process's stderr: colored on a terminal, plain otherwise. Landed in
        `hello_web_linux`: plain on a pipe, coloured on a pty, plain with `NO_COLOR`.
  - [ ] (e) IPv6 and mDNS in hello-web itself (the owner, 2026-12-14).
    - IPv6: the UEFI hosts run dual-stack. That means SLAAC with DHCPv6 for the DNS
      server (`dhcp6`), HTTP, HTTPS and HTTP/3 listening on both families, the
      resolver asking AAAA as well as A, and NTP over either family. The Linux host
      listens on both families (11b's IPv6 hosted sockets). The web host README's
      "IPv6: none is wired by a host for a route table" goes away. Tests: the twin on a
      v6-only and a dual-stack `sim_network`, and `hello_web_qemu` with the netns
      lab's router advertisements and dnsmasq's DHCPv6, curl `-6` to the leased
      address.
    - mDNS: `web::mdns("vtr")` in hello.cpp, answering for `vtr.local` with A and AAAA
      records and advertising `_http._tcp` and `_https._tcp`. The self-signed
      certificate names `vtr.local` ((c)).
    - [x] hello.cpp passes `web::mdns("vtr")` and `web::ipv6{}` (44 lines): vtr.local's
          A and AAAA records on both groups (the responder probes and announces again
          when the SLAAC address arrives), `_http._tcp`; the ready line is the mDNS one.
          `hello_web_twin` (AAAA and A on a dual-stack link, AAAA alone on an IPv6-only
          one), `hello_web_qemu` (`--mdns vtr --ipv6`: the address found as vtr.local,
          its AAAA records over IPv4 and IPv6 holding the SLAAC address, A the lease).
          The Linux host prints a notice for each (`hello_web_linux` checks them).
      - [x] The self-signed leaf ((c)) names the IPv6 addresses: `self_signed::issue`
            takes the usable IPv6 ones after the IPv4 one (`max_addresses` in all), and
            with `web::ipv6` the UEFI and simulated HTTPS parts reissue on each change
            (`ipv6_changed`). `hello_web_https_twin` ("a self-signed leaf names IPv6
            addresses").
        - [x] Tested end to end since (f): hello.cpp passes both; the twin's reissue for
              the SLAAC address on the same key, `hello_web_qemu`'s reissue line and curl
              pinned over IPv6, `_https._tcp` advertised in the twin and on QEMU.
      - [x] The Linux host's mDNS part (decision 0108 item 30; the "From phase 12d" item):
            `linux/.../host_mdns.hpp`, dual-stack with `web::ipv6` (AAAA from
            /proc/net/if_inet6, tentative and DAD-failed addresses left out, joined to
            ff02::fb too). `hello_web_mdns_linux` (A and AAAA, avahi-resolve and
            avahi-browse, the leaf served once vtr.local is served naming it, a moved
            address announced).
        - [x] The leaf's first issue naming vtr.local is proven: the name watch
              (`secure_server::named`) reissues, and prints a fingerprint again, only for a
              name the leaf does not cover, so `hello_web_mdns_linux` checks that the one
              fingerprint printed all run is the served leaf's (which names vtr.local).
              The mutant that issues the first leaf with no name (`self_signed_identity(
              nullptr)`) is killed now (`examples/hello-web/tests/mutations.json`).
      - [x] (f)'s part: `hello_web_mdns` (mdns/hello_mdns.cpp) is now a subset of
            `hello_web`; delete it with (f), its twin cases and `hello_web_mdns_qemu`
            moved into `hello_web_twin` and `hello_web_qemu`.
      - [x] `/now`'s 503 is seen on QEMU every run: `hello_web_qemu_no_rtc` (kvm-x86_64,
            24.9 s) boots hello_web with QEMU's RTC at 2000-01-01, which the clock refuses
            as implausible, and no DHCP server, so nothing can give the image a time. Once
            vtr.local is served (on its link-local address, before any lease) it requires
            the RTC's "implausible" line, `/now` at the link-local address answering 503
            with Retry-After and no Date, and the 503's warning on the console; then it
            starts dnsmasq and requires the lease and NTP's time. The ready line's timing
            is unchanged. Claude's reading: in `hello_web_qemu` QEMU's RTC seeds the
            clock, so `/now` answers with the RTC's time before NTP's and never 503 there;
            the lead chose this run over making the check optional (2026-12-22).
        - [x] The display's 503 line is checked every run: `hello_web_qemu_no_rtc` now
              boots with the display (`--display`, q35's VGA), and after the 503's console
              line `check_before_lease` takes a screendump once the console is quiet,
              checks it pixel for pixel against the replayed console (the status line
              "vtr  no address  up H:MM:SS  requests N  ntp not synchronized"), and
              requires a log row with the 503 line. kvm-x86_64: `hello_web_qemu_no_rtc`
              24.8 s, `hello_web_qemu` 17.6 s.
        - [x] The guest may ignore a DHCP OFFER that comes around its link-local bind: in
              `hello_web_qemu_no_rtc`'s first runs its DISCOVER was backed off, dnsmasq's
              3 s ping delayed the OFFER, the link-local address bound at 16.3 s, and no
              lease came by the check; `--no-ping` and a 35 s wait made the test pass
              without explaining it. Not investigated (2026-12-23). Claude's reading:
              rerun it without `--no-ping` with a 15 s lease wait until it fails; in
              `libraries/net/dhcp`'s selecting state, check whether the link-local bind
              resets the transaction id or the socket, or drops an OFFER; reproduce it in
              the twin with a server delayed past the claim. Found: the OFFER was taken;
              the REQUEST (ciaddr 0) left from the bound 169.254/16 address (netstack's
              `send_to` uses the interface's address), against RFC 2131 4.1, and the lab's
              namespace (reverse-path filter, no route to 169.254/16) dropped it as a
              martian. With the ping and a 15 s wait, 8 of 20 boots failed, each with
              REQUESTs from 169.254.120.8 in tcpdump, none of the 12 passes. Fixed where
              the source is chosen (the lead's choice, B, over rewriting the frame's
              source, A): netstack's `udp_socket::send_from` (`src/stack_udp_from.cpp`,
              the interface's address or 0.0.0.0 to the limited broadcast), and dhcp's
              `unspecified_source` sends each ciaddr-0 message from 0.0.0.0 on a
              `broadcast_host` (on every host now: below); renewals keep the lease's
              source. Tests: netstack_ipv4_test's send_from case, dhcp_test's
              `tests/dhcp_link_local_test.cpp` (OFFER 2 s late, address bound after the
              first DISCOVER, a server's host dropping other sources), 8 new mutations
              killed. `hello_web_qemu_no_rtc` now starts dnsmasq with its ping
              (`Lab.start_dnsmasq(ping=True)`) and waits 15 s for the lease
              (`LEASE_AFTER_DHCP_S`): 12 of 12 boots passed in a row (26.9 to 28.2 s).
              Footprint: hello_minimal .text -16 on kvm-x86_64, +0 on qemu-aarch64;
              hello_web +2016 and +2048 (superseded: won back, below).
          - [x] hello_web's +2016 (kvm-x86_64) and +2048 (qemu-aarch64) for one source
                address are won back: `send_to` and `send_from` share one out-of-line
                body that takes the source (`udp_socket::send_as`, `src/stack_udp.cpp`),
                `send_to` passing the interface's address; the always_inline copy and
                `detail/stack_udp_send.hpp` are gone. Against main at 62739803c
                (`footprint.py diff --symbols`): hello_web .text -1456 on kvm-x86_64
                (`send_from` 1403 to 125 bytes, `send_to` 1688 to 34, `send_as` 1678,
                `udp::finish` 199 now inlined into it) and -2048 on qemu-aarch64.
                hello_minimal, which now links `send_from` for DHCP's source (below):
                .text +512 on kvm-x86_64 (symbols +457: `send_as` +1678 against `send_to`
                -1654, `send_from` +125, dhcp's `send_operation` +189, `client::run`
                +105, `client::send` +11) and +0 on qemu-aarch64 (symbols +340).
          - [x] The other IPv4 labs keep `--no-ping`: closed without the change (the
                lead, 2026-12-24). Every host's client now sends its ciaddr-0 messages
                from 0.0.0.0 (below), so the race is gone from the product, and
                `hello_web_qemu_no_rtc` runs the ping where the link-local bind can come
                first; the ping would add 3 s to each other boot and test the race nowhere
                more. The alternative was the ping in every lab.
          - [x] `hello_web_qemu_no_rtc` starts dnsmasq at a fixed point: a packet socket
                on tap0 (`tests/dhcp_watch.py`) sees the client's DISCOVERs, and once the
                image has bound its 169.254/16 address (its console line), dnsmasq starts
                2 s before the earliest moment the next DISCOVER may leave (RFC 2131 4.1's
                4 s doubled, +/- 1 s), which is the fourth. The lease's bound,
                `LEASE_AFTER_DHCP_S`, is 18 s from dnsmasq's start, down from 30. The ping
                race stays and is now there every run: tap0 shows the OFFER 3.0 s after
                its DISCOVER (dnsmasq's ping, which never crosses tap0: no host answers
                its ARP) and the 169.254/16 address announced 14.4 s before the OFFER;
                each REQUEST from 0.0.0.0, which the test now requires. Claude's decision:
                waiting for the bind keeps the race in every run; it costs the test 16 s
                (DISCOVER 3 comes before the bind), 44 s instead of 27; the alternative,
                the next DISCOVER after the checks, left the race out (a run showed no
                169.254/16 address before the OFFER). 5 of 5 passed (44.0 / 46.9 / 50.4 s,
                under its 60 s limit with load up to 10.8). Cases: test_hello_lab's
                DhcpWatchTest and StartBeforeDiscoverTest; a dhcp mutant sending the
                REQUEST from the bound address, with `hello_web_qemu_no_rtc` as its
                oracle.
            - [x] Closed without the change (the lead, 2026-12-27): the test keeps the
                  shipped link-local timing, since a lab-only delay would test a timing
                  no image ships; 44 to 50 s is under the minute. The alternative was a
                  web-host field for the lab build. The finding: the test takes 44 to 50 s
                  against its 60 s limit. Claude's reading (the
                  worker's self-review): a shorter `link_local::after` in this image's
                  lab build would bind before the third DISCOVER and bring it to about
                  30 s with the race kept; it changes web-host's defaults, which the
                  batch could not touch.
          - [x] netstack: `udp_socket::send_from` is folded into `src/stack_udp.cpp`
                (`src/stack_udp_from.cpp` is gone, its 4 mutation entries moved); the
                linker drops an uncalled `send_from` all the same.
          - [x] Every host's client sends its ciaddr-0 messages from 0.0.0.0 (RFC 2131
                4.1), not only a `broadcast_host`'s: INIT-REBOOT's REQUEST after a link
                returns on console_dhcp_host (hello_minimal) left from the address it
                held. dhcp's `unspecified_source` is now a concept of the socket alone.
                Test: `tests/dhcp_link_local_test.cpp` ("on a host that is not a
                broadcast host, INIT-REBOOT's REQUEST after the link returns leaves from
                0.0.0.0"), its mutation in `libraries/net/dhcp/tests/mutations.json`;
                `research/protocols/compliance/rfc2131.md` row 32.
                - [ ] The client's frames grow with it for a host that is not a
                      `broadcast_host`: `dhcp_cost`'s peak is 1696 bytes with Clang
                      (1616 before, +80), 2328 with GCC as before. Not looked into: the
                      send's awaiter is one type either way.
        - [x] The event-log GIF at the head of the showcase is retaken with the full
              address set: vtr.local's "advertises" lines name each address (the lease's
              IPv4 address, "1 of 2, added", and the link-local IPv6 one, "2 of 2"), and
              the traffic has HTTP/3 GETs over QUIC beside HTTP/1.1 and HTTP/2
              (`screenshots.py`'s `Http3`, through `h3_fetch` and aioquic; the tool
              refuses before booting when no aioquic Python is found). Taken in the lead's
              quiet window under the measurement lock, the 1-minute load 0.07 at the start
              and 4.53 at the end, with the other screenshots (the dashboard counts the
              same traffic). Eight new entries killed in
              `tools/tests/screenshots_mutations.json`; the showcase's caption and the
              README teaser's alt text name the three protocols and the time source.
    - [ ] The option `web::ipv6{}`: SLAAC and `dhcp6` on the UEFI hosts, every listener
      one per family, the resolver asking AAAA; on Linux, listeners per family over
      11b's IPv6 hosted sockets (decision 0108, item 29).
      - [x] UEFI and simulated hosts: `web::ipv6` (`ipv6_option.hpp`, its `needs` sizing
            the stack's address table), `native_ipv6` (the stateless DHCPv6 client in the
            RA's mode, the usable addresses and DHCPv6's DNS servers read once a second:
            the stack has no address-change hook), an RFC 7217 secret from entropy, the
            HTTP and HTTPS listeners dual-stack, the NTP part's resolver over a dual-stack
            socket asking the lease's server (mapped) and DHCPv6's (`listed_resolver`),
            AAAA before A, the first lookup waiting for a server; the event log's `IPv6
            address` and `DHCPv6 DNS server` lines, no data logged as info, the status
            line's IPv6 address without IPv4, the UEFI console's address line.
            `hello_web_twin` (`twin_ipv6.cpp`, 11 cases: dual-stack and IPv6-only, an address after vtr.local is served, no
            DHCPv6 server, three seeds of link faults), `hello_web_qemu` on kvm-x86_64 and
            qemu-aarch64 (dnsmasq's RAs and stateless DHCPv6, chronyd on both families:
            curl -6 to the SLAAC address, `/ntp`'s source over IPv6),
            `hello_web_footprint_mdns_ipv6` and `_no_ipv6`, `hello_web_mdns_footprint`
            and `hello_web_https_footprint` forbidding IPv6.
      - [x] Decision 0108 item 14 words the listeners as "IPv6-only sockets beside IPv4
            ones"; the native stack's `tcp6_listen` takes a port from both families
            (IPv4 clients seen mapped), so each port has one dual-stack listener, which
            serves both with one connection budget. The owner accepted the single socket
            (2026-12-15); 0108 is amended.
      - [x] The Linux host: listeners per family need 11b's IPv6 hosted sockets. With
            `web::ipv6` each port's listener is one dual-stack `uring::tcp6_listener`
            on the unspecified address (item 14 as amended), the self-signed leaf names
            ::1 too, and the host prints the `[::1]` serving lines; `hello_web_linux`
            (`--ipv6`) GETs the routes over ::1 on HTTP and HTTPS (the certificate
            verified for ::1), mutations in hello-web's `tests/mutations.json`.
        - [x] A lab run over a routed IPv6 address: `hello_web_linux_routed6`
              (`tests/hello_routed6_test.py`, 10 to 13 s), not `tools/netns/m1_lab.py`
              (which still disables IPv6 and runs the web-app builds): hello_web in a
              namespace of its own behind a router namespace whose RAs give it a SLAAC
              address and a default route; GET / to that address, and NTP over IPv6
              through the router (resolv.conf naming an IPv6 server alone, pool.ntp.org
              an AAAA record on another prefix).
        - [x] The Linux host's NTP and fetches over IPv6 with `web::ipv6` (decision 0108
              item 33, proposed): every resolv.conf server in order, IPv4 ones mapped
              (`dns::parse_resolv_conf` into IPv6 addresses), the NTP part's sockets and
              resolver dual-stack (`uring::udp6_socket_source`); the fetcher dual-stack on
              every Linux run, asking AAAA only with `web::ipv6` (`fetch_resolver`), its
              `dns::connector` over `uring::tcp6_stream_source` asking AAAA then A and
              trying the addresses interleaved, IPv6 first (RFC 8305 4), an IPv4
              connector unchanged. `dns_connect_dual_test` (11 cases),
              `dns_resolv_conf_test`, `uring_ipv6_test`'s source contracts,
              `hello_web_linux_routed6`, `hello_web_events_linux` (IPv4 though the name
              has AAAA) and `hello_web_events6_linux` (`HELLO_EVENTS_IPV6`: IPv6, then the
              A record's address when IPv6 refuses); mutations in dns's, uring's and
              hello-web's `tests/mutations.json`.
        - [x] RFC 8305's racing (Happy Eyeballs v2) in the dual-stack `dns::connector`:
              its decisions in a sans-I/O class, `dns::happy_eyeballs`
              (`happy_eyeballs.hpp`, the time passed in), driven by the connect, whose
              lookups and attempts are child coroutines (`detail/race.hpp`) it starts and
              does not await, sleeping on the timer service until one ends (no executor
              needed). Both queries in flight together, AAAA first; a 50 ms Resolution
              Delay for AAAA after a positive A answer; the addresses sorted by RFC 6724
              6's rules 6, 8 and 10 and the families interleaved, a late answer merged
              into those not yet tried with the other family next; attempts started a
              Connection Attempt Delay apart while one is in flight (250 ms,
              `happy_eyeballs_config`, refused outside 100 ms to 2 s), 10 ms after the
              last once none is; the first connection wins, every other attempt and a
              lookup still asked are canceled and the connect returns once each has
              ended, a loser that connected closed; a child's exception ends the race and
              is rethrown after. Frames from a new `Frames` parameter (the default pool),
              counted in a test; the IPv4 connector unchanged (its constructor, fields
              and body; `dns_connect_test` and `web_fetch_test` pass as before).
              `dns_happy_eyeballs_test` (15 cases), `dns_connect_dual_test` (23 cases:
              timed lookups and simulated connections, each step at its simulated time),
              46 mutation entries in dns's `tests/mutations.json`, all killed;
              `research/protocols/compliance/rfc8305.md`. hello_web links no
              `dns::connector` (nm: Linux, kvm-x86_64 and qemu-aarch64), so +0 there;
              against main on linux-clang, `dns_connect_test` (the IPv4 connector) is +0
              and `hello_web_events6` (the dual one, in its fetcher) +4,880 bytes of
              .text, within the 4 to 6 KB estimate.
          - [x] `platforms/web-host/README.md`'s Linux fetcher paragraph says the connector
                races the addresses (RFC 8305).
      - [x] With `web::ipv6` the fetcher on the UEFI and simulated hosts asks AAAA too: a
            handler names `web::fetcher6`, whose resolver is a `listed_resolver` over
            dual-stack UDP (the lease's DNS server mapped, then DHCPv6's) and whose
            `dns::connector` runs over dual-stack TCP; `web_host::fetcher_of_set` refuses
            `web::fetcher6` without `web::ipv6` and `web::fetcher` with it, by
            `static_assert`. On Linux the two names are one type (above;
            `hello_web_events6_linux` fetches through `web::fetcher6` there). Claude's
            reading: the lead chose (B) over a run-time flag (A, +4,880 B .text on every
            fetching image) and leaving it open (C). `hello_web_events6` (events_app.cpp
            with `web::ipv6`) now builds for every host; `hello_web_events6_twin` (4
            cases: AAAA asked and fetched over IPv6 from the SLAAC address, A alone over
            IPv4, the lease's server alone at its mapped address, DHCPv6's server on an
            IPv6-only segment); `hello_web_fetcher6_refused` for the two refusals.
            Footprint: hello_web_events (no `web::ipv6`) +0 on kvm-x86_64 and linux-gcc.
        - [x] The UEFI host's `fetcher6_for` runs on QEMU: `hello_web_events6_qemu`
              (`tests/events_qemu_test.py --ipv6`, kvm-x86_64, 7.3 to 8.2 s over six runs),
              an IPv6 lab whose lease names no DNS server (no option 6 sent), RAs and
              stateless DHCPv6 naming the host's address: `upstream.test` asked (AAAA)
              from the SLAAC address at DHCPv6's server and fetched over IPv6 from it
              with IPv4 refused, then over IPv4 from the lease with IPv6 refused. Each
              phase refuses the other family: RFC 6724's default policy ranks IPv4 above
              a unique local address, so with both open Happy Eyeballs' winner followed
              the answers' order (one run in three went IPv4). Its mutation (the UEFI
              host's `fetch6_servers` dropping DHCPv6's servers) killed there.
          - [x] On qemu-aarch64 too: `hello_web_events6_qemu` is registered for both
                architectures; 5 of 5 passed there (14.2 / 16.1 / 20.5 s, after a first
                pass of 13.4 s). Its mutation entry is proven on kvm-x86_64 only.
      - [x] Tested on QEMU: DHCPv6's DNS server used alone on UEFI,
            `hello_web_qemu_dns6` (kvm-x86_64, 13 s): the lease names no DNS server
            (dnsmasq sends no option 6), the routes, then `/now` NTP's time from the IPv6
            source found through DHCPv6's server; its mutation (DHCPv6's servers dropped
            from the NTP part's list) killed there, where `hello_web_qemu` lets it
            survive.
      - [x] HTTP/3 over both families, as decision 0108 items 14 and 29 have it (one
            dual-stack socket under `web::ipv6`, which `host_h3.hpp` binds), tested over
            IPv6. Claude's reading: this replaced "HTTP/3 listeners per family", an
            agent's wording against the accepted decision. `hello_web_h3_twin` (10 cases):
            with a router's advertisement, HTTP/3 at the SLAAC address then at the IPv4
            one on the same socket (two connections, three answers), and Alt-Svc on IPv6
            TCP connections to ports 80 and 443, then HTTP/3 there. `hello_web_qemu`
            (kvm-x86_64, 20.6 s): aioquic reaches the guest's SLAAC address (5 pages on
            one connection, as at the leased one), and Alt-Svc over IPv6 TCP equals
            IPv4's on both ports. No HTTP/3 code is IPv6's alone (the socket gives each
            peer as an IPv6 endpoint, IPv4 ones mapped), so the twin's mutant drops the
            stack's native IPv6 UDP delivery; a QEMU mutant there fails earlier checks
            (DHCPv6, NTP over IPv6) first, so none is kept for `hello_web_qemu`.
      - [x] The UEFI lease resolver's report to the event log is tested hosted: the
            resolver moved to the common `lease_resolver.hpp` (over any host), and
            `hello_web_lease_resolver` kills its report mutant, no longer an expected
            survivor. Still no image passes `web::event_log` without `web::ipv6` or
            fetches, so no QEMU test reaches it in an image.
      - [x] Tested on QEMU: the UEFI set's `ipv6_changed` to the responder.
            `hello_web_qemu_dns6_late` (its RAs start only after vtr.local is served,
            when the responder waits with nothing due) now waits for the console's SLAAC
            line, then up to 5 s for the responder's address set marking that address
            added and its probing after (`check_announced_late`). The mutant (the
            `watch.watch(&ipv6_changed, this)` call removed) is no longer an expected
            survivor: killed 10 runs in 10 on kvm-x86_64 (`mutate.py --only 119`, each
            baseline and mutant boot under a minute; the passing run 22.1 s). Claude's
            reading: the test's waits were ordered, not the lab's RA timing, and the code
            under test is unchanged; hello_web_qemu's RA still comes while the responder
            probes, so that run does not see the wiring.
  - [x] (f) One example, everything at once (the owner, 2026-12-14). When (c)'s TLS
    and (e)'s mDNS are both in hello.cpp, the separate `hello_web_https`
    (examples/hello-web/https/) and `hello_web_mdns` (examples/hello-web/mdns/)
    builds are deleted with their sources, and their tests become cases of
    `hello_web_twin` and `hello_web_qemu`. Every part above then lands in that one
    app.
    - Pay-for-use still needs its evidence once the example selects everything. A
      minimal route table (no TLS, mDNS, IPv6, NTP, JSON or log) moves to `web`'s
      tests or `tests/`, not `examples/`. Decision 0108, item 31, makes it
      tests/hello-minimal (plain text, `hello_minimal`), and it moves first, before
      (f); each part adds its `hello_minimal_footprint_no_<part>` gate with the part. It keeps the footprint gates now on
      `hello_web` (`hello_web_footprint_no_tls`, `hello_web_footprint_no_trace`,
      and the rest) and gains one per new part, so each part's absence is still
      proven. hello_web's own gates change to `--require` for what it selects.
    - The root README's "What is in the image" table is measured again on the full
      image, with the minimal one's size beside it.
    - [x] tests/hello-minimal (`minimal.cpp`, `hello_minimal` on the Linux and UEFI
      hosts): hello.cpp's `/` and `/items/{id}` with no option (`/now` needs
      `web::ntp`'s clock). Its gates `hello_minimal_footprint_no_<part>` for `tls`,
      `x509_writer`, `h2`, `mdns`, `ipv6`, `ntp`, `log`, `display`, `trace`,
      `test_services` and `fetch` replace `hello_web_footprint_no_tls`, `_no_h2`,
      `_no_test_services`, `_no_trace`, and on Linux `_no_mdns` and `_no_ipv6` (there
      `hello_web_footprint_mdns_ipv6` forbids both: the Linux host serves neither).
      - [x] `hello_minimal_footprint_no_fetch` passes unchanged on GCC and Clang
        (2026-12-19): unselected concrete fetchers become an empty marker before
        forming the application type and constructor pointer. The former GCC
        constructor aliases shared one 99-byte implementation and ignored that
        pointer; no fetcher object or resolver implementation was linked. Hosted
        minimal/selected-events and x86-64/AArch64 minimal section sizes remain
        identical; both native minimal images serve the greeting and stored item.
        `hello_web_events_twin` checks both type selections and kills the selector
        mutation; it and both selected-fetch Linux host tests pass on GCC/Clang.
        Actual UEFI selected types compile on both compilers; selected native
        fetching remains the separate UEFI-events coverage item above.
    - [x] hello.cpp passes `web::tls_identity{}`, `web::https{}` and `web::h2{}` and
      routes `/cert` to the host's `web::tls_identity_page` (decision 0108 item 32 lists
      `/cert`; a library handler like `web::time_status_page` keeps hello.cpp short).
      hello.cpp is 64 lines, 48 of code.
      - [x] Over "about 60 lines" by four (blank lines between functions and one
        argument per line, the owner's layout): the owner accepted 64 lines
        (2026-12-15).
    - [x] The https/ and mdns/ programs, builds and gates are deleted. Their twins are
      `hello_web_twin`'s `sim/twin_https.cpp` (with IPv6: the leaf reissued on the same
      key for the SLAAC address, HTTPS/1.1 and HTTPS/2 over IPv6) and
      `sim/twin_mdns.cpp` (DNS-SD names `_http._tcp` on 80 and `_https._tcp` on 443);
      `hello_web_linux` runs with `--https`; `hello_web_qemu` on kvm-x86_64 and
      qemu-aarch64 checks DNS-SD by dig, the reissue for the SLAAC address, curl pinned
      over IPv4 and IPv6 on HTTP/1.1 and HTTP/2, and the handshake log lines.
      `hello_web_footprint_https` requires the TLS server, DRBG, issuer, HTTP/2 and
      `/cert` in `hello_web`.
      - [x] The client helpers `sim/twin_https.cpp` and `sim/events_twin_test.cpp` mirrored
        (the reply, the plain GET, the TLS client state, connect, handshake, the GET over
        HTTPS/1.1) are one copy in `sim/tls_client.hpp`, its authenticator and clock each
        test's own; HTTP/2's GET was never mirrored and stays in `twin_https.cpp`.
        `hello_web_twin` and `hello_web_events_twin` on linux-gcc and linux-clang.
      - [ ] Rerun the older entries of examples/hello-web/tests/mutations.json (the NTP,
        event-log and IPv6 ones, about 45) that `mutate.py --spec ... --since main`
        selected only because the twin's sources changed; the fold reran the 34 whose
        test or file it changed. The https credentials and mDNS-rename work adds 60 more
        whose files it changed (56 in hello-web's spec, 52 linux-gcc and 4 kvm-x86_64; 4
        in web-app's, kvm-x86_64), not rerun: `--since main` selected 235 (about 5.3 h).
      - [x] `hello_web_qemu` on kvm-x86_64 passes 20 runs in 20 (it failed 2 in 20, both
        on the `~`-stamped GET /now line): the log's sinks printed a record with the UTC
        offset in force when they printed it, not when it was logged, so a GET /now
        answered with the RTC's time and printed by the UART-paced console after NTP's
        first adjustment showed NTP's time unmarked, and a change between the console's
        print and the display's draw made their lines differ. `log::line_clock` keeps the
        offset, the instant it took over and the one before; every sink's setter takes the
        change's instant (an image bug, fixed in log, text-grid and the web host). Two test
        checks were wrong: the screendump now waits for a console quiet through the whole
        wait (a line just printed was not yet painted), and the ULA's mDNS add is accepted
        counted in a shortened change ("A and 1 more added", when the RA's address came in
        the same look as another) as well as named. A failed run's log holds the whole
        console.
        - [x] `display_out`'s forwarding of the change's instant has a deterministic
          test: `display_out` moved from the UEFI host's `host_log.hpp` to
          `platforms/web-host/common/include/vtr/web_host/display_out.hpp` (hosted, the
          UEFI host names it), and `hello_web_display_out` (two cases, linux) logs a line
          before any time, one under the RTC's time and one under NTP's, each drawn after
          the next change, through `host_events`' `ntp_rtc_time` and `ntp_wall_time` into
          a `marked_log_sink` grid, and reads each row's time (uptime, `~` RTC, NTP).
          Four mutants killed (both setters' instant, the UTC setter's and `write`'s
          calls; hello-web's `tests/mutations.json`); the spec's two QEMU-oracle entries
          on the old lines went, the defensive "survives" one with them (the hosted test
          kills it). hello_web's image unchanged (footprint diff, kvm-x86_64: +0 apart
          from the reverted `owned_room` move).
        - [x] `host_events`' `set_utc_offset_of` and `set_approximate_utc_offset_of`
          (event_log.hpp) refuse to compile a sink whose setter takes the offset alone
          (an `else static_assert`); a sink with no setter is still skipped.
          `hello_web_events_refused_0` to `_2` (compile-only, in
          `examples/hello-web/tests/events_refused.cpp`) check both and the accepted
          forms; the two mutants dropping the asserts are killed (hello-web's
          `tests/mutations.json`). hello_web's image unchanged (footprint diff).
    - [x] The root README shows the new hello.cpp and `vtr_app` call, bullets for
      `web::https{}` and `web::h2{}` and `/cert`, and the table remeasured with TLS,
      Cryptography, X.509 and HTTP/2 rows and `hello_minimal.efi`'s size
      (`tools/readme_image.py measure` reads both images).
  - [x] (g) Screenshots in the README (the owner, 2026-12-14): the root `README.md` and
    `examples/hello-web/README.md` show what the demo looks like, taken from QEMU, not
    drawn:
    - the event log screen working: the QEMU display after boot and a few requests
      (the DHCP lease, DNS, NTP syncs, requests over each HTTP version, a TLS
      handshake), colors and the status line visible. The screenshot run drives a
      readable mix of traffic, not the QEMU test's `/now` poll (today's test screen is
      mostly a column of 503 warnings while NTP syncs). The screenshot shows HTTP/1.1
      and HTTP/2 requests at the same time (the owner, 2026-12-15): clients on both
      versions running together, their log lines interleaved, the HTTP/2 ones several
      requests over one connection (one handshake line, then its requests);
    - the standard exception page: `/fail` and `/fail/plain` as a browser shows them,
      with the exception's type, what() and the trace (with (b)'s async frames and
      (c)'s names in the image once they land).
    - How: a script (in `tools/`, e.g. a screenshot mode of `tools/run.py`) boots the
      image under QEMU, drives the requests, takes the display with QMP `screendump`
      and converts it to PNG; the error page is the page the image serves for
      `GET /fail`, fetched from the booted image and rendered by a real headless
      browser at a set width (this machine has Playwright's headless Chromium in
      `~/.cache/ms-playwright` and `firefox --headless --screenshot`; a dev tool, so
      name it in `tools/README.md`). The root README shows it beside the `fail` and
      `fail_plain` walk-through (the owner, 2026-12-15: "the beautiful error handler
      with stack traces"): the exception's type, its what() escaped, and the stack
      trace with function names, cropped to the page's content. The console is an animated
      GIF (the owner, 2026-12-15): frames taken by QMP `screendump` at a steady interval
      from boot through the traffic (the lease, NTP's step to UTC, HTTP/1.1 and HTTP/2
      requests scrolling in), a pause on the last frame, looping. No GIF tool is
      installed, and the log screen's fixed palette needs no color reduction, so the
      script writes the GIF itself (in Python: the palette as the global color table,
      each frame only the rectangle that changed, LZW), exact to what QEMU drew; under
      about 1 MB, with the frame count and interval chosen to fit; a still PNG of the
      last frame beside it for places that do not animate. The console is captured at a small display (the owner, 2026-12-15: today's
      1280x800 shown at 2x leaves most of the screen empty): pick the resolution and
      font scale so the status line and a screenful of log lines fill the image with
      little empty space (for example 800x480 or 640x400 at scale 1, set through the
      QEMU display's xres/yres), and drive enough traffic to fill it. The root README
      shows the console screenshot beside its walk-through of `web::event_log{}` and the
      error page beside `fail`/`fail_plain`, each captioned. The images live under examples/hello-web/docs/ (sized to keep the
      repository small, a few hundred KB at most), each named and captioned with what
      it shows and the build it came from.
    - Every image goes through the best PNG optimizer available before it is committed
      (the owner, 2026-12-14): the script picks, in order, `oxipng` (`-o max`, Zopfli,
      metadata stripped), then `zopflipng`, then `optipng -o7`, and reports which ran and
      the bytes before and after; with none it refuses rather than commit an unoptimized
      image. Lossless only, so a screenshot shows exactly what QEMU drew; the log
      screen's fixed palette already makes an exact indexed-color PNG, which the script
      writes before optimizing. None is installed on this machine yet: install `oxipng`
      with `cargo install oxipng` (the owner, 2026-12-14; Ubuntu 24.04's apt has none),
      with a decision record for the dev tool (CLAUDE.md, "From scratch"), and say in
      `tools/README.md` how to get it.
    - Retaken when what they show changes: the script is deterministic enough to rerun
      (fixed seeds, a fixed clock source for the twin-driven parts, a set display
      size), and a check flags a screenshot older than the code it shows only if that
      is cheap; otherwise the README says when and from what commit it was taken.
    - Depends on (d)'s display sink and on the error page's (b)/(c) for the final shots;
      a first set may land earlier and be retaken.
    - Landed: `tools/screenshots/screenshots.py` (gif.py, png.py, h2.py; decision 0111)
      wrote `examples/hello-web/docs/` (event-log.gif and its last frame as a PNG, the
      two error pages), captioned with their build in `docs/README.md`; both READMEs show
      them. The run is not fully deterministic (QEMU's timing, the lease's delay, the
      RTC's error picks a step or a slew: a slew boots again); `docs/README.md` names the
      commit instead of a staleness check.
    - [x] Retake both the event log and the error pages once (b)'s async frames and
      (c)'s names are in the image (today the trace is addresses): rerun the script and
      commit its output. Run it outside 16:00 to 17:00 PST (around midnight UTC), so the
      screen's UTC clock does not read as a reset (the first set shows 00:00:45 UTC).
      Capture on an unloaded machine (the owner, 2026-12-15: the GIF's request times
      read 900 to 10,000 ns under the workers' builds; quiet, they are faster and steadier):
      `screenshots.py` takes the measurement lock (`tools/perf/lock.py`) and waits for a
      quiet machine, and `docs/README.md` records the load beside the build; the
      committed set is taken by the lead with no build-heavy worker running.
      The error pages were out of the READMEs until (b)'s hello-web sub-item (the owner,
      2026-12-15: "isn't really impressive yet without the demangling and async stack
      traces"); they are back in both, beside the `fail` and `fail_plain` walk-through,
      at their paths in `examples/hello-web/docs/`, and the retake replaces those files.
      Retaken once (c) landed: the event log is current, and the pages in `docs/` name
      their frames and show the image line, but have no awaited frames yet.
      - [x] `screenshots.py` takes the measurement lock after its build (`--max-load`
        1.0, `--wait` 60 s, then exit 75) and runs itself again inside it;
        `docs/README.md` records the 1-minute load at the start and the end, and
        `--unlocked` takes a draft captioned as one (`tools/tests/test_screenshots.py`).
      - [x] Retaken by the lead under the lock at load 0.95 (build 86b8c32f): the mDNS
        reason line, the peers on every request line, and `/fail`'s frames #10 to #17
        marked "(awaited)".
      - [x] Investigated and repaired the event-log GIF's delay before HTTP activity (the owner,
        2026-12-18): the reported roughly 50-second wait came from the capture
        driver withholding HTTP until live ensemble refinement. HTTP now starts
        after basic readiness and the first clock adjustment; genuine refinement
        remains visible later. The capture records real request/response timing
        separately from playback and restores the earlier first-HTTP timing.
        - The encoded GIF first shows HTTP at 18.78 s in `f51c6186` (99 frames,
          24.75 s total), versus 3.48 s in `ba9bc9ab` (36 frames, 9.34 s total)
          and 3.54 s in `aee85452` (37 frames, 9.77 s total). Decoded font pixels
          identify the first request. The current log has ensemble acquisition at
          15:39:02.505, refinement at 15:40:06.562 and HTTP at 15:40:06.683:
          the capture driver withheld traffic until refinement, about 64 s later.
          Browser playback was not measured; the owner's approximate 50 s remains
          their observation, separate from these encoded timings.
        - [x] Retaken once under the lock, load 0.64 at start and 5.22 after encoding
          and optimization. First HTTP is at 3.55 s encoded (97 frames, 23.43 s
          total, 366,873 bytes), with genuine later refinement retained. Real
          boot-to-first-request is 15.628150 s, first response 15.630461 s and
          ensemble readiness 79.626610 s (`docs/capture-timing.json`). All four real
          peers answered six requests each; the live dashboard's panels filled.
          Ordinary HTTP now precedes refinement by about 64 s; background convergence
          retains 4x playback and driven HTTP 2x. First-HTTP and final frames and
          the filled dashboard were inspected; browser playback remains unmeasured.
  - [x] (h) The showcase is its own document (the owner, 2026-12-15), the first of
    several ("this is just the first showcase"): a root directory showcases/ with one
    document per showcase (showcases/hello-web.md the full hello-web walk-through) and a
    README indexing them (title, one line, the teaser image); the root README keeps a
    teaser of hello-web and links to the index. The directory goes into `CLAUDE.md`'s
    map and `ARCHITECTURE.md` if it lists the top level.
    - [x] The root README's teaser: the event-log GIF, a short excerpt of hello.cpp (the
      options and a route or two; every line of it a line of hello.cpp, in order, checked
      by `tools/readme_image.py sources`), a very brief and plain statement that it runs
      with no OS and that everything in it is the project's own code (network stack, TLS,
      HTTP/1.1 and HTTP/2, DHCP, mDNS, NTP, drivers, runtime), the image's size in one
      line, and a link to the showcase. What the README has today about hello-web beyond
      that moves to the showcase.
    - [x] The showcase: the whole hello.cpp (the checked block moves here), the
      walk-through, the screenshots and error pages, the generated size block
      (`readme_image.py` measures into showcases/hello-web.md; the README's one-line size is
      generated too), and new sections, each claim with its number, build and machine:
      - prepared responses: what is built at compile time (the status line and fields,
        the HPACK images), what it costs in the image, and what it saves per response,
        from `http_bench`'s prepared-head case on a quiet machine (no speed claim until
        then);
      - arenas: where a request's memory comes from (the per-connection arena, the
        frames, the pools), what that removes (no general-purpose heap, no free on the
        hot path, no fragmentation), with counts from a run (allocations per request,
        peak arena use);
      - the size breakdown, explained part by part;
      - no section on inlining or "one program, one image" (the owner, 2026-12-15:
        "lets skip inlining discussion on the showcase").
    - [x] The tools, skills and memory that name the README's hello-web block
      (`readme_image.py`, merge-worker's section 3, the screenshots tool's captions,
      `docs/README.md`) point at the new places; `examples/hello-web/README.md` links to
      the showcase rather than repeating it.
  - [x] (i) A live dashboard as the index page (the owner, 2026-12-17): `/` serves a
    static HTML page (no server-side templating) whose script uses the showcase's own
    APIs, so hello-web shows a website built on the libraries, not only REST routes. A
    decision record first (an amendment to 0108 or its own): the page's asset, the new
    routes, and which parts they opt into. Each new route or source is an argument to
    `web::run`, so `hello_web`'s footprint gates still price each part and hello.cpp
    stays one screen.
    - [x] Decision 0116 (proposed): the page embedded from `dashboard.html` at configure
      time, `/` negotiated (the greeting for text or any type, the page for a client that
      prefers HTML), `/stability`'s JSON, and `web::stability{}` as the opt-in.
    - [x] The page: `examples/hello-web/dashboard.html`, one HTML file with its script and
      style, embedded in every build (`<hello_web/dashboard.hpp>`, at most 3,584 bytes so
      it fits one response buffer) and answered as `web::html` to a client that prefers
      HTML, over HTTP/1.1, HTTPS and HTTP/2 alike; its script refreshes its panels from
      `/ntp` and `/stability` every 5 s without a reload. `hello_web_twin` checks it byte
      for byte and the negotiation; `hello_web_qemu` on kvm-x86_64 over HTTP and HTTPS.
      - [x] Run in a browser: `tools/screenshots/screenshots.py` loads `/` from the booted
        image (kvm-x86_64) in headless Chromium over its DevTools pipe (`cdp.py`), waits
        by the page's DOM until each panel is filled, drives requests, and fails on any
        script exception, console error or failed request
        (`tools/tests/test_screenshots_dashboard.py` runs the page and its scripts against
        a local stand-in). Its first run found three defects, fixed: the log panel stayed
        stale while its stream was open (an "error" log line also fires `onerror`), the
        stability charts drew nothing for one averaging time (a polyline of one point;
        each point is now a circle too), and the server panel's table ran past the page's
        width (each object's counters now share one wrapping cell). `dashboard.html` is
        3,560 bytes of its 3,584.
        - [x] An error line's event is `err` (decision 0116 amendment A4), syslog's
          keyword, not "error", which `EventSource` also delivers to `onerror`; `log.js`
          listens for `err` and marks the panel stale on every `onerror` (its readyState
          test is gone). `hello_web_events_twin` checks the throw's event name and that no
          "error" event is sent; the screenshots test streams an `err` line.
    - [x] Time panels: the clock and the NTP state from `/ntp`'s JSON (servers, state,
      reach, stratum, offset, delay, jitter, the clock's quality, frequency and poll),
      and the clock's stability: `web::stability{}` keeps each slew's offset as a phase
      sample (tau0 the system poll; a step or a poll change starts a series) and ADEV,
      MDEV and TDEV at eight octave averaging times (`libraries/time/stability/`), at
      `/stability` as JSON and on the page as two log-log charts.
      `hello_web_footprint_stability` prices it.
      - [x] The stability hook is on `web::host_view` (decision 0116 amendment A1), bound
        only with `web::stability` or `web::metrics`: the NTP service's hooks table is
        16 bytes, not 24, on kvm-x86_64 `hello_web` (`footprint.py diff --symbols --base
        4ebcdbc7`); an image with neither option binds no view (hello-minimal's gate
        forbids `host_view`).
    - [x] Server metrics panels, landed: every counter the host collects (requests by
      version and status, TLS handshakes and failures, connections open and refused, the
      TCP and IP counters, DHCP and mDNS events, uptime) and the memory gauges (page
      heap, each pool's pages and leases, the request arenas), as one JSON route, the
      memory gauges opt-in with their cost on the footprint gate.
      - [x] `web::metrics{}` and `/metrics` (decision 0116 amendment A1) on the Linux,
        UEFI and simulated hosts through `web::host_view`: uptime, the HTTP server's
        counters (connections, active, refused, requests, bad requests, timeouts,
        handler failures, no buffer, arena refusals), the router's refusals, the TLS
        part's handshakes, failures and slot refusals, and on UEFI and the twin the
        native stack's IP and TCP counters; the page's server panel from
        `/metrics.js` (`metrics.js`, `web::script`). `hello_web_footprint_metrics`
        prices it; the twin (`sim/twin_metrics.cpp`), `hello_web_qemu` (kvm-x86_64,
        HTTP and HTTPS) and `hello_web_linux` check it.
      - [x] Requests by HTTP version and status class: `/metrics`' `requests` object
        (`"http1"` and `"http2"`, each `1xx` to `5xx`) from `web_host::request_counter`
        (`request_counts.hpp`, decision 0116 amendment A1), a `request_events` the host
        serves its handler through (`logged_handler`) only with `web::metrics`,
        forwarding to the event log's events when there is one; a handler's throw counts
        as 5xx. On the Linux, UEFI and simulated hosts. `hello_web_footprint_metrics`
        requires `request_counter`, `hello_minimal_footprint_no_ntp` forbids it; the twin
        (`sim/twin_metrics.cpp`: the cells, a throwing route as 5xx;
        `sim/twin_https.cpp`: HTTP/1.1 and HTTP/2 rows over both schemes),
        `hello_web_qemu` (kvm-x86_64) and `hello_web_linux` check it; the server panel
        shows it as a row.
        - [x] The answers the server makes itself, by version (decision 0116 amendment
          A5): each row gains `bad_requests` (HTTP/1.1: the parser's refusals; HTTP/2:
          431s and stream errors, with `web::h2`), and an `"unknown":{"refused":N}` row
          holds the connections refused at the limit before a byte was read
          (`fill_requests` on all three hosts). The twin: a field line without a colon
          counted in HTTP/1.1's row; a refusal at a limit of 4 in the unknown row
          (`sim/twin_limits.cpp`); the fill from both servers' counters.
          - [x] HTTP/2's `bad_requests` from a real exchange: a twin case
            (`sim/twin_https.cpp`, through `sim/h2_frames.hpp`) sends, on one TLS
            connection, a GET whose 90 fields come to more than `max_header_list_size`
            (answered 431) and a HEADERS frame written by hand with an upper-case field
            name (RST_STREAM(PROTOCOL_ERROR)), and reads `"bad_requests":2` in `/metrics`'
            HTTP/2 row, its status classes 0 (neither reached the handler). 2 mutations
            killed (each addend of the row's sum).
      - [x] DHCP and mDNS events in `/metrics`: a `dhcp` object from the DHCPv4 client's
        counters on UEFI (the only host that runs one) and an `mdns` object from the
        responder's with `web::mdns` on all three hosts (`fill_dhcp`, `fill_mdns` in
        `metrics_fill.hpp`), shown by the server panel as rows of their own. The twin
        (`sim/twin_metrics.cpp`: the mDNS counters as the part keeps them, the DHCP fill
        on counters of the client's shape), `hello_web_qemu` (kvm-x86_64: a lease
        acknowledged, the name probed and announced) and `hello_web_linux` check it.
      - [x] `hello_web_memory`'s router fixture binds `web::host_view` for the current
        dashboard handlers (2026-12-18). Both cases pass with GCC and Clang, with
        their request-memory assertions unchanged; the coroutine-arena and arena
        release mutations are both killed. The outer tier's missing-state compile
        failure is repaired; the tier still needs its complete run.
      - [x] The memory gauges (decision 0116 amendment A3): `/metrics`' last object,
        `memory`, on the Linux, UEFI and simulated hosts: the system page heap's gauge
        (absent where pages come from `::operator new`, the sanitizers), the default
        pool's chunks, each of the host's buffer pools (buffers' size, held, leased, bytes
        as strides, refusals) and the request arenas (pages, runs, spare, refusals,
        peaks). `web_host::pool_registry` (`memory_gauges.hpp`) is a member of each
        host's set only with `web::metrics` and lists the pools once the parts are built
        (each part's `list_pools`); its entries take heap pages and double, a refused
        join counted in `pools_unlisted`. The server panel shows the object and a row
        per pool. `hello_web_report`, `VTR_WEB_HOST_MEMORY_REPORT` and `memory_report.hpp`
        are removed; `hello_web_qemu --memory` reads the gauges at idle and prints each
        pool. `hello_web_footprint_metrics` requires `pool_registry`,
        `hello_minimal_footprint_no_ntp` forbids it and `list_pools`; kvm-x86_64
        `footprint.py diff --symbols --base e20621fb1`: hello_minimal +0, hello_web
        +4,230 B of symbols (.text +3,744). The twin (`sim/twin_metrics.cpp`: the
        object's shape and pool order, five held connections seen as five more conn
        buffers leased and none after, the registry past its first page, strides),
        `hello_web_linux` (the run's pools; the page heap's presence by build) and
        `hello_web_qemu` check it.
        - [x] A refused registry join (`pools_unlisted`) is shown by a test: the registry
          is `basic_pool_registry<Pages>` (`pool_registry` its `alloc::pages` form, the
          hosts'), and `hello_web_twin`'s "a join the page source refuses" case gives it a
          source that refuses its first page, then its doubling, then grants: each refused
          join counted in `unlisted()` and `/metrics`' `pools_unlisted`, the pools listed
          before kept in order, the next granted join listed, every run given back. The
          `++unlisted_` mutant (once `"expect": "survives"`) and three more are killed
          (hello-web spec). kvm-x86_64 and qemu-aarch64 `hello_web`: the registry's
          functions unchanged in size (renamed); `hello_minimal` +0.
    - [x] A live log view: the page shows the event log of part (d) as it happens,
      streamed by server-sent events (`text/event-stream`) through a `log::sink` that
      fans records out to the open streams, color-coded as on the console. It needs
      12d's server-sent events item, pulled forward; a slow or stalled reader is
      bounded (a per-stream queue that drops the oldest records and says so), never
      holds a buffer the logger waits on, and its cancellation frees its slot.
      - [x] The wrapper: `web_host::logged_handler` forwards `streams(head)` and
        `stream()` when its handler is mixed, and reports a streamed request when its
        stream ends; `hello_web_events_twin` streams `/ticks` through it.
        `footprint.py diff --symbols --base main hello_web -p kvm-x86_64`: +0.
      - [x] The feed and `/log` (decision 0116 amendment A2): `web::live_log{}` on the
        Linux, UEFI and simulated hosts, `web::log_feed` (one ring of lines formatted as
        the console colours them, a position per stream, a "dropped" event with the count
        a stream skipped, the logger never waiting), `web::log_stream`, and
        `event_writer::send(span)` (a batch per flush). `hello_web_events_twin`: a TCP
        client reads the records in order, coloured and named by level; a stalled writer
        gets `dropped 16` while 20 lines are logged; a client that goes frees its slot.
        `hello_web_footprint_live_log` requires it in `hello_web`,
        `hello_minimal_footprint_no_ntp` forbids it.
        - [x] A reader stalled at the TCP level holds at most one response buffer
          (decision 0117 amendment A1). The owned-write contract is now tcp's, for every
          protocol on the native stack, not http's: `tcp::connection::owned_room` copies
          an owned write of at most a segment into the send ring (its buffer back at once)
          and lends a larger one only when less than a segment of the newest range waits
          unsent, so a stream holds one unsent buffer plus what the peer's window has in
          flight. No pool-buffer wait (0124): the write waits on the peer.
          `hello_web_events_twin`: a `/log` reader that stops reading over HTTP, and one
          over HTTPS (TLS copies records into the ring already), each while 300 requests
          and a pipelined pair on another connection get no 503, then (HTTP) reading again
          gets the `dropped` event; a client that stops acknowledging altogether keeps its
          stream until the server's 30 s `write_timeout` (held 30 to 40 s), then 10 more
          requests are served. `netstack_owned_test.cpp`: five 2 KiB writes and at most
          two buffers held by a stalled reader (before: twelve and nine), small writes
          none, a black-holed peer 6 buffers for 342 s until retransmission gives up, an 8
          MiB download 153 ms virtual either way (wall median 16.5 ms before, 16.4 ms
          after, 15 runs, load 0.96; measured before the copy path, which the download's
          16 KiB writes do not take).
          - [x] Closed without the change (the lead, 2026-12-24), the evidence below: the
            +267 in `hello_minimal` is the copy path's decision, which gives every owned
            write a bounded hold of its buffer, a behaviour `hello_minimal` uses (before
            81054aa93 every write was lent); it is not an unselected feature. The
            alternative, a `stack` option that drops lending, adds a second send path and
            a test matrix to save it. Code size: `footprint.py diff --symbols --base
            81054aa93 -p kvm-x86_64`:
            `hello_web` +327 bytes, `hello_minimal` +267 (`connection::owned_room` +234,
            `stack::write_now` +111, the write awaiters -61, `after_change` -17; in
            `hello_web` also the KeyUpdate fix's tls +60). Every program with native TCP
            pays it; `owned_room` out of line is the candidate to shrink.
            - [x] Tried and reverted. `owned_room` out of line (declared in
              `tcp.hpp`, defined in `tcp.cpp`): `footprint.py diff --symbols
              hello_minimal,hello_web -p kvm-x86_64` against 611935d6a gave
              `hello_minimal` and `hello_web` each +38 symbol bytes (`.text` +32):
              `owned_room` grows 234 -> 272 and stays a single out-of-line function in
              both (Clang already emitted it once and called it from its three sites), so
              moving it shrinks nothing. The cost is the contract itself (the
              copy-or-lend decision: state, window, the newest range's lease and its
              unsent bytes, read at each of the three sites). What would shrink it: a
              native stack whose writes never lend (copy every owned write into the
              ring), or a `stack` option that drops lending for a program with no large
              writes; neither tried. Reason for `hello_minimal` not at +0: it has native
              TCP and the contract is tcp's, for every protocol on the stack.
          - [x] Closed without the change for (i) (the lead, 2026-12-24): the dashboard's
            streams are bounded by http's `write_timeout` (held 30 to 40 s in
            `hello_web_events_twin`, over HTTP and HTTPS); a protocol without a write
            timeout of its own stays the netstack's recorded Known hazard. The
            alternative, RFC 9293's user timeout as a run-time field, would add a field
            and a check to every native-TCP program for a protocol the showcase does not
            run; build it when one needs it, as a statically selected option. A peer that
            stops acknowledging holds what its window took (large lent writes; up to the 8
            send ranges) until the http `write_timeout` or, for a protocol without one,
            until retransmission gives up (342 s in `netstack_owned_test`). The twin's
            response pool is a fixed 8 (a simulation); the UEFI host's is a
            `paged_buffer_pool`, so there it costs pages, not refusals. Not changed in
            this batch.
            - [x] Recorded as the netstack's Known hazard ("A peer that stops
              acknowledging holds its lent writes until retransmission gives up", its
              README and CHANGELOG) with the bounds above: http's `write_timeout` (held 30
              to 40 s in `hello_web_events_twin`), retransmission's give-up (342 s in
              `netstack_owned_test`), no RFC 5482 user timeout, pages on the paged pool.
              The behaviour is unchanged; closing it is the lead's (a protocol with no
              write timeout of its own is bounded only by retransmission).
        - [x] A streamed request is logged from its real peer on HTTP/1.1, HTTP/2 and
          HTTP/3: `http::peer_streaming_handler` and `detail::call_stream` (`peer.hpp`),
          called at http's `stream_request`, http2's `run_streaming` and http3's
          `run_streamed` (the QUIC connection's remote address); `logged_handler::stream`
          takes the peer, and the Alt-Svc wrapper forwards it. No per-connection stash: a
          handler without the four-argument form is called as before. Tests: a case each
          in `http_peer_test`, `http2_peer_test` and `http3_server_test`;
          `hello_web_events_twin` (HTTP/1.1), `hello_web_events_h2_twin` and
          `hello_web_h3_twin` (HTTP/2 on TCP 443 through the Alt-Svc wrapper, and HTTP/3)
          read the logged line's address. Eight mutations killed (http, http2, http3, quic
          and hello-web specs). http's frame budgets (`http_frames`,
          `http_frames_awaited`) pass on linux-gcc and linux-clang unchanged.
          Footprint (kvm-x86_64, against the branch's previous commit): `hello_minimal` +0;
          `hello_web` symbols 1890004 -> 1891621 (+1617; `.text` +1616): `stream_request`
          +1055, `run_streamed` +295, `run_streaming` +220, `logged_handler::stream` +8,
          the quic driver +31.
          - [x] Found on the way: a QUIC connection the idle timeout closed was never
            turned again (`driver::serve` skips a closed slot), so the http3 server kept
            its running streams until another connection turned the loop; a `/log` stream
            whose client went silently outlived it. The driver now runs the handler once
            more after its timer closes a connection (`quic_adapter_test`).
          - [x] Closed without the change (the lead, 2026-12-24), the evidence below:
            HTTP/1.1's `stream_request` grows 1055 bytes in `hello_web` for the peer, a
            feature `hello_web` uses (the logged line's address), and `hello_minimal` pays
            +0. Of the forms measured the inline one is the smallest program: keeping
            the handler calls out of the coroutine loses Clang's coroutine elision (+46
            and a frame allocation per streamed request) or grows HTTP/2 too (+437). The
            alternative, the peer kept per connection, trades a field in every HTTP/1.1
            connection for about 1 KB of code, the wrong way for an embedded build. The
            peer (two connection types, both behind the Alt-Svc wrapper), where HTTP/2's
            grows 220.
            - [x] Looked into, not shrunk. Measured by building `hello_web`
              (kvm-x86_64) with `call_stream`'s peer form disabled and diffing the two
              ELFs (`footprint.py diff --symbols A B --disasm stream_request`):
              `stream_request` (.resume) 7032 -> 7999 (+967), `run_streamed` +247,
              `run_streaming` +220. Inside `stream_request`'s resume function: the peer
              read is one call (`tcp6_stream::peer_endpoint`, through `legacy_stream`'s
              `peer_address`, 27 bytes inlined); the four-argument `announced_handler::
              stream` and `logged_handler::stream` inline to 288 and 215 bytes where the
              three-argument ones were 85 and 82; the rest (686 -> 767 instructions, the
              stack frame 0x58 -> 0x78) is register pressure: the coroutine frame's
              pointer moves from `%rbx` to a stack slot and is reloaded at each use
              across the whole function. HTTP/2's grows less because its streaming
              coroutine is smaller. What would shrink it: read the peer once per
              connection (a field the connection fills at accept, passed by reference),
              so no address temporary lives in `stream_request`; not tried, as it adds a
              field to every HTTP/1.1 connection of a program with a peer handler.
              - [x] The calls kept out of the coroutine, tried and reverted;
                nothing tried shrinks the program without a field.
                `footprint.py diff --symbols hello_web -p kvm-x86_64` against 9642f9188
                (this batch's registry and quic changes, +71, in every row): (a) a
                `[[gnu::noinline]]` member `start_stream(head, body, out, peer)` in http,
                the peer a named local of `stream_request`'s frame: `stream_request`
                (.resume) 7999 -> 7037 (-962), but the handler's coroutine is no longer
                elided into `stream_request`'s frame (Clang's HALO):
                `logged_handler::stream`'s `.destroy` functions appear (+506 each, two
                connection types), `announced_handler::stream` goes out of line (+219
                each), `start_stream` +18 each, the inlined parts -484: symbols +117,
                `.text` +176, so +46 over the inline form, and a frame allocation per
                streamed request. (b) The same local with the call inline: no symbol
                changes (+71, the batch's). (c) `[[gnu::noinline]]` on
                `announced_handler::stream` (the forwarding layer): `stream_request` -954,
                but the same out-of-line pieces and HTTP/2's too (`logged_handler::stream`
                +506 for http2, `announced_handler::stream` +219, `run_streaming` -70):
                symbols +508, `.text` +528, so +437 over the inline form. For the lead:
                close it as the cost of the peer in a feature hello_web uses (the live
                log's address), or take the field.
        - [x] Closed without the change (the lead, 2026-12-24): the line's time is the
          console's (uptime, then UTC once NTP sets the clock), which is what the page
          should show; `log_feed_sink.hpp` prints records as `console_sink` does and
          takes the host's UTC offsets, so nothing is missing. The alternative, a time of
          the feed's own, would make the page disagree with the console.
          - [x] Each `/log` event has `id:`, the line's sequence number in the feed, and a
            client that reconnects resumes after its Last-Event-ID
            (`live_detail::resume_from`): from the next line while the ring holds it, past
            the ring a `dropped N` event first, and for an id the feed never wrote (the
            next line's or larger, past 64 bits, not a decimal number) a `dropped` event
            whose data is `unknown`, then the ring from its oldest line. The router gives
            an events handler the request's head when it names `const http::request_head&`
            (`events_argument`), so no field goes into `event_writer` and a handler that
            does not name it is called as before. Tests: five `hello_web_events_twin`
            cases (the boundaries at the last line, the oldest held, one past each; over
            HTTP end to end), a `web_events_test` case, and `hello_web_qemu`'s `/log` read
            now checks that ids count up by one. Nine mutations killed (hello-web spec).
            Footprint (kvm-x86_64, against the previous commit): `hello_minimal` +0;
            `hello_web` symbols 1891621 -> 1892140 (+519): `log_stream` +160,
            `batch::fill` +223, the router's `stream` +136 over the three protocols
            (passing the head).
          - [x] The router's `stream` for an events route whose handler names no head is
            measured (no image has one; `start_events` passes the head into an inlined
            call that then drops it). A `web_footprint` variant with such a route was
            suggested.
            - [x] Measured without an image: `web_events_test.cpp`'s table less its two
              head-naming routes (seven routes, six events routes naming no head),
              compiled with linux-clang's flags (`-O2`) against the router as it is and
              against the router before the head was passed (`start_events(writer)`,
              `call_events` taking the states only): the objects' code is identical
              (`.text` 138222 bytes each; `objdump -d` differs only in the
              `start_events` symbols' mangled names, which gained the head parameter).
              Passing the head costs a handler that names none nothing. No footprint
              test added: a `web_footprint` variant would need two routers to compare.
          - [x] `examples/hello-web/sim/events_twin_test.cpp` (1051 lines) is split: the
            live-log cases and their helpers moved to `sim/live_log_twin_test.cpp`, the
            twin site both use (the upstream, the TLS client, `struct twin`) to
            `sim/events_twin.hpp`; one ctest binary still (`hello_web_events_twin`, 28
            cases). A pure move. (From the batch's self-review, 2026-12-23.)
      - [x] The page's log panel: `log.js` at `/log.js` (embedded as `metrics.js` is), an
        `EventSource` on `/log` that colours the console's SGR codes and keeps the last 200
        lines; `hello_web_twin` serves it and finds it on the page; `hello_web_qemu` reads
        `/log.js` and the first three events of `/log` over HTTP and HTTPS.
        - [x] `hello_web_qemu` no longer loses the mDNS address line `ula_advertised` looks
          for. The cause: when the SLAAC address became usable, the host printed "IPv6
          address A at T ms" and the certificate reissued for it synchronously, while the
          paced console was sending the line the same change logged ("vtr.local advertises
          ... (A added)"). The port ends a paced line before a synchronous write, and
          `paced_console` cut the rest ("log: 1 console line cut short"). Now it sends
          such a line again from its start after the write, at most `line_restarts` (2)
          times, then cuts it (`log_paced_test`, 3 new cases; 8 mutations killed). The
          part sent before the write stays on the console as a fragment line.
          `hello_web` +239 B (`paced_console::send`). `hello_web_qemu` on kvm-x86_64: 10
          of 10 passed after the fix. Before it, 13 of 13 passed here, so the runs do not
          show the failure rate. The cause is the console of a failed run in the live-log
          worker's session.
    - [x] Tests: the page and each JSON route on the QEMU test and the twin; an SSE
      client in the twin reads log records in order, with a reader that stalls; the
      README and `showcases/hello-web.md` gain a screenshot of the dashboard (part
      (g)'s tools).
      - [x] The page and `/stability` on the twin and on `hello_web_qemu` (kvm-x86_64,
        HTTP and HTTPS).
      - [x] `/metrics` and `/metrics.js` on the twin, `hello_web_qemu` (kvm-x86_64, HTTP
        and HTTPS) and `hello_web_linux`.
      - [x] The SSE client: `hello_web_events_twin` reads `/log`'s records in order and
        stalls a reader (the live log view's sub-items above, where the stall at the TCP
        level stays open). The dashboard's screenshot,
        `examples/hello-web/docs/dashboard.png`, taken from the booted image in headless
        Chromium by `tools/screenshots/screenshots.py` with every panel filled and no
        error on the page, the server panel's and the log panel's scripts included; in the
        README and `showcases/hello-web.md`.
      - [x] Before `/metrics`: the page grows by separate script routes (amendment A1);
        the host view is bound into the router; the twin's fixture is in `sim/twin.hpp`
        and the metrics cases in `sim/twin_metrics.cpp`.
  - [ ] (j) Concurrency made visible: the asynchronous log (the owner, 2026-12-24). The
    owner's words, in order:
    - "I would like to add a second log renderer for the kvm/hyperv/native display
      output. It would split the screen into zones. one zone is HTTP logs, one might be
      NTP logs, one DHCP/mDNS etc. -- my goal is to show multiple things happening
      concurrently because the current log looks like things might be happening
      sequentially."
    - "the logging might be augmented as well, to support showing when an operation
      starts and completes. to make clear that asynchronous concurrent actions are
      occurring that are dependent on I/O etc."
    - "what do you think of an "asynchronous log". the UI would literally have a concept
      of a log line that evolves -- an async i/o could indicate its current status, some
      graphical spinner could be shown while it's in progress, the log line itself would
      support a 'started' and 'finished' time. i would want logging to still be
      lightweight, so it would need to be 'cheap to emit, give breadcrumps for the UI to
      be able to show logs like this'"
    - "i want beautiful UX. i want a showcase that is impressive in both functionality
      and how easy it is to understand. i want performance, so it should be both cheap to
      emit and easy to turn off (like log level filters at runtime *and* compiletime)."
    - "can it be even better? what other cool UX things would be actually useful while
      showing really well in a showcase designed to instantly hook interest with
      something real?"
    - Shown the lead's mockup (a live 1024x768 display: the status bar, the waterfall,
      three zones of evolving lines): "wow the mockup looks REALLY cool. i love it."

    Claude's reading, the design the mockup shows (the lead, 2026-12-24); a decision
    record for the breadcrumb format comes first, a proposal until the owner accepts it:
    - [x] (j1) Breadcrumbs in `libraries/core/log` (decision 0244, proposed): an operation
          emits `start` (id, time, category, text, parent id), `progress` (id, a short
          state) and `end` (id, time, result) records into the log's stream; its token
          lives in the coroutine frame and allocates nothing, and its destructor writes
          `end` ("cancelled") so no line is left open. Filtered as log records are:
          compiled out by category and level (the token an empty type, no clock read, the
          image unchanged) and off at run time by the same per-category level (one branch,
          an inert token); an operation started while on always ends. A benchmark of ns
          per start and end in each mode in log's README; footprint +0 when compiled out.
          The console prints the breadcrumbs as lines tied by id. Landed: `operation.hpp`
          (start, progress, done, failed, cancelled; `release`/`resume`), `level_slots`
          and `set_level`, the console's and text-grid's marked lines,
          `log_operation_test` (15 cases), `log_refused_8`/`_9`, `log_watering` in
          USAGE.md, the 32-bit freestanding probe; log_bench: an operation 12.6 ns, 0.4
          off at run time, 0.3 compiled out (README); hello_minimal +0.
    - [x] (j2) hello-web's operations instrumented: DHCP exchanges, DNS lookups, NTP
          queries, mDNS probes and answers, TLS handshakes, HTTP requests and the
          upstream fetch, each with its parent (a request's lookup, connect, handshake
          and fetch under it). The `dhcp` and `dns` lines go in with the PC's claims
          (plan/claims.md). Landed in the host seams, the protocol libraries log-free
          (callbacks defaulted to nothing: dhcp's `state_changed`, mdns's `probe_sent`,
          ntp's `replied`, web's `fetch_hook`); parents explicit (`web::cause`, `get`'s
          `parent`); hello.cpp sets NTP to debug through `event_log_levels`, and a twin
          changes it while running; the events twin checks a request with its fetch and
          the fetch's lookup; the twins fail on a ring drop (peak 18 of 64).
      - [x] A fetch's DNS lookups are the fetch's children: the host's `lookup_parts` (the
            fetcher's resolvers' dns_hook) takes the parent the get gave its connect (the
            sub-item below; it first took the fetch that started last). No field or code
            in a hookless fetcher or connector (the UEFI host's size assertions below).
            Tests: hello_web_events_twin's "a request is an operation, and its upstream
            fetch and the fetch's lookup ..." and "two fetches at once each have their own
            lookup as a child ...", hello_web_events6_twin's "both of a dual-stack fetch's
            lookups, AAAA and A, are the fetch's children".
        - [x] The parent rests on an order ("the fetch that started last", right while the
              connector asks every lookup before the get first suspends): carry the
              fetch's context through `dns::connector` to its resolver instead, at no cost
              to a hookless one, so a change of that order cannot give a lookup the wrong
              parent (the intent review of the display batch, 2026-12-26). Landed:
              `dns::connector::connect(host, port, stop, context)` takes at most one
              context and gives it to each lookup when the resolver's `resolve` takes it;
              a reported get passes its own operation (`web::cause`); the host's three
              resolvers pass it to their report and `dns_hook` to `lookup_parts`; the
              order and `last_fetch_` are gone. An empty context compiles to the old code
              (dns_frames' budgets hold for the connects given none). Tests:
              dns_connect_test's and dns_connect_dual_test's "a context given to the
              connect goes to ...", web_fetch_test's "a reported get gives its connect its
              own operation ...", hello_web_lease_resolver's "the operation a lookup is
              for goes to its report ...", and the twins' cases above.
      - [x] A body route's handler gets its request's cause: the router's call takes the
            cause the host's source holds and gives it to the pull, which sets it for each
            of its dispatches and resets it after (web's router.hpp `dispatch_caused`; a
            router without a cause_source passes nothing). Tests: web_pull_test's "a body
            route's handler binds the cause the source held ..." and "in a body-route
            table, a route that binds no body binds the cause too".
      - [x] The TLS handshake is its connection's child, as the connection's requests are
            (the handshake precedes any request, so the connection is its parent); the
            fetch's connect stays a step of the fetch ("connected"), its lookups the
            fetch's children (the lead, 2026-12-25: the connect as a step is fine). Test:
            hello_web_events_twin's "an HTTPS connection is the parent of its handshake
            and of the requests on it ...".
      - [x] A `web::basic_fetcher` without a hook carries none: its third parameter is the
            hook, `no_fetch_hook` by default (no field, no test per get; `web_fetch_test`'s
            size assertion), `fetch_hook` for the event log's reports.
        - [x] A UEFI image's `web::fetcher` and `fetcher6` carry `fetch_hook` only when it
              is built with the event log: `vtr_app`'s EVENT_LOG defines
              `VTR_WEB_HOST_EVENT_LOG`, which `uefi_routes.hpp` reads to alias the hooked
              type, the handler still spelling `web::fetcher&`; any other image names the
              hookless one, which its `static_assert`s hold to three pointers, the config
              and the counters (and the connectors to their references, settings and
              counters), and an image passing `web::event_log` without EVENT_LOG does not
              compile. The Linux and simulated hosts keep the hooked type.
      - [x] The fetch's end line is its status alone ("200"), tied to its start by id:
            met before it was checked (`event_log.hpp`'s `fetch_ended` ends with
            `{status}`, the console prints `< #41 (43 ms) 200`). Found by the lead's intent
            review, 2026-12-27; a request's end, which repeats its request line, stays as
            it is.
      - [x] mDNS answers stay one-line events; only a name's claim (its probes and
            announcing) is an operation: met as it stood (read 2026-12-27, no change). The
            claim is the one mDNS operation (`mdns_reports.hpp`'s `reported_states`:
            `> claim vtr.local`, `~ probe N of 3`, `~ announcing`, done at
            `vtr.local serving`, failed at "no address", cancelled by the next claim). The
            other mDNS records are one-line events: the state lines
            (`vtr.local waits for an address`, a renamed name's warning) and the address
            lines (`vtr.local advertises A (n of m, added)`, `no longer advertises A`). An
            answer to a query makes no record at all: the responder's observer has no call
            per answer (`responder.hpp`'s optional members are `addresses_changed`,
            `probe_sent`, `heard` and the own-port ones), so answers are counted only
            (`/metrics`' and `/stats`' `mdns`: queries, `answered_multicast`,
            `answered_unicast`). Where each shows: the console and `/log` carry every
            record as a line (a claim six: its start, three probes, announcing, its end;
            an address change a line per address); the display draws the claim as a bar in
            the OTHER lane, in mDNS's colour, and its line in the Network zone, and each
            event as a tick on that lane and a line in the same zone (`colors.cpp`'s
            `other`). Tests: hello_web_twin's "mDNS logs every address it advertises after
            each change ..." (the console's lines, in order: three claims, one cancelled),
            hello_web_qemu's `MDNS_LOG_LINES`.
      - [x] mdns's `probe_sent` is tested for a probe whose send fails (the responder's
            `--step_` branch): `mdns6_test`'s "a probe whose send fails is not told to the
            observer" holds the pool's spare buffer for the first round; the mutant
            telling the observer there is killed (`libraries/net/mdns/tests/mutations.json`).
      - [x] In the twin, 10 and 24 concurrent plain requests (24: the plain port's share of
            the default limit) are served together and complete within 100 ms
            (`hello_web_twin`'s "plain requests at once, up to the plain port's limit").
            The cause was the fixture: the simulated host's server pools were fixed at 8
            buffers (an image's grow by pages), so the ninth connection got the no-buffer
            503, and the twin's `get` left a reply it could not read as code 0, which the
            wait took for "not yet"; the client's pool of 32 then held 16 gets. The pools
            now grow over `environment::conn_pages` and `resp_pages`, which a test limits
            (the limits twin's dry-pool case does), the client's pool is 64, and `get`
            ends every reply with a code (negative for its own failures).
        - [ ] A burst of SYNs to a server the client has no neighbour entry for waits for
              ARP, and the client's queue drops those past it, so they come a second later
              with the SYN's retransmission (24 at once from a cold cache: 16 together, 8
              at 1 s). The case warms the cache first; the native stack's neighbour queue
              and its fixed `accept_backlog` of 8 (netstack's, a compile-time ceiling) are
              netstack's to revisit.
    - [x] (j8) Fewer lanes (the owner, 2026-12-26): "DNS, mDNS, DHCP, BOOT, NTP -- lets merge
          those into an OTHER row in the operations list to save some space." The
          operations panel keeps HTTP, TLS and NET, and has one OTHER lane for the rest; the
          display's and the dashboard's (`waterfall.js`) panels both. Claude's reading:
          - A bar in OTHER keeps its own category's colour, and the zones' rows still
            name their category, so merging saves height without losing which operation
            a bar is. The theme keeps its eight colours, now used for the bars.
          - The zones (Web, Network, Time) keep their categories and gain the freed height;
            boot's steps still lead the Web zone's first screen. The space is checked: the
            waterfall is four lanes tall on both panels.
          - The QR code, which needs six lanes of height at the waterfall's right end, moves
            to the Time zone's bottom-right corner at the same module size, and the Time
            zone's text stops short of it. The alternative, a smaller code in the waterfall,
            risked phones not scanning it.
          - The lane list changes in step: `colors.cpp`'s `lanes`, canvas's lane-to-category
            mapping (a lane of several categories), `waterfall.js`,
            `tools/test-runner/screen_text.py`, and the website's reader (`make_site.py`'s
            `LANES`, the PC lead's: tell them).
          - Then one more live-network retake, with every caption and the website's lines.
      - [x] The display's four lanes: canvas's `lane_spec::categories` (`lane_category`,
            at most `max_lane_categories`, 8) maps a lane to several categories, each bar
            in its category's colour, each line in its category's zone with its name, the
            live count and "+N" over all; `valid()` refuses a member's zone out of range
            and too many members. A lane of one category draws as before and the sink
            keeps its 36,856 bytes on x86-64 (the member indices sit in padding).
            `colors.cpp`'s lanes are HTTP, TLS, NET and OTHER (DNS, DHCP and mDNS to
            Network, NTP to Time, BOOT to Web). `canvas_lanes_test` (4 cases): the colours
            and zones, the counts against a one-category control, the refusals, and four
            lanes against eight at 1280 by 800 (the waterfall's rule at four lanes, the
            zones' rows from 9, 9, 9 to 12, 12, 12).
      - [x] The code's corner: at the bottom right of the last row of zones, Time's
            corner side by side (the rows beside it stopping short of it, those above it
            at the zone's whole width), a column beside stacked zones
            (800 by 600), the caption alone on a row too short (the status bar keeps the
            address), the tracks to the margin; `scan_code_lanes` gone, `valid()` refusing
            a 1280 by 720 screen's last row too short for the code
            (`detail::place_zones`, shared with the layout). The screens that draw no code
            are in canvas's README, Limits; neither QEMU screen the tests boot is among
            them. `canvas_scan_test` (8 cases); `screen_text.py`'s `zoned_places` mirrors
            the corner, and `hello_web_qemu` reads the code there.
      - [x] The dashboard's panel (`waterfall.js`): the same four lanes, each bar in its
            category's colour, the canvas as tall as its lanes (94 pixels, set by the
            script) and each zone keeping 13 ended lines in place of 9
            (`test_four_lanes_leave_their_height_to_the_zones_lines`).
      - [x] The website's reader (tools K13 in part): `screenshots.py` keeps the
            recording's `display:` line (`docs/display-line.txt`), and `make_site.py`
            takes the lanes, the zones' weights and the code from it; a picture without
            it is refused. `make_site_test.py` lets a protocol's line hold that protocol's
            earlier requests, which the taller zones now keep on the last frame.
      - [x] The live-network retake (2026-12-26, under the measure lock, 1-minute load
            0.92 at the start and 5.25 at the end): `event-log.gif` (917,150 bytes, 39
            frames), `event-log.png`, `dashboard.png`, the captions saying OTHER and the
            code in the Time zone's corner; `website_make_test` passes on it, as it did on
            an unlocked trial first. The traffic's frames come every 0.4 s, not 0.33: four
            takes at 0.33 made 966,868 to 1,038,844 bytes against `MAX_GIF_BYTES`
            (1,000,000).
      - [x] Closed without the change (the lead, 2026-12-27): a third overlapping OTHER bar
            goes to "+N", the overflow the lanes were designed with; idle lanes of 17
            pixels would cramp the waterfall to show a third sub-row, against (j8)'s "to
            save some space". The alternative was the 17-pixel idle lane. The finding: an
            OTHER lane busy beside three idle ones gets two sub-rows, not three: the
            waterfall's height is four lanes of 24 pixels (96), an idle lane takes 18, and
            three sub-rows want 44 (54 + 44 = 98). A third overlapping OTHER bar goes to
            "+N". An idle lane of 17 pixels would fit it.
    - [x] (j7) The GIF from a live network (the owner, 2026-12-25): "i'd like the animated
          gif re-taken without a test network -- i want it on a live network, to resolve
          pool.ntp.org to real IPs, to resolve the time from my local `time.home.arpa` as
          well, without simulated latencies." Claude's reading: the guest itself resolves
          both names through the network's real DNS and queries their real servers, with
          no lab DNS or NTP, no relay and no netem delay; hello.cpp's local NTP name
          becomes `time.home.arpa` (RFC 8375's name for a home network, a unicast DNS
          name, where `time.local` was a multicast one resolved by unicast). This host is
          on Wi-Fi only, which cannot bridge a guest's MAC, so the capture uses QEMU's
          user-mode network (NAT through the host's own connection, no root, no host
          change): DHCP and the DNS forwarder are QEMU's, every lookup and query goes out
          to the real network. What that mode does not carry (mDNS on the LAN, the LAN's
          IPv6) is said in the captions; `--lan-tap` stays for a wired bridge.
      - [x] `screenshots.py --live-net` (`tools/screenshots/live_net.py`): QEMU's user-mode
            network with loopback forwards for the driven HTTP/1.1, HTTP/2 and HTTP/3
            traffic (the clients moved to `clients.py`, each taking a port); no lab,
            relay or netem; one boot; the NTP request bound of the ordinary poll schedule;
            refuses before the build when either name does not resolve on the host, and
            after the traffic unless time.home.arpa and two pool sources had replies
            accepted (`check_sources`, which `--live-ntp` now uses too); ntp-capture.json
            records the mode, the host's answers and the final /ntp with LAN addresses
            redacted. The frames are paced by phase (`--boot-interval` 0.75 s,
            `--interval` 0.25 s in the traffic, `--settle-interval` 4 s after it): a live
            capture waits about a minute for the ensemble's refinement, and at one pace
            the trial's GIF was 1,777,764 bytes, over the 1,000,000 cap. The live modes'
            check for distinct servers' queries read the log's form before operations
            (`N queried`) and now reads a query's start line. On this host's trial boot
            QEMU's network left no warning: mDNS probes and announces with nobody to
            answer, and the guest's second IPv6 address is QEMU's fec0::/64. Tests:
            `test_screenshots_live_net.py` (17 cases), 13 new cases in
            `test_screenshots.py` (the boot's forwards and pacing, the refusals, the
            captions) and one in `test_screenshots_live_ntp.py`; 43 new mutation entries
            in `tools/tests/screenshots_mutations.json`, all killed.
      - [x] hello.cpp, the lab fixtures and the tests name `time.home.arpa`: hello.cpp,
            the screenshots lab's dnsmasq record, the twin's cases, `now_linux_test.py`,
            the live-ntp relay's names, the showcase's and README's excerpts, the website's
            expected keys and its NTP rows.
        - [ ] `libraries/core/log`'s operation test and `libraries/media/canvas`'s
              zoned-display example, guide and screen fixture still show `time.local` as a
              sample server name; they do not name hello.cpp's server, and were left.
      - [x] The GIF, event-log.png, the error pages and the dashboard retaken with it
            (2026-12-25, one boot, under the measurement lock: the 1-minute load 0.92 at
            the start and 7.75 at the end, as docs/README.md records). The guest resolved
            time.home.arpa to a LAN address and pool.ntp.org to four public pool addresses
            (AAAA: no records); the clock stepped 2.147 s from the RTC's time and synced
            at stratum 2 from the LAN server, the ensemble acquired with 2 sources, one
            pool server an outlier. The first request 12.48 s after boot, the ensemble
            ready at 76.49 s (capture-timing.json). event-log.gif 731,052 bytes (43
            frames, 401 colors; the trial before it 722,815), event-log.png 13,620,
            error-page-fail.png 57,591, error-page-fail-plain.png 43,616, dashboard.png
            242,766. Frames read with `screen_text` before it (the trial) and after it.
            Captions in the README, the showcase, SHOTS (docs/README.md) and the website
            say it is a live network, real pool servers and the home network's own, no
            delay added, and that mDNS and IPv6 are not the LAN's; the lab's 150 ms
            sentences are gone where they described these pictures. The website's mDNS row
            is `unseen` now (its lines have scrolled off the last frame).
        - [ ] The end load (7.75) was another job's, arrived during the run; the guest's
              own busy share on the status bar is its core's, but a retake at a quiet end
              would make the record cleaner.
    - [ ] (j3) The display: a waterfall of the last seconds, a lane per subsystem, each
          operation a bar from start to finish that grows while it waits; below it zones
          (web, network, time; full-width bands) of evolving lines, each with an
          anti-aliased activity ring while live, a check or a cross at the end, the
          started time, the category, the label, the current state, and the duration
          ticking; a live line scrolled away is pinned at its zone's foot until it ends;
          the status bar's in-flight and served counts. A small 2D drawing layer beside
          `text-grid` (rects, rounded corners, an arc, blending). Repaints only while
          something is live; a still screen costs nothing. A separate sink type, chosen
          at compile time; images with the single log pay nothing. `screen_text.py`
          learns the zones; the README GIF and screenshots retaken.
      - [x] The drawing layer and the sink: `libraries/media/canvas` (`vtr::canvas`:
            shapes blended in linear light, text in text-grid's font, `present` to any
            GOP format; `zoned_sink`, `paint`), its tests, fuzz target, benchmark and
            usage guide. A line's state drops the start's text an end repeats (a
            request's "GET / HTTP/1.1 200" shows "200").
      - [x] The host option `web::zoned_display{config}` (`<vtr/web/zoned_display.hpp>`):
            on the UEFI host (x86-64, AArch64, the Hyper-V image) the display shows the
            zoned sink in place of text-grid's, over a back buffer of pages, with the
            same status text; the Linux and simulated hosts accept it and change nothing.
            hello.cpp selects it. Footprint (kvm-x86_64, against the merge base):
            hello_minimal +0 and hello_web_events (the single log) +0 in symbols on
            kvm-x86_64 and qemu-aarch64; hello_web +72,379 symbol bytes on kvm-x86_64
            (.text +28,864, .rodata +7,104, .bss +36,864: the sink object, 35,064) and
            +66,641 on qemu-aarch64.
      - [x] `screen_text.py --zones` reads a zoned screen back from its pixels (status
            bar, rows, marks, live by the row's tint): `canvas_zoned_screen` on the
            example's frame, and hello_web_qemu on kvm-x86_64 reads the requests' lines
            ended with a check, the 503's with a cross, and GET /log held open as a live
            line that, once closed, ends with a check (the same line by its start time).
            Claude's reading: the brief placed that check in the events QEMU test, but
            hello_web_events has no display; hello_web, which selects the zoned display,
            holds it.
      - [x] The README's GIF and screenshots retaken by tools/screenshots/screenshots.py
            (1280x800 now; the live log's stream held open through the traffic and a
            second through its second half, so two lines are live beside the requests,
            and the lease and the claim run at once at boot). The GIF encoder gives each
            frame a table of its own past 256 colors (the zoned display's blending: 428
            in all), still exact; the firmware's pictures are told from the zoned
            display's by the status bar's corner; the dashboard run waits for the log
            panel's last line to change (it keeps 200). showcases/hello-web.md and the
            README describe the new screen.
        - [x] The lead's review of that GIF, fixed and retaken: it had found (1) almost no
              concurrency, one live HTTP bar and every other operation a 1-pixel tick; (2)
              the status bar's "requests 3" disagreed with "4 served"; (3) a Time zone
              label cut mid-word with no ellipsis. Fixed in the tree: a bar is at least
              `bar_min_width` wide with rounded ends, moved left at the window's right
              edge; the zoned bar drops the status line's requests' count
              (zoned_screen::without_requests), leaving "M served"; a label or state past
              its bytes is cut at a character's boundary and ends in an ellipsis (the
              label had been cut at 64 bytes); the scenario runs its HTTP/1.1, HTTP/2 and
              HTTP/3 clients at once (drive_together) over a lab link with `LAB_DELAY_MS`
              (150 ms) of netem delay, which the captions state. A trial retake (not kept)
              still showed at most three live at once: every bar of a lane shared one
              track, so three live HTTP operations drew as one bar; overlapping bars of a
              lane now stack in up to `lane_slots` (3) sub-rows with a "+N" badge past
              them, which screen_text's read_waterfall reads back. The TLS handshake's
              operation spans from the accept to the client's Finished (server_impl's
              on_client_finished), one round trip: about 150 ms in the trial. Retaken (90
              frames, load 0.56): sub-rows used in the HTTP, NTP, mDNS lanes, the HTTP
              lane in all three with "+4" from frame 76 (frame 78: 16 bars drawn), the TLS
              bar about 43 px (one round trip), the DNS lookups 150 ms each.
        - [x] A lane grows with its overlapping bars: each sub-row a 10-pixel bar (24,
              33, 44 pixels for 1, 2, 3 sub-rows), idle lanes shrinking to 18 (their name's
              row) within the waterfall's usual height, the busiest lane giving up sub-rows
              first when every lane is busy; heights move 3 pixels a frame; a one-shot
              event is a tick across its track and takes no sub-row. screen_text's
              read_waterfall finds the tracks from the pixels. Tests: canvas_zoned_test's
              "a lane grows ...", "with every lane busy ...", "a lane's height moves ...",
              "a one-shot event is a tick ...". In the trial retake (not kept), the NET
              lane drew three sub-rows and HTTP two with "+13". The 0.25 s interval's GIF
              is then 1,195,666 bytes, over MAX_GIF_BYTES (the moving heights repaint the
              lanes); at 0.33 s it is 966,220 bytes.
          - [x] The zones' layout. The owner (2026-12-24): "i think NTP needs to be able to
                show more lines. perhaps we split horizontally too." Claude's reading: the
                Web zone keeps the full width; below it the Network and Time zones sit side
                by side, each half the width, sharing the height Network and Time split
                today, so each has about twice the lines; a line too long for its half is
                cut with "…", and the host's NTP lines are shortened where they do not read
                at 640 px, not the font; screen_text learns the columns. Landed:
                `zone_spec::beside` (stacked in its row on a screen under 1200 pixels
                wide), a half-width row with no start-time column and a 24-glyph state, an
                event's label running on to the duration column; hello.cpp's Time zone
                beside Network (10 rows each at 1280x800, was 6 and 3). The host's texts
                (decision 0244 A2): a lookup's end repeats its start, which the display
                strips to "→ addr" or the answer; an NTP query's end is the offset alone;
                the ensemble's line "{n} sources, offset {o}, {f} ppb". A connection's line
                gets its status ("HTTP/1.1 · 3 requests", `operation::status`, which the
                console and /log leave out). screen_text reads the "9:9|3" zones line.
            - [x] The QEMU checks of the side-by-side layout on the image pass:
                  hello_web_qemu (screen_text reads it) on kvm-x86_64, qemu-aarch64 and
                  kvm-x86_64-1core, hello_web_events_qemu on kvm-x86_64 and qemu-aarch64.
        - [x] An HTTP/3 connection's handshake is an operation, "QUIC handshake from
              {peer}", from the turn after its first Initial to its confirmation
              ("handshake, ALPN h3") or to its close (a CRYPTO_ERROR's alert, the client's
              or ours, else none), in TLS's shape (`h3_handshakes.hpp`, read after each of
              the HTTP/3 server's turns through `http3::server::serve`'s watch; quic and
              http3 hold no log). `hello_web_h3_twin` checks both ends,
              `http3_server_test` the watch.
            - [x] `quic_peer`'s IPv4 path (a host whose UDP socket is IPv4 only) is
                  tested: `hello_web_events_h3` (events_app.cpp with `HELLO_EVENTS_H3`,
                  web::h3 and no web::ipv6, simulated host) and its twin
                  `hello_web_events_h3_twin`'s "on an IPv4-only socket a QUIC client's
                  connection, handshake and requests name its IPv4 address"; the mutant
                  that drops the path dies there.
        - [x] A server request on the native stack ends when its response's last byte is
              handed to the device, and a connection is an operation (decision 0244 A1).
              The owner (2026-12-24): "on native stack, that'll be weird for the request
              times to include the ACK. i think it's useful info but the higher-value
              option is actually going to be (for HTTP at least) the moment the bytes are
              queued up to be put on wire." Claude's reading: the request ends when the
              stream's SND.MAX (`tcp_stream::send_marks`) reaches the written mark taken
              when `http::connection` calls the handler's `response_written()` (a
              defaulted hook); if it is not there yet, the host's tap in front of the
              stack's transmit function (`stack::swap_transmitter`, no poll) reads the
              marks again at each frame until it is, and comes out when nothing waits. A
              response that waits adds a "sending {status}" step; Linux sockets end at the
              write. hello_minimal and web_app_uefi +0 on kvm-x86_64 and qemu-aarch64. A
              connection (category `net`, accept to close, "closed after {n} requests") is
              the parent of its handshake and its requests, so the display's concurrency
              comes from the connections, which is honest. Tests: netstack_test's "a
              stream's marks ..." and "a transmit function put in front ...";
              hello_web_events_twin's "a request ends when its response's last byte is
              sent ...", "a response larger than the congestion window ..." and "a second
              response that waits ..."; hello_web_h3_twin's "on port 80 a request is its
              connection's ...".
          - [x] The acknowledgment is shown on the native stack (2026-12-26): after a
                request's end, a progress record "acked at {elapsed}" of the same
                operation when the peer's acknowledgment reaches its response's last byte
                (TLS's: the sealing record's). `net::receive_loop` takes an `after`
                callable it calls after each frame the stack took (`no_input_hook` by
                default: no call), and `basic_sim_network<P, After>` the same for a twin;
                the UEFI image and the Hyper-V virtio-net build with the event log pass
                `web_host::input_tap` (`host_input.hpp`), which `deliveries` sets only
                while a sent end waits for its acknowledgment. A Linux socket's host, and
                any host whose loop is given no tap, shows none (hyperv's netvsc too). The
                zoned display adds the text to the ended line past a comma ("200, acked at
                82.000 ms"), and `waterfall.js` draws a tick in the lane at its time
                (3,551 bytes of 3,584: its header comment shortened). Tests:
                `hello_web_delivery`'s five acknowledgment cases (first reaching frame,
                two responses and a reused slot, close before it, no tap, never sent),
                `hello_web_events_twin`'s "with the receive loop's input tap ..." (the
                time between a round trip and a round trip plus the client's delayed-ACK
                bound after the end; none without the tap), `netstack_test`'s "a receive
                loop calls its hook once ...", `canvas_zoned_test`'s "a progress after an
                operation's end ...", `test_screenshots_dashboard`'s "an ended request's
                acknowledgment is a tick ...".
            - [x] The console leaves the acknowledgment out: it is an aside
                  (`operation::aside`, `log::site::aside`), which the console sink prints
                  only with `console_options::asides` and text_grid's log sinks never
                  draw; `/log`'s sink sets it, so the panel still draws its tick, and the
                  zoned display still shows it on the ended line. The lead (2026-12-26):
                  it stays in `/log`'s events and on the display, but the console's text
                  log leaves it out, as it leaves out quiet statuses. Console lines per
                  native-stack request: one fewer (none for the acknowledgment). hello_web
                  +24 symbol bytes on kvm-x86_64 (console_sink::write +16), +28 on
                  qemu-aarch64; hello_minimal and web_app_uefi +0 on both. Tests:
                  hello_web_qemu's check_acked (the console holds no "acked at" line,
                  `/log` carries one for a GET / made while it streams; one kvm-x86_64
                  run, 22.9 s), log_operation_test's "an aside is a progress record the
                  console prints only when asked for asides", text_grid_log_test's "an
                  operation's aside draws no row ...", hello_web_events_twin's "the live
                  log's sink writes an aside the console leaves out, and no status" and
                  the input-tap case's `aside` check.
          - [x] A request's steps are quiet statuses (decision 0244 A2), its line's state
                on the display, which the console and /log leave out (2026-12-26): a
                streamed request says "streaming" from its start (a held stream's line no
                longer shows "…" for its life), and a pulling handler's request with a
                body "reading body" as its handler is called. `logged_handler` tells the
                events' optional `request_step(op, step)` (`request_step` in
                `request_log.hpp`; `request_counter` passes it on); events without it
                compile none of it. Tests: hello_web_events_twin's "a streamed request
                says it is streaming ...", hello_web_twin's "a posted item's request says
                it is reading its body ..." (hello.cpp's POST /items, through
                `web::metrics`' counter). An HTTP/3 request's head names no body framing,
                so its POST shows no step.
            - [x] Closed without the change (the lead, 2026-12-26): a buffered handler's
                  "reading body". Its body is read before the request's operation exists;
                  the alternative, starting the operation at the head, would change every
                  server's order to serve the log.
            - [x] Closed without the change (the lead, 2026-12-26): the handler "waiting".
                  A waiting record would cost one more record on every awaited request, in
                  the burst that already filled the ring once; telling a real suspension
                  apart would need a resume from inside `await_suspend`.
          - [x] HTTP/3's QUIC connections are operations, as the TCP server's are: "QUIC
                client {peer}" (category net) from the turn after its first Initial to its
                closing or draining ("closed after {n} requests"), the parent of its QUIC
                handshake and of its requests (`h3_handshakes.hpp`'s record holds a
                `connection_watch`; `h3_told` derives from the logged handler and gives
                each call its connection from http3's new `stream_started(conn, stream)`
                hook). A slot another client takes ends the first's connection. With the
                rest of the 2026-12-25 batch (items j2, j3 and j4 of it): hello_minimal
                and web_app_uefi +0 on kvm-x86_64 and qemu-aarch64, hello_web +3,574
                symbol bytes on kvm-x86_64 (+3,535 on qemu-aarch64), hello_web_events +75
                (+12); `hello_web.efi` 1,817,088 to 1,822,720 bytes. Tests:
                hello_web_h3_twin's "an HTTP/3 connection is an operation, the parent of
                its handshake and of its requests ..." and "each QUIC connection counts
                its own requests ...".
          - [x] A slow console no longer costs the display and the live feed their
                records. The routes' burst, with the QUIC connections' lines in it,
                filled the image's log ring behind the paced console, the drain's one
                sending sink, so every sink lost records and the zoned display marked
                its lines unknown. main's image dropped too: 14 ring-drop warnings in one
                run, 20 at the HTTP/3 commit. The console now sits behind a queue of its
                own (`log::queued_sink`, 64 records from the page heap, sent by its task
                beside the drain); it drops and announces only its own lines ("dropped N
                records: this sink fell behind"). hello_web +1,771 symbol bytes on
                kvm-x86_64 (`hello_web.efi` 1,822,720 to 1,824,768 bytes), hello_minimal
                and web_app_uefi +0. Tests: log_queued_test's
                four cases (a slow sink awaited by the drain makes the ring drop for the
                sink beside it, behind its queue only it drops, its notice where the gap
                is, a failing send); hello_web_qemu's `check_ring_kept` (no ring-drop
                warning on the console through the routes, `/fail` and the clock's
                requests), after a wait for the console to send its queue before `/fail`
                (`wait_settled`), whose lines it must show.
            - [x] The console's queue is a run-time option of the host's event-log part,
                  as the owner's run-time configured limits ask (2026-12-16):
                  `web::event_log_at`'s `console_records` (64 unless set), which its
                  `valid()` takes from 1 to the most records whose bytes a `size_t` holds;
                  the UEFI part builds `web_host::console_queue` (common, so tested
                  hosted) of that many from the page heap, or none with a console line
                  when the option is not valid. hello_web +233 symbol bytes on kvm-x86_64
                  (the line and the count; +184 on qemu-aarch64), hello_web_events +234
                  (+156); hello_minimal and web_app_uefi +0 on kvm-x86_64 and
                  qemu-aarch64. Tests: hello_web_console_queue's 5 cases; hello_web_qemu
                  boots the default.
                - [ ] The console line for an option that is not valid is printed by no
                      test: no image is built with such an option (the queue it builds,
                      none, is tested hosted).
          - [x] HTTP/2 requests on the native stack end when their own response's last
                byte is sent, as HTTP/1.1's do: http2's server tells a handler with
                `response_written(stream)` each stream once the write carrying its
                END_STREAM (or an orphaned task's reset) is done, and `stream_started`
                each call's stream before it; a handler without them compiles to the same
                code. The host holds each request's end by its stream and arms it at its
                own stream's tell (`deliveries::written(conn, stream)`), so one stream's
                answer no longer ends another's. hello_minimal and web_app_uefi +0 on
                kvm-x86_64 and qemu-aarch64; hello_web +2,449 symbol bytes on kvm-x86_64
                (+1,284 on qemu-aarch64), hello_web_events +1,227 (+1,024), most of it the
                connection status's count noun. Tests: http2_told_test's "each call is
                told its stream first ...", hello_web_events_h2_twin's "each HTTP/2
                request ends when its own response's last byte is sent ...".
            - [x] Every stream that ends before a flush waits for it to be told: the held
                  ids are a table from the connection's memory, eight at first and doubled
                  as more end (no fixed array; kept for the next flush, given back with
                  the connection); only a stream that finds it full and the memory
                  refusing to grow it is told at once, a flush early, those held still
                  after. Tests: http2_told_test's "twenty streams ended before one flush
                  are each told after it, none early" and "when the memory refuses a
                  larger table, ...".
            - [x] HTTP/3 requests end when the packet carrying their response's FIN went
                  to the socket: quic's driver tells a handler with `sent(connection&)`
                  after each turn's send loop, http3's watched turn passes it to a watch
                  that has it, and the host's watch then arms each held end whose stream
                  `quic::connection::send_ended` (new: Data Sent, Data Recvd or reset)
                  says is done (`deliveries::written_if`; a QUIC connection followed with
                  `connection_watch::follow_told`, sent once told, needs no tap). Test:
                  hello_web_h3_twin's "an HTTP/3 connection is an operation ..." (with a 2
                  KiB client window, `/waterfall.js` ends a round trip after `/`, which
                  ends in the turn that answered it).
          - [x] Over TLS a request ends when the TLS record holding its response's last
                byte is sent: tls-stream's pump hook (`stream_state`'s fourth parameter,
                `tls::no_pump_hook` by default: no byte, call or branch) is told each seal
                (`sealed(n, queued)`: the plaintext and where its records end in `out`)
                and each transport write (`written(taken)`), after it returns, and the
                event log's `tls_pump_marks` (delivery.hpp; an HTTPS host's slot takes it
                only with the event log) places the seal holding the response's last byte
                in the transport's byte stream: at that seal the end's target is that
                place's TCP sequence number (the written mark plus what the transport has
                still to take: TCP carries the TLS stream's bytes alone), so a frame TCP
                sends inside the pump's write ends it too. The lead's decision was the
                pump-write completion hook as a template knob, with the end at the TCP
                mark of the pump write that carried the last record; the seal's place is
                finer, the same hook. What can still delay an end: a seal takes all the
                plaintext held, so a response sealed into one record with the next's first
                bytes (pipelined, or HTTP/2's other streams) ends with that record, by at
                most `plain` (4 KiB) late, never early; the client cannot open the record
                sooner (delivery.hpp's header comment, the web-host README). The wire is
                unchanged. hello_minimal and web_app_uefi +0 on kvm-x86_64 and
                qemu-aarch64; hello_web +871 symbol bytes on kvm-x86_64
                (`arm_if`'s TLS instantiation 588, `fill_queue` +82; +536 on
                qemu-aarch64), hello_web_events +809 (+496).
                Tests: tls_stream_test's "the pump's hook is told each seal ..." and "...
                counts a transport write that takes part of `out`"; hello_web_delivery's
                seven cases (two pipelined responses sealed together end no earlier than
                their seal's TCP place, one sealed apart at its own inside the write
                carrying both, a part write, a frame sent inside the pump's write, a part
                seal, a close); hello_web_events_h2_twin's interleaved case (`/` ends with
                the record it shares with `/big`'s first frames, a round trip later than
                the TCP mark when told).
          - [x] Each stack has a tap of its own (2026-12-26): `deliveries` keeps a
                `stack_tap` per stack a held end was on (from a page-backed pool, made at
                that stack's first held end and kept until the deliveries go), on its
                stack while one of its connections is watched, so a connection on a second
                stack while the first's tap is on ends its request at its own written
                mark, not at the answer; `hold()` refuses only when a pool does. Test:
                hello_web_delivery's "connections on two stacks are held at once ..."
                (each end by its own stack's frame, each tap off with its stack's last
                end, a slot reused on the other stack). No host of hello-web runs two
                stacks today (per-core stacks are the user it is for), so no twin case.
        - [x] The part-3 trial frame's polish: a connection's line counts "1 request" and
              "closed after 1 request" (`requests_noun`); the two "live" HTTP bars beside
              a Web zone saying idle were ended bars, drawn at the alpha a live one nearly
              had: an ended bar is now fainter and a live one has a bright head at its
              growing end, so the lane and the zone agree (canvas_zoned_test's "a live bar
              has a bright head ..."). A trial retake then showed a live NET bar hidden in
              "+2" behind two ended ones (the waterfall busy, each lane one sub-row): a
              live bar past the drawn sub-rows now takes an ended bar's row, never a live
              one's ("a live bar past a lane's drawn sub-rows takes the row of an ended
              one", "... takes no row a live bar holds").
        - [x] Part 2's leftovers: the UEFI host's zoned sink is built in pages of its own
              when the display opens (`zoned_screen`, placement new; given back with the
              back buffer at its end), not in a `std::optional` in .bss; `srgb_of` is 1 KB
              (a linear value's top 10 bits) and `srgb_code` refines it to the nearest
              code by at most `srgb_steps_up` comparisons (4); the waterfall's and zones'
              distances are `canvas/zoned_layout.hpp`, which zoned_draw.cpp draws by and
              screen_text.py reads (`load_layout`). hello_web on kvm-x86_64 against the
              merge base, with items 1 and 2: .bss -36,864, .rodata -3,008 (srgb_of
              -3,072), .text +2,640; qemu-aarch64 .bss -36,864, .rodata -2,992.
              hello_minimal, web_app_uefi and hello_web_events (no display) unchanged by
              it. Tests: canvas_test's "every linear value goes to the code ... nearest",
              test_screen_text's "the distances are read from the canvas header".
        - [x] One GIF frame (of 87) showed "1 in flight" while the Network zone showed two
              live lines, the next frames agreeing: the count is right
              (canvas_zoned_test's "operations live at once ..."), but `paint` copied each
              part to the framebuffer as soon as it drew it, the status bar first, then
              the waterfall (the slow part), then the zones, so a screendump between them
              showed this frame's count over the last one's rows. A frame's parts are now
              queued and copied in one pass once it is drawn whole, rows that follow one
              another as one rectangle (`zoned_stats::copies`). Test: canvas_zoned_test's
              "a frame reaches the screen in one pass once it is drawn whole ...".
          - [ ] A screendump during that copy pass can still mix two frames (GOP's
                framebuffer has no page flip); the pass is a few row copies long, against
                the whole frame's drawing before. Not reproduced either way: the next
                retake's frames are read for it.
      - [x] Frame cost (canvas_bench, linux-clang, i7-4810MQ): a frame with one live line
            193,387 ns, a still frame 228 ns; at the paint task's 20 frames a second while
            something is live, about 0.4% of a core per live line.
        - [x] The text grid's log stays shown and tested on a display: hello_web_events
              selects `DISPLAY` without web::zoned_display, so its display is
              text_grid::log_sink's grid, and hello_web_events_qemu (`--display`, q35's
              VGA at 1280x800, AArch64's ramfb) checks its screendump against the
              console's lines pixel for pixel (hello_qemu_test's check_screen_shows), its
              status line a host's with no NTP and a row a fetch's 200. hello_web (and the
              Hyper-V image) keep the zoned display.
          - [x] The console no longer drops lines in the test's burst (ten `/log` reads
                back to back), which made every run fail on main at 9b93861d7 (the replay
                against a screen that had the dropped lines): `log::queued_sink` lets a
                record its console prints nothing for (a status, an aside) go without a
                slot (`prints`), which took the burst's drops from 39 to 9, and
                hello_web_events' option sets `console_records` to 128, at 115,200 baud
                about 70 lines behind there. check_screen_shows now fails with "the
                console dropped N records: the replay can't stand for the screen" after a
                drop notice, before comparing cells. Tests: log_queued_test's "a record
                the sending sink prints nothing for takes no slot ..." and its twin
                without `prints`, the console's and the paced console's `prints` cases,
                hello_web_events_qemu.
        - [x] The README's GIF and screenshots retaken (2026-12-25, at ed4384346, after
              j4 and j5's busy share; 0.4 s a frame, as 0.33 s made 1,011,442 bytes, over
              MAX_GIF_BYTES): event-log.gif 815,257 bytes, 56 frames. Read with
              screen_text before the commit: near the end the Network zone holds four
              live connections (the HTTP/1.1 client's at "5 requests", the HTTP/2 one at
              "10 requests", the two `/log` streams'), the Web zone two held `/log`
              streams, the status bar "6 in flight   9% busy   19 served", and the Time
              zone ten whole NTP lines (no "dela…"); dashboard.png shows the operations
              panel. The README's, the showcase's and docs/README.md's captions say so.
        - [x] The frame's cost and rate measured on the kvm-x86_64 image itself: the UEFI
              host serves the paint task's counters as /metrics' `display` object
              (`frames`, `still`, `frame_ns_max`, `frame_ns_mean`; `fill_display` from
              canvas::zoned_stats, only with web::zoned_display and a display), and
              hello_web_qemu prints them once, from its idle /metrics request, with the
              rate over the uptime; the image prints no recurring line. One run on
              kvm-x86_64 (2026-12-26): 419 frames in 21.5 s (19.5 a second), longest
              6.38 ms, mean 1.96 ms, 0 paints that found nothing. hello_web +689 symbol
              bytes on kvm-x86_64 (+636 on qemu-aarch64); hello_minimal, web_app_uefi and
              hello_web_events +0. Tests: hello_web_twin's "/metrics' display object
              carries the paint task's frames ...", hello_web_qemu's check_display.
        - [x] The pictures retaken on the live network after the j5 and j6 batch
              (2026-12-26, at 147c5752e, under the measurement lock, load 0.92 at the
              start and 5.20 at the end; `screenshots.py --live-net`: pool.ntp.org
              resolved to real pool servers, time.home.arpa to the LAN's time server, no
              added delay): event-log.gif 893,242 bytes in 43 frames, opening on the
              boot's timeline and ending with the QR code of the guest's own address under
              QEMU's NAT, the dashboard open in a browser through the traffic (its
              stream's row marked "you" in frames 12 to 19); dashboard.png with the page's
              own rows marked "you". No shown path, on the display or the page, holds the
              page's tag, and the page's log leaves out the console's asides ("acked at",
              the boot's steps). The captions in SHOTS, docs/README.md and the showcase,
              and the website's reader of the last frame (eight lanes, the QR corner),
              follow. The 2026-12-25 batch changed what they would show: a fetch's DNS
              lookup drawn under its fetch, a body route's handler under its request, an
              HTTPS connection's handshake and requests under it, each HTTP/3 connection a
              line of its own in the Network zone with its handshake and requests under
              it, an HTTP/3 request ending when its FIN went, the GIF's "in flight" count
              taken from a frame drawn whole, and the browser panel's bars on free
              sub-rows with times kept across the uptime-to-UTC switch. The README's, the
              showcase's and docs/README.md's captions are rewritten with the retake. The
              2026-12-26 observation batch changes them too: an HTTPS request's bar ends
              when the TLS record holding its response's last byte is sent; a request's
              line on the native stack gains ", acked at T" and its lane a tick at the
              client's acknowledgment (the display and the browser panel); a streamed
              request's line says "streaming" and a posted item's "reading body" while
              they last; and the server panel's /metrics table gains a "display" row (the
              paint task's frames, longest and mean frame).
    - [x] (j4) The browser: the dashboard's operations panel (`waterfall.js` at
          `/waterfall.js`, 3,551 bytes, held to decision 0116's 3,584 by its generated
          header's `static_assert`) draws the display's lanes and zones from `/log`'s
          events, which already carry what it needs: each line as the console writes it,
          an operation's mark, id, elapsed time and parent (`vtr/log/console.hpp`). So
          `/log` gained nothing, and a build without the event log has neither route. By
          the display's rules: a lane per category, a bar per operation over the last 4 s,
          whole with a bright head while live, at 0.3 once ended, 3 sub-rows and "+N", "N
          live"; the Web, Network and Time zones, a row per operation or event with its
          mark (ring, check, cross, dot), what its end said and its time, a live row kept
          when a zone trims to 9. Colours from the theme's `--lane-N` and `--track`
          (colors.cpp's sheet gained `track` and `lane`). hello_web against the merge
          base, with the batch's other items: kvm-x86_64 .text +3,568, .rodata +2,656,
          .bss -36,864; qemu-aarch64 .text +2,048, .rodata +2,664; hello_minimal and
          web_app_uefi +0 on both. Tests: test_screenshots_dashboard's "the operations
          panel draws the log's operations by lane and zone" (console lines over a
          stand-in `/log` in headless Chromium: each zone's rows, a live bar's pixel, an
          ended bar's 0.3 blend, an empty lane's track) and "... needs its script";
          hello_web_twin's "the operations panel's script is served as JavaScript ...".
      - [x] `dashboard.png` shows the panel (the retake at ed4384346), and its caption in
            `screenshots.py`'s SHOTS names it.
      - [x] A live bar takes the first sub-row no bar, live or ended, holds at its start
            (an ended bar holding its row until 60 ms past its end, the 6 px a short one
            is drawn), else "+N": no bar is drawn over another. Test:
            test_screenshots_dashboard's "a live bar takes a sub-row no bar holds at its
            start, ended ones included".
      - [x] A stream that switches from uptime to UTC (NTP's first step) keeps its bars:
            at the first line in the other base every bar and live row moves by the
            difference between that line's time and the page's clock, so each stays where
            it was against now (`waterfall.js` 3,523 bytes). Test: "bars keep their place
            when the times go from uptime to UTC" (a bar ended across the change, one
            started after it, a live row's elapsed time).
    - [ ] (j5) The extras the lead proposed for M5 (2026-12-24, after the owner's "can it
          be even better?"): a QR code for `http://vtr.local` on the display, with a
          visitor's own request highlighted when it lands; the core's busy share beside
          the in-flight count ("41 in flight, 3% busy", from the executor's halts); a
          selected request's causal chain highlighted (parent ids); boot as the first
          screen's timeline, then the live view; what a live operation waits on
          ("timer, 180 ms left"). Later, not M5: fault toggles in lab builds only, h2 and
          h3 streams drawn inside their connection's bar, pause and rewind on the page,
          a memory gauge.
      - [x] The busy share: with web::zoned_display the UEFI host's run loop runs over
            `web_host::timed_idle` (`busy_meter.hpp`), which times each idle wait (the
            halt) on the stack's clock, and the zoned status refresh gives the sink the
            share of each second spent outside them (`busy_share`, rounded);
            `zoned_sink::busy` draws "N in flight   X% busy   M served". A NIC with its
            own run loop (Hyper-V's) leaves the meter unstarted, and the bar shows no
            share, never 0. hello_web on QEMU reads "0 in flight   3% busy   51 served".
            Bytes, hello_web against the merge base after item 6: kvm-x86_64 symbols
            +1,479 (draw_status +959, the timed event loop +66 net); hello_web_events,
            hello_minimal and web_app_uefi +0 from it. Tests: hello_web_twin's "the
            display's busy share is the time outside the run loop's idle waits ...",
            canvas_zoned_test's "the status bar shows the busy share ...",
            hello_web_qemu's ZONED_COUNTS (screen_text's new `read_counts`).
      - [x] The causal chain: with `zoned_config::chain` (hello-web's `display_look`) the
            display marks the newest request's chain, the newest start in a served lane
            not under another request, the operations it runs under and those under it,
            by the records' parent ids, each a strip of its lane's colour at its row's
            left edge. The dashboard's zones (`zones.js`, from `waterfall.js`) mark the
            same chain from the "(in #N)" parents `/log`'s lines name, for the row pointed
            at or clicked. Bytes, hello_web against the chain's merge base: in_chain +585
            / +460 and draw_row +528 / +388 (kvm-x86_64 / qemu-aarch64); hello_minimal and
            web_app_uefi +0 on both. Tests: canvas_chain_test (5 cases),
            test_screenshots_dashboard's "a row pointed at or clicked marks its chain by
            the parents the lines name", hello_web_qemu's check_chain (of the Web zone's
            requests the newest alone is marked, a tie of starts in one millisecond
            taken as one), screen_text's `chain`.
      - [x] The QR code: `libraries/formats/qr` encodes ISO/IEC 18004 byte mode at every
            level and version, its mask chosen by the penalty rules, at run time and in
            a constant expression (its README). With `zoned_config::scan_code`
            (hello-web's `display_look`), the display draws a version 2-M code of
            `http://` and the leased IPv4 address in the waterfall's right corner, encoded
            again when the lease changes and blank without one, captioned with the name
            mDNS answers for now (`vtr.local`, or `vtr-2.local` once renamed). The
            console's display line ends `, code 160`. The address, not the mDNS name:
            a phone's browser that resolves no `.local` still opens it. Bytes, hello_web
            against the merge base (qr's encoder, the corner and item 1's +24/+28
            included): kvm-x86_64 symbols +21,341, qemu-aarch64 +16,444; hello_minimal
            and web_app_uefi +0 on both. Tests: canvas_scan_test (5 cases);
            hello_web_qemu's check_scan_code, which reads the code back from the
            screendump (screen_text's `read_code`, a decoder of versions 1 and 2) and
            compares it with the status bar's address, and the caption with the name;
            test_screen_text's ScanCodeReadTest, over a symbol libzbar also decodes.
        - [x] The sink's code is a part the host gives: `canvas::scan_corner` (the code
              as a `qr::modules` view and its caption), which `zoned_sink::scan_code`
              takes by pointer, so a sink without `scan_code` holds 8 bytes of it:
              `zoned_sink` 36,856 to 36,744 bytes on x86-64 (GCC).
          - [x] The sink holds no pointer to the corner: the host gives its `scan_corner`
                to each paint (`zoned_sink::paint(now, corner)`, `dirty(corner)`,
                `canvas::paint`'s last argument), and `zoned_sink::scan_code` is gone.
                `zoned_sink` is 36,744 to 36,736 bytes on x86-64 (GCC and Clang,
                `probe.py --sizeof` against origin/main) with or without `scan_code`, and
                36,688 both ways on Cortex-M (the pointer lay in padding). A
                `[[no_unique_address]]` member chosen by the feature, the alternative,
                would need the sink to be a template over `scan_code`, a run-time field of
                its config today. hello_web, which shows the code, .text -208 on
                kvm-x86_64 (`draw_code` -16, `draw_frame` +0, the paint task +16 among 21
                names; symbols -214) and +0 on qemu-aarch64 (symbols -316); hello_minimal
                and web_app_uefi link no canvas. A sink without `scan_code` reads no
                corner it is given (`canvas_scan_test`'s "a config without scan_code"),
                and the paint task draws a corner changed after a frame before the status
                is due (a new case); five mutation entries killed.
        - [x] A symbol type bounded below version 7 links no `draw_version` (`if
              constexpr` on the bound): hello_web -446 bytes of it on kvm-x86_64, -396 on
              qemu-aarch64.
        - [x] With no IPv4 lease and `web::ipv6`, the corner holds `http://[` and the
              global or ULA address `]/` (byte mode, version 3 at L; the corner 168 high
              while it is shown, laid out and drawn again, then back to 152); bound 3 only
              in an image with `web::ipv6`. Claude's decision: a 169.254/16 address counts
              as no lease, and with no IPv6 address either the corner still holds its
              code, as before (a phone on the link can open it); no code only with no
              address at all. The lead kept it at the merge: a phone on a link with no
              DHCP self-assigns a 169.254/16 address too, so the code still opens the page
              (the alternative, a blank corner, was the brief's wording). Cases:
              canvas_scan_test's version 3 cases at 1280 by 800 and 800 by 600 and its
              blank corner, `hello_web_qemu`'s IPv4 code, and `hello_web_qemu_ipv6_code`
              (dnsmasq ignores DHCPv4; the code, read back with screen_text's decoder, now
              of versions 1 to 3, is `http://[SLAAC]/`, 19.7 s on kvm-x86_64). Against the
              batch's base (`footprint.py diff --symbols`, all of the batch): hello_web
              .text +560 on kvm-x86_64 and +0 on qemu-aarch64; hello_minimal and
              web_app_uefi +0 on both.
      - [x] A visitor's own request highlighted: the dashboard tags itself (seven base-36
            characters from `crypto.getRandomValues`) and adds `?you=` to every request it
            makes, `/log`'s included; the routes ignore the query, so no answer changes.
            `zones.js` says "you" on the rows that carry the page's tag, and the display
            does the same from the records alone (`zoned_config::visitor_key`,
            `visitor_stream`): the visitor is the tag of the newest stream request in a
            served lane, so two pages behind one address are told apart. Bytes, hello_web
            over the chain's commit: +1,458 / +1,752 (kvm-x86_64 / qemu-aarch64);
            hello_minimal and web_app_uefi +0. Tests: canvas_visitor_test (4 cases),
            test_screenshots_dashboard's "the page tags its requests and its zones mark
            its own rows you", hello_web_twin's tag case, hello_web_qemu's check_visitor
            (a tagged stream and GET /metrics the visitor's, an untagged one from the same
            address not).
      - [x] Boot as the first screen's timeline: with web::zoned_display the UEFI host
            records the boot's steps as `cat::boot` asides (`log::logger::aside_at`), each
            at the instant it happened: the platform ready with its memory (at the
            platform's own "boot:" total, `host_boot.hpp`), the NIC up (when its bring-up
            returned), the listeners (when the drain starts), the first address, and with
            web::ntp the clock synchronized (at NTP's first adjustment). `/log` and the
            display show them, the console none (it printed those steps itself); one
            record each per boot, none per request. hello-web's BOOT lane is in the Web
            zone, so the first screen is the timeline until requests push it out; the
            dashboard's panels have the lane too. Bytes, hello_web against the merge base
            with items 1 to 6: kvm-x86_64 symbols +27,335 (+2,992 over the stage before
            this item and log.js's; `push<at_stamp>` +646), qemu-aarch64 +22,080 (+2,700);
            hello_minimal and web_app_uefi +0 on both. Tests: log_operation_test's "an
            aside event carries the instant it is given ...", test_screenshots_dashboard's
            "a boot step is a row of the web zone ...", hello_web_qemu's check_boot_screen
            (the first screen's BOOT rows in order) and check_boot_log (`/log`'s boot
            lines in order, the platform's and the NIC's at the instants the console
            printed, the clock's within 10 ms of NTP's adjustment line, none on the
            console), on kvm-x86_64 and qemu-aarch64.
        - [x] The address's and the clock's steps are recorded once each whatever the lease
              and the clock do next: the flags are `web_host::boot_steps`
              (`common/.../boot_steps.hpp`, which host_log.hpp holds with
              web::zoned_display), tested hosted in hello_web_events_twin: "the address's
              boot step is recorded once when the lease is renewed, lost and bound again",
              "a lease lost before the first address records no step until an address is
              bound", "the clock's boot step is recorded once, at its first
              synchronization".
        - [x] A Hyper-V machine records the "platform ready" and "NIC up" steps:
              `hello_web_hyperv` is built with `VTR_WEB_HOST_EVENT_LOG`, as vtr_app's
              EVENT_LOG builds hello_web, so uefi.hpp's start notes the NIC; and
              host_boot.hpp's `platform_ready(clock)` puts the platform's stage counter on
              the stack's clock where that is not the platform's (decision 0208's found
              machine): it reads both clocks and places the step as long before the
              host's reading as the counter is before the CPU's. The machine's console line
              says how far Hyper-V's clock reads from the CPU's ("reading the CPU's clock
              -23.104 ms"), and `check_boot_log` adds it to the "boot:" total before its 2
              ms check, which now runs on Hyper-V too. With the boot screen passing, the
              busy share failed on both machines: found_nic's own run loops now time their
              idle waits (run_loop's `Timed`). `hello_web_hyperv_qemu` and
              `hello_web_hyperv_on_kvm_qemu` pass on kvm-x86_64 (30.0 s, 28.8 s).
          - [ ] netvsc's loop times its idle waits too, but no QEMU test runs it (QEMU offers
                no network adapter on its VMBus): its mutation entry is an expected
                survivor in `platforms/hyperv-x86_64/tests/mutations.json`.
        - [x] `hello_web_hyperv_dns6_late_qemu`'s "the responder was not told of fd00:…
              within 5 s" was the test's: in the failing run (the (j8) worker's log) the
              routes were checked while the responder's claim of the lease's address was
              still announcing, so its own announcement timer woke it at +9.367 s, it read
              the SLAAC address before the host's IPv6 hook did (the hook's console line at
              +9.496 s), and its "#3 cancelled" line fell between the address set and the
              new claim, which `check_announced_late` does not allow. Not seen again in 10
              runs on main before the change. `scenario_dns6_late` now starts RAs once every
              claim on the console has ended (`wait_claims_ended`), the premise its check
              states. After it, 5 of 5 each: `hello_web_hyperv_dns6_late_qemu` (18.0 to 23.8
              s), `hello_web_hyperv_on_kvm_dns6_late_qemu` (18.3 to 19.5 s),
              `hello_web_qemu_dns6_late` (18.0 to 20.1 s). The PC's four failed logs of
              2026-12-25 show the same order (the address "(2 of 3, added)", "#3 (2.7 s)
              cancelled", a new claim, within 0.3 s); the lead chose the test's premise
              over widening `check_announced_late`'s pattern, which would also pass a
              responder that missed the address.
        - [x] On qemu-aarch64's 800x600 screen the boot steps show with their times.
              Measured first: the Web zone held the five steps and its 744-pixel rows
              had no start column (rows under 900 had none). A row from 700 to 900
              pixels now shows its start to the second, in 9 glyphs, with the narrow
              state, so the label keeps 38 glyphs; only rows under 700 (beside a zone or
              the stacked code column) have none. `hello_web_qemu` on qemu-aarch64 reads
              the starts `+5`, `+5`, `~08:12:13`, `~08:12:22`, `~08:12:23`, in order
              (29.3 s). Cases: canvas_scan_test's 800-wide case, test_screen_text's
              short-start row. The pictures (1280 by 800) do not change: no retake.
      - [x] What a live operation waits on ("timer, 180 ms left"), the lead's proposal
            (j5): the hook's shape (decision 0244 amendment A4, proposed) and the waits
            of the DHCP lease, the mDNS claim, DNS lookups, TCP's connect and send,
            HTTP/2's flow-control credit and TLS's reads. Each library defines a `wait`
            and an optional concept (`dhcp::wait_host`, mdns's observer,
            `dns::lookup_watch`, `net::tcp_watch`, `tls::read_wait_hook`), called under
            `if constexpr`, and an HTTP/2 handler's `window_waiting` and `window_waited`.
            The gaps are the unticked sub-items below.
            - The log writes `op.wait<S>(until)` as an aside marked `site::wait`.
            - The display (canvas's zoned_sink) and `/log`'s dashboard (zones.js) show
              "probe 1 of 3 · timer, 180 ms left", counting down at each paint. The time
              shown is the armed timer's deadline, and none is shown under a millisecond.
            - The console and the text log leave waits out. The operation's next record
              takes a wait away. A wait that ends while its operation goes on (a TCP send
              wait, an HTTP/2 window wait, a TLS record's rest) also writes its end
              (`op.waited()`, "resumed"), which the display reads at once and `/log`'s
              feed skips at intake (`log_feed_sink`), so it takes no slot of the ring.
            - Tests: `log_wait_test` and `canvas_wait_test`; dhcp's and mdns's cases;
              `dns_test`'s and `dns_order_test`'s watched lookups; the twins' claim rounds
              and the NTP lookups' waits, and the NTP lookups' rounds on a link losing
              20 % (`hello_web_twin`, six seeds: each round's wait once, 2.0 s then
              4.0 s); `hello_web_dashboard_waits`; `hello_web_qemu_no_rtc` reading the
              lease's "offer, 5.0 s left" from the screen. It reads the "offer" wait
              because a normal boot shows no wait reliably: each passes before a paint can
              catch it.
            - [ ] `zoned_sink` grows 40 bytes a line for the wait, whether a program's log
                  writes waits or not. The alternative, as for the corner pointer: a
                  `[[no_unique_address]]` member chosen by the feature, which would need
                  the sink to be a template over it.
            - hello.cpp asks for `web::live_log{.records = 128}`, 64 lines more at 320
              bytes, 20 KB of page heap in hello-web alone. The default ring was near full
              by the lease on kvm-x86_64: about 53 lines before "address". The boot's
              twelve waits pushed the boot lines out of the replay that
              `hello_web_qemu`'s BootWatch reads.
            - [ ] `hello_web_qemu`'s BootWatch relies on /log's ring still holding the
                  boot's lines when it connects, after the lease. One slower lease or more
                  NTP traffic before it removes that margin, at any ring size. The test
                  should read the boot lines as they happen, or the feed should keep them.
            - [x] TCP's send window and connect's SYN-ACK wait. tcp's core gives
                  `retransmit_deadline()` and `persist_deadline()`. netstack has
                  `net::tcp_wait` and `net::tcp_watch` (`vtr/net/tcp_waits.hpp`), with
                  watched overloads of `tcp_connect` and `tcp_stream::write`, and
                  `tcp_stream::send_wait()`. `dns::connector::connect_watched` and
                  `io::legacy_stream_source` pass a watch on; `web`'s reported fetch is
                  its connect's watch (`fetch_hook::connect_waiting`). The host writes
                  "SYN-ACK, 1.0 s left" on a fetch's operation. It writes "peer's window"
                  or "acknowledgment" with its timer's deadline on a request whose
                  response the transport holds unsent, once, after its "sending" step, and
                  that wait's end once, at the first look after it ends: a wait for the
                  peer's window when the transport no longer says it is closed (a
                  zero-window probe's byte is no end), one for acknowledgments when the
                  sent mark moves. A send that ends the response ends the wait with it.
                  Tests: `netstack_watch_test` (3 cases), `dns_connect_test`'s watched
                  connect, `web_fetch_test`'s, `hello_web_delivery`'s, and four
                  `hello_web_events_twin` cases: on a clean link; on one losing 20 %
                  (eight seeds; the deadline told is the timer a retransmission armed, not
                  the clean link's 200 ms, on some); and a client pausing its reads over a
                  sweep of 34 runs, clean and losing 5 %, each wait and its end once.
                  Measured under the lock on kvm-x86_64, base and branch interleaved twice
                  (60 s idle, then 60 s of keep-alive GET /dashboard.js; load 0.72 to
                  1.52):
                  - busy share 0 to 1 % idle on both; under the bulk, base 39–43 and
                    37–42 %, branch 37–45 and 36–44 %;
                  - 3.00 records per request on all four runs, 13,081.7 and 13,370.4
                    records/s on base, 12,904.9 and 13,688.8 on the branch. No response
                    over the lab's tap was held unsent, so this load wrote no wait.
                - [ ] A response sent through TLS tells no TCP send wait: the sealing
                      path passes no connection to `say_sending`.
                - [ ] "peer's window" and its end are tested in `hello_web_delivery`
                      alone. In the twin the server's last write finds the window open
                      on every run of the paused-reader sweep, so its wait is for
                      acknowledgments.
                - [ ] A dual-stack fetch (`web::fetcher6`) passes no watch to its
                      connect.
                - [ ] `send_wait_of` (netstack `stack_streams.cpp`) names a wait by the
                      timer armed. No test reaches a closed window with the
                      retransmission timer armed (told "acknowledgment") or with neither
                      timer armed (told "peer's window" with no deadline). Its mutant
                      proves only the persist case.
            - [x] HTTP/2 flow-control credit. `http2::window_wait` (the stream's or the
                  connection's window, its credit, the bytes held, the deadline) is told
                  through a handler's `window_waiting(stream, wait)` from `arm_windows`,
                  once each time a response starts to wait under `window_timeout`, and its
                  end through `window_waited(stream)` from `fill_output` when a DATA frame
                  of it goes again (none for a stream reset while it waits).
                  `logged_handler` passes both on, and the host writes "stream's window"
                  or "connection's window" with the reset's deadline on the held request,
                  then "resumed". hello.cpp's handler on TCP 443 is the Alt-Svc wrapper
                  over web::metrics' counter, and each passes them on. Tests: three
                  `http2_window_test` cases, two `hello_web_events_h2_twin` cases
                  ("stream's window, 30.0 s left", nothing for /; and a client that
                  reopens the window: "resumed" a round trip on, no reset) and two
                  `hello_web_h3_twin` cases through both wrappers. Footprint against
                  6cecdd276: `http2_hello`, without the hook, +0 on linux-gcc and
                  linux-clang; hello_minimal and web_app_uefi +0 on kvm-x86_64 and
                  qemu-aarch64. hello_web's .text grew 7,056 bytes for every wait of the
                  batch on kvm-x86_64 (+6,576 before HTTP/2's) and 8,192 on qemu-aarch64
                  (unchanged by HTTP/2's). Of those, `h2_window_waiting` is 329 and
                  `arm_windows` 131 more on kvm-x86_64. With the waits' ends (TCP and
                  HTTP/2), against 90a8ece77: `http2_hello` +0 on linux-gcc and
                  linux-clang; hello_minimal and web_app_uefi +0 on both image presets;
                  hello_web .text +7,504, .rodata +1,392, .data +960 on kvm-x86_64, and
                  .text +8,192, .rodata +1,424, .data +960 on qemu-aarch64, for every wait
                  of the batch.
            - [ ] HTTP/3 flow-control credit: partial, not built. The route, agreed with
                  the lead:
                  - a quic accessor for a stream's send credit, stream versus connection
                    (quic tells only `unacknowledged(id)`);
                  - a "no progress across a sweep" rule, so that there is one record per
                    wait (`expire_stalled` restarts its deadline at every octet taken);
                  - the server comparing before and after per stream, so that no field is
                    added to `stall_sweep` for HTTP/3 users who do not want it.
            - [x] TLS: `tls::read_wait` and `read_wait_hook`. A pump hook with
                  `reading(wait)` is told before each transport read what the read waits
                  for: the peer's flight, a record's rest (the bytes held and the record's
                  length) or the next record. web-host's `tls_pump_marks` tells the
                  handshake's operation "client's flight" once, until the handshake's
                  deadline. It tells the connection's operation "rest of a TLS record" once
                  when a read stops inside a record, and that wait's end ("resumed") at the
                  next record boundary; a bulk upload gives one pair. Tests:
                  `tls_stream_test`'s read waits, and two `hello_web_events_twin` cases.
                  hello_web grew 933 bytes more on kvm-x86_64 and 817 on qemu-aarch64;
                  hello_minimal and web_app_uefi are +0.
                - [ ] The record wait names no amount: its bytes held and the record's
                      length would be stale for the later records of a bulk upload, which
                      tells one wait. A per-record amount would need one record per TLS
                      record.
            - [ ] NTP's poll: no wait row. A live operation per association would add rows
                  to the first screen. The alternative is ntp reporting its due time on
                  `queried`.
            - [ ] The fetcher's lookups (through `dns_hook`) report no waits; neither
                  does a TCP retry of a truncated DNS answer.
            - [ ] The Linux host's NTP lookups (`reported_resolver`) take the same watch.
                  No test reads them from /log.
      - [x] `hello_web_trace_names_size` holds the name table to 32 bytes a function
            (`--max-bytes-per-function`; the fixed 65,536 went, which 80,035 bytes had
            passed): the history ran 29.50 to 30.79 bytes a function from 1,584 to 2,618
            functions, and 32 leaves 1.7 times that spread. The names lost their return
            types (46 names) and their enclosing functions' parameter lists (a lambda's
            or local class's function as `()` or `(...)`; a lambda's own list and a
            constraint stay), except where two functions would then share a name (33 of
            2,618 keep the list; three instances of the router's lambda, told apart only
            by their function's parameters); a thunk's doubled `()()` went. hello_web's
            table on kvm-x86_64: 80,035 bytes (30.57 a function) to 77,945 (29.77), every
            row kept, 2,036 distinct names before and after. The option takes no
            abbreviation (an old `--max-bytes N` would read as N a function).
        - [x] The table's version 3: each function's row is three seven-bit numbers (its
              start as the folded difference from the end of the row before, its size, its
              name's number doubled plus the application's bit) in blocks of 16, each
              block's start a word before them. `name_table` searches the blocks' first
              starts and walks one block; the number reader is the line table's, moved to
              `detail/numbers.hpp` and shared. Every reader moved in one commit:
              trace_names.py (`encode`, its fixtures, `--fixture-appended` for the fuzz
              seed), `names.cpp`, the fuzz target and both seeds, throw-trace-linux's
              hand-built table, the tool's tests; `kernel_names.py` and `symbolize.py`
              read no row (the first appends what trace_names.py writes, the second reads
              the ELF). Tables, version 2 to 3, from each `.efi`'s `.vtrn` (source lines
              included): hello_web 80,231 to 61,938 on kvm-x86_64, 80,746 to 62,483 on
              qemu-aarch64; hello_minimal 22,042 to 17,281 and 22,294 to 17,483;
              web_app_uefi 26,916 to 21,369 and 27,264 to 21,703; on qemu-aarch64-kernel,
              both written from the same ELF, kernel_validate 6,783 to 5,285,
              web_app_kernel 26,708 to 20,988. `hello_web_trace_names_size` now holds 25
              bytes a function (22.98 at 2,652). The reader's code: `.text` +624 on
              kvm-x86_64 in hello_minimal and web_app_uefi, +584 on qemu-aarch64 (they had
              no line table, so no number reader), hello_web +352 and +316; each `.efi` is
              smaller in all (hello_minimal 387,584 to 383,488 bytes on kvm-x86_64). A
              lookup in a table of 2,618 functions (`throw_trace_bench`, linux-clang,
              quiet machine at load 0.97): 132.1 to 133.1 ns before, 237.1 to 238.8 after,
              so a printed trace of 16 frames pays about 1.7 µs more. Cases: two functions
              at one start, a block past or running past its part, 2,618 random rows read
              back, refused part sizes; the tool's random round trip and the appended
              seed.
    - [ ] (j6) The theme from `libraries/media/color` (the owner, 2026-12-24: "part of
          12g should be making use of the media color library to create a color theme
          with fantastic color theory."). Claude's reading:
          - The palette is computed in OKLCH at compile time and gamut-mapped to sRGB
            (`gamut_map`). It is then encoded to the framebuffer's pixel format
            (`encode`), so the image holds only the resulting constants.
          - A neutral ramp in even lightness steps, with a slight cool hue and little
            chroma: ground, surfaces, borders, three text levels.
          - The lane hues share one lightness and one chroma, at hues spaced to maximize
            their least Oklab difference, apart from the status hues.
          - The status colors (done, warning, failed) also differ in lightness and come
            with a shape (check, cross), never hue alone.
          - The live tints are mixes into the surface in Oklab (`mix`), and finished bars
            are lower in chroma, so no alpha is needed.
          - `static_assert`s prove the theory: text contrast at least 4.5:1 on its
            surface, bars at least 3:1 on their track, the lanes' least difference above
            a threshold. That difference holds also under protan, deutan and tritan
            simulation, which the color library gains (a matrix in linear RGB, with
            tests).
          - The dashboard's CSS takes the same values, so the screen and the browser
            match.
          - The theme is an example in color's USAGE.md, as its best showcase.
      - [x] hello-web's theme: examples/hello-web/colors.cpp builds one `vtr::theme` from
            one brand colour (j6a's library, so its checks stand for the `static_assert`s
            above: contrast of each text role on its surface, the lanes as categories
            clear of the status colours and readable on the surface, under protan, deutan
            and tritan simulation too). The lanes are the display's (`display_look`),
            dark; done and failed (success, danger) differ in lightness and come with a
            check and a cross, a cancelled line with a dash, a lost end with "?". The same
            theme writes the dashboard's sheet, served at `/theme.css` (`web::style`,
            text/css): its properties light and dark, then the page's rules, 2,710 bytes
            (a `static_assert` holds it under decision 0116's 3,584). dashboard.html,
            without its style, is 1,483 bytes (from 3,523), and dashboard.js draws its
            charts from the sheet's properties. hello.cpp holds only the two names it
            uses. hello_minimal +0 (kvm-x86_64, qemu-aarch64).
        - [x] log.js colours the live log's lines from `/theme.css`'s properties, part by
              part: the time text-faint, the level's letter and a warning's or error's
              message in the level's status colour, the category in its lane's (soft text
              for one with no lane), an operation's mark in its end's. log.js is 2,138
              bytes. Tests: test_screenshots_dashboard's "the log colours each part of a
              line from the theme's properties", hello_web_twin's style sheet case (each
              property log.js reads).
        - [x] Eight lanes (BOOT the eighth), as `theme::distinct({.least_apart = 0.03})`:
              the lightness staggered, and the lanes' least difference asserted at 0.03 in
              Oklab under normal, protan, deutan and tritan vision, light and dark.
              With `categories()` it was asserted at 0.02 to normal vision alone; the
              rest were remarks: 0.0273 (light, lanes 1 and 5, protan) at 7 lanes, 0.0249
              (light, lanes 0 and 7, deutan) at 8. Text stays at 4.5:1 on its surface and
              the bars at 3:1 (`for_marks`).
          - [ ] The lanes against the status colours stay remarks under protan vision:
                0.0200 (light, lane 1 and info) and 0.0211 (dark, lane 3 and info),
                below 0.05; `clear_of` at 0.03 or 0.04 does not compile.
        - [ ] The theme as an example in color's (or theme's) USAGE.md: those components
              are the Windows PC's; hello-web's colors.cpp is the example to take.
      - [x] (j6a) A theming library, libraries/media/theme (`vtr::theme`, on `color`
            alone) (the owner, 2026-12-24: "the theming constraints like contrast etc
            --- this sounds like a really powerful compile-time theming library could be
            made under media. things like complementary colors/etc. could be part of
            it, giving utilities to extrapolate themes while allowing overrides
            somehow."). hello-web's theme is its first user. Claude's reading:
            - `derive(seeds)`: one or two seed colors, dark or light, and a contrast
              level give a theme of named roles: the neutral ramp, harmony accents
              (complementary, analogous, triadic, split-complementary, by OKLCH hue), a
              categorical set of N of equal weight with the largest least difference,
              status colors, and state variants (hover, active, live, disabled, done) as
              Oklab mixes and chroma shifts. Light from the same seeds, checked again.
            - `.with(role, color)` overrides a role; what derives from it follows.
            - The checks run when a theme is built in constant evaluation, so a
              violation fails to compile and names both roles and the numbers.
              Exempting one pair is explicit, by name. The checks:
              - contrast by WCAG 2's ratio (APCA only if its license allows an
                implementation from the published formula: check first);
              - least difference within a set, also under CVD simulation;
              - gamut;
              - lightness order.
            - The same functions at run time return violations as values.
            - Outputs: encoded pixels; a CSS custom-property sheet as a compile-time
              string (served by hello-web); the console's nearest terminal colors.
            - Header-only and constexpr: an image holds only the constants it uses.
            - The new-library gates; USAGE.md with a theme derived from a brand color
              as its showcase.
            - Hex text (the owner, 2026-12-24, said directly to the session building the
              library): "hex conversion should call into the charconv library vtr has".
              Claude's reading: `charconv` gains a header for unsigned integers in base
              16, and `color`'s `#rrggbb` and `0x1f78b5_srgb` call it; the header stays
              out of `color.hpp`, so a program without hex text pays nothing.
            - Its companion, the theme studio (a static page running this library as
              WebAssembly, giving C++), is phase 12o (M5c).
            - Landed (2026-12-24): the library, on `color`, `charconv` and `fmath`, with
              the parts it needed in `color` (`hex.hpp`, `contrast.hpp`, `vision.hpp`,
              `gamut_edge.hpp`) and `charconv` (`hex.hpp`). hello-web takes it in (j6).
              Decided on the way, each with its alternative:
              - A program's own roles have the library's type; an enum of roles could not
                be extended. `live` and `done` are such roles, made with `mix`.
              - An override is used exactly and checked; `repair` offers a shade and
                changes nothing by itself (alternative: move it in silence).
              - `brand` is the seed; `accent` leaves it only when it would not stand out
                or could carry no text (alternative: always the seed, and an error).
              - An accent that has to move goes on to a contrast of 3 (alternative: the
                nearest shade that stands out, which was hard to see for a dark brown).
              - What the library itself chose is never an error; errors are for the
                program's own colors and requirements. So a set that comes out closer
                than it aims at is a remark (alternative: a refusal, which left the
                program nothing to correct). The exception is a set with two members of
                one color (nearer than 0.005 in Oklab): it was not delivered, so it is
                refused, and the sentence says to ask for fewer. Before that the search
                takes hues nearer to the avoided ones, and one hue at two lightnesses;
                no set of up to 24 meets the floor in 600 themes of each kind.
              - Any one of the three surfaces can be given, in any color that black or
                white text is readable on, and the other two follow it; so do the other
                statuses when one is given. Only two surfaces that are both given can be
                out of order (alternative: three fixed lightnesses, which refused a white
                page and most editors' greys for colors that nobody gave).
              - A finding names a color that was given and offers a shade of it; between
                two of the library's own it is left out beside its cause.
              - Under the pointer and pressed a button goes the same way: the one that
                has room for the whole step, so a pale brand darkens in the dark theme
                too (alternative: each step for itself, where a yellow went to cream and
                then to gold).
              - What is no fault is a remark: a brand near the red of `danger`, a brand
                or override with less than 3 of contrast on a surface, more than four
                categories of one lightness, a set near a status color it was not told
                of, a role that nothing checks. The compiler prints none of them;
                `no_remarks` makes them errors (alternative: always warnings, which no
                compiler lets a library print with computed text).
              - `carries` names the text that lies on a program's own background
                (alternative: guess it, and check `text` on every added color).
              - `clear_of` on a single color checks a distance of 0.05 and does not move
                its hue; `turned_from` steers the hue (alternative: one word for both).
              - No APCA: its license allows web content only.
              - The fingerprint covers what the seeds give (the library's roles and two
                sets of categories), so an override never changes it, nor does a role that
                a later version adds.
              - One object has both modes, `colors[accent][now]`, and both are checked
                (alternative: `colors(dark)[accent]`). `checked<look, dark>` is one mode.
              - A set's hues are chosen once for both modes, so a member keeps its hue
                (alternative: the best set of each mode, where "the purple room" is green
                at night).
              - What a rule promises is checked of the color the role ends with. Several
                `readable_on` add up.
              - A set keeps clear of one color to every vision, and of several to normal
                vision with a remark: four statuses leave no four colors beside them for a
                color-blind reader.
              - Contraction to fused multiply-add is not made harmless: with it on, a rare
                color of a theme made at run time can differ slightly. None of 752,000 did
                in the last count, some did before it. The README's hazards say so.
            - [x] A brand that only a color-blind reader takes for the red of `danger`
              (#466713, a dark green, 0.021 apart) has a remark: 744 of 16,000 themes
              are under 0.05 with `accent`, 159 with `second`.
            - [ ] Other code writes hex digits with loops of its own, which
              `charconv::format_hex` could do: `json`'s writer, `http`'s request head and
              server response, `web`'s error page, `log`'s text form, `core`'s printf and
              the UEFI runtime. `core` is below `charconv` and keeps its own.
- From phase 12d, "hello-web gains a route whose handler throws" (the error page):
  - [ ] (b) async frames in the page (decision 0107 items 1 to 3; 13j's T1 and T2):
    `basic_error_page` prints the record's async frames after its machine frames,
    each marked as awaited and named by its `Symbols` (the destroy function's name
    stripped of its clone suffix), and its causes (13j's T6) under "caused by".
    Done when `hello_web_twin` and `hello_web_linux` (GCC and Clang) show `fail()`'s
    coroutine and its awaiters up to the connection task, `hello_web_qemu` the same
    frames as addresses (names are (c)), and `web_error_test` checks the order and
    marking from a handler two awaits deep, elided under Clang; a table without the
    page still links none of it (`web_footprint_unused`). With the full tier on
    (13j's T3) the page also shows each `co_await`'s line on Linux.
    - [x] The page's awaited frames: after the machine frames, numbered on from them,
      each named by `Symbols` without its clone suffix and marked `(awaited)`, from the
      record's awaited part (13j's T1, below); `web_error_test`'s "a handler two awaits
      above the throw" checks the order, the marking, the numbering and the suffix on
      linux-gcc and linux-clang, and its coroutine-handler case that a handler's own
      boundary gives the chain.
    - [x] hello-web shows it: its `/fail` is a plain handler, whose exception the server
      catches inside its own coroutine, so its record has no awaited part (only the full
      tier, 13j's T3, would give one). The owner, 2026-12-15: "make `/fail` a coroutine
      and have it perform a co_await before throwing, so we can see the async stack trace"
      (the lines `hello.cpp` grows by are accepted with it). Then `hello_web_twin`,
      `hello_web_linux` (GCC and Clang) and `hello_web_qemu` check `fail`'s coroutine and
      its awaiters, the screenshots are retaken, and the error pages go back into both
      READMEs.
      - Landed: `fail` is a `web::handler_task` taking `web::arena&` that awaits
        `stocked`, a `vtr::task`, then raises. `hello_web_qemu` checks `#1 fail(...)+0x`
        and the awaited part named from the image's table, in order: `fail(...)`, the
        router's `pull_body`, the frames between, `run_detached`. The twin and
        `hello_web_linux` (GCC and Clang) check the raise named, frame #1 and at least
        three awaited frames. Both READMEs show the error pages again, beside the
        walk-through, at the existing paths.
      - [x] The Linux process and the twin name a coroutine's frames: today `fail`'s
        frame and every awaited one show as addresses, since a coroutine's resume and
        destroy functions (GCC's `.actor`/`.destroy`, Clang's `.resume`/`.destroy`) have
        internal linkage and `web_host::hosted_symbols` names through dladdr's dynamic
        table. Two routes, to be compared first: (A) a `.symtab` fallback in
        `hosted_symbols` (the executable's own ELF; a new parser, so a fuzz target), or
        (C) the images' embedded name table (`tools/image-builder/trace_names.py`, read
        by `web_host::image_symbols`) put into the Linux executable and the twin by a
        post-link step, with no new ELF parser on the read side. Then the twin and
        `hello_web_linux` check the names as `hello_web_qemu` does. Route C also brings
        the frames' classes to hosted builds (decision 0107 item 10a: the table's class
        bit, from the build's debug information); route A would need its own classing
        (dladdr and `.symtab` give no declaring file). Then the twin and
        `hello_web_linux` check the classes too, which today assert that no frame is
        marked.
        - Landed, route (C) (decision 0107 item 10a, where hosted classing was left
          open): `trace_names.py --append` writes the table after the executable's last
          byte, offsets from its ELF header (`__ehdr_start`), then an 8-byte footer
          (`name_table::appended_at`, fuzzed with the table); CMake's `vtr_trace_names`
          runs it after each link (`vtr_app`'s TRACES on the Linux process, and
          `hello_web_twin`; 0.5 to 2.5 s a link). throw-trace-linux's header-only
          `appended_names` maps it from `/proc/self/exe`; `hosted_symbols` names and
          classes from it first and by dladdr for the rest (the shared libraries'
          frames), and falls back to dladdr alone for a file without it (`strip`,
          `objcopy`). `trace_names.py` now classes GCC's coroutine clones with their
          ramp (GCC names them by the frame type) and takes a ramp's first-line file
          when llvm-symbolizer shows its declaring file as `<invalid>` (the kvm-x86_64
          image's table is unchanged byte for byte). The twin and `hello_web_linux` (GCC
          and Clang) check what `hello_web_qemu` checks: the raise unstarred, `take` and
          `ship` starred, `ship` and `fail` starred among the awaited frames through to
          `run_detached`, the legend, `fail_plain` starred; the twin also checks take's
          offset against dladdr's. `throw_trace_linux_appended_test` covers a cut or
          wrong footer and a size past the file. hello_minimal and `web_example` (Linux,
          GCC): +0 bytes, no symbol changed.
      - [x] The error pages retaken with the awaited frames: the retake sub-item under
        (g), taken by the lead on a quiet machine.
      - [x] The page tells the application's frames from the platform's. The owner,
        2026-12-16: "for exceptions, can we color-code or use shading so that the
        platform-provided code is shown differently from the user (i.e. the hello-web
        example code). and also, the example in hello-web would ideally show more of the
        'user's stack' to make it very clear how the stack trace is helping."
        - Each frame is classed application or platform, and the HTML page shades them
          apart (the application's frames stand out, the platform's are muted); the
          plain-text page marks them too, so a reader without colour sees the split.
          Where the class comes from is decided and recorded: by the image's name table
          (which objects a function came from, known at link) or by a rule the
          composition passes; a frame that cannot be classed shows as platform. Free for
          a program that does not opt into the page (`web_footprint_unused`).
        - `hello.cpp`'s `/fail` goes through a few application functions before the
          throw, plain and awaited (a handler awaiting a coroutine that calls a plain
          function that raises, or the like), so the trace shows an application call
          chain under the platform's frames; kept short, as the showcase quotes it.
        - `web_error_test` checks the classing and the markup; `hello_web_qemu`, the twin
          and `hello_web_linux` check the application frames by name and class; the
          showcase and `examples/hello-web/docs/` describe it; the error-page screenshots
          are retaken by the lead in a quiet window.
        - Landed: decision 0107 item 10a (proposed): the name table (version 2) classes
          each function by its declaring file in the image's debug information against
          `vtr_app`'s sources, a coroutine's clones with it; an image whose functions
          cannot be classed fails its build. `web::basic_error_page` stars the
          application's frames (shaded in HTML), mutes the platform's and prints a legend
          when its symbols' `origin_at` classes the trace; `image_symbols` does, and
          `hosted_symbols` marks nothing (hosted classing is route C's, above).
          `hello.cpp`'s `/fail` awaits `ship`, which calls `take`, which raises.
          `hello_web_qemu` (kvm-x86_64 and qemu-aarch64) checks `take` and `ship` starred
          in the machine frames, `ship` and `fail` starred among the awaited ones, the
          raise and the router's frames unstarred, and the legend; the twin and
          `hello_web_linux` (GCC and Clang) check `take` by name and that nothing is
          marked; `web_error_test` checks the marks, the markup, an awaited frame's class
          and a source that cannot class. UEFI images now link dropped functions' debug
          addresses at -1: at 0 they covered the image's first functions, which the
          table (and `tools/symbolize/symbolize.py`) then named from a dropped
          function's file.
        - [x] The error-page screenshots retaken with the classes shown (the lead, in a
          quiet window; `examples/hello-web/docs/README.md` is regenerated with them):
          2026-12-16 at load 0.56; `take`, `ship`, `app_main` and the awaited `ship` and
          `fail` starred and shaded. The screenshots tool waited for "clock stepped by",
          which a close RTC no longer gives since NTP's first adjustment logs the move
          from the RTC's time: it now waits for that line.
      - [x] json's `binder::object` (`detail/bind_read.hpp`) renames its local `count`:
        GCC 14.2 crashes (an internal compiler error) instantiating it in a program with
        a function named `count` at namespace scope
        (`research/gcc14-ice-shadowed-constant.md`, a reduced repro; GCC 13 and Clang 20
        compile it). Not a rename (the `desc` local crashed it too): the bound is the
        qualified `detail::member_count<M>`; `json_fields_test` declares `count`, `desc`
        and `seen` at namespace scope and crashes GCC 14.2 with the old header.
      - [ ] Rerun `examples/hello-web/tests/mutations.json` over the entries whose file or
        oracle these changes touched: `--since main` selected all 136 (about 2.8 h, 37 of
        them on QEMU), since hello.cpp and the web-host headers feed every oracle. The 22
        entries this work added ran (18 killed, 4 expected survivors); the other 114 did
        not. Split the run by `--match` into jobs under the outer tier's budget, or run
        it in a quiet window.
    - [x] Causes under "caused by" (13j's T6): `/fail` wraps the raise in its own
      `order_failed`; the page shows it, then the raise under "caused by" with its trace
      and awaited frames (`hello_web_qemu`, `hello_web_twin`, `hello_web_linux`).
      - [x] A page with causes past the 4 KB response buffer arrives whole (phase 11b's
            L4: the response goes on into further buffers): `web_error_test`, "a page
            with causes longer than the response buffer arrives whole"; with no buffer
            left for a piece the page is replaced by its title and a line saying it was
            left out, never sent cut ("a page with no buffer left for the rest says it
            was left out").
      - [x] `examples/hello-web/docs/error-page-fail.png` and its alt text show the page
            with its causes (`order_failed` and the raise under it) and, with the async
            frames, `fail` waiting at its await: retaken in the T3 batch (99d6a484c).
  - [x] (c) names in an image (decision 0107 item 10; 13j's T9): every image carries
    a build id, and `tools/` gains an offline symbolizer that names a page's, a serial
    log's or a panic's addresses from the image's ELF (function and line); hello_web,
    which shows names itself, links the embedded front-coded function table
    (`TRACE_NAMES` in its image), whose size is gated. Done when `hello_web_qemu`'s
    page names `fail()` on kvm-x86_64 and qemu-aarch64, the symbolizer names a
    `coro_exceptions_qemu` panic's frames in its test, and an image without
    `TRACE_NAMES` carries no table (a footprint gate).
    - Landed: `--build-id=sha1` on every image kind, the note kept by each linker script
      (`__build_id_start`); `tools/image-builder/trace_names.py` writes the table
      (demangled short names: `<...>` for template arguments, `()` or `(...)`; type
      names too) and `elf2efi.py` appends it at `__image_end` only to an image that
      names `__trace_names` (uefi.ld's `PROVIDE`); throw-trace's `name_table` reads it;
      `web_host::image_symbols` is the UEFI host's `web::error_page` symbols, with the
      page's `image: build ID at 0xSTART` line; the VM platforms' panic prints the same
      line and its frames (`_Unwind_Backtrace`); `tools/symbolize/symbolize.py` names
      them from the ELF, and `vtr_qemu_test(... SYMBOLIZED ...)` runs
      `coro_exceptions_detached_qemu` through it. Gates: `hello_web_trace_names_size`
      (64 KiB; 48,571 bytes on kvm-x86_64), `hello_web_footprint_trace_names`,
      `hello_minimal_footprint_no_trace` (no `__trace_names`, no `image_symbols`).
    - [x] Every 64-bit VM image gets a table: `vtr_kernel_image` appends it to the `.img`
      after the bss (`tools/image-builder/kernel_names.py`, its header's image size
      counting it, `kernel_validate_*_qemu` checking that the memory provider starts past
      it), as `vtr_uefi_image` does to the `.efi`. The microcontroller images print no
      image line or panic trace (T9: they rely on the build id and the symbolizer).
    - [x] The root README's size block (`tools/readme_image.py`) counts the table in
      the file's size but does not name it: the sentence lists code, read-only data and
      data only, so about 50 KB of the 1,175,552 bytes goes unexplained. Done
      2026-12-15: a "Function names (stack traces)" row from the .efi's `.vtrn`, and
      rows for the rest of the file, which add up to its size.
  - [x] A streaming handler's throw before its head is answered by its `failure_response`
    (decision 0105 item 1, amended), as the buffered and awaited kinds' are, on HTTP/1.1
    (`http_failure_test`, `http_entries_test`) and at HTTP/2's per-stream boundary
    (`http2_streaming_test`; `http2_awaited_test` already covered the awaited kind): written
    into a response buffer taken after what the handler buffered went back, sent with a
    Content-Length. A throw after the head still resets the stream; web's events routes
    run only after their head went out, so theirs always do (`web_events_test`).
  - [x] Prove TCP continuity in `hello_qemu_test.check_fail`: socket identity is now
    checked after fully draining both responses, with automatic reopening disabled.
    `tools/tests/test_hello_qemu_keepalive.py` reproduces the old false positive using
    owned loopback TCP (close after either response), accepts retained connections,
    and preserves page/body/frame checks and separate new-connection liveness.
    Both restoration mutations in `tools/tests/hello_qemu_keepalive_mutations.json`
    are killed. Registered x86-64 UEFI baseline/repaired scenarios pass (15.8/15.2 s).
    Registered AArch64 UEFI passes in 19.9 s on an owned current image (named
    `hello_web` build: 124 steps, 42.4 s). The first reused AArch64 image passed the
    error-page probes but failed the browser comparison: offline EFI inspection
    confirmed its old 3559-byte dashboard versus source 3523. It was replaced before
    the next boot. Both full scenarios retain display, HTTPS, mDNS and IPv6 checks.
    This fixes a test gap, not an observed server continuity defect (native UEFI
    events self-review, 2026-12-19).
  - From its "strict pay-for-use" sub-item:
    - [x] `throw_trace_bench` remeasured on a quiet machine with the capture at
      `__cxa_throw` (2026-12-16, load 0.97 to 0.98), beside the same objects linked
      without the wraps: a caught raise 4,177 ns against 1,731 (31,799 instructions
      against 12,894), in the README.
- HTTP/2 on the host's HTTPS: decision 0108, item 14, replaces the opt-in
  `.h2` field of `web::https` with the option `web::h2{}` ((c)'s sub-item above). What
  the field's item also said stays true of the option: it retires `examples/https`'s
  copy of the TLS slots (M; its `.text` was never measured, its bss about 3.5 MiB at 24
  slots).
  - The same item, as filed under the TLS item:
    - HTTP/2 (ALPN h2) on the host's HTTPS: `examples/https` keeps its own server
      for it; `web_host::https_server` offers no ALPN.
- From phase 12d, "mDNS and the discard, chargen and bulk services" (the web-app
  rewrite):
  - [x] The Linux host has no mDNS or test-services part (its headers refuse them);
    `hello_web_mdns` builds for UEFI and the twin only. Size S (about 120 to 160
    lines, from `examples/web-app/linux_sockets.cpp`); uring needs nothing new
    (`udp_options`' multicast fields, `interface_address`); the host needs
    `--interface` and `--hostname`, an address poll (no lease event on Linux), port
    5353 shared with avahi, a refusal message (not a panic) for the privileged ports
    9 and 19, and a ready line; decide whether `web::mdns` takes a runtime interface.
    Decision 0108, item 30, settles it: `web::mdns` takes no runtime
    interface (the interface is the host's).
    - Landed: `host_mdns.hpp` (the responder on a uring UDP socket, `--interface IF` or
      the first default IPv4 route's interface; no `--hostname`: the label is the
      application's `web::mdns`), `detail/interface.hpp` (the interface's state read again
      on each rtnetlink message about links, addresses and IPv4 routes, not a poll; group
      joins by index; TTL and hop limit 255), port 5353 by `SO_REUSEADDR` (0108 item 30
      amended: `SO_REUSEPORT` alone gets EADDRINUSE beside avahi),
      `host_test_services.hpp` (discard and chargen with `serve_bulk`; "test services:
      cannot listen on port 9 (discard): ..." and exit 1), the ready line
      `serving on http://vtr.local:8080/` at the first `serving`, the no-interface notice,
      the self-signed leaf naming `<label>.local`. `hello_web_mdns_linux`,
      `hello_web_services_linux` (`tests/services_app.cpp`: discard, chargen, the refusal
      under setpriv, the notices, a unicast query, a link flap probing again, multicast
      leaving by the chosen interface), `hello_web_interface` (rtnetlink link messages),
      mutation entries in `examples/hello-web/tests/mutations.json`.
    - [x] Tested on Linux: given credentials whose leaf does not cover `<label>.local`
      panic at start (`hello_web_uncovered_linux` on `hello_web_events_uncovered`,
      events_app.cpp with `HELLO_EVENTS_UNCOVERED`: SIGABRT, the panic's line, no HTTPS
      served, 0.4 s); IPv6 multicast leaving by the chosen interface
      (`IPV6_MULTICAST_IF`: `hello_web_mdns_linux`'s second dummy holds the route for
      ff02::fb, and every IPv6 response for vtr.local arrives by eth0, with hop limit
      255) and unicast responses' TTL and hop limit 255 (a legacy query's answer over
      each family read with IP_RECVTTL and IPV6_RECVHOPLIMIT). The two `"expect":
      "survives"` entries are killed; three new ones (IPV6_MULTICAST_HOPS,
      IPV6_UNICAST_HOPS, the Linux host's `require_leaf_covers` call) killed too.
      `hello_web_mdns_linux` 9.8 s, `_conflict` 9.6 s on linux-gcc.
    - [x] One `path_txt` in `mdns_reports.hpp` serves the common `native_mdns.hpp` and the
      Linux `host_mdns.hpp` (the two mirrored copies removed). `hello_web_twin` and
      `hello_web_mdns_linux` on linux-gcc and linux-clang, `hello_web_qemu` on kvm-x86_64.
    - [x] Found by the hello-web gate on linux-asan: `hello_web_footprint_error_page`
      failed there, since ASan's interceptors
      (`___interceptor___cxa_rethrow_primary_exception`) matched its `--forbid
      "__cxa_rethrow"`. Both forbids are whole names now (`^__cxa_rethrow$`); the test
      passes on linux-asan and linux-gcc, and the anchored pattern still finds the
      kvm-x86_64 image's own `__cxa_begin_catch`.
- [x] The event log names the wrong HTTP version for HTTP/2 (the lead, from (f)'s QEMU
  screendump, 2026-12-15): after "tls handshake, ALPN h2" the request line reads
  `GET / HTTP/1.1 200`. The access line takes the version from the request (h2, and h3
  when (d) lands), and a twin case and a `hello_web_qemu` check pin `HTTP/2` on an h2
  request, with a mutation entry. `http::request_head::version_major` (http2's server
  sets 2; an HTTP/3 server sets 3) and `version_text()`, which the access line prints;
  `hello_web_twin`'s "the event log names each request's version" and `hello_web_qemu`'s
  `HTTPS_LOG_LINES` (curl's `/items/1` and `/items/9` over HTTP/2).
- [x] The wall clock gives the RTC's time until NTP's, with its quality (the owner,
  2026-12-16, on the log's "clock seeded from the RTC" line, which reads as if the clock
  were set while `now()` stays empty until NTP's first adjustment: "i think
  `clock.now()` should return RTC time until NTP time is available, but also return the
  'quality' of the time it is returning"). This amends decision 0108 items 10 and 24 (the
  RTC was a seed, not a time source) and is recorded there as an amendment.
  - `web::wall_clock::now()` gives a time from the RTC's seed onward, its reading
    carrying where the time comes from: the RTC (not synchronized: no offset, stratum or
    sync age to claim), NTP (synchronized: the stratum, offset and time since the last
    adjustment it has today), and NTP past its holdover, if the record keeps a time
    there; with neither an RTC reading nor an adjustment it is still empty. The quality
    is a value a handler can branch on, not text.
  - What reads it decides per quality, each choice in the record with its source: the
    router's Date header (RFC 9110 6.6.1: an origin without a clock giving a reasonable
    approximation sends none), `hello.cpp`'s `/now` (shows the quality beside the time),
    the status line and `/ntp` page, and the TLS certificate's validity if it reads the
    clock.
  - The log's RTC line says what happened ("time from the RTC: ..., not yet
    synchronized" or the like), and NTP's first adjustment says the clock moved from the
    RTC's time to NTP's and by how much.
  - The log's lines and the status line show that time too, from the RTC's reading on,
    not the uptime `+S.mmm` until NTP (the owner, 2026-12-16: "the log lines themselves
    will also show that time too rather than just '+...'"; `log/console.hpp`'s
    `set_utc_offset`, `web_host/status_line.hpp`); a line stamped with the RTC's time is
    told apart from one with NTP's (a mark in the timestamp, decided and recorded), and
    uptime stays only for a host with neither.
  - Tests: `wall_clock`'s cases for each quality and each change between them; the twin
    (an RTC, none, an implausible one) and `hello_web_qemu`'s lines; mutation entries.
    The showcase and `examples/hello-web/README.md` describe it.
- [x] A ctest for the Linux host: `hello_web_linux` (the routes over HTTP and HTTPS in a
  network namespace, SIGTERM's exit; HTTPS is its `--https`, no test of its own) landed
  with the TLS item, and drives `/now` through the host's resolver (dnsmasq naming
  pool.ntp.org, chronyd behind it: 503, then the time). `/now` when the resolver gets no
  answer: `hello_web_now_linux` (`tests/now_linux_test.py`), processes each with a
  resolv.conf of its own naming a server that answers NXDOMAIN or never answers
  pool.ntp.org: 503 with no Date, Retry-After 1 during the lookup and the pool's next
  lookup (64) after it, as the twin's "/now stays 503 while the pool's name does not
  resolve"; the questions one lookup asks and no more; the event log's warnings.
  - [x] Short resolver timeouts: the Linux host's `--dns-timeout-ms MS` (beside
        `--arena-page`: `linux_options.hpp`'s `parse_timeout_ms`, 10 to 60000, else exit
        2) sets web::ntp's resolver's `dns::config::timeout` (`host_ntp.hpp`), and
        `hello_web_now_linux` passes 250 ms: 13 s to 2.2 s. It also checks the refused
        values (9, 60001, 100000, abc, empty) and the upper bound accepted, and three
        more peers: SERVFAIL and REFUSED (asked again next round, the lookup failed,
        "server failure" logged) and one answering 1.5 timeouts late (the retry's
        answer taken, the source added). Its mutation entries are in
        `examples/hello-web/tests/mutations.json`.
    - [x] The fetcher's resolver takes the option too: `app.hpp`'s `resolver_config()`
          builds both resolvers' `dns::config` (`fetch_parts` and `host_ntp.hpp`).
          `hello_web_fetch_timeout_linux` (`tests/fetch_timeout_linux_test.py`, under a
          second): `hello_web_events` with `--dns-timeout-ms 100` against a server that
          never answers, `/fetch` 502 within 2 s, the two questions 100 ms apart.
- [x] A footprint gate for hello-web: no resolver, connector or client in an
  application whose table takes no fetcher. `hello_minimal_footprint_no_fetch` (no
  `basic_fetcher`, HTTP client, `dns::` code or UEFI lease resolver) on every host.
- [x] An X.509 DER writer in `x509`, fuzzed through a write-then-parse round trip
  (split from (c)'s "Self-signed certificate"): the certificate needs it, and it
  doesn't exist yet. Its scope is decision 0108, items 18 and 19:
  `der_writer`, `issue` for exactly the item 18 profile, and `x509_write_fuzz`.

Exit criteria: (f) holds on every host, the twin and `hello_web_qemu` show each part,
every part's absence is still proven by a footprint gate, and the items below are met.

## What hello-web needs from other phases

Moved here on 2026-12-17, when the phases were aligned with the milestones: the items
of other phases that M5 names (`plan/milestones.md`, "The milestones after M4"), so
that this phase holds all of M5's showcase work. Phase 11 (HTTP/3 and QUIC) and 11b (the
prototype, its verdict and IPv6 on the hosted sockets) are M5's whole and stay there.

- From phase 12d, web: the high-level framework (routing, middleware, service lifecycle):
  - [x] server-sent events: decision 0117 built whole (`web::events`, `event_writer`,
    `http::mixed_handler` in `http` and `http2`, the peer watch).
    - [x] The per-request handler kind (item 1): `http::mixed_handler`, a handler with an
      awaited call, `stream()` and `streams(head)`, served per request by the streaming
      or the awaited (or pulling) path in `http` and `http2`; `response_stream::stop()`
      (HTTP/1.1: a streamed request without a body watched for the peer's drop; HTTP/2:
      RST_STREAM, the connection's end). A handler without `streams` compiles as before:
      `footprint.py diff --symbols --base main` on `hello_minimal` and `hello_web`,
      kvm-x86_64 and qemu-aarch64, +0 bytes, 0 names differ. `http_mixed_test` (5 cases),
      four "h2 mixed" cases in `http2_streaming_test`; nine mutation entries, all killed.
    - [x] The route (items 2, 3, 5, 6): `<vtr/web/events.hpp>`, `web::events<Path, fn>`
      and `event_writer` (`send`, `comment`, `retry`, `stop`): `text/event-stream`,
      `Cache-Control: no-cache`, chunked on HTTP/1.1 and DATA on HTTP/2, each send awaited
      until sent, the head alone for HEAD, the stop at the client's half-close, reset or
      RST_STREAM. `web_events_test` (9 cases), a case in `web_h2_test`;
      `web_footprint_unused` forbids `event_writer`, `start_events`, `event_index` and
      `start_watch`; nine mutation entries in `web`'s spec, all killed.
    - [x] Decision 0117 (auto-accepted): a handler that picks its kind per request
      (`streams(head)`) in `http` and `http2`, so the router runs `web::events` routes on
      the existing streaming path and every other route as today; `text/event-stream`,
      chunked on HTTP/1.1, DATA frames on HTTP/2; the framing; back-pressure by awaiting
      each event's send; `event_writer::stop()` on the client's going.
    - [x] The framing (item 4): `<vtr/web/event_format.hpp>`, `format_event` (`event:`,
      `id:`, a `data:` line per line split at LF, CR and CRLF, the dispatching blank
      line), `format_comment`, `format_retry`; a name or id that would start a line, or
      an id with NUL, refused with `invalid_argument` before a byte is written.
      `web_event_format_test` (7 cases), six entries in `web`'s `tests/mutations.json`,
      all killed.
- From phase 12d, the host compositions and vtr_app (L):
  - [x] The UEFI host's `lease_resolver` before a lease answers `no_servers` at once,
    without asking, and reports it: `hello_web_lease_resolver` (4 cases, hosted, over a
    scripted lease and resolver; the resolver is now the common `lease_resolver.hpp`),
    with five killed mutants in `examples/hello-web/tests/mutations.json`.
- From phase 13j, "Logical stack traces, T1 to T10" (the owner, 2026-12-14; T4, T5, T7,
  T8 and T10 stay in 13j, M8):
  - [x] T1. The async frame header and the boundary chain (0107 items 1 to 3; closed
        2026-12-21 under the owner's delegation, its residual bytes in programs without
        the capture moved to 12h "Code size"):
        `coro`'s `async_frame`, the first base of every promise (`task`'s,
        `when_all`'s children, the detached starters', the executor's spawn wrappers',
        `web::handler_task`'s), its first member the continuation; `static_assert`s
        that a promise is at most 16-aligned and that a task's awaiter is an async
        frame (`sync_test`'s `manual` and `executor_test`'s promise converted); the
        frame named by its destroy pointer; the stored exception the header's second
        member, so the out-of-line function every `unhandled_exception` already calls
        with its address becomes an `extern "C"` function in `coro`'s library (`coro`
        is header-only today: it gains one source file) that
        `vtr::throw-trace-capture` wraps, and the wrap reaches the header by the
        member's offset and attaches the chain (up to `max_frames`) to the
        exception's record. Done when: `throw_trace_test` shows
        the chain through three awaits, a `when_all` and a `task_scope` on linux-gcc
        and linux-clang (elided there: `coro_elide_test`'s frame count is unchanged);
        `coro_exceptions_qemu` prints it on the five no-OS presets; a footprint
        check shows `coro`'s await and frame code identical to before for a program
        without the capture; the mutations killed (`coro`'s and throw-trace's
        `tests/mutations.json`).
        - [x] The header (`vtr/coro/async_frame.hpp`) as the first base of `task`'s,
              `when_all`'s children's, the detached starter's, `web::handler_task`'s and
              http2's stream run's promises; `task` and `when_all` refuse at compile time
              an awaiter whose promise is not one (`web::awaited_response` cannot:
              web_host's request log wraps it and passes the handle type-erased)
              (`sync_test`'s and `executor_test`'s promises await no task, so stay as they
              are); `vtr_coro_keep_exception` in coro's first source file; throw-trace's
              `src/awaited.cpp` wraps it and writes the record's awaited part (`awaited`,
              `awaiters`, `awaited_truncated`). `throw_trace_awaited_test` on linux-gcc
              and linux-clang: three awaits deep, a `when_all` child, a throw caught where
              thrown, sixteen kept whole and a longer chain cut.
        - [x] A `task_scope` case in `throw_trace_awaited_test` (exec's): a throw two
              awaits under a scope's child records the grandchild, the child and the
              scope's starter, keeps that record through join's rethrow, and does not
              reach the joining coroutine; linux-gcc, linux-clang, linux-asan.
        - [x] `coro_exceptions_qemu` prints the chain on the five no-OS presets: the
              three coro_exceptions images link the capture; the chain case checks its
              record's eleven awaited frames in the image and prints each `(awaited)`
              after the image line, and the test names them from the ELF through
              `tools/symbolize/symbolize.py` (which now looks an awaited frame up at its
              own address). The detached-task panic itself still prints no record.
        - [x] The footprint check that a program without the capture has `coro`'s
              await and frame code as before, by hand with `footprint.py diff
              --symbols`: pre-T1 42c1e5db against T1's last coro commit 1f6b10fc
              (later commits change the frame allocator), and this branch against
              73d5f1c3 (+0 on `coro_example` linux-gcc and linux-clang, and
              `hello_minimal` kvm-x86_64). The pre-T1 comparison is not identical: the
              two sub-items below.
        - [x] The detached starter has no header (0107 items 1 and 2 amended,
              auto-accepted): its promise holds the task's frame where a header's
              continuation would be, `make_detached` hands the task over after the
              ramp, and the walk stops at a continuation leading back to the frame it
              came from, after the starter (chains still end with `run_detached`).
              `footprint.py diff --symbols` and `frames.py list`, pre-T1 42c1e5db
              against T1's last coro commit 1f6b10fc with this change: `coro_example`
              no coro symbol grows (Clang -51 bytes, GCC -92; `main` as pre-T1) and
              `run_detached`'s frame is pre-T1's (64 Clang, 88 GCC); `hello_minimal`
              kvm-x86_64 frame 64 as pre-T1, `run_detached` `.resume` -35 and
              `.destroy` -16, and Clang's inlining moved (`exec::run` -367,
              `exec::executor::spawn` -269, `start_detached` +288 out of line,
              `uefi_host::run_loop` +75, `main_task` +51: -222 together). Measured
              against the two alternatives on the same pair: a trivially destructible
              continuation-only header, Clang +22 (`main`) and frame 72, GCC +39; the
              forwarder fix alone, Clang +47, GCC +41. `coro_frames` holds the frame.
        - [x] `task`'s and `when_all`'s checking `await_suspend<P>` are always
              inline: linux-gcc `coro_example` loses the two out-of-line forwarders
              (-36 bytes); `coro_inline_awaits` refuses one in `coro_exception_test`.
        - [x] A `when_all` child has no header (0107 items 1 and 2 amended,
              auto-accepted): its promise holds only the state's address plus
              `async_join_tag` where the continuation would be, the walk takes the
              parent from a tagged link's state (`async_join`, the state's front),
              and the child awaits its task through `child_awaiter`, which moves the
              task's exception into the state without a rethrow, so the child calls
              no boundary and its body cannot throw. `coro_example` gains a
              `when_all`; `coro_frames` holds the child's frame. Measured on it
              (`footprint.py diff --symbols`, `frames.py`) against pre-T1 42c1e5db
              (main's example) and against a synthetic zero (main with the pre-T1
              child: state pointer only, no continuation store, the plain boundary
              into the state's slot): frames as pre-T1 (`when_all_run` 48 Clang, 64
              GCC; main 64 and 80), symbols below the zero (Clang -44, GCC -103;
              main was +742 and +206 over it) and below pre-T1 on coro's names
              (Clang -16, GCC -103). Not byte-identical: a load through the tagged
              link takes a displacement byte where pre-T1's offset was 0 (the
              sub-item below), inside the reductions. Images against main:
              `hello_web` kvm-x86_64 -512 bytes (1,436,160 to 1,435,648, README and
              showcase rewritten), `web_app_kernel` qemu-aarch64-kernel symbols -484,
              `coro_exceptions` kvm-x86_64 (with the capture) -351; `hello_minimal`
              and `web_app_uefi` kvm-x86_64 +0 (no `when_all`).
              `throw_trace_awaited_test`'s `when_all` case unchanged; coro and
              throw-trace tests on linux-gcc, linux-clang and linux-asan;
              `coro_exceptions_qemu` on the five no-OS presets; coro's spec since
              main 20 killed and 1 expected survivor (the child's unreachable
              `unhandled_exception`), throw-trace's 11 `throw_trace_awaited_test`
              entries killed (two new on the walk's tagged link).
        - [x] `dns::detail::race_child` has no header (0107 items 1 and 2 amended,
              auto-accepted): its promise holds the group's address plus
              `async_end_tag` (2) where the continuation would be, the walk ends at
              that link, and its `unhandled_exception` stores straight into the
              group's slot through `vtr_coro_store_exception`, coro's boundary code
              under a second (alias) name the capture does not wrap; `async_linked`
              lets such a promise await a task. Recording changed for one case: a
              throw in a task the child awaits records [task, child] as before; a throw
              in the child's own body records no chain at the child (its resume
              function is in the machine frames) and gets the connect's chain at its
              rethrow (`dns_connect_trace_test`, 2 cases, capture linked; dns and
              throw-trace READMEs). No race_child existed at pre-T1 42c1e5db, so the
              baseline is a synthetic zero (main with a pre-T1-shaped child: group
              pointer only, the plain boundary on the group's slot). Programs linking
              it without the capture: `hello_web_events` (Linux host) and
              `dns_connect_dual_test`; no footprint-gated program links it. `.text`
              against the zero (`footprint.py diff --symbols`, hello_web_events /
              dual test): main GCC +192 / +320, Clang +240 / +240; this change GCC +0
              / +0, Clang +16 / +32; frames (`frames.py diff`) main +16 per child,
              this change +0 on both compilers (`dns_frames` holds them:
              `tests/frames.json`, GCC 192 / 480, Clang 160 / 456 without elided
              callees). Candidates measured on the same pair and rejected: a second
              wrapped boundary carrying the frame (records as before) GCC +91 / +91,
              Clang +96 / +112; the body as a task awaited through a
              `child_awaiter`-style awaiter GCC +1,088 / +2,304, Clang +512 / +976,
              plus a 72 (GCC) / 48 (Clang) byte frame and an allocation per child.
              Three mutations in dns's `tests/mutations.json`, killed on linux-gcc
              and linux-clang.
  - [x] T2. Records live as long as their exception (0107 item 6): image records
        index primary exception slots per core, with dependent-to-primary identity;
        Linux shares sixteen synchronized entries, freed by a destructor trampoline
        preserving the original destructor. Exhaustion counts a dropped trace and
        never replaces a live record. Four retained exceptions across eight later
        throws pass on Linux and all five no-OS profiles; ordinary four-slot images
        additionally retain three across eight. Never-thrown/rethrow semantics,
        null and reentrant destructors, thread exit/handoff/release, core-local
        references and slot reuse are verified. The 0105 retention consequence and
        README are retired. Full affected GCC/Clang/ASan component gates, TSan,
        standalone examples, five-profile regressions and since-main mutations pass;
        124 selected mutations: 115 killed, nine documented expected survivors.
        Evidence and exact scopes: `libraries/core/throw-trace/tests/README.md`.
        - [x] Image budget reconciled without growing ordinary images: a separate
              `basic_core_state<5>` runtime archive provisions the mandatory four
              primaries plus one sequential fresh/dependent exception. Encoded
              capacity accessors, mismatch/control tests, link maps and tests-off
              configurations verify selection. Additional storage is 160 runtime
              and 280 trace bytes per 64-bit core in this fixture only; default
              capacity stays four. Unselected control sections remain exactly +0
              on x86-64, AArch64 and the single-core profile.
        - [x] Lead remeasured hello_web after merge and updated the showcase/root
              README: x86-64 image 1,437,184 bytes, `.bss` 581,669 bytes, actual
              capture table 17,920 bytes (1,120 per configured core); minimal image
              remains 337,408 bytes. `hello_web_memory` passes GCC and Clang and
              reproduces the published per-request table. The showcase explains
              the configured-core cost and the summary labels `.bss` accurately.
              Selected throw_causes control deltas in bytes
              (text/rodata/data/bss): x86 +672/+400/+96/+16384;
              AArch64 +0/+400/+96/+8192; single-core +432/+240/+64/+0.
              This records the selected feature cost and the reserved showcase
              deliverable; it is not an implementation gap or a budget waiver.
  - [ ] T3. The full tier, `VTR_ASYNC_FRAMES` (0107 items 4 and 5): a build-wide
        option in `vtr_profile`; a per-core current frame (a global on single-core
        images, `thread_local` on Linux, `vtr_cpu_index()` on multicore images until
        T5); enter and leave per frame in the promise's `await_transform` and in
        `coro`'s own awaiters, the task passed through as
        `coro_await_elidable_argument`; each frame's `co_await` site from a noinline
        `await_suspend`; the capture at `__cxa_throw`, the panic handler and the
        terminate handler walk from the current frame. Done when: tests cover a
        throw caught where it was thrown, a coroutine resumed inline by another
        (an event's `set`), a panic's message, and an elided chain; off, a
        footprint gate shows `coro` and an M1 image byte-identical to a build
        without the option; on, `coro_bench`, `http_pipeline_bench` and
        `frames.py`'s budgets are recorded both ways. On in the Linux development
        presets (linux-gcc, linux-clang, the sanitizer presets), the simulated twins
        and the no-OS VM image presets (kvm-x86_64, kvm-x86_64-1core, qemu-aarch64,
        qemu-aarch64-kernel and the boards' images on them): the owner (2026-12-14)
        wants no-OS VM images to get the full exception experience. The
        microcontroller presets (qemu-cortex-m, qemu-riscv32) keep it off by default
        and may opt in per image, their flash and RAM measured both ways. The
        option stays selectable, so a build that turns it off pays nothing (the
        footprint gate above). On multicore VM images it needs T5's per-core base
        register to stay within its measured cost; until T5 it uses
        `vtr_cpu_index()`. Done also requires: `hello_web_qemu`'s page shows the
        full chain on kvm-x86_64 and qemu-aarch64, and a trace for an exception
        caught where it was thrown, printed by a QEMU test.
        - [x] The option (`cmake/vtr.cmake`): on by default for the 64-bit no-OS presets
              (kvm-x86_64, kvm-x86_64-1core, qemu-aarch64, qemu-aarch64-kernel and the
              boards on them); off by default for every hosted build, so a library
              configured alone pays nothing per await, and turned on by the Linux
              development presets (linux-gcc, linux-clang, linux-asan, linux-tsan,
              linux-fuzz, linux-coverage, linux-fma, linux-aarch64: `CMakePresets.json`'s
              hidden `async-frames`), under which the twins build; off on windows-clang,
              wasm, qemu-cortex-m and qemu-riscv32. Claude's
              reading: a microcontroller build opts in with `-DVTR_ASYNC_FRAMES=ON` for
              the whole build, not per image, since every library's coroutines are
              compiled with it (`cmake/README.md`). The current frame is
              `vtr_async_current`, a `thread_local` hosted and one per core in an image
              (`[0]` on single-core ones); enter and leave in `await_transform`
              (`async_entering`), the initial and final suspends and the task's awaiter, a
              task passed through with `coro_await_elidable_argument`; the site from the
              noinline `vtr_async_await`; the capture at `__cxa_throw`, the panic handler
              (hosted through core's weak `vtr_panic_async_trace`, images through
              uefi-common's) and the terminate handler walk from the current frame. Cases:
              `throw_trace_awaited_test` (12; caught where thrown, an inline resume, an
              elided chain), `throw_trace_print_test` (a panic's message),
              `web_error_test` (39) and `hello_web_twin` on linux-gcc and linux-clang;
              `throw_print_detached_qemu` (caught where thrown, names the waiting tasks)
              on kvm-x86_64, qemu-aarch64 and qemu-aarch64-kernel; `hello_web_qemu`
              (`--async-frames`: fail waiting at `co_await ship(db);`) on kvm-x86_64 and
              qemu-aarch64.
        - [x] Off: coro's library and hello_minimal, hello_web, web_app_uefi,
              web_app_hyperv and hello_web_hyperv (kvm-x86_64) and the first three
              (qemu-aarch64) built with `-DVTR_ASYNC_FRAMES=OFF` have the reference's
              (dbba2eb0c, before the option) `.text` and `.rodata` byte for byte and the
              same symbols and sizes; `.data` differs only in eight `source_location`
              line numbers of the headers the option's `#if`s moved. `coro_off_test` (29
              cases), `coro_off_frames` and `coro_off_none` keep coro without the option
              running in linux-gcc's and linux-clang's lists. The header is 16 bytes off
              and 32 on (64-bit).
        - [x] Closed without the change (the lead, 2026-12-27): a standing gate of byte
              identity has no reference to compare with, since the only build without
              the option's code is an older commit; stored digests would change with any
              change to coro. `coro_off_none` holds the absence of the option's code and
              `coro_off_test` runs the off path; the identity was shown once (`.text` and
              `.rodata` equal at dbba2eb0c). The alternative was digests refreshed by
              hand. The finding: the check above is one run of two configured trees.
        - [ ] Measured regression, M6 performance work (phase 13's perf milestone): every
              task await costs 29 instructions more with the option on, the default on
              Linux and on the kvm-x86_64, kvm-x86_64-1core, qemu-aarch64 and
              qemu-aarch64-kernel images. Instructions per operation (`insn.py`,
              linux-clang, off against on):

              | benchmark | off | on |
              |---|---|---|
              | coro create+await+destroy child (default pool) | 48.1 | 77.1 |
              | coro chain of 8 awaits, the leaf returns | 1861.2 | 1963.2 |
              | coro chain of 8, the leaf throws | 177249.7 | 177272.7 |
              | http client sequential | 3443.2 | 3742.2 |
              | http client pipelined, one coroutine | 4959.2 | 5515.2 |
              | http client pipelined, eight coroutines | 4539.0 | 5058.4 |

              Wall time, ns/op (`tools/bench/collect.py --ab`, 5 runs, fastest median;
              Intel Core i7-4810MQ, 8 hardware threads, not pinned, clang 20 optimized;
              under the lock, 1-minute load 0.95 to 0.99):

              | benchmark | off | on | on/off |
              |---|---|---|---|
              | coro chain of 8 awaits, the leaf returns | 162.9 | 173.6 | 1.066 |
              | coro chain of 8, the leaf throws | 17321.9 | 17171.2 | 0.991 |
              | coro create+await+destroy child (default pool) | 5.3 | 10.0 | 1.876 |
              | coro create+await+destroy child (single-instance pool) | 5.3 | 9.9 | 1.859 |
              | http client sequential | 353.6 | 413.1 | 1.168 |
              | http client pipelined, one coroutine | 560.2 | 621.1 | 1.109 |
              | http client pipelined, eight coroutines | 510.1 | 573.6 | 1.124 |

              Claude's reading: the +4.7 ns an await costs, more than 29 instructions
              take, comes from the dependent store and load through the TLS slot (each
              enter reads what the leave before it wrote). Tried: a start and a task's
              resume set the current frame without testing it (`async_enter_left`): 81.1
              to 77.1 instructions, kept; folding leave and enter into one hand-over at
              the await and at the task's end: 82.1, reverted; a global in place of the
              `thread_local`: about one instruction an access, refused, since one build
              holds threaded programs; the site from the awaiter's own return address
              without `vtr_async_await`: not possible in portable code
              (`__builtin_return_address(0)` there is the resume's caller, labels as
              values stop inlining, inline assembly is barred).
        - [x] The microcontroller presets' flash and RAM with the option on, measured
              both ways: every image of qemu-cortex-m and qemu-riscv32 built at 4e833e1a3
              with `-DVTR_ASYNC_FRAMES=OFF` (the presets' default) and `=ON`, in scratch
              build directories; flash is `.text` plus `.data`, RAM `.data` plus `.bss`
              (`llvm-size-20 -B`; the stacks and the heap's region are not in them). The
              images that await tasks grow: the coroutine and throw images by 4.3 to 6.4
              KB of flash (the walk, `vtr_async_await`, each await's enter and leave) and
              16 bytes of RAM or none, the demos with a few tasks by 0.1 to 2.2 KB and 4
              bytes (`vtr_async_current`), the link probe by 15.0 and 15.5 KB; images
              without coroutines do not change. The option stays off on both by default:
              a board that wants the tasks' chain in its traces pays this.

              qemu-cortex-m (38 images, `MinSizeRel`):

              | image | flash off | flash on | change | RAM off | RAM on | change |
              |---|---:|---:|---:|---:|---:|---:|
              | charconv_values | 62,304 | 62,304 | +0 | 19,908 | 19,908 | +0 |
              | clock_contract | 20,406 | 20,406 | +0 | 19,876 | 19,876 | +0 |
              | cm_console_stall_demo | 21,342 | 21,342 | +0 | 19,892 | 19,892 | +0 |
              | cm_constrained_demo | 33,750 | 34,038 | +288 | 20,224 | 20,228 | +4 |
              | cm_frames_demo | 35,174 | 35,690 | +516 | 20,240 | 20,244 | +4 |
              | cm_gpsdo_second | 74,640 | 74,640 | +0 | 39,668 | 39,668 | +0 |
              | cm_guides_demo | 33,046 | 33,346 | +300 | 20,288 | 20,292 | +4 |
              | cm_held_line_demo | 29,226 | 29,450 | +224 | 20,052 | 20,056 | +4 |
              | cm_memchr | 19,846 | 19,846 | +0 | 19,876 | 19,876 | +0 |
              | cm_overflow_demo | 19,858 | 19,858 | +0 | 19,880 | 19,880 | +0 |
              | cm_runtime_bench | 29,414 | 29,658 | +244 | 20,640 | 20,644 | +4 |
              | cm_setup_lines_demo | 19,694 | 19,694 | +0 | 19,876 | 19,876 | +0 |
              | cm_setup_twice_demo | 19,694 | 19,694 | +0 | 19,876 | 19,876 | +0 |
              | coro_exceptions | 48,922 | 54,390 | +5,468 | 20,948 | 20,948 | +0 |
              | coro_exceptions_detached | 49,850 | 55,362 | +5,512 | 20,948 | 20,948 | +0 |
              | freestanding_link_probe | 889,312 | 904,336 | +15,024 | 30,176 | 30,176 | +0 |
              | gpsdo_hat_fw | 93,712 | 93,712 | +0 | 72,064 | 72,064 | +0 |
              | interrupt_hook | 21,672 | 21,672 | +0 | 20,036 | 20,036 | +0 |
              | interrupt_hook_throw | 21,288 | 21,288 | +0 | 20,024 | 20,024 | +0 |
              | std_errors | 26,542 | 26,542 | +0 | 20,028 | 20,028 | +0 |
              | throw_causes | 27,278 | 31,566 | +4,288 | 20,660 | 20,676 | +16 |
              | throw_lifetime | 27,034 | 31,370 | +4,336 | 20,616 | 20,632 | +16 |
              | throw_print_detached | 37,806 | 38,762 | +956 | 20,752 | 20,760 | +8 |
              | throw_print_terminate | 36,882 | 37,750 | +868 | 20,752 | 20,760 | +8 |
              | unwind_frames | 60,808 | 60,808 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_exhaust | 61,360 | 61,360 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_large | 61,176 | 61,176 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_no_table | 60,800 | 60,800 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_noexcept | 60,824 | 60,824 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_rtti_bases | 60,952 | 60,952 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_rtti_depth | 60,952 | 60,952 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_rtti_no_vtable | 60,984 | 60,984 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_rtti_null_base | 60,944 | 60,944 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_rtti_visits | 60,956 | 60,956 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_terminate | 60,848 | 60,848 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_uncaught | 61,184 | 61,184 | +0 | 20,484 | 20,484 | +0 |
              | unwind_frames_uncaught_what | 61,184 | 61,184 | +0 | 20,484 | 20,484 | +0 |
              | web_match | 74,414 | 74,414 | +0 | 20,452 | 20,452 | +0 |

              qemu-riscv32 (39 images, `MinSizeRel`):

              | image | flash off | flash on | change | RAM off | RAM on | change |
              |---|---:|---:|---:|---:|---:|---:|
              | charconv_values | 72,994 | 72,994 | +0 | 20,164 | 20,164 | +0 |
              | clock_contract | 30,870 | 30,870 | +0 | 20,132 | 20,132 | +0 |
              | coro_exceptions | 64,744 | 71,110 | +6,366 | 21,188 | 21,188 | +0 |
              | coro_exceptions_detached | 65,754 | 72,180 | +6,426 | 21,188 | 21,188 | +0 |
              | freestanding_link_probe | 1,077,199 | 1,092,739 | +15,540 | 30,620 | 30,620 | +0 |
              | interrupt_hook | 33,298 | 33,298 | +0 | 20,340 | 20,340 | +0 |
              | interrupt_hook_throw | 32,114 | 32,114 | +0 | 20,280 | 20,280 | +0 |
              | rv_console_stall_demo | 32,012 | 32,012 | +0 | 20,148 | 20,148 | +0 |
              | rv_constrained_demo | 47,348 | 47,712 | +364 | 20,464 | 20,468 | +4 |
              | rv_frames_demo | 49,224 | 49,846 | +622 | 20,480 | 20,484 | +4 |
              | rv_guard_load_demo | 29,810 | 29,810 | +0 | 20,132 | 20,132 | +0 |
              | rv_guard_top_demo | 29,810 | 29,810 | +0 | 20,132 | 20,132 | +0 |
              | rv_guides_demo | 38,118 | 38,219 | +101 | 24,384 | 24,388 | +4 |
              | rv_memchr | 29,746 | 29,746 | +0 | 20,132 | 20,132 | +0 |
              | rv_overflow_demo | 29,834 | 29,834 | +0 | 20,136 | 20,136 | +0 |
              | rv_plic_demo | 42,052 | 42,216 | +164 | 20,456 | 20,460 | +4 |
              | rv_plic_no_sink_demo | 42,124 | 42,288 | +164 | 20,456 | 20,460 | +4 |
              | rv_plic_overlap_demo | 42,116 | 42,264 | +148 | 20,456 | 20,460 | +4 |
              | rv_runtime_bench | 41,769 | 42,107 | +338 | 20,880 | 20,884 | +4 |
              | rv_spi_nor_demo | 82,507 | 84,731 | +2,224 | 20,776 | 20,776 | +0 |
              | std_errors | 38,218 | 38,218 | +0 | 20,324 | 20,324 | +0 |
              | throw_causes | 38,606 | 43,896 | +5,290 | 20,908 | 20,924 | +16 |
              | throw_lifetime | 38,110 | 43,476 | +5,366 | 20,868 | 20,884 | +16 |
              | throw_print_detached | 51,692 | 53,006 | +1,314 | 21,000 | 21,000 | +0 |
              | throw_print_terminate | 52,356 | 53,670 | +1,314 | 21,000 | 21,000 | +0 |
              | unwind_frames | 82,396 | 82,396 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_exhaust | 83,136 | 83,136 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_large | 82,964 | 82,964 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_no_table | 82,424 | 82,424 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_noexcept | 82,452 | 82,452 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_rtti_bases | 82,600 | 82,600 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_rtti_depth | 82,600 | 82,600 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_rtti_no_vtable | 82,648 | 82,648 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_rtti_null_base | 82,600 | 82,600 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_rtti_visits | 82,616 | 82,616 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_terminate | 82,492 | 82,492 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_uncaught | 82,960 | 82,960 | +0 | 20,872 | 20,872 | +0 |
              | unwind_frames_uncaught_what | 82,960 | 82,960 | +0 | 20,872 | 20,872 | +0 |
              | web_match | 97,892 | 97,892 | +0 | 20,712 | 20,712 | +0 |
        - [x] With the option on, the coroutine boundary's attach (throw-trace's
              `src/awaited.cpp`, coro's `vtr_coro_keep_exception`) repeats what the
              throw's own walk from the current frame already recorded ... Either drop the
              attach under the option, or name what it still adds there. Kept, and named:
              it gives the chain to an exception thrown while no task runs and rethrown in
              one (an `exception_ptr` rethrown, or one a callback's source gives by
              `done.fail`), which the throw's walk cannot. The line's premise was stale:
              the attach's mutant is killed on linux-gcc, the option on, by
              `throw_trace_awaited_test`'s "a throw outside every task, in the place of a
              record that had tasks, ..." (there since the T3 batch) and by the new "an
              exception thrown outside every task and given to a waiting callback takes
              the chain of the task that waited". The other cases the walk might miss pass
              without the attach: `when_all`, `task_scope`, "an exception caught in one
              task and rethrown in another keeps the chain of the task that threw it", a
              foreign awaiter's throw from its resume. A foreign awaiter's throw from its
              suspend did not: coro's wrapper (`async_entering`) gave the core back before
              the inner `await_suspend` ran, so the throw walked from the task before it
              (or none), and caught in the awaiting task it named the wrong chain. Fixed
              in coro: a suspend that may throw runs with the frame current, and the core
              goes back after it returns; one that cannot throw leaves first, as before.
              Cases: "a throw from a foreign awaiter's suspend, caught in the coroutine
              that awaits it, ...", "... in a task resumed inside another's run records
              its own chain, not the other's", "a task parked by a foreign awaiter whose
              suspend may throw is current no longer once it is parked" (19 cases with the
              option, 12 before); four new entries in throw-trace's spec, killed.
  - [x] T6. Causes (0107 item 8): `std::nested_exception` in `cxxabi` for images
        (`src/nested.cpp`), so `std::throw_with_nested` works there; throw-trace's
        `cause_of` walks the nest and `made_around` names a nest by the class it was
        made around; the error page prints each cause with its own machine and async
        trace under "caused by", the frames it shares with the trace above as one
        line; `.claude/rules/errors.md` says who may wrap (an application) and that
        library code does not (a nest holds a pool slot per level), and that a failure
        kind, being final, drops its cause. Landed with `throw_trace_causes_test`
        (linux-gcc, linux-clang) and `throw_causes_qemu` (two wraps, three traces
        printed, on the five no-OS presets); hello-web's `/fail` wraps its failure,
        its page checked in `hello_web_qemu` and the twin.
  - [x] T9. Names in images (0107 item 10): a build id in every image; an offline
        symbolizer in `tools/` (function and line from the image's ELF, from a
        page, a serial log or a panic); an embedded front-coded function table for
        an image that opts in (`TRACE_NAMES`), with a footprint gate on its size
        and on its absence where a build turns it off. 12d's (c) is its first user:
        hello_web's image embeds the table, so its QEMU error page names functions
        (the owner, 2026-12-14). Every no-OS VM image (x86-64 and AArch64) embeds it
        by default, so its panics, error pages and serial traces name functions with
        no tool (the owner: the full exception experience on VM images); the
        microcontroller images rely on the build id and the offline symbolizer unless
        one opts in. Done also requires a panic on kvm-x86_64 and qemu-aarch64 that
        names its frames, and each VM image's table size in its README.
        - [x] The build id in every image, the offline symbolizer
              (`tools/symbolize/symbolize.py`, tested on
              `coro_exceptions_detached_qemu`'s panic), the table and its reader,
              embedded in an image whose error page names `__trace_names`
              (hello_web), its size gated: 12g's (c).
        - [x] By default in every VM image: `vtr_uefi_image` and `vtr_kernel_image`
              link `vtr_frame_name` (`platforms/uefi-common/src/frame_names.cpp`),
              which names `__trace_names`, unless the image says `NO_TRACE_NAMES`
              (`fault_demo`, gated by `fault_demo_footprint_no_names`); a panic and
              `print_trace()` print `name+0xOFF` beside each address, read with no tool
              (`coro_exceptions_detached_qemu` on kvm-x86_64, qemu-aarch64 and
              qemu-aarch64-kernel; `guides_panic_qemu`). Each VM platform's README
              gives its images' table bytes (hello_minimal 22,036 on kvm-x86_64,
              22,283 on qemu-aarch64; web_app_kernel 26,601; hello_web 79,728).
              hello_minimal keeps it (`hello_minimal_footprint_trace_names`): +1,824
              bytes of `.text` on kvm-x86_64, +3,112 on qemu-aarch64. Opt-out is per
              image (`NO_TRACE_NAMES`).
- From the netstack guide (12l usage9, 2026-12-25):
  - [x] `tcp_connect` to an address with no next hop (beyond the subnet, on a stack with
        no gateway and no route for it) throws `connection_failure`
        (`network_unreachable`) at once, before a SYN, as a UDP send is refused
        (`connect_awaiter::await_ready`, `src/stack_streams.cpp`). `netstack_test`
        "connecting beyond the subnet with no route throws network_unreachable at once";
        the example's line "an address beyond the cable" reads
        `network unreachable after 0 s`.
  - [x] A failed IPv4 address resolution is reported to what was parked on it: each
        datagram draws a host unreachable of the stack's own (`flush_pending`,
        `src/stack_frames.cpp`), delivered as a received one would be: a ping ends with
        `host_unreachable` within the resolution's bound (`stack_config::neighbors`: its
        retry interval times `max_retries` + 1 requests, 4 s by default), a UDP socket's
        `take_error()` gives it, and a connect's SYN gets TCP's soft error, so the connect
        throws `host_unreachable` at its timeout (item 4's reading: no abort). A ping also
        ends on an ICMP or ICMPv6 error quoting its request (it waited for its token
        before), and frames parked while a failure is reported are left for their own
        resolution, in both families. `netstack_ipv4_test` "a failed address resolution
        ends a waiting ping with host_unreachable within the resolution's bound", "a
        failed address resolution is a UDP socket's error, host unreachable", "a host
        unreachable received ends only the ping it quotes"; `netstack_test` "connecting to
        an address nobody has throws host_unreachable after its retries";
        `netstack_ipv6_test` "a ping to an on-link address nobody has ends with
        host_unreachable once neighbor discovery gives up", "a destination unreachable
        quoting a ping ends it: no route as network_unreachable, any other code as
        host_unreachable". The example's lines: "nobody has the address"
        `host unreachable after 183 s`, the ping `host unreachable after 4 s`, "cut, the
        laptop sending" `host unreachable after 342 s` (the board's address is asked for
        again and nobody answers).
    - [x] Closed without the change for the RFC behaviour (the lead, 2026-12-25): the
          failed resolution's report and the discarded reassembly key stay in every
          image, the rule every stack follows; the alternative, an option, would let an
          image deviate. The ping branches are the sub-item below.
      - [x] The ping branches of `on_icmp_error` and `on_icmp6_error` are behind the echo
            waiters' hooks: a waiting ping's awaiter carries `echo_code::table` (the
            reply, the ICMP and the ICMPv6 error, in `src/stack_echo.cpp`), so an image
            that never pings links none of them. Measured apart
            (`footprint.py diff --symbols` against 1af1a01b6): hello_minimal and
            web_app_uefi on kvm-x86_64 .text -80 (`on_icmp_error` 851 -> 776, `on_icmp`
            +3), on qemu-aarch64 .text +0 by the section's rounding (symbols -52:
            `on_icmp_error` 824 -> 768, `on_icmp` +4); hello_web, which does not ping
            either, .text -144 on kvm-x86_64 (`on_icmp_error` -75, `on_icmp6_error` 680
            -> 610) and +0 on qemu-aarch64 (symbols -120). ICMP errors still reach TCP and
            UDP in a program that never pings (`netstack_unpinged_test`, 6 cases, IPv4 and
            IPv6; `netstack_unpinged_linked` holds it to no ping symbol); a Packet Too Big
            quoting a ping, and an error quoting another protocol's packet or another ICMP
            message, leave the ping waiting (new cases in `netstack_ipv4_test` and
            `netstack_ipv6_test`); seven new mutation entries, killed.
    - [x] The three netstack items cost every image, pinging or not
          (`footprint.py diff --symbols` against 4905e8748): hello_minimal and
          web_app_uefi on kvm-x86_64 .text +448 (symbols +430: `flush_pending` +321,
          `on_icmp_error` +87, `expire_reassembly` +26, `on_icmp` +14, `on_fragment` -18);
          on qemu-aarch64 symbols +408 (`flush_pending` +256, `on_icmp_error` +72,
          `on_fragment` +60, `on_icmp` +20; hello_minimal's .text +2048 by its section's
          rounding, web_app_uefi's +0). hello_web adds IPv6's `v6_flush_pending` +141
          and `on_icmp6_error` +98 (kvm-x86_64). A failed resolution's report and the
          discarded reassembly key are the RFC's behaviour for every stack, so no option
          leaves them out; the ping branches of `on_icmp_error` and `on_icmp6_error` are
          behind the echo waiters' hooks (the sub-item above).
          With the batch's quic and http2 changes, `hello_web.efi` grew from 1,817,088 to
          1,818,624 bytes (`tools/readme_image.py measure`, after merging main).
  - [x] IPv4 reassembly keeps a discarded datagram's key (an overlap, or any other
        inconsistency, as the IPv6 half does) until the reassembly timeout, without its
        buffer, and drops its later fragments; the key ends silently (RFC 5722 for IPv6;
        IPv4 by the same policy, decision 0022). `netstack_ipv4_test` "the rest of an
        overlapped datagram is dropped until the reassembly timeout".
  - [x] An IPv6 connect to an on-link address nobody has waits the connect's whole timeout
        too: ND's failure reaches TCP as a soft error, and only the timeout throws
        `host_unreachable` (the guide's reader against the code; the README's hazard).
        Closed without the change (the lead, 2026-12-25), for IPv4 and IPv6 alike: an
        abort is forbidden, so a connect whose next hop's resolution failed stays on its
        retries and, at its timeout, throws the soft error it last recorded
        (`host_unreachable`), as Linux reports EHOSTUNREACH there; IPv4 now matches IPv6
        (`netstack_test` "connecting to an address nobody has throws host_unreachable
        after its retries"). RFC 4861 7.2.2: "If no Neighbor Advertisement is received
        after MAX_MULTICAST_SOLICIT solicitations, address resolution has failed. The
        sender MUST return ICMP destination unreachable indications with code 3 (Address
        Unreachable) for each packet queued awaiting address resolution." RFC 9293
        3.9.2.2: "For ICMPv6, these include: Destination Unreachable -- codes 0, 3; ...
        Since these Unreachable messages indicate soft error conditions, a TCP
        implementation MUST NOT abort the connection (MUST-56), and it SHOULD make the
        information available to the application (SHLD-25)." RFC 5461 4.1: treating soft
        errors as hard in SYN-SENT "has been implemented in the Linux kernel since version
        2.0.0 ... However, it should be noted that this change violates section 4.2.3.9 of
        [RFC1122]"; its section 1: "this document unambiguously does not change the
        standard reaction". RFC 4861 7.3.3 asks only that the failed entry be deleted.
        Claude's reading: IPv4's ARP failure is the same event with no RFC naming its
        message, so it takes the same soft error (one mechanism for both families). The
        alternative was Linux's abort at the first failure, a deviation from MUST-56. A
        program bounds a connect with a deadline of its own, as the guide says.

## M5 validation

### Diagnostic handoff, 2026-12-19

The owner moved security-related diagnostics, including the current HTTPS
investigation and the individual held linked-shutdown/descriptor-reuse reproducer,
to [M6's diagnostic handoff](phase-12h-showcase-performance.md#security-and-tls-diagnostics-the-owner-2026-12-19)
for another agent. M5 continues with features and ordinary functional regression
coverage. Existing assertions remain unchanged; carried failures are not passes.
The dated session execution record is preserved there as non-normative history.

### Current validation work

- [x] Diagnose the Linux events scenario's intermittent post-limit 503
  (2026-12-19): local outer GCC ran 1130 tests, 1127 passed, two known skips;
  `hello_web_events_linux` failed in 1.23 s. After holding six plain connections,
  checking the next is refused and HTTPS still serves, closing the held sockets
  is immediately followed by `/fetch`; it received `(503, '')`. Preserve the
  connection-limit requirement and establish deterministic lifecycle evidence
  before a fix; do not add an arbitrary sleep or treat a passing rerun as proof.
  - The HTTPS composition's `accept_plain` checks `connection_budget::admit`;
    `run_plain` releases only after its awaited HTTP coroutine ends. Closing the
    six client sockets queues EOF, without ordering that release before the next
    accept. This is expected asynchronous cleanup, not a runtime admission defect.
    `test_events_linux_admission.py` deterministically reproduces the old immediate
    fetch's 503 with cleanup held pending. It verifies bounded admission observation,
    permanent refusal with a fake clock, unexpected replies and closing greetings.
    The successful greeting keeps its admitted socket for the single real fetch,
    with automatic reconnection disabled and identity checked. Fetch status, Date,
    upstream family/count, DNS and shutdown assertions remain independent.
    Nine focused fixture cases pass; all seven harness mutants and the existing
    HTTPS-budget mutant are killed. Named IPv4/IPv6 events tests pass on both
    GCC and Clang (1.1/1.7 s each). Lead regeneration and merged-tree dependencies
    pass in 96 s; named events tests pass again on main, GCC 1.1/1.7 s and
    Clang 1.1/1.6 s, with both named builds confirmed current.
    Premerge review also caught the admission remainder leaking into the fetch's
    socket timeout. Resetting the live retained socket to the original 10 seconds
    preserves its independent budget; a controlled near-deadline admission and
    delayed fetch response kills removal of that reset.
  - [x] Repeat the complete outer tier after this validation batch, including
    the cold CI prerequisite repairs below. The previous 488 s run passed every
    stage except this intermittent GCC case; named reruns alone do not replace
    the required merged-tree outer verification. Keep the push pending until
    required checks pass. Closed without the change (the lead, 2026-12-24): a later
    complete outer run on main passed, `tools/ci.sh status outer` "last outer run
    20261224-102957-1539380-ae4b9c: 1176 s of its 1200 s budget, passed", so no
    separate repeat is needed. The alternative was one more outer run for this item
    alone.
    - [x] Make the authorized M5 validation selection explicit (2026-12-20):
      `--scope m5` preserves ordinary invocation order through four scoped HTTPS
      registrations, reports the two deferred invocations as NOT RUN, and isolates
      ledger, selection and JUnit evidence from full scope. Fixture tests in
      `tools/tests/test_ci_scope.py` cover selection, caller accounting and CLI
      propagation; nine scheduling mutations and the refreshed fallback mutation
      are killed. Deps passed in 102 s (1227 tool tests); generated CTest listing
      confirms nine registrations and five selected in each scope. Full outer and
      last-line verification remain unexecuted here.
- [x] Restored the freestanding link probe's documented no-GC coverage (2026-12-19):
  the profile selects final no-GC for the all-library probe, including the existing
  capture/wrap interface. The unused undefined-reference replay rejects the missing
  symbol and its baseline/GC controls link on all five native presets. Both missing
  MCU `memchr` providers have actual ABI boundary tests and retained mutations;
  ordinary consumers retain GC and verified opt-out footprints. Evidence and exact
  scope: `plan/adhoc/m5-link-probe-gc.md`.
- [x] `m1_sim_week` runs under ASan at a smaller size through the twin's existing
  `sanitized` knob: 300 clients in place of 1,000, the same 14 periods of 12 hours, 13
  flaps and 353 renewals; linux-gcc and linux-clang keep the full size. A profile of the
  ASan run found its time spread over per-frame simulation work (event heap, stack polls,
  ASan's memset, memcpy and allocator), proportional to client traffic, with nothing the
  scenario does not need. Alone, at a 1-minute load of 1 to 2 (2026-12-21): linux-asan
  56.1 s before, 18.2 s after; linux-gcc 14.3 s and 14.3 s, linux-clang 6.9 s and 6.8 s
  (ctest times through `check.py test`).
  Two DHCP mutants (no INIT-REBOOT on a link's return, no renewal at T1) are killed by
  the ASan size (`examples/web-app/tests/mutations.json`).
- [x] Provisioned the cold GitHub GCC prerequisites; remaining failure diagnostics
  moved to M6 at the owner's direction. Historical evidence
  (2026-12-19): [run at b44a48f9](https://github.com/scalablecory/vtr/actions/runs/50481903949)
  ran 1130 tests: 1112 passed, eleven skips, seven failures in 849 s. Downloaded
  `outer-linux-gcc-diagnostics` (artifact 17308196136) preserves full JUnit output.
  New [run at 4edce413](https://github.com/scalablecory/vtr/actions/runs/50514331889)
  ran 1131 tests: 1123 passed, seven skips, one failure in 1090 s (CTest 158 s).
  Artifact 17320933559 preserves JUnit and complete CTest output. All seven
  previously failing prerequisite cases passed, as did the four newly provisioned
  ordinary interoperability cases. Checks/Clang ran 1132 tests: 1124 passed,
  seven skips, the same one failure in 1266 s (CTest 127 s); artifact 17321665197
  retains its diagnostics. Neither job establishes a full-tier pass.
  - [x] Repaired compiler-contract ownership for the capacity fixture
    (2026-12-19): KVM jobs 155899243606 and 155901658603 in runs 50525223065
    and 50525998561 stopped before tests with `ValueError: compiler contract has no
    component manifest owner: /home/runner/work/vtr/vtr`. Root CMakeLists.txt had
    registered `throw_lifetime_capacity_refused`, while the contract collector
    required a component definer. The registration now belongs to cxxabi, retaining
    its source declaration, dependency currentness and unknown-owner rejection.
    The observed failure was in CI collection, before runtime tests.
    Registration now belongs to cxxabi; the ABI-only source retains its freestanding
    fixture path so hosted tidy selection stays unchanged. Real `test_units` metadata
    collection passes on all five no-OS presets and fingerprints only cxxabi, core and
    unwind. `test_capacity_contract.py` (gone since 2026-12-25 with the slot settings:
    decision 0257 item 19) checked real CMake registration and tests-OFF
    exclusion on a fixture tree; `test_ci_tidy.py` covers the root-owner metadata crash,
    unknown owners, source/header/response invalidation and skipped/stale rejection.
    All five `throw_lifetime_capacity_refused` runs reject the six-slot accessor against
    the five-slot archive; all five `throw_lifetime_without_tests` configurations pass.
    Mutations: capacity_contract 0-1, ci_tidy 3-26, cxxabi 95, throw-trace 59/64 all
    killed, none invalid (the latter two specs selected with `--since main`). No runtime
    code or image flags changed; no footprint measurement or image runtime claim.
    - [x] Verified pushed KVM execution after the repair: run 50530745254 at
      `bcb663a0`, job 155916456317, ran all 171 registered tests and passed all
      171 in 229 s. The independent Clang/M1 failure below remains open.
  - [x] Provision native toolchains for changed-file lint: the workflow invokes the
    established --cross installers and configures all native TIDY_CROSS metadata
    before a bounded four-architecture machine.cpp native AST smoke check and the
    original event-base lint command. Cold owned fixtures in
    `tools/tests/test_github_lint.py` execute production workflow selection and real
    CMake/Ninja with fixture compilers and bounded installer/Tidy executables. They
    cover every mapped native unit, unchanged header consumers, unrelated-source
    exclusion and installer, missing-compiler and analysis failures. Retained proof:
    `tools/tests/github_lint_mutations.json` entries 0-5, all killed. Native smoke lint passed
    all four real profiles in 4.955 s after metadata preparation. Original evidence:
    lint job 155899243731 in run 50525223065 passed host/KVM Tidy then failed
    qemu-cortex-m configuration; the bounded excerpt omits the compiler value.
    - [x] Verified cold lint in run 50532306073 at `b49c1e89`, job 155921339818:
      installer output reports devkitARM GCC 16.1.0 and xPack GCC 15.2.0.
      Real metadata configuration identifies Clang 20.1.2 for KVM/AArch64 and
      those GCC versions for Cortex-M/RV32. The separate smoke command runs
      native AST analysis on all four machine.cpp units: KVM 1.0 s, AArch64
      0.9 s, Cortex-M 0.8 s and RV32 0.8 s, all passed; the event-base lint also
      passes. These are real cold-run observations, separate from local fixtures.
  - [x] Host setup installs NumPy and SciPy and verifies the discovered interpreter's
    import before proceeding. Local discovery selected `/usr/bin/python3.12`,
    NumPy 1.26.4; `audio_artifact_calibration` passed in 0.8 s.
  - [x] All setup profiles install `g++-aarch64-linux-gnu`: host probes invoke
    Clang with `--target=aarch64-linux-gnu` and need its C++ headers too.
    Local `barrier_asm_check`, `bcm2835_gpio_asm_check`, `rp1_gpio_asm_check`
    passed in 0.4, 0.6, 0.8 s respectively.
  - [x] Setup fetches decision 0048's complete MIT corpus at
    `8a1406e7d14bfcb6c046021f13cc15cfb162726d`, verifies identity before delivery,
    and restores no corpus cache. A fresh owned fetch ran locally: 478 stories,
    47142 decoded blocks, 50526 re-encoded; all eleven `http2_hpack_test` cases
    passed in 1.5 s.
  - [x] `http_pipeline_interop_exchange` nginx startup reproduced as UID 1000 on
    Ubuntu 24.04 nginx 1.24.0: exit 1, `mkdir() "/var/lib/nginx/body" failed
    (13: Permission denied)`. All five HTTP temporary paths now use the owned prefix;
    inherited ephemeral listeners remove port 18089 conflicts. `http_nginx_peer`
    covers seven lifecycle fixtures, including delayed and fragmented readiness,
    complete diagnostics and independently owned fixture cleanup.
    Both pipeline variants and both server interop tests pass GCC and Clang with nginx
    exercised (0.7 s pipeline, 2.9 s fixtures, 0.2 s server interop). A barrier forced
    simultaneous actual nginx starts on distinct ports for both compiler variants;
    every client retained all 60 request/response assertions and exit 0. Eight
    lifecycle mutants in `http`'s `tests/mutations.json` were killed; deps passed in 97 s.
    Lead dependencies passed in 96 s after merge; both pipeline variants and the
    seven fixtures passed again on main with actual nginx on GCC and Clang.
    The pure-Python fixture test is explicitly `build-nothing`.
  - [x] Extracted NTPsec colocates a relative library link beside its wrapper and
    verifies the import. Ubuntu 24.04 packages `1.2.2+dfsg1-4build2` search there
    before an installed absolute multiarch path; an owned Ubuntu container ran
    extracted `ntpdig --version`. Peer setup declares runtime libraries, including
    `libbsd0` absent in the minimal container. Local daemon and external-client
    `ntp_interop_ntpsec` passed in 7.3 s with chrony retained. Named test metadata now
    builds only `sntp_tool`. Bootstrap fixtures cover all eight flag combinations,
    failure propagation and missing libraries; eight new mutations were killed.
    Lead dependencies passed in 97 s after merge; the discovered-interpreter
    probe and all six named prerequisite checks passed on main. Final serialized
    proof killed eight prerequisite, three F5 and two installer mutations.
    These local checks do not establish a new GitHub GCC or Clang/Tidy pass.

- [x] Repair the outer tier's runtime and MCU tidy failures (2026-12-18):
  `tools/ci.sh outer --only tidy` passed 775 units but failed six `cxxabi` units,
  `unwind/src/ehabi_abi.cpp`, Cortex-M's `machine.cpp`, and RV32's `machine.cpp`
  and `plic.cpp` (`build/ci-logs/ci-tidy.log`). Errors include missing ABI
  definitions and page-heap helpers. Inspect the compile database, source selection
  and cross-toolchain arguments before changing runtime code; the regular Clang
  build and its selected tests passed. Prove the failing units and the complete
  tidy stage pass with the intended target configuration.
  - [x] Outer tidy shares component lint's supported profile mapping, rejects absent
    profiles and compile commands, regenerates only `build.ninja`, and fingerprints
    compile commands and cross arguments alongside recorded header dependencies.
    MCU allocator definitions regenerate outside the cached `FLAGS_INIT` values.
    Twenty-one fixture tests in `tools/tests/test_ci_tidy.py` pass; the 24 entries in
    `tools/tests/ci_tidy_mutations.json` prove profile and cache behavior. All ten
    previously failing units
    pass real `clang-tidy-20` checks using fresh KVM, Cortex-M and RV32 metadata;
    stale Cortex-M and RV32 caches also preserve a custom flag and acquire PAGE=0,
    with all three machine/PLIC checks passing. Configure costs about two seconds
    per fresh preset and one second for metadata regeneration.
    Shared profile ownership also covers six additional native-only units, each passing
    real tidy. Fifteen compile-only fixtures declare source-bearing CTest labels;
    their 67 compiler contract tests pass (about 25 seconds), with current passed test
    fingerprints required for coverage, including transitive manifest dependencies and
    response files. The only prerequisite build was `vtr_throw_trace` (seven steps,
    0.6 seconds). AST analysis and compiler contracts are reported separately.
    Cache fingerprints retain every compile variant and the union of their recorded
    headers; any missing variant graph prevents a stable result. Relative response
    files resolve against CTest's working directory, with the build directory as fallback.
  - [x] Run the complete outer tidy stage after merging the profile repair; the focused
    worker checks do not establish the full stage's result. Run
    `tools/ci.sh outer --only linux-clang,tidy` to refresh compiler contract coverage
    before tidy; `--only tidy` fails when that ledger is absent or stale.
    The 2026-12-19 full run passed Clang but crashed after analysis: `stage_tidy`
    accessed `.note` on `pool_run`'s tuple. Repair the result conversion and prove
    the nonempty success, failed-analysis, deadline and unchanged result paths;
    the saved unit ledger alone does not establish a complete stage pass.
    Passed after the reporting repair on 2026-12-19: Clang ran all 1,131 selected
    tests (1,129 passed, the two known disabled tests skipped) in 140 s; Tidy
    passed in 8 s with 67 current compiler contracts. One generated AST cache
    entry was invalidated to force real analysis through the repaired result path;
    all other AST units were current from the preceding complete analysis sweep.
    The combined run took 147 s; post-review dependency checks passed in 115 s.
    - [x] Convert the analysis pool result before reporting compiler contracts.
      `TidyResults` in `tools/tests/test_ci_tidy.py` exercises the real pool and
      disk ledger through the outer caller's `as_result` boundary: nonempty success,
      unchanged clean, failed analysis with diagnostics and log, and deadline work
      left retain their states and counts. Three added mutations restore the tuple
      crash, break the return shape and omit the compiler contract note; all are killed.
- [x] Repair the KVM DNS scenarios' limits check (2026-12-19): the outer run
  passed 157 of 160 tests, but `hello_web_qemu_dns6`, `hello_web_qemu_dns6_late`
  and `hello_web_qemu_dns4` failed with "TLS 962 KiB with HTTPS off". They boot
  hello_web's HTTPS-enabled image without requesting HTTPS probes. Inspect whether
  `check_limits_line` confuses the lab's requested probes with the image's selected
  features; retain checks for actual TLS budget presence and absence, total memory,
  connection counts and the three scenarios' DNS behavior.
  Lead validation: the complete outer tier passed in 508 s on 2026-12-19,
  including all 160 KVM tests in 88 s. Post-review dependencies passed in 130 s.
  - [x] Separate the selected image profile (`--image-https`) from HTTPS probes
    in all six QEMU harness callers. No runtime/image source or DNS timing changed.
    `tools/tests/test_hello_qemu_limits.py`: 3 offline tests through the actual main
    caller, the registered DNS arguments and exact failed limits line, TLS presence
    and absence across probe selections, counts, arithmetic and RAM negatives.
    `tools/tests/hello_qemu_limits_mutations.json`: 3/3 killed (original probe/profile
    confusion, disabled TLS assertion, disabled resource sum). Named kvm-x86_64
    tests passed: dns6 14.9 s, dns6_late 22.0 s, dns4 18.3 s; hello_web build
    124 steps/45.2 s. DNS scenarios are registered only on x86, so no AArch64
    DNS test exists to run. Source/Python lint and docs-check passed. Parent awaits
    lead validation; lead refreshes generated PLAN.md after merge.
  - [x] Re-run deps after the lead's PLAN.md refresh: worker deps stopped at the
    expected stale generated plan check (8 s); docs-check and indexes passed first.
    The merged full outer run passed dependencies in 88 s, followed by the
    post-review dependency pass above.
- [x] Keep outer KVM status current after the trace-name size check (2026-12-19):
  the complete outer run passed in 508 s, but the subsequent status reported
  `hello_web_trace_names_size` pending. A KVM-only repeat passed that one test in
  1 s and immediately left the same test pending again. `test_units` fingerprints
  absolute command paths, including this test's output, while `trace_names.py`
  rewrites OUT.bin on every run. Make unchanged generation or input/output
  accounting stable; retain the 64 KiB size cap, changed-output replacement and
  invalidation when the image or generator changes. Prove a pass followed by a
  current status, without repeatedly rerunning an unchanged test.
  - [x] Remove the size gate's generated output from its command: `--check-size`
    generates the same table in memory, requires a cap and rejects OUT. Normal
    output generation and append remain unchanged. Tiny compiled ELF fixtures run
    the production CMake command through real CLI I/O and `test_units`: first and
    unchanged passes preserve currentness; changed ELF and generator each invalidate
    before a pass and remain current afterward. Exact-cap succeeds, over-cap and
    malformed ELF fail; incompatible CLI arguments fail with usage errors.
    The real CI pool/ledger adapter records the stable passing fingerprint and
    refuses to record malformed or oversized generation as passed. Mutation proof
    includes the original caller defect, a lost cap, exact-cap rejection and lost
    ELF invalidation (`tools/tests/trace_names_mutations.json`).
  - [x] Lead: verify actual outer pass followed by status current after merge;
    worker fixtures do not claim the main KVM ledger is current.
    Passed on 2026-12-19: the complete outer tier took 507 s, including all 163
    KVM tests in 102 s; the immediate outer status check exited 0 with every stage
    current. Post-review dependencies also passed in 111 s. The native events
    coverage is included in this outer run; its separate postmerge AArch64 run
    passed in 17.0 s.
- [x] Prepared Tidy's prerequisites in the cold GitHub checks job (2026-12-19):
  `.github/workflows/ci.yml` runs only format, regenerate, deps, compliance and
  tidy in that job; it restores only ccache, and `setup-github.sh` there installs
  only host tools. The native compile databases are absent, and Clang's separate
  job cannot supply this job's current compiler-contract ledger. Install the
  required toolchains and prepare metadata and compiler-contract evidence in the
  same job before Tidy. Preserve profile coverage and missing/stale-contract
  failures; do not transfer a ledger from a different checkout or build every
  native tree merely for metadata. Prove the cold-job command sequence and
  dependency ordering with fixtures before calling this integration complete.
  - [x] Checks now run cheap checks, native metadata preparation, full Linux
    Clang coverage and Tidy as separate fail-fast steps in one checkout. Clang
    was removed from the matrix to avoid duplicate coverage. The native metadata
    helper derives its presets from `TIDY_CROSS`; real configurations produced
    197/187/143/144 commands without target builds. Setup selects peers, cross
    compilers and AArch64 headers. Its host packages also include Valgrind, whose
    missing `memcheck.h` blocked GCC, Clang and FMA builds in the observed cloud
    run. Installer and workflow fixtures pass; seven mutants are killed. The
    worker's full tool suite and dependencies passed before the package-only
    correction; the affected fixtures and mutations passed again afterward.
  - [x] Verified the new checks job in GitHub after the independent build-check
    failure below is diagnosed. The existing
    [run at 1969d94f](https://github.com/scalablecory/vtr/actions/runs/50476767694)
    confirms the missing profiles and header; fixture/local metadata evidence is
    not a new successful cloud run.
    The later run at `b44a48f9` passes the independent FMA job (11/11 tests,
    1517 s), lint and TSan; checks still stops before Clang/Tidy at the
    reproduced Ninja diagnostic defect. GCC builds successfully and then exposes
    the separate test prerequisites and failures listed above.
    Run 50514331889 passes setup, format, regeneration, dependencies, compliance
    and native Tidy metadata preparation. Clang then fails only `hello_web_linux`
    with the TLS EOF recorded above; Tidy is skipped by the intended fail-fast
    dependency. The later
    [run at b2e34965](https://github.com/scalablecory/vtr/actions/runs/50516733969)
    passes the complete checks job: format, regeneration, dependencies, compliance,
    native metadata preparation, Clang (1132 run, 1125 passed, seven skipped,
    1646 s), and cold Tidy (807 passed, 67 current compiler contracts, 709 s).
    The separate GCC job still fails the intermittent M1 HTTPS case above;
    this verifies cold prerequisite delivery, not an overall green workflow.
- [x] Provision the pinned QEMU for the cold KVM job (2026-12-19): that run
  executed 163 tests, with 95 passing and 68 failing, including the freestanding
  exception probes. The job installs system QEMU through `--peers` and caches
  only ccache, while `qemu_run.py` requires the pinned 11.1.4 prefix. Provision
  and cache the required build consistently with decision 0049; preserve actual
  failed-test diagnostics to confirm the cause and any remaining failures.
  Do not substitute an unsupported emulator or skip the native tests.
  - [x] Add KVM-only pinned cache/provisioning and complete failure-log artifact
    selection for outer/checks jobs. Local workflow/setup fixtures cover cache hit,
    miss and installer failure with mocked installation; production capture retains
    full assertion context and failure status. Proofs:
    `tools/tests/github_kvm_mutations.json`.
    Lead validation: the complete local outer tier passed in 481 s, with all 163
    KVM tests passing in 90 s, followed by a current outer status (exit 0).
    Post-review dependencies passed in 95 s. These results do not replace the
    separate cloud verification below.
  - [x] Verify provisioning and artifact transport on an actual cold GitHub run:
    [run at b44a48f9](https://github.com/scalablecory/vtr/actions/runs/50481903949)
    restores the pinned QEMU cache, verifies emulator 11.1.4 and passes all 163
    KVM tests in 225 s with no ccache hit. This proves cache-hit provisioning;
    cache-miss installation remains covered by the local fixtures. The failed
    checks job uploaded `checks-diagnostics`
    (artifact 17307890210, 4374 bytes); the GitHub artifact API downloaded its ZIP,
    and reading `ci-logs/deps.log` recovered the complete assertion below.
- [x] Diagnose and fix the cold checks job's
  `Build.test_a_custom_command_left_undone_fails` failure (2026-12-19): the
  custom-output check now recognizes Ninja's recorded-mtime explanation without
  weakening missing/stale output rejection or completed/always-run build acceptance.
  - [x] Retrieve the complete failure from that run's diagnostics: line 135's
    `assertFalse(ok, out)` fails after advancing `gen.in`'s timestamp. The
    reported result is `[ok] build p gen (up to date) (0.2 s)`. Missing-output and
    completed-build assertions before it passed. The hand-written Ninja fixture
    does not configure CMake. Root Ninja is 1.11.1; establish the cloud tool's
    actual explanation before choosing a fix.
  - [x] Reproduce the identical assertion before editing with the PyPI `ninja`
    1.13.2 wheel in `/tmp/vtr-m5-ninja`: its selected executable is
    `/tmp/vtr-m5-ninja/bin/ninja`, reporting
    `1.13.2.git.kitware.jobserver-pipe-1`. The raw dry run says
    `ninja explain: recorded mtime of gen.hpp older than most recent input ../../gen.in`
    followed by timestamp values. The old regex ignored this form. `/usr/bin/ninja`
    1.11.1 passes the original fixture; the runner-image manifest lists 1.13.2,
    but the failed cloud job did not log its selected executable/version, so its
    exact binary remains unknown. No installer or tool pin changed.
  - [x] Both local Ninja variants pass all 13 focused build tests after the fix;
    fixtures exercise explanation variants through the build result, exclude
    unrelated/symbolic/always-dirty explanations, and reject changed commands.
    All 17 build-oracle entries in `tools/tests/check_mutations.json` are killed
    with each Ninja variant, including restoration of the missing grammar;
    post-review consolidation removed a duplicate membership-guard mutation
    while retaining its new negative fixture. Source and Python lint pass.
    Lead regeneration and full dependencies pass in 95 s after the implementation
    merge, completing the worker's stale-plan-blocked check.
- From phase 12h, Security and TLS diagnostics (moved back into M5 by the owner, 2026-12-21):
  - [x] Intermittent host HTTPS handshake failures diagnosed and fixed (2026-12-21): a
    closed socket's linked `IORING_OP_SHUTDOWN` shut down the next accepted connection,
    which took its descriptor number; `uring::ring::close_fd` now keeps a closed socket's
    descriptor until its operations end. The record of the failures, as it was:
    `hello_web_linux`
    failed in 7.56 s on `GET /items/1` over HTTPS on 127.0.0.1, expecting
    `200 {"id":1,"name":"serve"}` but receiving Python SSL
    `UNEXPECTED_EOF_WHILE_READING`. Pinned curl HTTP/1.1 and HTTP/2 GETs and
    POSTs, the HTTP/2 multiplexed paths, and the first Python HTTPS GET `/`
    passed beforehand. Investigate the actual host composition and connection
    lifecycle with retained diagnostics; do not replace the failed assertion
    with a retry or infer a TLS implementation cause from the EOF alone.
    Clang failed in 7.55 s on the same HTTPS path over `::1`, after all IPv4
    HTTP/HTTPS paths and the first IPv6 HTTPS GET `/` had passed.
    Run 50516733969 at `b2e34965` instead fails only `m1_linux_sockets_https`
    (3.67 s), concurrent curl index 13: `SSL_ERROR_SYSCALL`. Its eight HTTP and
    eight HTTPS clients retain all response assertions; metrics show nine TLS
    handshakes, one handshake failure, peak eight and zero refusals. Artifact
    17321995751 retains the full output; `hello_web_linux` passed in that run.
    Run 50517300611 at `2b02b0f1` passes GCC (1124 passed, seven skipped) but
    Clang fails only `hello_web_mdns_linux_conflict` (7.12 s). Rename, resolution,
    new-leaf verification and `GET /cert` passed, then the server logged the
    client's alert 50 before Python's EOF. Artifact 17321639619 retains this
    output; both other HTTPS cases passed. A local named M1 GCC run passed in
    20.4 s without rebuilding. These passing runs do not close the intermittent
    defect; establish causes in the actual compositions and retain diagnostics.
    Run 50525998561 at `0a9ea4e5` again fails only M1 HTTPS (3.58467 s), curl
    index 11 with SSL_ERROR_SYSCALL. Artifact 17325461410 records seven completed
    handshakes, three failures, peak eight and zero refusals. Shutdown can cancel
    other pending handshakes after the first failure; these counters do not prove
    three independent defects. Checks jobs in runs 50525223065 and 50525998561
    passed Clang (1133 run, 1126 passed, seven skipped) and Tidy (809 passed,
    67 compiler contracts current).
    Run 50530745254 at `bcb663a0` instead fails only M1 HTTPS on Clang (3.91522 s),
    concurrent HTTPS curl 12, with the new diagnostics retained in artifact
    17327058086. Its transcript shows TCP connected and ClientHello sent, then
    SSL_ERROR_SYSCALL, with no incoming server TLS flight shown. App counters were
    eight completed handshakes, two failures, peak six and zero refusals; cleanup
    cancellations may contribute to the failure count. This narrows the observed
    phase, not the cause. GCC passed; KVM passed all 171 tests as recorded above.
    Run 50535810183 at `0d7b95f6` subsequently passed all six jobs: GCC 1126 passed
    of 1133 with seven skips; Clang 1127 of 1134 with seven skips; KVM 172 of 172;
    Tidy 809 passed with 67 compiler contracts current, plus TSan, FMA and native lint.
    This verifies that tree's repairs, not an HTTPS cause or an unqualified full-tier
    pass; the intermittent scenarios and optional verification gaps remain open.
    Run 50544202294 at `02df375e`, with the selected server reasons, again failed only
    M1 HTTPS on GCC (3.86717 s), concurrent curl 14. Artifact 17332686752 retains the
    first server report:
    `code=connection reset stopping=0 has_alert=0 alert=0 peer=0`.
    The client connected and sent ClientHello (512 bytes), then reported
    SSL_ERROR_SYSCALL with no incoming TLS flight shown. Counters were nine completed
    handshakes, one failure, TLS peak seven, no refusals and zero held slots. GCC ran
    1137 tests: 1129 passed, seven skipped, one failed, in 206 s at load 4.46/3.25/1.37.
    The error category does not identify a peer TCP reset or the failing operation:
    tls-stream maps transport EOF and handshake close_notify to `connection_reset`;
    uring maps both ECONNRESET and EPIPE to it. Preserve this distinction before a runtime
    correction; the other two original scenarios also remain open. Retained local
    artifact: `/tmp/vtr-m5-02df-gcc-diagnostics.zip`, JUnit
    `ci-state/linux-gcc.junit.xml`.
    Run 50869395471 at `7082d60a` passed all six jobs; the next, 50873794082 at `b3bedcda`
    (test clients and a header move only), failed `hello_web_linux` on GCC (7.88 s,
    `GET /items/1` over `::1`) and, for the first time, `host_https_reason_success` on
    Clang (0.87 s): concurrent curl 12 connected, sent its ClientHello, then got
    SSL_ERROR_SYSCALL, and the server's first report was the one above,
    `code=connection reset stopping=0 has_alert=0 alert=0 peer=0`.
    - [x] Retain diagnostic evidence before further causal investigation:
      hello reports the failed operation phase and bounded remaining server log;
      M1 keeps file-backed verbose curl stderr separate from response stdout and
      prints the failed client's last 4000 bytes into retained CTest output.
      The initial delivery passed five forced-failure fixtures on GCC, Clang
      and ASan+UBSan (0.4 s each), killing its seven entries in
      examples/web-app/tests/host_https_diagnostics_mutations.json.
      Updated M1 passed locally in 20.4/20.5/20.5 s respectively. These checks
      establish diagnostics, not a cause or runtime correction; all three
      intermittent scenarios remain open, with their assertions unchanged.
    - [x] Retain the server's first public handshake failure before cleanup (2026-12-19):
      an optional compile-time-selected `noexcept` reports hook records the error code,
      stopping state and alert presence/value/origin. The Linux M1 demo selects a
      nonblocking reporter bounded to eight lines. Eight actual accept/handshake/cleanup
      cases, the real M1 failure-output carrier, throwing-hook refusal and eight verified
      successful TLS clients cover metadata, ordering, releases and no false reports.
      All fourteen closing mutations were killed with zero invalid or unchecked entries.
      GCC, Clang, ASan+UBSan and focused TSan checks pass; the component gate passes,
      with the separate ASan week-duration gap in
      [upkeep](upkeep.md#slow-and-load-sensitive-tests). Native hello-web and M1 integration
      pass on single-core x86, ordinary x86 and AArch64. Unselected plaintext/ordinary
      HTTPS images retain identical sections and symbol names on both architectures;
      ordinary Linux GCC HTTPS is also unchanged. Detailed scope, costs and timings:
      [the investigation record](adhoc/scratch-m5-host-https-failures.md).
      No spontaneous failure, cause or runtime correction is claimed; all three
      original scenarios remain open.
    - [x] Retain connection tuples and bounded TCP controls for the three Linux HTTPS
      scenarios (2026-12-19). The Python harness confirms collector readiness, SLL2
      and separate IPv4/IPv6 snapshots, preserving primary-flow control events and
      cap/drop/truncation status through the existing failure output. Curl metadata
      uses stderr; Python records its tuple before TLS wrapping. Collector failures
      preserve the primary functional error. CI explicitly installs decision 0008's
      existing tcpdump tool under `--peers`; application code and assertions are unchanged.
      Four collector fixtures and eight diagnostic fixtures cover positive collection,
      IPv6 matching, early RST retention through noise, failed collection, pre-connect
      failure, response stdout and owned-child cleanup. All 53 affected closing mutations
      were killed: 45 built, eight compile-unchecked shell/CMake/workflow entries, zero
      invalid or failed compiles; all baselines passed. GCC, Clang and ASan+UBSan pass
      the diagnostic suite and all three scenarios; focused TSan passes. Compliance
      passes in 2 s and source dependencies in 109 s. No C++/header/CMake/image inputs
      changed, and no new footprint claim is made. Exact scope, probe limitations,
      historical versus closing logs and timings are in
      [the investigation record](adhoc/scratch-m5-host-https-failures.md).
      These checks establish metadata delivery; no spontaneous failure was reproduced
      and no cause or runtime correction is claimed.
      - [x] Retrieved actual CI primary-flow metadata from run 50551271073,
        GCC job 155980697960, artifact 17334534308. Both retained failed attempts
        have ready collectors, matched primary tuples, zero kernel drops and no
        cap/file truncation. IPv4 M1 and IPv6 hello-web both show server FIN before
        client payload. This verifies capture delivery, not a cause or correction.
    - [x] Cause and fix (2026-12-21). The TLS host ends a connection with the pump's
      `flush_and_shutdown_write` (a send with `IORING_OP_SHUTDOWN` linked) and then
      `state.close()` at once; `fd_handle::close` canceled the slot by key and closed the
      descriptor. On kernel 6.14 (the Ubuntu 24.04 family GitHub runs on) the linked
      shutdown is issued by an io-wq worker that resolves the descriptor number only then,
      and the cancel submitted in the same batch finds nothing (-ENOENT): the accept
      loop's next connection took the number and had its sending side shut down. Artifact
      17334534308's capture shows it: 52194's close_notify and FIN never came (the
      client's FIN, then its RST), and 1.3 ms later the server's FIN went to 52224,
      accepted after it, whose ClientHello the server then ACKed (a shut-down socket, not
      a closed one).
      Kernel 7.0 (this machine) resolves the number before the close, so no local run
      fails. `ring::close_fd` replaces `cancel_fd`: it closes at once when nothing names
      the descriptor, else at the last terminal completion (`op_payload::close_after`).
      Reproducer `uring_descriptor_test` (5 cases): its first case failed 20 of 20 runs
      on 6.14 in QEMU before the fix (19 or 20 stray FINs in 20 rounds each), 0 of 20
      after; the other four check the descriptor's lifetime on any kernel. The four host
      tests in a 6.14 QEMU guest with the host's root (main's binaries vs the fix's, under
      busy loops; 10 runs at 4 vCPUs plus 25 at 2 vCPUs per test) failed before the fix,
      GCC: `hello_web_linux` 2 of 35, `hello_web_mdns_linux_conflict` 4,
      `host_https_reason_success` 4, `m1_linux_sockets_https` 2; Clang: 1, 5, 7 and 4 of
      35; each with the CI signature (Python's UNEXPECTED_EOF or, once, no response to
      `GET /fail`; curl's empty response with `code=connection reset stopping=0
      has_alert=0 alert=0 peer=0`). After it: 0 of 35 for each test on both compilers.
      On kernel 7.0 locally, 10 runs each under four busy loops: 0 of 160 failed before
      and after, on GCC and Clang. Mutations: 11 new
      entries in `hal/linux/uring/tests/mutations.json`, 10 killed, one defensive
      survivor; the spec's `--since main` selection killed 78 of 82, four expected
      survivors. `check.py gate uring` passes.
      - [x] Confirmed on GitHub runs after the merge: the six main runs from 41625050 to
        d2e3e619 passed every job, where the runs before it failed on these tests.
