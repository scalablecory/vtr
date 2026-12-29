# Phase 16: The performance loop

The owner's five steps (`plan/briefs/benchmarking-round.md`, 2026-12-28): a suite that runs
sustained, baselines and traces from both development machines, the time in buckets with
rich pictures, then optimize and report, with notes that become a skill. The suite is
[phase 12r](phase-12r-benchmark-suite.md); this phase uses it.

**Reached when** each computer that takes part has a baseline and traces; the owner has the
pictures and both reports; and the notes are a skill that a fresh session has used. Known
costs that no trace asks for stay in 12k, 12j and 17.

## What holds for every item

- A number comes by the `measure` skill, with its machine, threads and load beside it.
- A long run says how many threads it takes and how long. Until the owner gives this PC for a
  run, all of them, the daily one too, stay within 4 threads and are marked so; no timer
  starts one without the owner's yes. What waits for the owner alone is "not measured" on
  the page and holds up nothing.
- A change is kept with its numbers before and after on every system it touches, or taken
  back and named in the report.
- One area at a time: the largest bucket first.

## Items

- [ ] 1. Fair first. The repairs that change numbers are on main before a baseline counts:
      many connections, tables that grow, HTTP/3's rate, large answers. They are below.
  - [x] A QUIC server's work for a datagram, a due timer, a wake and a new client does not
        grow with its connections (decision 0287; `quic_many_bench`), and an HTTP/3 answer
        gives a turn to its own connection alone (`http3_server_bounds_test`).
  - [x] vtr's HTTP/3 server serves 10,000 connections over a real socket: 2,000 requests a
        second by the load tool, all answered, P50 115 us and P99 1.52 ms, against 119 and
        276 us with 100 connections, and no datagram dropped (2026-12-29, one run of 5 s
        on 4 threads of a computer in use; `http3_first.cpp` changed to hold so many, with
        the processor's AES and a receive buffer of 4 MiB). Its peak was 3.7 GB.
  - [x] No turn of `http3::server` looks through its connections
        (`http3_server_many_test`): a request takes 43,700 instructions with 100 of them,
        46,400 with 1,000 and 48,400 with 10,000, over a real socket at 2,000 requests a
        second. With 3,000 it took some 660,000 before.
  - [x] `hello_web` serves 10,000 HTTP/3 connections as it serves 100: 2,000 requests a
        second at P50 110 us and P99 175 us, against 103 and 165 us, nothing lost, 607 MB
        at the peak (2026-12-29, three runs of 10 s on loopback; the table is in the
        README of `http3`).
  - [ ] partial: HTTP/3 holds 40,000 connections. At 2,000 requests a second, with the
        server's processor at 82 %, 8.5 % of the requests got lost with their connection,
        3,269 connections ended by a stateless reset, new ones were refused 481,496 times,
        and 37,824 were held at once. Some 15,000 datagrams were dropped at the start of
        each run, when the load tool closes all connections and opens them again. Done
        when a run at that rate loses none.
  - [ ] In a closed loop `hello_web` on one core loses connections: of 10,000, 7.4 % of
        the requests with them, at 31,347 requests a second; of 40,000 the P99 is over 25
        s at 21,007. The one UDP socket drops the datagrams (the item on it below).
  - [x] The Linux web host's UDP socket holds 4 MiB while the server is busy, and the host
        says so where the system allows less (`uring::hold_datagrams`,
        `net_linux_descriptors_test`); both networks have the call for `web::serve`'s
        HTTP/3. Seen by reading the socket of a running host.
  - [ ] What a longer stall costs. A server of 3,000 connections at 2,000 requests a
        second that was stopped for 0.5 s lost no datagram: 1.4 MiB waited, and were gone
        50 ms later. Stopped for 2 s, 4 MiB were full with some 3,800 datagrams. Each
        connection had one request under way, so 3,000 datagrams at most were new and the
        others were repeats, which clients send at each probe timeout. The kernel dropped
        1,379 datagrams during the stall and 1,012 in the 70 ms after it, while the server
        worked through what it had; 170 ms after the stall nothing waited. The server was
        then idle, and the clients whose requests were lost waited for their next probe, 2
        s and more. That fits one earlier run of ten, which answered 1,259 requests a
        second (5,283 datagrams dropped) without a stall made on purpose; it did not come
        again, so its cause is not shown.
  - [ ] A QUIC server takes one datagram from its socket, does its work, and takes the
        next. Emptying the socket first would have saved at most those 1,012 of 2,391, for
        2 KiB of the program's memory each, and under steady overload it only moves the
        queue. Not done for that reason; not measured.
  - [x] An ended stream costs no packet: the client's credit for new streams goes with the
        next packet that is acknowledged anyway (`quic_streams_test`), and a static QPACK
        name is found by its length. A request of the same trial takes 28,200 instructions
        with 10 connections, 34,000 with 100, 33,900 with 1,000 and 36,400 to 38,500 with
        10,000, in 3.0 to 3.4 turns, two with 10 connections.
  - [ ] What is left of a request is flat. Its largest parts in user code, of some 37,900
        instructions under callgrind before those two changes: QPACK's encoder 3,900
        (1,300 of them gone), a field's text 1,600, QUIC's stream frames 1,200, GHASH
        1,100, the GCM tag 1,000, HTTP/3's response head 900, AES 800, `connection::send`
        800, the driver 750, Huffman decoding 700.
  - [ ] A client that is asked rarely acknowledges each answer in a packet of its own, the
        third turn: the client's choice (RFC 9000 13.2.1).
  - [ ] A QUIC server's slots are all there from the start, and their number is a limit
        that nobody configured (decision 0287 item 9). With rings on demand they are what
        is left: 458.5 of 565 to 616 MB with 10,000 connections and 1,820.3 of 2,250.9 MB
        with 40,000, some 45.5 KB each, taken before the first client. The next batch: a
        slot is made when a client comes and none is free; the web host's records for each
        slot too; no limit unless one is set, and exhaustion answered at once (decision
        0124). Then an idle server of any size takes what one connection does. In the same
        batch, what the 45.5 KB are: the records of sent packets, the stream slots, the
        session.
  - [ ] One UDP socket is too few for a closed loop of 10,000 HTTP/3 connections. In 12 s
        41 requests had no answer and 698 connections waited over 3 s once, with
        `connection_storage` 40 and 637: the kernel dropped the datagrams, whose socket
        buffer has at most 4 MB there, and a client's repeats come at doubling distances.
        Neither side stood still. Over two sockets of the same server all were answered,
        the slowest in 756 ms (49,614 and 70,360 requests/s), and with 2,500 connections
        nothing was dropped. A socket for each core is the repair on several cores; a
        server on one core has it still. Two cheap questions first, in a quiet window: does
        the driver empty the socket before it works on requests (above), and does it take
        many datagrams with one call (`recvmmsg`, GRO)?
  - [ ] A least rate for who holds a ring of a limited pool (decision 0287 item 13): one
        byte in order every nine seconds keeps it for ever. Only as a setting.
  - [x] A QUIC client's probe that repeats lost NEW_CONNECTION_ID frames alone has a PING
        beside them: these are probing frames (RFC 9000 9.1), and a server that got nothing
        else did not follow it to a new port (`quic_paths_test`). Of 300 uploads at 20 %
        loss with one change, 7 stay unfinished and not 13.
  - [ ] A QUIC client of ours that only downloads and whose port changes under way can stand
        still until its idle timeout: it has nothing in flight, 21 of 300 at 5 % loss. It
        has to ask (`ping()`) when what it waits for stops coming; HTTP/3's client could.
  - [x] A QUIC server follows a client that moves on purpose (a new connection ID each
        time, RFC 9000 9.5) as often as it moves: it retires the client's ID of a path
        that it gave up (5.1.2), and the client gives another (`quic_paths_test`). Ten
        moves a second apart, 100 simulated worlds for each case: before, none finished;
        now all do at 0 and 5 % loss, and at 20 % 98 with four IDs and 93 with two.
    - [ ] A lost RETIRE_CONNECTION_ID, or its answer, leaves the server without an unused
          ID for a while, and it refuses the client's next move until one comes: a packet
          was refused in 6 of 100 of those worlds at 5 % loss, in 14 (four IDs) and 42
          (two) at 20 %, in none without loss.
    - [x] A client with two IDs that turns back to its earlier address within 5 ms, or
          moves on after coming back to a proven one, is followed (`quic_paths_test`). It
          was lost before in the first case and refused in the second.
  - [x] Copies of a client's packets that keep coming from a proven address where nobody
        is any more do not renew that address's validation (`quic_paths_test`). A 1 MB
        download with a copy every 20 ms had not ended after 100 s and drew 9.3 MB there;
        now it takes 6.7 s and 0.57 MB (from another port of the same host 13.4 s and
        1.1 MB, 40 s and 15.9 MB before).
    - [ ] It takes 0.5 s without copies: who can send one before each of the client's own
          packets still slows a connection down. And a copy still draws far more than its
          size: 1.77 MB went to the dead address for 5 KB of copies, one every 40 ms.
    - [ ] Dearer since then: one copy per round trip from a new host. 1 MB takes 3.24 s
          and not 2.21 at 20 ms, 12.12 s and not 7.82 at 100 ms, where 3.0 MB and not 1.1
          go to that host in 20 runs. None stays unfinished. The cause, by its reader: the
          open validation sends no new challenge for a returning copy, so stream data
          takes its allowance. Owe a new challenge, keep the deadline: 2.21 s and 8.69 s.
    - [ ] The random worlds of moves (`fourteen`, `tenworlds`) as a test in the tree, and
          a path's state as one enum in place of flags.
    - [ ] `quic_on_demand_fuzz` bounds one input's work: 4,749 inputs in 60 s prove little.
  - [x] Every PATH_CHALLENGE has data of its own (RFC 9000 8.2.1, 13.3), and an answer to
        any of the last four proves the address, for round trips longer than the PTO
        (`quic_paths_test`).
  - [x] A packet sent to the old host and acknowledged or lost after a move to another
        gives no RTT sample there and changes no window (RFC 9000 9.4; `quic_paths_test`).
        The proven host's window and RTT are kept until another is proven. With this item
        and the two above, `quic::connection` has 14,784 bytes and not 14,544 (linux-gcc).
  - [ ] By reading, not reproduced: an ACK of nothing but a packet that probed another
        path raises `largest_acked` and sets the PTO's backoff back, though nothing
        counted was acknowledged. Loss detection should go by the largest packet that
        counted.
  - [ ] There is no limit for each address on a QUIC server's handshakes (decision 0287
        item 15): one real address can answer the Retries and fill their memory for 10 s
        at a time. The same for the slots. Many users may share an address (a NAT), so the
        limit is a share of what there is, not a number.
  - [ ] An index of 524,288 entries (58,000 connections with nine IDs) doubles in one piece
        of 1.8 ms, during which the server does nothing else.
  - [ ] On a socket that reports ICMP, reports that never end may keep a QUIC server from
        its datagrams: two in a row make a receive wait 1 ms. By reading, not reproduced;
        our servers' sockets do not report it.
  - [ ] Two live paths of a QUIC connection whose IDs one NEW_CONNECTION_ID frame retires
        can go on with the same new ID, which lets an observer link them (RFC 9000 9.5).
- [ ] 2. The baseline: every row of the suite for vtr, Tokio and ASP.NET Core, uncapped and
      at 50 % of the processor, on this PC, then on the Linux computer.
  - [ ] Before it, one start of ASP.NET Core alone on one processor, on a quiet computer: a
        trial on a busy one had 3,422 requests a second by HTTP/1.1, where another run had
        16,735 on two processors. If it stays there, what does it do with its processor?
  - [ ] A server that the page calls NOT FULL: what did it wait for?
- [ ] 3. Traces of the same rows: VTune, uProf, and an image's own samples, which 12r has as
      "later" and this phase needs.
- [ ] 4. The buckets. A list in the tree gives each function its area: system and
      hypervisor, driver, TCP or QUIC, TLS, HTTP, routing and handler, JSON, database
      clients, buffers and copies, allocation, scheduling, idle. At most 5 % has no area.
- [ ] 5. Report 1, one page: cycles a request by area for each protocol and system, flame
      graphs, each copy of a request's bytes on its way, encryption's share (HTTP/3 has no
      form without it), and the most that each area could win.
- [ ] 6. The lowest concepts, a page each before code: buffers; I/O; streams; the HTTP
      server's API; data in place or copied. Each page has the program as its author writes
      it, the one extra step for the most speed, and its cost on Linux, Windows, KVM and
      Hyper-V. hello-web's and the shop's source are the test, read by somebody new.
- [ ] 7. Optimize, the largest bucket first, until three in a row win under 3 % (Claude's
      stopping rule, not the owner's).
- [ ] 8. Report 2: what was won, what was tried in vain, what is left; where vtr stands
      against Tokio and ASP.NET Core in each row, and each row that it loses with the reason.
- [ ] 9. Notes as the work goes, three lines each: what was done, what it cost, what is
      quicker. They end as a skill with its tools, tried by a new session on one bucket.
- [ ] 10. A finished feature keeps the speed, from M6's end on:
  - [ ] In `check.py done`, inside the ten minutes: when a change reaches the shop's server,
        its simulated twin answers each call over HTTP/1.1, 2 and 3 and counts instructions,
        allocations and copied bytes a request. More than 2 % over the number in the tree is
        repaired, or the number is raised in that commit with its reason. Aim: 90 seconds,
        not measured.
  - [ ] Once a day that main moved, started by a lead: the old and the new program by turns.
        It sees what counting can't (caches, locks, an image's exits).
  - [ ] At each milestone the whole suite, beside the last one's page.
- [ ] 11. For 12r, to move there when its file is free: H2C; the sustained run (a fresh
      database, bounded logs and traces, a stop before the disk is short); a row for KVM;
      TechEmpower's scenarios on all three servers; the Linux computer's set-up. H3C: no
      standard has it (RFC 9001), so no row compares it, and MsQuic is not searched for it.
- [ ] 12. The page that wakes the Linux lead: what to install, the one command, its time,
      where results go. It is written when, on this PC, every row has run, Hyper-V on
      every core among them, the sustained run has passed for each server, and item 1 is
      done. A [draft](briefs/linux-baseline.md) is there; its last section has what it
      waits for.
- [ ] 13. What a reader of vtr's shop found (2026-12-29), to be measured before it is
      changed:
  - [ ] A login takes 19.7 ms of processor time on vtr, 16.0 on ASP.NET Core and 14.0 on
        Tokio. First: which part of it is our Argon2, and which the rest?
  - [ ] An idle HTTP/1.1 connection is closed after 30 s (`web::times::silence`); Kestrel
        waits 130 s, and Tokio's hyper for ever. The shop sets 120 s on all three. Is 30 s
        right for a server with tens of thousands of quiet visitors? What one of them
        holds in memory, against the handshake that it needs when it comes back.
  - [ ] `memcached`: a `put` for a key that cannot be there yet. The shop's sign-in asks
        for a key that it has just drawn, so that it may fill it: one command too many.
  - [ ] `arena`: a `copy` that throws `out_of_space`. Today each use has an `if` and a
        `raise`, at three places of the shop.
  - [ ] `json`: a moment (`utc_time`) as a member, with `T` and `Z`.
  - [ ] `web`: a parameter that is the token of `Authorization: Bearer`.
  - [ ] The shop's `place` has four `std::vector`s beside the request's arena, and keys of
        the cache are `std::string`s: allocations that a request need not make.
- [ ] 14. For the suite, from the self-reviews of vtr's shop (2026-12-29):
  - [ ] `race.sh` in `benchmarks/suite`: a server's program built with linux-tsan, all calls
        at once from many clients, SIGTERM, `conformance.py`; it prints the number of
        reports and how long the end took, with a planted race as its control.
  - [ ] `conformance.py` keeps a list of servers that cheat (a password remembered, a row
        kept, a statement left out), each refused by a named case.
  - [ ] The contract: for each input of a call its wrong forms with their status, and for
        each counter one sentence of what it counts and one of what it leaves out.
  - [ ] A script counts the lines of the three shops for the README's table and says when
        the table is stale.
- [ ] 15. A lowest rate for an answer, for HTTP/1.1, HTTP/2 and HTTP/3 together. Today
      `web::times::sending` (30 s) begins again with each piece that goes, so a client
      that takes a byte every 29 s holds an answer, its memory and its place for as long
      as it likes, in each version (a reader's finding, 2026-12-29). Kestrel's default is
      240 bytes a second after 5 s of grace. An event stream has no such rate, and a phone
      with a bad link must still get its page.
- [ ] 16. Nobody holds a core for long, and without background threads. The owner,
      2026-12-29: "I don't want background threads if I can avoid it. Resizing an image
      might await between rows etc." Passwords and PostgreSQL's sign-in go in steps
      already, 0.5 ms and 256 rounds; the others were not looked at.
  - [ ] The suite's vtr servers count steps over 1 ms (`set_stall_threshold`) under load,
        and the report names what took them: a large JSON document, a page's compression,
        a signature, the end of thousands of connections.
  - [ ] What takes longer by its input's size gets steps: a plain function that does a
        part and says whether more is left, as `pbkdf2_block::step`, and above it a
        coroutine that gives the loop back by the clock, as `passwords::keeper` does.
  - [ ] That "do a slice of half a millisecond, then yield" stands in `keeper` alone. One
        small helper in `executor` for everybody's loop over rows, so that a program needs
        one line and no number.
  - [ ] The guides of `executor` (`Everything is slow in fits`) and `web-server` (`One
        thread serves all`) show it with an image that is resized row by row. The guide of
        `sync` says first that such work needs no thread, and keeps `sync::workers` for a
        library that blocks and can't be cut; its photo example goes.
- [ ] 17. A browser that scrolls quickly over a page of pictures takes back hundreds of
      requests, and `http2::config::reset_budget` ends its connection: 200 resets of
      unfinished streams, of which each answered stream earns one back and time none
      (`http2`; whether `http3` has the same is to be looked at). The budget is against
      rapid reset (CVE-2023-44487): work begun and thrown away without a bound.
  - [ ] What others do (read on 2026-12-29 in their sources, nginx in its announcement).
        Go: a taken-back request counts until its handler has ended, others queue, and
        more than four times the limit in the queue end the connection. nginx: at most
        twice the limit of new streams in one turn of its loop, and 1,000 requests for
        each connection. Envoy: from 500 streams on, when most were reset within a second
        and without an answer. Kestrel: a new stream is refused while more than twice the
        limit are tracked, and the connection ends after 100 of these in 5 s. Chromium's
        own server was not found.
  - [ ] Proposal: `http2::server` has Go's bound already, since a taken-back request holds
        its slot until its handler has ended. So the budget may come back with time, some
        100 a second, and is left against the cost of the frames alone. To be measured
        first: what one request that is taken back at once costs.

### Resources grow at run time (decision 0124; first in M6) (from phase 12h)

The owner approved, 2026-12-21: after M5's L1 to L4 (phase 11b), the fixed tables the
caps audit found on hello-web's path are sized at run time or grow, first in M6.

- [ ] R1. HTTP/2 connection storage at run time: `connection_storage<MaxStreams,
      DecoderTable, EncoderTable, MaxBlock, MaxList, MaxFields>` is compile-time and
      allocated whole per connection (web-host `h2_streams = 16`); stream slots grow up
      to `max_concurrent_streams`, decoded lists and fields go to the stream's arena
      (MaxFields 100 refuses a request with 101 small headers today), the response's
      HPACK block (`response_room` 4096) encodes into a growing buffer, and
      `body_buffers` becomes configuration. The client's storage follows.
  - [ ] A response's field block is still bounded by `response_room` (4096 octets):
        past it the server answers 500 (`oversized_heads`), though since L4 (phase 11b)
        the field count itself has no limit. A block over it should go out as HEADERS
        and CONTINUATION frames or encode into a growing output buffer, not a 500.
- [ ] R2. Native-stack tables: the ARP cache `neighbor_cache<16>` and IPv6 neighbors
      (8) become growing tables with expiry (decision 0113 item 15, amended by 0124);
      a UDP socket's queue (8 datagrams) becomes a run-time receive budget; TCP's
      out-of-order ranges (4, data forgotten on the fifth hole) and owned send ranges
      (8, the writer waits) are bounded by the window, not a count.
- [ ] R3. TLS's per-connection `tls_slot` sizes (ClientHello reassembly 8 KiB, chain
      7 KiB): handshake reassembly grows up to a run-time maximum, and the output is
      sized from the certificate chain at startup.
- [ ] R4. The DNS resolver's answer cache (`Slots = 8`, compile time) grows or is sized
      at run time; NIC rings (virtio-net, e1000) size from the device's maximum; the UEFI
      memory map keeps every conventional region, not the largest 32.
- From phase 12g, (c) Every HTTP version from one route table (moved to M6 by the lead, 2026-12-24: decision 0124 item 5, accepted by the owner, places HTTP/2 connection storage in M6):
  - [ ] Growth with load: the pools have no ceiling of their own; where the
    composition has a growing allocator (the general heap, phase 13i) they grow
    from it until the system is out of memory and give memory back when idle. What
    bounds memory is the protocol layer's limits, not the pools: concurrent
    connections, `SETTINGS_MAX_CONCURRENT_STREAMS`, `SETTINGS_MAX_HEADER_LIST_SIZE`,
    the flow-control windows, the body limit (the owner, 2026-12-15).
  - [ ] A request's body in its request arena rather than a connection buffer (its
    head and trailers already are). Partly done by 11b's L4: a body past the buffer
    is gathered into the stream's arena (`gather`). Still open: a buffered or
    awaited body that fits takes a connection buffer of its own for the request
    (`stream_ctx::req`), and one gathered keeps that buffer, emptied, until the
    stream ends ("the lease stays, as the stream's body buffer").
  - [ ] `http`: a refusal waits for the body that it refuses. `POST /me/ping` with
    `Content-Length: 100`, 50 bytes of its body and no credential, to a route behind a
    `web::filter`: nothing comes for 30 s, then 408 where the handler had answered 401.
    The answer should go out at once, with the drain after it and bounded, or with a close
    (RFC 9112, 9.3 and 9.6). Until then each stranger can hold a connection and its buffer
    for `body_timeout` without a credential.
  - [ ] Per-connection state (the stream table, HPACK's dynamic tables, the field
    block and decoded-list scratch: about 45 KB with `h2_storage`) is still in the
    connection's coroutine frame from the default pool, not an `object_pool` sized
    by the connection budget: a static pool of `max_https_connections` would add
    about 1.4 MB of .bss until the field block and decoded list move to leases or
    the request arena.
  - [ ] The input buffer is held for the connection's life, not returned between
    frames: a lease per read (taken when bytes are ready, returned once the frames
    in it are parsed) needs a readiness wait in `io::byte_stream`, which has none.
    - [ ] Not built: a read owns its lease until it completes, and
      `source_bound_stream` went with decision 0124. What it needs is a
      readiness wait as an optional refinement of `io::byte_stream` on uring, the
      netstack's TCP socket and the simulated stream, with a contract suite, then
      http2 opting in; an idle connection would then hold no pool buffer (it holds
      one now).

### The showcase's numbers (from phase 12h)

- [ ] The showcase's numbers, recorded on each host hello-web builds for: requests per
      second per HTTP version (1.1, 2 and 3, cleartext and over TLS), latency
      percentiles, the image's size, and memory at idle and under load. They go in
      `showcases/hello-web.md` with the machine and load, and are taken again after the
      items below land, so each item's gain is shown on the showcase.
- From phase 11, quic: transport, streams, recovery, congestion control, migration:
  - [ ] Server endpoint and the datagram driver over `io::datagram_socket`; simulated twin
        (`quic_adapter_test`); fuzz target `quic_packet_fuzz`; benchmark; matrix
        `rfc9000.md`; a handshake deadline and Retry under slot pressure (P11Q-2, P11Q-32,
        P11Q-33 fixed). partial: the benchmark has no recorded numbers yet.
- From phase 12g, (g)'s retake of the event log and the error pages:
  - [ ] The request times did not fall on the quiet machine: 1.4 to 38 us (most 2 to
    10 us; the failing routes 175 to 187 us), where the loaded set read 0.9 to 10 us.
    So the host's load was not what made them long. Find where a request's time goes
    inside the guest before the next retake: the display sink's paint passes and the
    console on the single core, QMP screendumps every 0.25 s pausing the vCPU, timer
    reads under KVM, TLS for the HTTP/2 requests; measure with the event log's own
    timestamps and a run without the display and without screendumps.
- From phase 12g, the event-log GIF's retake, under (e), the owner's demo item:
  - [ ] partial: taken with the lab's fixture NTP server (pool.ntp.org resolved to
        a chronyd on the host), not `--live-ntp`: time.local did not resolve on
        this machine (getaddrinfo: no such name; avahi had no record). Retake with
        `--live-ntp` once time.local resolves.
    - [x] The fixture set retaken without warnings: the lab answers time.local at
          a second tap address (192.168.100.3, the same chronyd;
          `fixture_dns_records`, `ntp_peer.Chronyd`'s `also`), so the log has no
          "W dns time.local: server failure" lines; the GIF's leading
          firmware-logo screendumps are left out (`firmware_frames`, the grid's
          palette at most `GRID_MAX_COLORS`). An unlocked draft read frame by
          frame first; then taken under the measurement lock in the lead's quiet
          window, the 1-minute load 0.67 at the start and 4.53 at the end (the
          capture's own load). 7 entries killed in
          `tools/tests/screenshots_mutations.json` (with the aioquic ones); the
          showcase's caption names both names. The live retake stays open above.

### TechEmpower's benchmarks (the owner, 2026-12-25) (from phase 12h)

"add to the plan for m6: techempower benchmarks". The rest of this section is Claude's
reading.

The project ended on 2026-03-24: its repository is archived, so nothing can be handed in
and no new round will come. Its tests are still the comparison that readers know, so vtr
runs them itself, under the project's own rules, beside a few of the best entries of the
archive on the same machine. Sources, read 2026-12-25: the archive's
[test rules](https://github.com/TechEmpower/FrameworkBenchmarks/wiki/Project-Information-Framework-Tests-Overview)
and [the notice of its end](https://github.com/TechEmpower/FrameworkBenchmarks/issues/10932).
The rules were read in part: the databases allowed, `wrk`'s command line, a run's length
and the last round's hardware are not in what was read. The first item settles them.

- [ ] The rules on record: a research note with every rule quoted, the archive's revision
      and its checker of answers, and which entries run beside vtr. They are third-party
      programs for development only, so a decision record; installs wait for the owner.
  - [x] The rules for the answers, read at the source on 2026-12-28, and what differs from
        the project's own runs: `benchmarks/suite/techempower.md`, the second part of the
        suite's contract.
- [x] The seven tests beside the shop on the benchmark suite's other two servers, checked
      by its conformance test (`benchmarks/suite/techempower.py`) over each version of
      HTTP.
  - [x] ASP.NET Core, all seven: the page of `/fortunes` is a Razor component, the cache
        of `/cached-queries` is .NET's `MemoryCache` with a limit of its size.
  - [x] Tokio, all seven: the page of `/fortunes` is a template of askama, the cache of
        `/cached-queries` is moka's (the owner said yes to both, 2026-12-29). For
        `/plaintext` alone `--pipeline-flush` lets the answers of one connection leave
        together, an option that hyper calls experimental; the page says so.
  - [x] vtr, the first five, in the shop that is measured
        (`benchmarks/suite/servers/vtr/techempower.hpp`, `shop_test`).
  - [ ] vtr's `/fortunes` and `/cached-queries`, by decisions 0290 and 0291.
- [ ] These rows as the projects' own entries at TechEmpower have them ("ASP has
      implemented techempower so you should probably do exactly what they're doing for the
      best perf comparison", the owner, 2026-12-29). Claude's reading: a program or a mode
      of its own for each server, so that nothing of it reaches the shop, after
      `frameworks/CSharp/aspnetcore` (its Minimal application) and `frameworks/Rust/axum`
      there: packages and versions, data access, page, cache, build flags and settings.
      The page names the entry and its revision, and what differs from the shop's mode.
      The number of connections to PostgreSQL is theirs scaled to the processors, or the
      best of `benchmarks/suite/connections.py`, whichever is faster.
- [ ] One application in `examples/`, on the framework as any user would write it, for
      every host: Linux sockets, the native stack and an image. A server tuned for the
      test alone would show nothing about vtr. Its twin and its answers' checks run in
      ctest.
  - [ ] `/plaintext`: "Hello, World!", pipelined, at 256 to 16,384 connections. The rules
        ask that the whole response is composed for each request: check that a prepared
        head is allowed before it is used here.
  - [ ] `/json`: one object made and serialized for each request.
- [ ] The tests with a database: `/db`, `/queries` (1 to 500 rows, a query for each),
      `/updates`, `/fortunes` (sorted and escaped by the server, UTF-8) and
      `/cached-queries`.
  - They use phase 12r's client for PostgreSQL. The tests spell out their rules on
    pipelining.
  - [ ] What the application still needs from `web`: HTML from a template with its text
        escaped, a list that grows, a cache that evicts. Look for what is there first.
- [ ] The numbers, by the `measure` skill: requests a second and latency for each test and
      connection count, for vtr and the entries beside it, with the machine, the load and
      both command lines. The load generator on its own cores, and on its own machine
      where there is one, since on one machine it takes from what it measures. Published as
      vtr's own runs of the tests, never as a TechEmpower result.
- [ ] Each test where vtr is behind an entry: why, by a profile, and an item here for what
      can be won.
  - [ ] `/queries` and `/updates`: `postgres::database` sends each statement to the
        connection that owes least, so the 20 of one request leave on up to 20 connections
        with a write for each. A client that sends them on one, with a Sync behind each,
        writes once. Measure both; if it matters, a way to ask for it that any program
        has.
- From phase 19, Batch 3, the web stack (from phase 12m):
  - [ ] Handlers as types, in `web` (the Linux lead's component: see `plan/claims.md` for who
        builds it). The owner (2026-12-26): "i'm interested in handlers becoming functor types.
        then those types can be annotated. this moves things into the types rather than into a
        big `web::get<...` statement.", and "the handler type could also take the 'injected'
        types like store in its constructor, separator from operator()". Asked whether to
        support plain functions, handler types with parameters and handler types with members,
        with hello-web moving to handler types: "yes, all three styles is OK". The study, with
        sizes, times and wrong programs: `research/projects/routing/handler-types.md`; the
        prototype is commit d884b3ccd on the PC, not for main.
    - [ ] `struct find : web::get<"/items/{id}"> { store& db; ... operator()(std::uint32_t id)
          const; };` stands in `web::routes<...>` beside today's lines, with a constructor or
          without. The rule: what the program gives may be a member or a parameter; what the
          request brings is a parameter. One object for each request, `const` when called.
    - [ ] `web::route_text<api>`: the list of routes made by the compiler, since a table of
          names no longer shows the paths. The website's picture draws from it.
    - [ ] The guide says plainly that a member coroutine left running after the answer uses a
          dead object: such a helper is `static` and takes what it needs. Look for a way to
          refuse it; the study found none.
    - [ ] hello-web moves to handler types, with what quotes `hello.cpp`. Expected cost: 48
          bytes of `.text` on kvm-x86_64, explained in the study. The error page names
          `fail::operator()(...)`: show `fail`.
    - [ ] A type that nobody lists in a table is a 404 without a word: look for a cheap way
          to say so.
    - [ ] Annotations, each when a program uses it: `web::summary<"...">`, then options for a
          group of routes. Who may call is a parameter (a logged-in `user`), which needs a
          parameter kind that any method can have and that can refuse with its own answer.
- From phase 12m, Awaiters that do not let go when the frame that waits is destroyed:
  - [ ] TSM-1 (`plan/reviews/2026-12-26-tls-stream-out-of-memory.md`): `tls-stream` without
        memory for its sender ends the program or hangs. The patch beside the review waits
        for the Linux lead's word (`plan/claims.md`); with it, web-server's https case for
        an empty pool comes in.
- From phase 13g, NetVSC with RNDIS, as a packet device, passing the packet-device contract suite against the simulated host (link faults included):
  - [ ] A send buffer that follows use, for the Linux lead. A raw stream to Windows sends 167
        to 175 MB/s with the native compositions' 16 KiB (`native_tcp_tx`, and `tcp_tx` of
        the web host) and 334 to 359 with 64 KiB. hello-web does not follow: neither its
        large answers nor its requests a second gain clearly
        (`platforms/hyperv-x86_64/tests/README.md`, "hello-web and the send buffer"). A
        connection holds its buffer from the SYN on, so 64 KiB costs each idle one 48 KiB
        more, and the size stays 16 KiB (the PC's lead, 2026-12-23).
        An outline: `tcp::connection` takes and gives back its ring; `stack::write_now`
        leases one at the first byte, and the ACK that empties it gives it back; a refused
        lease is a new outcome of the write (`no_buffer_space`), with a case in the stream
        contract suite. The receive buffer of 128 KiB could follow at the first data.
  - [ ] What limits hello-web's large answers, for the Linux lead: found on 2026-12-23
        (`platforms/hyperv-x86_64/tests/README.md`, "hello-web's large answers"), not fixed.
        The patches were applied on main by the Linux lead (2026-12-23); the PC ticks each
        once it has run them there.
    - [ ] TLS and QUIC run portable AES-GCM on every host, since nothing passes them
          `crypto_features()`: 21 MB/s of HTTPS on KVM, 157 with it. `web-host-crypto.patch`;
          +256 of `.text` in `hello_web` on kvm-x86_64.
    - [ ] The silent default behind that: `cpu` is `{}` in the configs of TLS's server and
          client and of QUIC, and in `ticket_keys`, `aes_gcm` and QUIC's `packet_key`. It
          gets no default, so that forgetting it does not compile, as with the entropy,
          and whoever wants portable code writes so (the lead, 2026-12-29); after the QUIC
          worker's hand-overs, which change the same headers. It caught the load tool too:
          of its 130,000 instructions for a request by HTTP/3 it was 121,000.
      - [x] The networks of a system tell it (`net.crypto_features()`), `web::serve` and
            `tls-connect` take it from the one that they are given, the second for
            `web-client` and `dns-over-tls`, and the guide's `http3_first.cpp` passes it.
    - [ ] A server on a CPU without AES still prefers AES-GCM: it takes the first suite of
          its provider's list that the client offers, and does not look at `cpu`. Portable
          AES-128-GCM seals 16 KiB at 22.8 MB/s, ChaCha20-Poly1305 at 456.
    - [ ] The Linux process holds an answer's last segment until the client's delayed ACK, up
          to 48 ms: `io::no_delay` finds no `set_nodelay` on `uring`'s streams and does
          nothing, without a word. HTTP over loopback: 97 to 155 MB/s, 469 to 488 without
          Nagle's algorithm. `linux-nodelay.patch`.
    - [ ] A response buffer and a TLS record of 4 KiB: with 16 KiB, HTTP on Hyper-V goes
          from 168 to 207 MB/s to 252 to 314. The memory that it costs was not measured.
    - [ ] HTTP/3 gives 4 MB/s, whatever the cipher: a stream has at most its send ring of 8
          KiB on its way for each delayed ACK of the client. With a ring of 32 KiB lent
          to a long answer, 14.1 MB/s on Hyper-V (3.5 before), where the Python client is the
          limit, and 32 KiB more held afterwards: `h3-send-ring.patch`, whose README also says
          how the response buffers above could grow the same way. An upload has the same
          limit in the receive ring, which the patch leaves at 8 KiB.
    - [ ] QUIC copies its rings byte by byte, with a division for each: some 60% of the
          instructions of the Linux process during large HTTP/3 answers.
          `quic-ring-copy.patch`.

## The owner's part

The lead asks for the first three at once; each says what it unlocks.

- [ ] The way from the Hyper-V machine to the database: a port and a firewall rule. Unlocks
      the rows of vtr on Hyper-V that use the database.
- [ ] The limit of 8 processors in the Hyper-V runner. Unlocks Hyper-V on every core.
- [ ] When the suite may have the whole PC. Unlocks numbers above 4 threads.
- [ ] The installs on the Linux computer (PostgreSQL, memcached, Rust, MsQuic). Unlock its
      baseline and traces.

      This and the next one wait: the owner, 2026-12-28, asked whether
      that computer may get the installs: "don't worry about the linux lead right now."
      Nobody asks again until the suite works on this PC.
- [ ] Starting the Linux lead, when item 12's page is there.
