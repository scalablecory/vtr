# Phase 12g: The hello-web showcase

Added on 2026-12-14 (the owner; `plan/reviews/2026-12-14-plan-reorganization.md`,
change 1): one example with every HTTP version, NTP time, JSON in and out, IPv6 and
mDNS, a self-signed certificate, the event log on the console and display, and the
error page with async frames. It is first in `PLAN.md`'s order and part of M5. The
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
  - [ ] (b) Time from NTP, not from an upstream HTTP server. The host runs an NTP sync
    loop as a service (`web::ntp("pool.ntp.org")`, the server's name resolved through
    the host's resolver, polled on RFC 5905's schedule with the discipline in
    `libraries/net/ntp`). A handler takes `web::wall_clock&`, which reads the
    disciplined time, or reports "not synchronized" before the first good sample.
    `web::wall_clock` is a class (decision 0108, items 8 to 12).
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
      - [ ] The sim part without web::ipv6 (its environment's DNS server followed on the
        hook) and the fetcher's resolver following the twin's lease are compiled, not run:
        no twin passes web::ntp without web::ipv6, or a fetcher with a lease change.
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
        - Landed: the observer's `addresses_changed(change, hostname)` gets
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
      - [ ] A pulling HTTP/2 handler that asks for the peer is untested (an expected
        survivor in `libraries/net/http2/tests/mutations.json`).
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
      - [ ] Not on UEFI (no image of it), and its fetch is plain HTTP: the HTTPS
        fetch stays covered by `web`'s and the web-app's tests only.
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
  - [ ] (c) Every HTTP version from one route table: HTTP/1.1 cleartext on 80;
    HTTP/1.1 and HTTP/2 over TLS on 443 (ALPN `http/1.1` and `h2`); HTTP/3 over QUIC
    on UDP 443 (ALPN `h3`).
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
      - [ ] `web::h3{}`: waits for phase 11's HTTP/3.
      - [ ] `examples/https` still keeps its own copy of the TLS slots for HTTP/2; retire
        it onto `https_server` with `h1_h2` (the item below).
        - [ ] It cannot retire today (the owner to decide): it is the libraries composed
          by hand (`http`, `http2`, `tls`, `tls-stream`, `uring`; no `web` or `web-host`)
          and the server tlsfuzzer, testssl.sh and h2spec run against, and it needs what
          `https_server` lacks: session tickets (`--tickets`, tlsfuzzer's resumption
          scripts), a slot count of its own (`--connections N`, the HTTP/2 build's 16
          slots for h2spec), TLS without the plain listener, and the TLS client
          (`https get`, the self test, the twin's client). It could retire once
          `https_server` takes ticket keys and a slot count and can serve TLS alone, and
          the client moves to an example of its own; or once the suites run against
          `hello_web_https` and the example is reduced to the client. Its HTTP/2 now
          shares its connection pool (the `h2_request_buffers` item under "No fixed cache
          of frame buffers"); the README's "Why this is not `web_host::https_server`" says
          the same.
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
          - [ ] The web-app's fresh ready line after a rename (`rpi_app.hpp`,
            `kernel.cpp`) has no test: no test of those images holds their name with a
            rival, and the web-app twin has no `on_mdns_state`.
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
      - [ ] HTTP/3 in the twin and `--http3-only` in `hello_web_qemu`; a client that
        follows `Alt-Svc` from h2 to h3.
    - [x] `http2`'s server gains `http`'s awaited handler kind (decision 0102): each
      stream's handler a child task of the connection, at most
      `SETTINGS_MAX_CONCURRENT_STREAMS` at once, with 13j's per-stream failure table
      (0108 item 16). The task's frame comes from the default pool, not the request's
      arena as item 16 says: a handler may give the arena back while its task runs.
    - [x] `server_config::always_fields` in `http` and `http2` (the plan's
      `server_settings` is `server_config` in both): a prepared field set appended to
      every response, error answers included, which carries the host's `Alt-Svc` (0108
      item 17; no Alt-Svc parser).
      - [ ] A host sets it: no host announces anything yet. 443's `h3` waits for
        `web::h3{}`; port 80's announcement of 443 comes with it, so a client is never
        sent to a version the host does not serve.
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
        `hello_web_https_twin` (2) and `hello_web_https_linux` under curl (3). http2's
        connection waits for a pair (`http2_pool_test`).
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
        - [x] Running dry is back-pressure: a request waits for its output buffer and its
          body's (`buffer_waits`) up to `read_timeout`, then the connection closes
          (`no_buffer`) or the stream is refused, retryable (`refused_no_buffer`).
        - [x] `https_server`'s `h2_buffers`, `h2_connections` and `h2_request_buffers` are
          gone (with `h2_buffer_size`, the body clamp to it, and the h2-only pool): HTTP/2
          serves from the host's connection pool. The twin checks one idle-to-busy
          connection's peak (2 with no body), hello_web_linux curl's (3 to 6, with the
          pool's peak). hello_web on kvm-x86_64 against main: .bss -262,144, .text
          +7,968 (the pieces and the waits, with the event log's version change beside
          them), .rodata +112.
        - [ ] The input buffer is held for the connection's life, not returned between
          frames: a lease per read (taken when bytes are ready, returned once the frames
          in it are parsed) needs a readiness wait in `io::byte_stream`, which has none.
        - [ ] A frame larger than one buffer is taken in pieces, not as a `buffer::chain`;
          a request body still lives in one connection buffer (as HTTP/1.1's), so a body
          is bounded by the buffer's size as well as `limits.max_body`.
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
          - [ ] A response trailer from a streaming handler is refused on HTTP/2
            (`add_trailer` returns false); HTTP/1.1 sends them.
          - [ ] Buffered and awaited handlers still get the body whole in one connection
            buffer, bounded by its size as well as `limits.max_body`.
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
          - [ ] hello_web_twin's HTTP/2 client reports no completion order, so the
            order of interleaved slow and fast streams is pinned at the library level
            (`http2_streaming_test`), not through hello.cpp's table.
        - [ ] Per-connection state (the stream table, HPACK's dynamic tables, the field
          block and decoded-list scratch: about 45 KB with `h2_storage`) is still in the
          connection's coroutine frame from the default pool, not an `object_pool` sized
          by the connection budget: a static pool of `max_https_connections` would add
          about 1.4 MB of .bss until the field block and decoded list move to leases or
          the request arena.
        - [ ] A request's body in its request arena rather than a connection buffer (its
          head and trailers already are).
        - [ ] Growth with load: the pools have no ceiling of their own; where the
          composition has a growing allocator (the general heap, phase 13i) they grow
          from it until the system is out of memory and give memory back when idle. What
          bounds memory is the protocol layer's limits, not the pools: concurrent
          connections, `SETTINGS_MAX_CONCURRENT_STREAMS`, `SETTINGS_MAX_HEADER_LIST_SIZE`,
          the flow-control windows, the body limit (the owner, 2026-12-15).
        - [x] examples/https keeps its own `h2_request_buffers` and a pool sized by it
          (`examples/https/https_h2.hpp`): move it onto the shared connection pool as
          web-host did, or say in its README why it stays. Moved: `h2_request_buffers`,
          `h2_conn_buffers`, `h2_config` and the HTTP/2-only pools are gone; `h2_server`
          serves from the context's pools with http2's default config, and the HTTP/2
          build's pool is one buffer per slot plus 8 spare ones (a dry pool is
          back-pressure). `https_h2_sim`'s uploader holds `max_request_buffers` bodies and
          the next connection is served with no buffer wait.
        - [ ] A test for the flush before a body wait (`take_body_buffer`'s
          `out_.size() > 0` flush, an expected survivor in http2's spec): a response
          written but unsent when a body starts waiting reaches the peer during the wait.
    - [x] A handler naming a version does not compile: `web`'s parameter check refuses a
      type derived from `http::request` or `http::response` (`web_version_refused_*`),
      and `web_h2_test` serves one table's plain and coroutine routes over HTTP/2.
    - [ ] A3: HTTP/2 ALTSVC frames (RFC 7838 section 4): the server sends one on
      stream 0 with `web::h3{}`.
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
  - [ ] (d) A color-coded, scrolling event log (the owner, 2026-12-14). It shows on
    the QEMU display at whatever size the host gives, and on the console on Linux.
    Typical events: a DHCP lease, DNS queries and answers, NTP syncs and steps, each
    request (method, path, version, status, duration), TLS handshakes and failures.
    It needs nothing the other parts wait for, so it can land first. A decision
    record first, as part of the record above or its own.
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
                    - [ ] The Linux host still starts its clock at the leap table's last
                          change (a first step of years): it could seed from
                          CLOCK_REALTIME the same way.
        - [x] mDNS events: `native_mdns` reports each responder state change ("vtr.local
              probing", "announcing", "serving"; a warning when a conflict renamed it).
              - [x] Tested: hello.cpp passes both `web::mdns` and `web::event_log`;
                    `hello_web_twin` (`twin_ipv6.cpp`) checks the lines in order (probing,
                    announcing, again for the SLAAC address, serving) and
                    `hello_web_qemu` finds each on the console and the screen.
        - [ ] The Linux host logs no address (it has no DHCP); the level is chosen at
              compile time only (`event_log_at<level>`).
        - [x] TLS handshake lines tested end to end: `hello_web_events_twin` (a
              handshake, a refused name's alert) and `hello_web_events_linux` (the line
              on stderr), on the `hello_web_events` test program.
              - [x] On QEMU since (f): `hello_web_qemu` requires the `handshake, ALPN h2`
                    and `ALPN http/1.1` lines.
              - [ ] The line names no server name: the hosts' TLS servers configure no
                    names (they accept any), and `tls::server` keeps only a configured
                    one, so the name the client sent is not available after its
                    ClientHello.
              - [ ] `sim/events_twin_test.cpp` copies the HTTPS twin's client helpers
                    (marked "mirrored in"): move them to a shared test header.
        - [x] The DNS and TLS hooks are static: `reports.hpp`'s program-wide globals are
              gone; `hello_web_mdns` is 57 bytes and `hello_web_https` 239 bytes smaller
              on kvm-x86_64 than with the hooks (`footprint.py diff --symbols --base
              main`), and with the one report call left deleted by hand both are equal
              symbol for symbol (zero cost without the log); `hello_web_https_footprint`
              and `hello_web_mdns_footprint` forbid `events_reports`.
              - [ ] The fetcher's resolver keeps a run-time `dns_hook` (handlers name
                    `web::fetcher`'s type, so it cannot depend on the options): a
                    program that fetches without the log pays a null check per lookup.
                    Neither hello-web image fetches.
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
              - [ ] On AArch64 the paced console's wait on a stalled UART is shown by the
                    PL011 model only (`arm_test`'s `put_some` case): QEMU's PL011 blocks
                    the CPU's thread in its write (hw/char/pl011.c), so no QEMU run can
                    show it; phase 15's hardware can.
              - [ ] No image test prints while a paced line is half out: the HAL's
                    newline before a print (`write` and `vprint` ending the open line) is
                    shown by the log's UART model alone.
              - [ ] The pacing assumes 115,200 baud: COM1 is set to it, but on AArch64
                    the firmware chose the PL011's rate, which nothing reads back.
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
    - [ ] The display sink:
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
            - [ ] The text-grid README's Benchmarks still give the whole repaint only:
                  add the longest pass per framebuffer size, taken on a quiet machine
                  under the `measure` skill (the numbers above were at load 7).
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
            - [ ] Unverified on hardware (phase 15): TCG models no caches, so no QEMU
                  test sees the difference (the call's mutant survives
                  `a64_display_*_qemu` and `hello_web_qemu`).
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
            avahi-browse, the leaf naming vtr.local, a moved address announced).
      - [x] (f)'s part: `hello_web_mdns` (mdns/hello_mdns.cpp) is now a subset of
            `hello_web`; delete it with (f), its twin cases and `hello_web_mdns_qemu`
            moved into `hello_web_twin` and `hello_web_qemu`.
      - [ ] The ready line comes once vtr.local is announced, which may be before the
            lease: `hello_web_qemu` may then see no `/now` 503 (it requires the 503 line
            only when it saw one; the twin tests the 503).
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
          - [ ] RFC 6724 6's rules 1 to 5, 7 and 9 (RFC 8305 4's MUST sorts by all ten)
                compare the source address each destination would use; no stream source
                gives it, so they are not applied (matrix row 8, partial). Each source
                would need a "source address for this destination" query (Linux: a
                connected UDP socket's getsockname; the native stack: its route and
                source selection).
          - [ ] Section 5's SHOULD that the resolver go on processing answers for 1 s
                after the connection, for its cache, is not done: a canceled lookup's
                socket closes at once (matrix row 14). It needs a lookup that outlives
                its caller, with the name copied.
          - [ ] Section 3.1: the resolver asks its servers in the order set, not IPv6
                first, and keeps at most three whatever their families (matrix rows 6
                and 7).
          - [ ] Section 7 (NAT64 and DNS64: detection, synthesis for IPv4 literals and
                broken AAAA records) is not done (matrix rows 19 to 21).
          - [x] `platforms/web-host/README.md`'s Linux fetcher paragraph says the connector
                races the addresses (RFC 8305).
      - [ ] The stable secret is drawn per boot on UEFI (no storage), so the SLAAC
            address changes at each boot (RFC 7217 wants it stable per network).
      - [ ] The fetcher's resolver on the UEFI and simulated hosts (`web::fetcher`'s type
            does not depend on the options) asks A records over IPv4 alone; hello.cpp does
            not fetch. The Linux host's is dual-stack (above).
      - [x] Tested on QEMU: DHCPv6's DNS server used alone on UEFI,
            `hello_web_qemu_dns6` (kvm-x86_64, 13 s): the lease names no DNS server
            (dnsmasq sends no option 6), the routes, then `/now` NTP's time from the IPv6
            source found through DHCPv6's server; its mutation (DHCPv6's servers dropped
            from the NTP part's list) killed there, where `hello_web_qemu` lets it
            survive.
      - [ ] HTTP/3 listeners per family, with (d)'s HTTP/3.
      - [ ] Untested on QEMU since hello_web passes `web::ipv6`: the UEFI lease
            resolver's report to the event log (`uefi_routes.hpp`; no image passes
            `web::event_log` without `web::ipv6`, none fetches), and the UEFI set's
            `ipv6_changed` to the responder (the lab's RA comes while it still probes);
            both kept in `mutations.json` as expected survivors, the simulated set's
            same wiring killed in the twin.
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
      - [ ] `h3` and `json` gates: with (d)'s HTTP/3 and (a)'s JSON, which add them.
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
      - [ ] The TLS client helpers (connect, handshake, pinned GET over HTTP/1.1 and
        HTTP/2) are mirrored between `sim/twin_https.cpp` and `sim/events_twin_test.cpp`:
        extract one shared helper.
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
        - [ ] The mDNS and screendump failures did not recur in 40 kvm-x86_64 runs and 10
          qemu-aarch64 runs, so their causes (the ULA added in the same change as another
          address; a line printed but not yet painted, or the offset change above) are
          read from the code, not a kept log. qemu-aarch64 passed 10 runs in 10.
        - [ ] `display_out::set_utc_offset`'s forwarding of the change's instant
          (platforms/web-host/uefi/.../host_log.hpp) has no deterministic test: only a
          QEMU run where a line waits through NTP's adjustment shows it.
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
      - [ ] The request times did not fall on the quiet machine: 1.4 to 38 us (most 2 to
        10 us; the failing routes 175 to 187 us), where the loaded set read 0.9 to 10 us.
        So the host's load was not what made them long. Find where a request's time goes
        inside the guest before the next retake: the display sink's paint passes and the
        console on the single core, QMP screendumps every 0.25 s pausing the vCPU, timer
        reads under KVM, TLS for the HTTP/2 requests; measure with the event log's own
        timestamps and a run without the display and without screendumps.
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
    - [ ] The router's `pull_body` frame (216 to 224 bytes) comes from the default pool
      on every request of a table with a body route and coroutine handlers
      (`hello_web_memory`); it could live in the request's arena, as a coroutine
      handler's frame does.
    - [ ] A request's arena is one block sized for the worst case any route could need
      (98,880 bytes for hello.cpp: the 64 KiB body, a handler frame and a fetch's body),
      while hello.cpp's routes use 64 to 4,160 bytes (`hello_web_memory`); size it per
      route, or grow it on demand, so a GET does not reserve a POST's body.
  - [ ] (i) A live dashboard as the index page (the owner, 2026-12-17): `/` serves a
    static HTML page (no server-side templating) whose script uses the showcase's own
    APIs, so hello-web shows a website built on the libraries, not only REST routes. A
    decision record first (an amendment to 0108 or its own): the page's asset, the new
    routes, and which parts they opt into. Each new route or source is an argument to
    `web::run`, so `hello_web`'s footprint gates still price each part and hello.cpp
    stays one screen.
    - [ ] The page: one HTML file with its script and style, served from the image
      (embedded; 12d's static files on `fat` are not needed), working on every HTTP
      version hello-web serves, refreshing its panels from the JSON routes below
      without a reload.
    - [ ] Time panels: the NTP state `/ntp` already gives (servers, offset, delay,
      jitter, stratum, the clock's source and quality), plus the clock's stability:
      ADEV and TDEV (and MDEV) over a range of averaging times, from
      `libraries/time/stability/`, fed from the NTP offsets the host already takes, as
      a JSON route and a chart.
    - [ ] Server metrics panels: every counter the host collects (requests by version
      and status, TLS handshakes and failures, connections open and refused, the TCP
      and IP counters, DHCP and mDNS events, uptime) and the memory gauges (page heap,
      each pool's pages and leases, the request arenas), as one JSON route. The
      pools gauge now in the separate `hello_web_report` image moves into this part,
      opt-in, with its cost on the footprint gate.
    - [ ] A live log view: the page shows the event log of part (d) as it happens,
      streamed by server-sent events (`text/event-stream`) through a `log::sink` that
      fans records out to the open streams, color-coded as on the console. It needs
      12d's server-sent events item, pulled forward; a slow or stalled reader is
      bounded (a per-stream queue that drops the oldest records and says so), never
      holds a buffer the logger waits on, and its cancellation frees its slot.
    - [ ] Tests: the page and each JSON route on the QEMU test and the twin; an SSE
      client in the twin reads log records in order, with a reader that stalls; the
      README and `showcases/hello-web.md` gain a screenshot of the dashboard (part
      (g)'s tools).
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
        - [ ] Measure what dropping `-rdynamic` (ENABLE_EXPORTS) from the TRACES Linux
          process and the twin saves (the dynamic symbol table's size), and whether the
          dladdr fallback is still needed for anything but the shared libraries' frames
          (libstdc++'s, libc's) and a stripped executable.
        - [ ] The Linux and sim `app.hpp` include `hosted_symbols.hpp` (and so
          throw-trace-linux's header) in every build: include it only in TRACES builds,
          so a program without the error page does not compile it (from the hosted
          frame-names self-review, 2026-12-16).
        - [ ] GCC 14 builds name `vtr::web::run<...>` on the Linux page as
          `int vtr::web::run<...>(store&&, vtr::web::tls_identity&&, ...` cut at 255
          bytes: `trace_names.py`'s short name keeps the return type and the parameters
          for that symbol (seen in hello_web's trace on linux-gcc; Clang's builds and
          the images are not affected).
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
      - [ ] A page cut by the 4 KB response buffer says so: with causes a page can
            exceed it, and the pieces that do not fit are dropped with no marker (web's
            `error_page.cpp`; `errors.hpp` documents the drop).
      - [ ] `examples/hello-web/docs/error-page-fail.png` and its alt text show the
            page before causes: retake it in a quiet window.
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
    - [ ] The panic's image line and trace cost every VM image 1,410 bytes of text
      (`hello_minimal` kvm-x86_64: `_Unwind_Backtrace` 677, `vtr_image_line` 576, the
      walk and handler 147, `_Unwind_GetIP` 8); no option turns them off.
    - [ ] Only UEFI images get a table: an aarch64-kernel image that names
      `__trace_names` would get none (its `.img` is `objcopy -O binary`, with no append
      step), and the microcontroller images print no image line or panic trace.
    - [x] The root README's size block (`tools/readme_image.py`) counts the table in
      the file's size but does not name it: the sentence lists code, read-only data and
      data only, so about 50 KB of the 1,175,552 bytes goes unexplained. Done
      2026-12-15: a "Function names (stack traces)" row from the .efi's `.vtrn`, and
      rows for the rest of the file, which add up to its size.
  - [ ] the streaming kind keeps the bare 500 (no `failure_response`); HTTP/2's
    per-stream boundary calls it (`http2_awaited_test`).
  - From its "strict pay-for-use" sub-item:
    - [ ] no Cortex-M or RV32 image links the capture: the wrap under their GCC
      toolchains' linkers, and the walk through `__wrap___cxa_throw` on the EHABI, are
      untried (the UEFI images on x86-64 and AArch64 run it in `hello_web_qemu`).
    - [x] `throw_trace_bench` remeasured on a quiet machine with the capture at
      `__cxa_throw` (2026-12-16, load 0.97 to 0.98), beside the same objects linked
      without the wraps: a caught raise 4,177 ns against 1,731 (31,799 instructions
      against 12,894), in the README.
      - [ ] The throw without the capture is a hand-linked copy (the bench's link
        command less its three wrap options), not a target: a `throw_trace_bench`
        variant linked without `vtr_throw_trace_capture` would let `collect.py --ab`
        rerun it from the build.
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
    - [ ] Untested on Linux: given credentials whose leaf does not cover
      `<label>.local` panic at start (the other hosts' check, `require_leaf_covers`);
      IPv6 multicast leaving by the chosen interface (`IPV6_MULTICAST_IF`) and unicast
      responses' TTL 255 (both `"expect": "survives"` entries: one interface besides lo,
      no TTL read from dig).
    - [ ] An IPv6-only Linux host finds no interface without `--interface` (only
      /proc/net/route, IPv4, is read for the default route).
    - [ ] With `web::ipv6` the socket is dual-stack, and while avahi runs the kernel gives
      an IPv4 unicast datagram to avahi's IPv4 socket: a unicast query to the host's IPv4
      address (RFC 6762 5.5) goes unanswered (web-host README, Known hazards).
    - [ ] The test-services refusal takes its reason from `errno` after uring's throw
      (the failure carries no errno): a uring listen that reports its errno would make
      it exact.
    - [ ] `path_txt` is copied between the common `native_mdns.hpp` and the Linux
      `host_mdns.hpp` (each marked "mirrored in ...: change both"): one copy in
      `mdns_reports.hpp` serves both.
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
- [ ] Pools draw pages on demand (the owner, 2026-12-16; `plan/rules.md`, "Pools take
  pages on demand"): buffer pools, object pools and arena sources get memory dynamically
  from a page-level provider, akin to VirtualAlloc, not from static arrays or a fixed
  carve. Found in hello_web on kvm-x86_64 (.bss 10.9 MB): `tcp_memory` (7,077,888 bytes,
  48 connections' buffers), the host's `rx_pool` (787,008), `conn_buffers` (655,616),
  `tx_pool` (524,736), `resp_buffers` (164,096), `reasm_pool` and `dhcp_pool` are static
  arrays sized at compile time, and the boot code carves `heap_bytes` (16 MiB by
  default, 4 MiB in the web host) for the system page heap, which cannot grow past it.
  - [x] A decision record, proposed for the owner: decision 0113 (commit-only
        providers, a system page heap that grows and gives back 2 MiB chunks, paged
        buffer pools, TCP buffers as leases, the hosts' page sources, what stays
        static, the migration order). Its open questions wait on the owner; the items
        below follow its item 13 and are briefed only after it is accepted.
  - [x] (a) Chunk providers free what they give (0113 item 2): `span_provider`, and so
        the no-OS platforms' `region_provider`, hands out whole chunks and takes back
        any of them in any order (a bump per region and a free list threaded through
        freed chunks, no table; a run goes back chunk by chunk); the provider contract
        suite frees out of order and returns a multi-chunk run as single chunks, and
        the span, region, hosted and simulated providers pass it. Nothing outside
        tests frees through it yet; (b) wires it.
    - [x] Small `platform::memory()` allocations take pages instead of a whole 2 MiB
          chunk: the NICs' DMA rings (`platforms/web-host/uefi/src/virtio_nic.cpp`,
          `intel_nic.hpp`), the display's cells (`host_log.hpp`, `display_demo.cpp`),
          the storage demo's and the multiqueue examples' rings and buffers go through
          `alloc::pages_provider`; the cores' stacks stay on `memory()`.
  - [x] (b) The system page heap grows by 2 MiB chunks and gives wholly free ones back
        with one spare (0113 items 3 to 5): `chunk_page_heap` (`chunk_heap.hpp`);
        `VTR_ALLOC_PAGE_CHUNK_BYTES` in the allocators' configuration symbol (0 on
        Cortex-M and RV32, which keep `page_heap` and `install_system_pages` until (c));
        the link-time page source (`take_system_chunks`, `give_system_chunks`) defined
        over `platform::memory()` by `platforms/uefi-common/src/runtime.cpp` for the two
        UEFI platforms and the AArch64 kernel boards, and by `allocators-hosted` over
        `mmap`, linked into every hosted executable; the sanitizer presets keep
        `::operator new` behind one switch (`VTR_ALLOC_SANITIZERS_TAKE_NEW`, 0113 F3);
        `heap_bytes` and its weak definitions removed;
        `platforms/uefi-common/demo/memory_demo.cpp` checks growth and give-back on
        both UEFI platforms (`memory_qemu`, `a64_memory_qemu`).
    - [x] 0113 F3: the sanitizer presets keep `::operator new`
          (`VTR_ALLOC_SANITIZERS_TAKE_NEW` 1), decided by Claude under the delegation
          (2026-12-16).
    - [x] `default_pool` gives its per-CPU chunks back (0113's question, decided by
          Claude under the delegation, 2026-12-16: no exception to memory following
          load; 0113 item 10, "Built"): the chunks are tracked pages, each chunk's header
          counts its blocks out (the current chunk one more, a remote free until its
          owner merges), an empty chunk kept as the one spare or, with an empty spare
          held, unlinked from the free lists and given back; `default_pool::chunks()`
          and the UEFI host's memory report line; `allocators_giveback_test` grows,
          empties and gives back (the system pages' gauge), holds a chunk freed on
          another thread until the merge, and trades blocks across threads (linux-gcc,
          linux-clang, linux-asan, linux-tsan); 14 mutation entries in
          libraries/core/allocators/tests/mutations.json. `allocators_bench` retaken.
      - [ ] The cost recovery's final code (allocators, arena, pools) has no footprint
            diff on either arch (`footprint.py diff --symbols` against 1996f63b on
            hello_web, kvm-x86_64 and qemu-aarch64); the last, before its final short
            paths, was hello_web .text -160 on kvm-x86_64.
      - [x] The fast path is below its number before the give-back (`insn.py
            --by-function --base` the merge base 1996f63b's binary, linux-clang,
            2026-12-17): allocate and free of 256 bytes 34.7 (base 40.7, before the
            give-back 36.7), a block freed on another thread, merged and reused 82.6
            (113.2; 100.6), the local carver's allocate 29.4 (57.4; 53.4). `pool_allocate`
            is a leaf that saves no registers when the state exists and the free list
            holds a block (`pool_allocate_unattached` out of line); `allocate_slow` calls
            the carver's `allocate_rounded`, whose bump in the current chunk is inline
            and the rest in `allocate_more`. Test: allocators_giveback_test's "the
            default pool counts each block it carves and the largest carved".
      - [ ] hello_web grew (`footprint.py diff --symbols` against main, 2026-12-17):
            .text +1,888 on kvm-x86_64 and +4,096 on qemu-aarch64 (symbols +1,708 and
            +2,364), the give-back's four functions 463 and 532 bytes of it.
      - [ ] No image run shows a chunk given back: `hello_web_report_qemu`'s report at
            idle (kvm-x86_64, 2026-12-17) reads "default pool: 1 chunks held, 0 given
            back", the run's frames fitting the executor core's first chunk. A load past
            two chunks (512 KiB of frames on one core) would show it: a burst case in
            `hello_web_report_qemu` that reads the report before and after.
      - [ ] Giving a chunk back walks all of the CPU's free lists; a per-chunk mask of
            the buckets it served would bound the walk to those. Not tried (2026-12-17):
            the mask costs a store on every carve, and no benchmark measures a give-back
            yet, so one is needed first to show the walk's cost.
      - [ ] `default_pool::prepare_cpu` counts its probe block (a block left counted
            would pin the CPU's first chunk); only the no-OS SMP platforms call it and no
            test checks the count it leaves.
      - [ ] `hello_web_qemu` on kvm-x86_64 failed once in five runs (2026-12-17): "no
            mDNS address line reports the ULA SLAAC address added (2 added in all, 0
            unnamed; the image has 3)"; the four reruns passed. The cause is not known.
    - [ ] `storage_demo_uefi` on qemu-aarch64 hung once in the firmware (no line from
          the image in 340 s, exit status None) and passed in 13 s on the rerun; the
          cause is not known (AAVMF's boot order over the test's disks is a guess).
  - [x] (c) No-MMU builds keep one region, all free RAM between `.bss` and the stack, from
        the linker scripts' symbols (0113 item 6, "Built"): both `link.ld` put the main
        stack (and RV32's guard) at the top of RAM and define `__pages_start`,
        `__pages_end` and `__pages_bytes`; the `page_region` arrays in
        `platforms/mps2-an505/src/runtime.cpp` and
        `platforms/riscv32-virt/src/runtime.cpp` removed (.bss -81,808 on each demo);
        `cm_constrained_qemu` and `rv_constrained_qemu` check the region against the
        sections' symbols and drain the page heap; 8 mutation entries in the two
        boards' `tests/mutations.json`.
    - [ ] The runtime's .text is not +0 (`footprint.py diff --symbols` against the merge
          base, 2026-12-17): `setup_pages` +12 on `cm_constrained_demo` (the page heap's
          `init` no longer folds over a constant size), `frame_pool_bytes` +2 there and
          +6 on `rv_constrained_demo` (the absolute symbol's load); the demos' own check
          adds +124 to `app_main` on each. Not tried (2026-12-17): the region's start
          and size are link-time symbols and the start is not page-aligned, so `init`
          has no constant to fold; a linker-computed aligned start and page count would
          need a second `init` that repeats its checks.
    - [ ] The demos' drain check allows 64 KiB of slack, so an install short by under
          about 36 KiB passes; a `page_heap` capacity accessor would make it exact.
    - [ ] `main_stack_bytes` in each `platform.hpp` and the 16K in its `link.ld` are kept
          equal by a comment only; a link-time ASSERT (or the size from one symbol)
          would check it.
  - [x] (d) `paged_buffer_pool<A>` (0113 item 7): slabs of 64 KiB from `A`, a buffer
        above 8 KiB a slab of its own with its header and state byte in a record (decided
        by Claude under the delegation, 2026-12-16, over the page heap's chunk header or a
        tag API there, which no-MMU, sanitizer and direct runs lack: 0113 item 7, "Built");
        double, foreign, misaligned and out-of-range releases panic; an empty slab given
        back with one spare; `pools_paged_test` grows past the first slab and gives it back
        over the hosted pages, a span provider and a refusing `A`; mutation entries in
        libraries/core/pools/tests/mutations.json; `pools_bench` acquire and release 65.4
        instructions against `fixed_buffer_pool`'s 61.1 (`insn.py`, linux-clang).
    - [x] The paged pool's code measured in hello_web and shrunk: the record path out of
          line (`take_record`), one slab form (every header a record, the constructor's
          fit loop gone, the constructor `constexpr`); in hello_web on kvm-x86_64
          `take_slab` 1,011 to 583, the constructor 222 to 0, `take_record` +524
          (`footprint.py diff --symbols` against main, 2026-12-17).
      - [x] The paged pool's members in hello_web shrunk from 2,152 to 1,355 bytes on
            kvm-x86_64 (`nm`: `release` 467, `take_slab` 287, `grow` 178) and 1,656 to
            1,428 on qemu-aarch64: one record size from `alloc::default_pool`
            (`take_record` gone), `give_slab` out of line, the buffer-threading loop not
            unrolled; hello_web .text -864 on kvm-x86_64 and +0 on qemu-aarch64,
            hello_minimal -800 and +0 (`footprint.py diff --symbols` against main,
            2026-12-17).
        - [ ] Still above 0113 item 14's estimate of about 600 bytes: `release` (467 and
              396) and `take_slab` (287 and 284) are most of it. Since (2026-12-17, `nm`
              on kvm-x86_64): doubly linked slab lists (no walk to unlink; `give_slab`
              unlinks) and a 32-bit index division: `release` 327, the destructor 93,
              `grow` 161, `give_slab` 146 (+32), `take_slab` 287: 1,029 bytes with the two
              record functions (was 1,204); `pools_bench`'s slab case 931.9 against 937.9,
              acquire and release 65.8 equal. qemu-aarch64 not measured. Tried and
              reverted: `take_slab`'s loop over locals (278, -9 bytes, +1 instruction).
      - [x] A slab taken and given back, looked at after the shrink (`insn.py
            --by-function`, linux-clang, 2026-12-17): acquire and release 65.7 against
            65.5; a slab's own cost (its record, its run, threading its buffers, giving
            both back) about 290 instructions against 321.
        - [ ] With four-buffer slabs a loop that takes and gives back a slab per slab's
              worth pays that cost eight times as often: 186.6 instructions a 2 KiB
              buffer against 132.4 with 32-buffer slabs (`pools_bench`'s slab benchmark,
              now 932.9 for 5 acquires and releases, 4,367.9 for 33 before). The
              spare keeps a steady pool from paying it; a burst pattern that crosses a
              slab boundary on every cycle does. To measure: a slab that grows with
              its pool (the first a page, each next doubling up to 64 KiB), which keeps
              the small pools' idle cost and gives rx 9 slabs, not 65. Not built
              (2026-12-17), traced on paper: with C3's one-spare rule a burst of 0 to 5
              buffers and back churns one slab a cycle at any slab size below the burst;
              growing slabs stop the churn only once the current slab holds the burst,
              and then a used and emptied pool keeps that larger slab (the test "a small
              pool used and emptied holds one slab of a page or a few" would hold 32 KiB
              at 2 KiB buffers), raising the idle cost the item keeps.
    - [ ] A second release after the buffer's slab went back reads freed memory; it is
          caught only while the slab is held (a named hazard in the pools CHANGELOG).
  - [x] (e) TCP buffers as leases (0113 item 8): the stack takes a receive pool and a send
        pool (`net::tcp_pools`) instead of `tcp_memory`; `tcp_memory_needed` removed; a
        refused lease drops the SYN (`tcp_syn_dropped`, or a cookie) or ends an active
        open with `no_buffer_space`, reclaiming and evicting nothing; `tcp_memory` gone
        from every composition (the UEFI web host, `examples/web-app/kernel.cpp`,
        `linux_tap.cpp`, `rpi.cpp`, the board twins, `examples/multiqueue-http/uefi.cpp`
        and its twin), the simulator's hosts and the fuzz targets, each composition's
        pools `paged_buffer_pool`s over the system pages. A slot keeps its buffers as a
        lease's parts (`detail::held_buffer`, 24 bytes each), so 32 IPv6 slots stay in one
        64 KiB chunk (65,408 bytes, asserted). Tests: `netstack_ipv4_test`'s
        `tests/netstack_buffers_test.cpp`; 8 mutation entries, all killed. Measured
        against main (`footprint.py diff --symbols`): hello_web .bss -7,077,888 on
        kvm-x86_64 and qemu-aarch64, .text +3,456 and +2,048 (symbols +3,760 and +3,028
        without `tcp_memory`: `paged_buffer_pool<>`'s members, about 2.3 KB, are new to
        these images, and `alloc_conn` +628); hello_minimal .bss -4,718,592 on both, .text
        +3,440 and +2,048. `insn.py` (linux-clang): a pure ACK 1,439.1 instructions before
        and after; a SYN at an empty table of 1,000,000 slots 6,456.5 against 6,249.3
        (+3.3%, the two leases taken and returned).
    - [ ] `netstack_bench` has no benchmark of a data segment, so the brief's
          before-and-after of one was not taken.
    - [x] The SYN's lease cost looked at after the shrink (`insn.py --by-function` against
          netstack_bench built before (e), linux-clang, 2026-12-17): 6,457.7 against
          6,249.2 instructions (+3.3%), of which `paged_buffer_pool::release` 87.9 (two
          leases back per connection), `alloc_conn` +55 (two acquires), `release_conn` +24
          and `~conn_slot` +13; `find_conn` -43. An acquire and release is 4.4
          instructions over a fixed pool's, so nothing beyond the pool's per-lease cost
          was found to recover; the shrink left the SYN unchanged (6,456.5 before it).
  - [x] (f) The web hosts' and examples' static pools are paged pools (0113 item 13's
        list, and multicore-http, multiqueue-http, multiqueue-echo, https, sntp-tool and
        the AArch64 kernel demos): no `fixed_buffer_pool` under `platforms/` or
        `examples/` outside simulations and tests; the TLS slots (`https_server`'s
        985,456-byte array) taken from the heap per admitted connection and given back
        when it ends, a refused one closing the connection (`slot_refusals`;
        m1_sim_https's "a refused TLS slot closes the connection and leaks nothing", two
        mutation entries, both killed). An idle hello_web's .bss holds no pool: .bss
        3,768,357 to 548,901 bytes on kvm-x86_64 and 3,850,400 to 626,848 on qemu-aarch64,
        hello_minimal 2,699,329 to 516,161 and 2,781,361 to 594,097
        (`footprint.py diff --symbols` against main, 2026-12-17), in
        `examples/hello-web/README.md` and the showcase. The Pi twins run the image's
        pools, so they refuse a starved pool slabs (`rpi_app.hpp`'s page-source
        parameter).
    - [x] The hosts' request-arena pages stay heap pages with the spare: `http_bench`'s
          round trip is 3,365.2 instructions with them and 3,516.3 over a 4 KiB
          `paged_buffer_pool` (+4.5%; `insn.py`, linux-clang, 2026-12-17), and the pool's
          idle cost is a 64 KiB slab and a record page against one 4 KiB page.
    - [x] From (e)'s self-review: the hosts' two TCP pools come from one helper,
          `net::tcp_buffer_pools<A>` (netstack's `tcp_buffer_pools.hpp`; a
          `netstack_ipv4_test` case and two mutation entries, both killed).
    - [x] From (d)'s self-review: every slab's header is a record, so a slab of 2 KiB
          buffers holds 32 and one of 4 KiB 16 (0113 item 7, "Built (step (f))"); the
          record path is out of line (`take_record`).
      - [x] A used small pool keeps a page or two: a slab is the smallest power-of-two
            page run holding four buffers (`slab_count`), its 112-byte record from
            `alloc::default_pool` (freed on another CPU through its inbox, tested); both
            options measured apart and together in 0113 item 7. Idle in
            `hello_web_report_qemu` on both arches: NTP's pool 4,096 bytes, DHCP's,
            DHCPv6's and mDNS's 8,192 each (`pools_paged_test`, 25 cases; mutation
            entries in libraries/core/pools/tests/mutations.json).
      - [x] hello_web's committed memory measured in the running image:
            `chunk_page_heap::gauge()` and `system_pages_gauge()` (pages taken, held and
            free, read on demand; `allocators_chunk_heap_test`, five mutation entries,
            all killed); the test image `hello_web_report` (`VTR_WEB_HOST_MEMORY_REPORT`,
            the shipped hello_web +0 bytes on both arches) prints the gauge and each
            pool on a connection to TCP port 11, and `hello_web_report_qemu` reads it:
            2,048 KiB taken, 1,192 KiB held on kvm-x86_64 (1,176 on qemu-aarch64); the
            table in examples/hello-web/README.md and the showcase.
        - [ ] The gauge leaves out runs above half a chunk (taken from the source
              directly; counting them costs every heap a field), and a slab's record in
              `default_pool` is in the gauge's held pages but in no pool's line.
  - [x] (g) Object and frame pools (0113 item 9): `object_pool<T, A = alloc::pages>` grows
        by slabs as a typed face over `paged_buffer_pool<A>` (`pools_object_test`, 8
        cases; 7 mutation entries in the pools spec, killed); the web app's frame set (all
        of its frames, mDNS's among them) replaced by the default pool
        (`web_app::frame_source`), `web_app_uefi` .bss -942,080 on kvm-x86_64 and
        qemu-aarch64; `fixed_frame_pool` and `frame_pool_set` removed, the tests that
        counted through them on `vtr::testing::counting_frames`. 0113 item 9 says why no
        frame pool is needed.
  - [x] (h) The twin under a refusing allocator (0113 item 11, `sim::faulty_allocator`):
        `sim::faulty_allocator<A>` (simulation's `memory.hpp`: refusals by a seeded
        probability, after a count or beyond a page limit, until `recover()`; the runs and
        pages it holds counted) is the page source of every simulated host's frame,
        receive and TCP pools (`basic_sim_host::pages`, `basic_sim_network::page_limit`).
        `hello_web_pages_twin` (examples/hello-web/sim/twin_pages.cpp, 4 cases): a SYN
        that finds no buffer dropped with no reset, with SYN cookies the cookie's ACK
        dropped, a host with no page posting no receive buffer (its loop backing off to
        64 ms), a refused request arena answered 503; each served once pages return, the
        refused work bounded, and the host then holding the pages, arena runs and TCP slabs
        of a twin never refused. The lint is `check.py lint`'s `fixed-pool` (no finding in
        the tree, so no ratchet). Mutation entries in the simulation, hello-web, netstack
        and source_lint specs, all killed.
    - [x] A defect the refusals found: a SYN cookie's ACK that found no slot, no buffer or
          a full accept backlog was dropped uncounted; counted in `tcp_syn_dropped` now
          (IPv4 and IPv6, netstack tests and mutation entries).
    - [x] A test the growing pools broke: netstack_test's "TCP output waits for a frame"
          took a simulated host's frames until the pool came back empty, which a growing
          pool never does (25 GB resident before the kill); it refuses the host pages
          first. The simulation README names the hazard.
    - [ ] Since (g) the twins' frame shortage case ("coroutine frame classes empty") is
          gone with `frame_pool_set`, and it cannot come back as it was: a refused frame
          panics (`frame_allocate`, libraries/core/coro/include/vtr/coro/frame.hpp:119),
          and `default_pool`'s page source is not per twin (its carver takes chunks from
          `alloc::pages`, whose system heap's `take_system_chunks` is defined once per
          program; under linux-asan `pages` is `::operator new`). The fix, decided by
          Claude under the delegation (2026-12-17): the owner's direction makes a refused
          page back-pressure, not a failure, and decision 0096 lets a failure throw, so
          `frame_allocate` throws `std::bad_alloc`, and every spawn site the app's frames
          cross (the accept loops, mDNS, DHCP, the web host) catches it, counts it and
          backs off. The case then drives the frames dry through a per-program refusing
          page hook on linux-gcc and linux-clang (skipped on linux-asan), shows
          connections refused and the recovery, and joins `m1_shortages`. A separate item,
          after the allocators and coro cost-recovery work merges.
    - [x] The web-app twins (`m1_sim*`) run under the refusing allocator: every board's
          pools, the TCP pools included, are `paged_buffer_pool`s over one
          `sim::faulty_allocator` per app host (`examples/web-app/sim/host.hpp`'s
          `host_pages`; `twin_pages` is one pool's view of it, kept because the twin's
          per-pool starve needs a refusal that knows its pool, which the shared allocator
          is not told), and the request arenas' heap goes through a second (`host_heap`).
          Two shortages join `exhaust()` (scenarios.cpp): "application pages refused"
          (`_exhausted_application_pages` on every twin: the host held to its quiet
          point's pages, so SYNs are dropped or answered with a cookie and the TCP pool's
          slabs refused) and "request arena refused" (`m1_sim_exhausted_request_arena`,
          `m1_sim_https_...`: every request answered 503, counted by the clients as
          `unavailable`); after each, every client is served again and the host holds its
          earlier quiet point's pages (now checked after every shortage). Mutation entries
          in `examples/web-app/tests/mutations.json`.
      - [ ] The page shortage shows no unposted receive buffer on the web-app twins: at a
            quiet point the receive pools already hold their posted buffers and swaps, so
            no receive meets a refusal (`receive buffers refused 0` in the case's log); a
            case refusing the host's pages before the device posts its ring would show it.
            `hello_web_pages_twin`'s host with no page shows it, and the boards'
            `_receive_swap` and `_device_receive` starves.
  - [ ] (i) The stack's tables sized at run time (0113 item 15; the owner, 2026-12-16:
        "TCP connection tables must be at runtime. A raspberry pi image is expected to
        discover the RAM available and fill it"): the TCP connection table and the stack's
        other per-entry tables take memory from the page source, sized from a run-time
        connection limit, not `sized_stack<Limits>`; the limit is configured (the owner,
        2026-12-16: connection count and the request head's size, request line and header
        fields, are the two limiting factors; bodies stream; "there will be no
        'connections take half of system memory' type limit"); the design (sized at boot,
        or grown in chunks) recorded in 0113 before the code; hello_web's 105,664 bytes of
        tables leave .bss.
    - [x] The design, in 0113 item 15: every table but the connection slots sized once
          at construction from run-time `stack_limits`, the slots grown in chunks of up
          to 32 and given back with one spare, the timer heap and generations in the
          sized-once arrays; the limit configured (the owner replaced the proposed
          share-of-memory default the same day); its open question on giving chunks
          back waits on the owner.
    - [x] (i1) Run-time limits, tables sized once: `stack_limits` a constructor argument
          checked at run time (`invalid_argument`), `stack_protocols` (`tcp`,
          `reassembly`, `ipv6`) the template parameter that selects the protocol hooks,
          `sized_stack<L>` replaced by `protocol_stack<P, A = alloc::pages>` whose tables
          are one run from `A` (refused: `out_of_space` from the constructor); every
          caller converted (`platforms/web-host/uefi`'s `start<>`, which prints and
          returns no machine on a refusal, `examples/web-app/native.hpp`,
          `examples/multiqueue-http`, the hello-web twin, `basic_sim_network`,
          `tests/interoperability/tcp_differential.cpp`, the netstack, dns, mdns and dhcp6
          tests, fuzz targets and benchmark). `footprint.py diff --symbols` against main:
          hello_web .bss -102,400 on both arches, .text -576 (kvm-x86_64) and +0
          (qemu-aarch64); hello_minimal .bss -65,536 and -61,440, .text -336 and -2,048
          (0113 item 15, "Step (i1) as built", says why .text is not -3.5 KB).
          `netstack_udp_only` and `netstack_all_protocols` pass unchanged; tests in
          `netstack_tables_test.cpp`; mutation entries in
          `libraries/net/netstack/tests/mutations.json`.
      - [x] IGMP is not a `stack_protocols` member (its code is linked by `join_group`,
            not a hook; recorded in 0113 item 15). Kept: it is pay-for-use as built (no
            join, no code; no groups, no state); decided by Claude under the delegation
            (2026-12-16).
      - [x] Slot numbers and handles are 32-bit (done in (i2)): connections and listeners
            up to 2^31 - 1, UDP sockets up to 2^32 - 2, routes unbounded.
      - [x] The UEFI host's `start<Nic, P, Host>(limits)` takes its limits at run time (done
            in (i4)): a service set gives its protocols as a constant and its limits from
            its arguments; its TCP buffers are leases from paged pools (done in (e)).
    - [x] (i2) Connection slots in chunks: `detail::slot_chunks` (`slot_chunks.hpp`), a
          directory sized to the limit in the run, chunks of up to 32 slots and their
          IPv6 addresses one page run each from the stack's page source, the lowest free
          slot of a held chunk from a bitmap (a chunk taken only when the held ones are
          full), generations in the run, the wholly free chunks but the lowest given back
          at the next poll (a release only marks the trim due, so no walk loses its
          chunk); a refused chunk is a full table (a cookie, a dropped SYN, an eviction
          from a full chunk, `no_buffer_space` for an open). Slot numbers and handles
          32-bit. Tests in `netstack_tables_test.cpp`: through the stack (growth past the
          first chunk, give-back with a spare at the next poll, refusals) and through
          `slot_chunks` alone (the lowest free slot, the limit, refusal, trim, a stale
          generation after a chunk came back, the extra bytes); mutation entries in
          `libraries/net/netstack/tests/mutations.json`. `insn.py` on `netstack_bench`
          (linux-clang), a pure ACK in: 1 connection 1,582.1 against 1,572.1 (+10), 32
          connections 1,846.1 against 1,792.1 (+54: about +4 a probe of the 4-tuple
          index, and the timer heap's slot lookups). `footprint.py diff --symbols`:
          hello_web .text +3,440 (kvm-x86_64) and +2,048 (qemu-aarch64), hello_minimal
          +3,152 and +4,096, .bss +0 (0113 item 15, "Step (i2) as built", says why .text
          is over the +1,000 to +1,500 estimate). `netstack_udp_only` and
          `netstack_all_protocols` pass unchanged.
      - [x] A stale handle resolves to nothing through the stack: the tests' hook
            `net::testing::stack_access` (befriended by `stack`, defined in
            `netstack_tables_test.cpp`) presents one whose slot was taken again and one
            whose chunk went back ("a stale connection handle resolves to nothing");
            `stack::conn`'s generation and null checks are killed mutants, no longer a
            survivor.
      - [x] Every table lies inside the run: an IPv4 and an IPv6 stack with every count
            nonzero over a page source that puts guard bytes around each run, two chunks
            filled and a table of each kind used, find every guard untouched ("every
            table lies inside the run"; mutants that leave a protocol's tables or a
            chunk's last slot out of the count are killed). A check by layout
            descriptor was not needed: the guards see what the layout writes.
      - [x] Taking a chunk and trim find the lowest free slot, the lowest chunk not held
            and each wholly free chunk past the spare through three hierarchical bitmaps
            (`detail::bit_tree`, done in (i3)): a few words a search at any limit.
      - [x] 0113's open question (chunks given back with one spare, or kept at their
            peak): one spare, decided by Claude under the delegation (2026-12-16), in the
            spirit of "pools grow on demand" and "never a share of memory": memory
            follows load, and one spare damps a burst's churn.
      - [x] The receive path recovered in (i3): a pure ACK costs 1,506.1 instructions at 1
            connection and at 32 (`insn.py`, linux-clang; 1,582.1 and 1,846.1 on main
            before, 1,572.1 and 1,792.1 before (i2)). Each 4-tuple index entry holds a
            32-bit tag beside the slot number (a probe reads a slot only on a match), the
            index hashes with SipHash-1-3 (`random::siphash13`), and the timer heap holds
            slot pointers. A stronger mix would not shorten the chains: SipHash-2-4 on
            sequential ports measured like random four-tuples (1.41 and 1.47 probes at 32
            in 64 buckets, 1.50 at 1,024 and 65,536); the bench's 12-probe chain was one
            key's luck.
    - [x] (i3) The scans that ran per SYN or per open became lists or indexes: free slots
          and chunks through hierarchical bitmaps (`detail::bit_tree`); a full table's
          reclaim and eviction candidates, the connections waiting for backlog room and
          those whose output is blocked in intrusive lists (`detail::slot_lists`, kept by
          `stack::classify`), a count of the draining ones; an open's port checked
          against the 4-tuple index; `connections_in_use()` constant time (0113 item 15,
          "Step (i3) as built"). `netstack_bench`'s 1,000,000-slot benchmarks: a SYN at a
          full table 2,539 ns against 6,260 at an empty one, an open, abandon and SYN
          4,494 against 8,878 (before: 328,041,678 and 475,372,743 ns at the full table;
          unquiet, load 10). hello_web .text against main: +3,024 on kvm-x86_64.
      - [ ] MEASURE: the 1,000,000-slot benchmarks in a quiet window, before and after:
            `netstack_bench --filter "1,000,000"` on the before binary (main plus the
            bench, commit eb7d69c9) and the after binary (this branch), both linux-clang;
            the README's table holds the unquiet numbers.
      - [x] A SYN at an empty table measured 3,186 then 6,260 ns, the second at load 10:
            load, not the change. Under callgrind it fell from 11,118.9 to 6,389.3
            instructions an operation (`insn.py --filter "SYN at an empty table"
            --iterations 16384`, the before binary main plus the bench, -42.5%; the
            table's construction is spread over the iterations in both, and the index no
            longer has its 2,097,152 entries set to -1 one by one); the open, abandon and
            SYN from 408,120.6 to 10,278.3. The quiet MEASURE run above still records the
            nanoseconds.
      - [x] `kvm-x86_64-1core` after (i3): `hello_web_qemu` passed (28.2 s), `m1_uefi`
            ready after 42.48 s (53.6 s).
      - [x] The ports of the UDP sockets and listeners in use are an index
            (`detail::port_index`, open addressing with backward-shift removal, twice
            their count in buckets, in the run): `ephemeral_port`, a UDP bind's and a
            listen's conflict checks, a datagram's socket (IPv4 and IPv6) and a SYN's or a
            cookie ACK's listener look a port up instead of scanning both tables; closing
            a listener resets its waiting list and walks the half-open list (where
            `stack::classify` keeps every other connection still naming a listener), not
            the table.
            Tests: "a port index finds each port's entries through inserts and removals
            in any order, at half its buckets" (32,000 lookups against a model), "an open
            skips a port a UDP socket or a listener is bound to, and takes it once that
            closes", "closing a listener resets its own half-open connections, not
            another's, and a SYN to its port is then reset", and the connected-UDP case
            with the unconnected socket bound first; 14 mutation entries. Code, against
            the merge base (`footprint.py diff --symbols`, hello_web, with (i4)'s report
            change): kvm-x86_64 .text -112, .rodata +320, .data +48, .bss +0 (symbols
            -107: `ephemeral_port` -1,189, `port_index` +425); qemu-aarch64 .text +0,
            .rodata +320, .data +48, .bss +0 (symbols +580).
      - [ ] The index's cost on the SYN path (`insn.py --by-function`, linux-clang,
            against the merge base's `netstack_bench`): a SYN at a full stack answered
            with a cookie 2,348.2 instructions against 2,324.1 (+1.0%), a SYN at an empty
            1,000,000-slot table 6,545.8 against 6,528.2 (+0.3%): a hash and a probe
            where the old scan read one or two listeners. A pure ACK is unchanged
            (1,439.1 at 1 and 32 connections); a segment to no connection 1,501.1 against
            1,541.1 (-2.6%), an open, abandon and SYN 10,251.8 against 10,422.1 (-1.6%).
      - [x] Still linear, and left so (decided by Claude under the delegation,
            2026-12-17: (i3) covers the scans per SYN or per open; none of these runs
            per segment or per SYN, each is in proportion to the load or its own limit,
            and a datagram must reach every socket bound to its port): `stats()` sums the
            counters of the connections in the chunks held (a diagnostic, in proportion to
            the load, not the limit; live totals would add work to every segment); the
            path MTU hook walks the held chunks for the connections to a destination
            (only on a lowered MTU, floored at 576 and quoting a segment a connection
            sent, so at most once per destination per `path_mtu_age`); the address-loss
            hooks (`abort_all`, an IPv6 address removed) must reach every connection they
            end. Taking a free UDP-socket or listener slot at a bind or listen scans its
            table (per bind, in its own limit), and a datagram's lookup visits each socket
            bound to its port (connected ones to many peers share it).
      - [x] An IPv6 open's four-tuple check (`tcp6_connect`'s callback through
            `find_conn6`) has its own test, "an IPv6 open skips a port only where a
            connection holds its four-tuple" (the port skipped for the same destination,
            shared with another destination port), and a killed mutant.
      - [x] The stuck-orphan tie-break (decision 0064 as amended): among equal timeouts,
            the first to reach the count, then the longest closed past its limit, then the
            first whose probe went unanswered (was the longest closed), so each silent
            list is appended, not sorted; decided by Claude under the delegation
            (2026-12-16), recorded in 0113 and noted in 0064.
    - [x] (i4) The configured limit: `web::connection_limit{N}` among `web::run`'s host
          options on every host (`web_host::connection_limit_of`; absent,
          `default_connection_limit`, 32; 0 panics), the HTTP server's and the HTTPS
          budget's total (each port's reserve `reserve_for(N)`); the UEFI host's
          `start<Nic, P, Host>(limits)` takes the stack's limits at run time (N plus each
          option's connections, `stack_limits_for`). At boot the image prints `limits: 32
          connections, request head 8192 bytes; at worst 8914 KiB (...) of 215 MiB of
          RAM` (hello_web on kvm-x86_64; `stack::bytes_at_limit` for the tables,
          `web_host::report_limits`), and a second line past the RAM present: an
          overcommitted configuration is reported, not refused (decided by Claude under
          the delegation, 2026-12-16, recorded in 0113 item 15, "Step (i4) as built").
          The twin passes a limit of 4 (`environment::connections`): a fourth plain
          connection is answered 503 and closed, then served once one ends
          (`sim/twin_limits.cpp`, 5 cases; `hello_web_qemu` checks the boot line). The
          web-host README ("The connection limit"), hello-web's and the showcase say how
          an image sets it. `footprint.py diff --symbols` against main, hello_web:
          kvm-x86_64 .text +1,312, .rodata +384, .bss +0 (symbols +1,263); qemu-aarch64
          .text +0, .rodata +432, .data +8, .bss +0 (symbols +940). Mutation entries in
          `examples/hello-web/tests/mutations.json` and
          `libraries/net/netstack/tests/mutations.json`.
      - [ ] A UEFI image reads no start-up configuration (load options), so its limit is
            set when it is built, in the application's `run` call (as its arena page size,
            (j)); the Linux host has no command-line flag for it either.
        - [ ] Not built in (i4): a parser of the LoadOptions string is small, but the
              image has no path to the string. Both entry points (`x86_64-uefi` and
              `aarch64-uefi`'s `efi_main`) would read the loaded image protocol through
              `boot_services::handle_protocol` and copy the options before
              `ExitBootServices`, a platform call would hand them to the host, the parser
              (input from outside the image) needs a fuzz target, and an image booted as
              the tests boot it (the ESP's removable-media path, `BOOTX64.EFI`) is given
              no options: a test needs a boot that passes some (QEMU's `-kernel` with
              `-append`, or a shell `startup.nsh`) on both architectures. With that path
              in place the arena page size ((j)) takes an option too.
      - [x] Tests pass `web::connection_limit` to the Linux host's two servers:
            `hello_web_services_linux` (the plain server, a limit of 2: two idle
            connections held, the third answered 503, served again once one closes) and
            `hello_web_events_linux` and `hello_web_events6_linux` (the HTTPS host's
            budget, a limit of 8: six plain connections held, the seventh answered 503
            while an HTTPS GET is still 200).
      - [x] The worst case counts a pulled body when the application's router pulls one
            (`router::pulls_body`): four times http's `max_body` per connection
            (`web_host::pulled_body_bytes`: a chunked body's span doubles past its room and
            leaves its copies in the arena), shown near by web_pull_test's "a chunked body
            copied at every growth holds under four times its size in the arena". The
            boot line gains "bodies N KiB" (hello_web: 32 connections, 8,192 KiB).
      - [ ] A pulled body's bound is four times `max_body` because `read_whole` leaves
            each abandoned copy in the arena as the span doubles; reusing or giving back
            the abandoned copy would halve it to twice `max_body`.
      - [ ] Not counted, and not boundable by a constant: a handler's coroutine frames
            and what it allocates from the request's arena (their sizes are the
            compiler's and the handler's: no constant expression gives a frame's size),
            and a route's `json_limit`, which lowers the body's bound but which the router
            does not expose as one number (the count uses `max_body`, an upper bound).
  - [ ] (j) One arena type (the owner, 2026-12-16: "an arena should be a single type. an
        arena itself does not need a template parameter. and similarly, whatever uses an
        arena should really only use the single arena type ... the arena should pull from
        the buffer pool when it can allocate pages of a specific length, otherwise it
        should allocate from the general-purpose heap allocator if it needs something
        even larger. ... its fast path is 100% inlinable while its slow path (allocating
        a new page) is in a .cpp, ideally"): one concrete `alloc::arena` replaces
        `span_arena`, `block_arenas`, `owned_arena`, `arena_ref`, `arena_handle`,
        `test_arenas` and the io-prototype's `spill_arena`, in every user (http, http2,
        uri, web, web-json, web-host, tests, fuzz, benchmarks).
    - [x] The design, recorded as a decision before the code: decision 0114 (proposed).
          The inline fast path is 12.0 instructions per allocation on clang (12.7 on gcc)
          against the bare bump's 15.3 (13.7) and `arena_ref`'s 35.4 (33.8)
          (`research/arena-fast-path/arena_probe.cpp`); pages from a buffer pool, larger
          requests from `default_pool`, both behind `arena_memory`; marks and rewind
          across pages and runs; release and `adopt`; test exhaustion through
          `arena_memory`'s heap hooks with no pages, so every allocation is a take; the
          peak folded at rewind and release; a six-step migration.
      - [x] 0114's open questions answered: the first decided by Claude under the
            delegation (2026-12-16), the family's chunk bump folded into `default_pool`
            as a detail; the second by the owner (2026-12-16): "Arena pages can come from
            a configurable pool size".
    - [ ] The code, in 0114 item 9's six steps: the libraries/core/arena component
          (`alloc::arena`, `arena_memory`, src/arena.cpp, testing/memory.hpp); the servers
          without their `Arenas` parameter, each composition giving an `arena_memory` (the
          hosts' over `arena_pages`, heap pages of a host option's size), a refused
          allocation answered 503 in `http` and `http2` (431 stays for a head over
          `max_head`); `web`, `uri`, then the parser and clients taking `alloc::arena&`;
          the old types removed. `http_bench`'s heads and `hello_web_memory`'s peaks
          retaken (its table gains pages and runs); `footprint.py diff --symbols` on
          hello_web, both arches.
      - [x] Step 1: libraries/core/arena (`vtr::arena`): `alloc::arena` with its inline
            bump, pages from `arena_memory`'s pool at the pool's buffer size, runs from
            the heap, marks and rewind across both, release from inside its own block,
            `adopt`, a caller's room, `extend` and `shrink`, `used`, `held`, `peak` and
            `arena_stats`; `testing::test_memory`. `arena_test` (29 cases),
            `arena_make_refused_0` to `_2`, `tests/mutations.json`, `arena_bench` with
            the probe's cases (numbers in the README), `arena_footprint`. The family's
            `arena<Source, Sync>` folded into `default_pool` first, as
            `pool_detail::chunk_carver` (`detail/chunk_carver.hpp`, step 6's part).
        - [x] `cpu_arena`, default_pool's public per-CPU bump (pool.hpp), renamed
              `cpu_bump` (decided by Claude under the delegation, 2026-12-16: the coro
              test names it, so it stays public, without "arena" in its name).
        - [x] An adversarial review of libraries/core/arena (`adversarial-review`):
              `plan/reviews/2026-12-17-arena.md`, ten findings; repros in its `.patch`
              and `-mutations.json`. The open ones:
          - [x] ARR-1: http2 reads nothing of the request's head after a take: whether
                it is HEAD is read when its HEADERS arrive (`slot_state::head_request`,
                for `respond` and `dropped()`), a take is recorded (`slot_state::taken`,
                set by `http::request::take_arena` through the request's new `taken`
                pointer and by `body_reader::take_arena`), `failed_head(c)` gives
                `on_failure` and `failure_response` an empty head after one, and a
                pulling handler's trailers are not written into a taken head. The
                comments corrected (http2 `server.hpp`, `server_stream.hpp`, http
                `request::take_arena`, web `handler_task.hpp`). Tests: the HEAD repro in a
                forked child (`vtr/testing/panics.hpp`'s new `holds_in_child`), the
                throw repro, `dropped()` and both streaming takes in
                `http2_streaming_test`, the pulling trailers case (its mutant killed on
                linux-asan only).
            - [ ] A pulling handler that takes the arena before its body's end
                  (`http::request::take_arena`) gets no trailers: the head struct is in
                  the arena it took. Moving the head struct into the stream slot (a
                  `request_head` per slot, about 100 bytes) or deferring that take as
                  `body_reader::take_arena` does would keep them.
          - [x] ARR-2: http/1's `failed_head` reads a flag the take sets
                (`connection::arena_taken_`, from `request::take_arena` and the streaming
                `body_reader`'s, cleared when the request ends), not `held() == 0`.
                Tests: the repro, a streaming take at once and at the body's end, and a
                take not carried to the next request.
          - [x] ARR-3: each block's header carries a serial number
                (`arena_memory::serial`) and a position records its newest block's;
                `rewind` panics when the block at the position's address has another.
                Test: a reused address after a release, after a rewind, and the spare
                taken again (a heap of one block makes the reuse certain).
          - [x] ARR-4: the header and README say a zero-byte allocation at an alignment
                up to 16 moves the page's position to it (no instruction on the fast
                path); the repro now checks that and the slow path's larger alignment.
          - [x] ARR-5: a rewind to a position in the current page past where the page
                is (a shrink below it) keeps the page where it is, so the mark stays
                usable; the in-page stale case (a rewind to a later mark after an
                earlier one) no longer panics and gives back nothing it should not.
          - [x] ARR-6: the patch's cases and entries moved into the component; the pool
                check in `first_from_spare` is killed by "a spare kept before a pool was
                set goes back at the next take, and the pool serves".
          - [x] ARR-7: `allocate_slow`'s `n != 0` removed, with a comment saying why no
                zero-byte request reaches the short path.
          - [x] ARR-8: the `arena_memory` comment and the README say the hooks and the
                pool change only while no arena over the memory holds a block (a Known
                hazard).
          - [ ] ARR-9: `arena_test` runs on no 32-bit target (`vtr_test` skips
                freestanding presets, and this machine has no 32-bit hosted libraries for
                `g++-14 -m32`); the 32-bit sizes are checked by reading only (a Known
                hazard in the README).
          - [x] ARR-10: a spare that can no longer be taken (a pool set, or `page_bytes`
                at most the header) goes back at the next block taken (`take_block`).
          - [x] The fixes' cost recovered (`insn.py --base` the merge base 1996f63b's
                binary, linux-clang, 2026-12-17): rewind alone 92.1 (base 108.1, target
                100.1), a page taken and given back 248.1 (273.1; 261.1), a run 292.4
                (322.7; 307.7); http_bench's round trips equal to base. `rewind` takes
                its position by `const&`, checks the serial and restores the fields
                before an out-of-line `give_back_all`; `release` has short paths for the
                heap spare, a room alone and one block (`release_more` gone).
            - [ ] Per allocation the arena cases are 11.81 and 14.38 over "rewind
                  alone" (were 11.69 and 14.25): a rewind after allocations costs 2
                  instructions more than the case alone does, while each operation is 14
                  fewer. `respond_awaited`'s frame budget stays 1152 (measured 1032):
                  `{arena, taken}` as one pair saves one pointer, not the 72 bytes the
                  1024 budget needs; not tried.
            - [ ] `http_bench`'s round trips are where the fixes left them (the heap-spare
                  round trip 3337.2, before the fixes 3332.9; the minimal GET's 6440.7
                  before them, not remeasured); the parse of a 480-byte head is 5705.1,
                  below its 5722.8.
      - [x] Step 2: the servers and their users. `http::connection`, `serve` and
            `server` take an `alloc::arena_memory&` (overloads without one make their
            own, heap pages); `default_arenas`, `held_arenas`, `limits::handler_room`
            and `return_arena` removed; `request::arena()` is `alloc::arena&`,
            `take_arena` and `with_arena` adopt into a handler's `alloc::arena&`;
            http2's stream contexts hold an `alloc::arena`; a refused allocation is 503
            in both (`server_stats::arena_refusals`), 431 only over `max_head`; web's
            `frame_arena` and `handler_task` over `alloc::arena`. The hosts run over
            `web_host::arena_pages` (`arena_pages.hpp`: heap pages taken on demand, 4
            KiB by default, one spare kept by the `arena_memory`; the Linux host's
            `--arena-page BYTES`, the twin's `arena_page_bytes`); every
            composition passes an `arena_memory`. `arena_source`, `owned_arena`,
            `block_arenas` and `test_arenas` removed from allocators. `hello_web_memory`
            and the showcase's table gain pages and runs.
        - [x] A router's rejected route gives its decoding back: `web::arena&` is
              `alloc::arena&`, whose marks the router takes and rewinds (step 3). Tests:
              web_bind_test's "a rejected route's decoding goes back to the arena's
              memory before the request ends" and "a handler's web::arena& rewinds to a
              mark it took", each with a mutation entry.
        - [ ] The UEFI host's arena page size is `default_arena_page_bytes` alone: the
              UEFI hosts read no load options or other start-up configuration, so an
              option there needs that mechanism first ((i4) found none either: its
              connection limit is set in the application's `run` call; what the
              mechanism needs is under (i4)'s load-options sub-item).
        - [x] hello_minimal's growth of .text +2,224 and .bss +29 on kvm-x86_64
              (`allocate_more` 828, `default_give` 595, `default_take` 462 at step 5) is
              the request arena's pages: the UEFI host's `arena_pages` memory takes heap
              pages through `default_take` and gives them through `default_give` (each
              inlines `default_pool`'s small path, which no other call in the image
              keeps out of line), and every request's head copy takes its first page
              through `allocate_slow`, from the memory's spare after the first. A
              server with no arena memory has no requests to parse, so the paths are
              the feature, not an unselected one.
          - [ ] `default_take` and `default_give` each inline `default_pool`'s small path
                (1,057 bytes together); one out-of-line `allocate` and `deallocate` in
                allocators that both call would save about half. Not measured; not tried
                (2026-12-17): they are the only run-time-size callers in hello_web, so an
                out-of-line copy moves the bytes rather than sharing them, unless a second
                caller appears.
        - [x] `hello_web_qemu` reads the serial log by position: `output()` in
              examples/hello-web/tests/hello_qemu_test.py reads with `os.pread` from
              offset 0 (QEMU's appends moved the shared file offset, so a seek and
              read could return '' while the log had content), with `\r\n` and a lone
              `\r` normalized. On kvm-x86_64 on the step-3 branch it passed 9 of 10
              runs (16.2 to 18.3 s, load 0.4 to 1.5); no run read '' or missed a
              ready or mDNS line.
          - [ ] Run 7 of those 10 failed "GET /now (http): not NTP's time after 30 s"
                (44.4 s): the image added both pool servers (fd00:76:74::1 and
                192.168.100.1) at 08:58:46 and logged no NTP line after, quality
                stayed "rtc". Find whether the lab's chronyd answered (capture the
                lab's port 123) or the client stopped polling.
        - [ ] Not rerun after the last merge of main into step 2: the http and http2
              gates and the linux-gcc set (qemu-aarch64's `hello_web_qemu` and `m1_uefi`
              passed on main after the merge, 21.2 s and 27.7 s).
        - [x] The hosts' arena pages are taken on demand: no `buffer_pool`, heap pages
              of the host's size, the one spare kept in `arena_memory` (`keep_spare`,
              `spare_page`; 0114's answer on pool sizes), the rest given back at once.
              The UEFI host's static 256 KiB pool is gone. Tests: arena_test's spare
              cases and "arenas over the default memory take pages past the heap's
              first chunk on demand, and give all but the spare back"; the twin's "a
              page source that refuses is a 503, and the next request after it gives
              way is served".
        - [ ] MEASURE: http_bench's round trips in wall time against the merge base, on a
              quiet machine: build http_bench on linux-clang at 033c1dc0 (a detached
              worktree, `tools/check.py build -p linux-clang http_bench`) and here, then
              `tools/perf/lock.py run --wait 300 -- tools/bench/collect.py --runs 5 --ab
              BASE/build/linux-clang/vtr/http/http_bench
              build/linux-clang/vtr/http/http_bench`. The instruction counts are in the
              http README's Benchmarks.
        - [x] The round trips cost what they did over the block arenas (`insn.py`, http
              README: -0.4% to +0.0%, and +0.9% for four fields added, a `memset` Clang
              now calls in the connection): the memory's spare page makes a request's
              page take 51 instructions and its give 42, and a run-time alignment up to
              16 is inline, with no page held per idle connection.
        - [x] `return_arena` is removed rather than changed to take `alloc::arena&`: its
              only caller, web's handler_task, adopts the request's pages instead. 0114's
              `http` users item and item 9.2 (the migration's step 2) say so.
        - [ ] MEASURE: `tools/perf/lock.py run --wait 300 -- tools/bench/collect.py --runs
              5 arena_bench` (linux-clang), its nanoseconds per operation into the
              README's Benchmarks; the instruction counts are recorded there.
      - [x] Steps 3 and 4: `web::arena` is `alloc::arena`; web's binders, `router::grow`,
            `fetch`, `write_allow`, web-json's `read` and web-host's
            `tls_identity_page` take `alloc::arena&`; a coroutine handler's frame comes
            from the arena among its arguments (the request's first); `arena_handle` is
            removed from allocators. `uri`'s `decode`, `resolve` and `normalize` take
            `alloc::arena&` (uri depends on `vtr::arena`, not allocators), with its
            tests, fuzz, benchmark and example. hello_web on kvm-x86_64: .text +16,
            symbols -30 bytes; qemu-aarch64: .text +0, symbols -40 bytes
            (`footprint.py diff --symbols` against ea6105c0). `hello_web_memory`'s
            /fail peak is 208 bytes (was 224: no handle in the frame).
        - [x] uri_bench's cases make one arena over their room and rewind it after each
              operation (`rewind`, 53 instructions), and `release()` empties a room
              held alone on a short path (an arena made and released per operation
              costs about 57: constructor 28, release about 29). Against 98ffd4cf
              (`insn.py`, linux-clang): decoding 3 segments, 2 escaped, 1,053.1 (from
              1,092.1; 1,055.1 over `arena_ref`), normalize 3,342.2 (from 3,409.2;
              3,312.3), resolve 1,464.2 (from 1,515.2; 1,453.2). Test: arena_test's
              "release empties a room held alone in place, its peak in its memory's
              stats".
          - [ ] normalize and resolve stay 30 and 11 instructions over the numbers through
                `arena_ref` (whose cases made a `span_arena` per operation, three stores,
                where these rewind, 53); not broken down by function. With the cheaper
                `rewind` (2026-12-17, measured before `release`'s last short paths, not
                remeasured): normalize 3,329.2 (target 3,312.3), resolve 1,451.2 (at
                target 1,453.2), decoding 1,039.1.
      - [x] Step 5: the parser (`head_parser`, `response_parser`, `parse_trailers`,
            `parse_response_trailers`, `copy_into`, `copy_fields`), `client::receive`
            and the pipeline's `receive` and `wait_continue` take `alloc::arena&`; the
            pipeline's drained head and the server's look ahead parse into an
            `alloc::arena` over a room; `http2::client_response::arena` is an
            `alloc::arena*` (none fails a response with fields as `too_large`);
            `testing::entries`, `http_bench` (one arena rewound per parse),
            `parser_fuzz`, `benchmarks/compare/http-parser` (its `run.py` now
            compiles the arena and the hosted page source too), the `https` example,
            `twin_https.cpp` and web_h2_test converted; `room_for` moved to
            `vtr/arena/testing/room.hpp`. Round trips -0.1% to -1.1% (`insn.py`
            against 98ffd4cf, the http README's Benchmarks). Test: http2_adapter_test's
            "a response with fields and no arena fails as too_large". `footprint.py diff
            --symbols` against 98ffd4cf: hello_web .text -128 (kvm-x86_64) and +0
            (qemu-aarch64), symbols -18 and -36 bytes; hello_minimal .text -192 and
            +192, symbols -49 and -112 bytes (`arena_ref`'s operations gone, the room
            constructor 250 and 192 bytes in).
        - [ ] The 4 KiB head's `parse_head` is 13,085 instructions against 12,977 over
              `arena_ref` (+108, about two a field: two more stack spills an iteration
              in Clang's register allocation of the field loop once the bump and its
              slow-path call are inlined; the browser head's is +5). Taking the
              entries out of line (13,184) or the field loop out of line (13,305) cost
              more. Find the spill's cause (the slow path's call inside the function)
              and bring the loop back to 12,977 or below. Tried (2026-12-17):
              `[[gnu::cold]]` on `arena::allocate_slow` left `parse_head` at 13,085 and
              raised the round trips 0.5%; reverted. The whole 4 KiB parse is 24,092.2
              against 24,119.2 with the cheaper rewind, `parse_head` itself unchanged.
      - [x] Step 6: allocators loses `arena.hpp` (`arena_operations`, `span_arena`),
            `arena_ref.hpp` (`arena_allocator`, `arena_mark`, `arena_ref`) and
            `testing/arenas.hpp` (`failing_arena`), with `allocators_arena_test`,
            `allocators_make_refused_0` to `_2` (`arena_test` and `arena_make_refused_*`
            test the same typed allocation on `alloc::arena`), two `allocators_test`
            cases and seven mutation entries; `arena_bench` drops its `span_arena` cases
            (their numbers stay in the arena README). `alloc::arena` is the one arena
            type in the tree.
- [ ] A ctest for the Linux host: `hello_web_linux` and `hello_web_https_linux` (the
  routes over HTTP and HTTPS in a network namespace, SIGTERM's exit) landed with the
  TLS item; `/now` through a resolver is not tested on Linux.
- [x] A footprint gate for hello-web: no resolver, connector or client in an
  application whose table takes no fetcher. `hello_minimal_footprint_no_fetch` (no
  `basic_fetcher`, HTTP client, `dns::` code or UEFI lease resolver) on every host.
- [x] An X.509 DER writer in `x509`, fuzzed through a write-then-parse round trip
  (split from (c)'s "Self-signed certificate"): the certificate needs it, and it
  doesn't exist yet. Its scope is decision 0108, items 18 and 19:
  `der_writer`, `issue` for exactly the item 18 profile, and `x509_write_fuzz`.

Exit criteria: (f) holds on every host, the twin and `hello_web_qemu` show each part,
and every part's absence is still proven by a footprint gate.
