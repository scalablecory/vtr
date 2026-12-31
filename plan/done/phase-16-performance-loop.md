# Phase 16: The performance loop: what is done

Moved word for word from [the open file](../phase-16-performance-loop.md).

## Items

- Under "1. Fair first":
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
  - [x] HTTP/3 holds 40,000 connections: `hello_web` on one core answers 2,000 requests a
        second of them and loses none, P50 125 us and P99 3.29 ms, its processor at 23 %,
        2.42 GB at the peak (2026-12-29, three runs of 30 s on loopback, a computer in
        use; the table is in the README of `http3`). Before, 8.5 % were lost: when the
        load tool closed all connections at once, the socket dropped 15,660 datagrams,
        15,658 dead connections kept their places for 30 s, and the full server turned
        out honest handshakes that were milliseconds old. Now the socket drops none.
    - [x] A new client beside 40,000 others that connect, ask 2,000 times a second and all
          close at once: of 1,479 (one every 50 ms for 75 s, `curl --http3-only`) all were
          answered, half within 0.33 s, 99 of 100 within 1.33 s, the slowest after 1.65 s,
          while the crowd connected. Of those begun in the 15 s around the close the
          slowest had its answer after 1.00 s. No datagram was dropped. Other builds ran
          beside it (load average 12.5; the server stood in line for its processor for
          72 % of the time), so these are upper bounds.
  - [x] The Linux web host's UDP socket holds 4 MiB while the server is busy, and the host
        says so where the system allows less (`uring::hold_datagrams`,
        `net_linux_descriptors_test`); both networks have the call for `web::serve`'s
        HTTP/3. Seen by reading the socket of a running host.
  - [x] A QUIC server takes what waits at its socket into memory of its own while it works,
        every 0.1 ms of work, at most 8 MiB (`quic/detail/backlog.hpp`,
        `io::waiting_datagram_socket`), and gives a full server's young handshakes half a
        second. Of 40,000 connections that all close at once no close is lost, so their
        places are free for those that come next.
  - [x] An ended stream costs no packet: the client's credit for new streams goes with the
        next packet that is acknowledged anyway (`quic_streams_test`), and a static QPACK
        name is found by its length. A request of the same trial takes 28,200 instructions
        with 10 connections, 34,000 with 100, 33,900 with 1,000 and 36,400 to 38,500 with
        10,000, in 3.0 to 3.4 turns, two with 10 connections.
  - [x] A QUIC client's probe that repeats lost NEW_CONNECTION_ID frames alone has a PING
        beside them: these are probing frames (RFC 9000 9.1), and a server that got nothing
        else did not follow it to a new port (`quic_paths_test`). Of 300 uploads at 20 %
        loss with one change, 7 stay unfinished and not 13.
  - [x] A QUIC server follows a client that moves on purpose (a new connection ID each
        time, RFC 9000 9.5) as often as it moves: it retires the client's ID of a path
        that it gave up (5.1.2), and the client gives another (`quic_paths_test`). Ten
        moves a second apart, 100 simulated worlds for each case: before, none finished;
        now all do at 0 and 5 % loss, and at 20 % 98 with four IDs and 93 with two.
    - [x] A client with two IDs that turns back to its earlier address within 5 ms, or
          moves on after coming back to a proven one, is followed (`quic_paths_test`). It
          was lost before in the first case and refused in the second.
  - [x] Copies of a client's packets that keep coming from a proven address where nobody
        is any more do not renew that address's validation (`quic_paths_test`). A 1 MB
        download with a copy every 20 ms had not ended after 100 s and drew 9.3 MB there;
        now it takes 6.7 s and 0.57 MB (from another port of the same host 13.4 s and
        1.1 MB, 40 s and 15.9 MB before).
    - [x] One copy per round trip from a new host was dearer since then: 1 MB took 3.24 s
          and not 2.21 at 20 ms, 12.12 s and not 7.82 at 100 ms. The new host's validation
          stayed open between the copies, so a copy drew no PATH_CHALLENGE and its
          allowance went to data that was lost there. Now each draws one, within the
          deadline of the first: 2.21 s and 8.69 s (`quic_paths_test`). With half of the
          packets copied and 30 % loss, 4 of 200 connections of its reader's worlds ended
          with NO_VIABLE_PATH, and 3 of the same 200 before; nothing is planned for that.
    - [x] A client with an empty connection ID that moves with a new ID of the server's is
          followed: the server looked for an unused ID of the client's, which it can never
          have (RFC 9000 5.1.1; `quic_paths_test`).
  - [x] A packet sent to the old host and acknowledged or lost after a move to another
        gives no RTT sample there and changes no window (RFC 9000 9.4; `quic_paths_test`).
        The proven host's window and RTT are kept until another is proven. With this item
        and the two above, `quic::connection` has 14,784 bytes and not 14,544 (linux-gcc).
- [x] 12. [The page](../briefs/linux-baseline.md) that wakes the Linux lead: what to install,
      the one command, its time, where results go. Every row ran on this PC at `1f4bda637`
      (2026-12-31). What item 1 still has open is optimization, after the baseline.

## The showcase's numbers (from phase 12h)

- Under "partial: taken with the lab's fixture NTP server (pool.ntp.org resolved to a chronyd on the host), not --live-ntp":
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

## TechEmpower's benchmarks (the owner, 2026-12-25) (from phase 12h)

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
- Under "These rows as the projects' own entries at TechEmpower have them ("ASP has implemented techempower so you should probably do exactly what they're doing for the best perf comparison", the owner, 2026-12-29)":
  - [x] ASP.NET Core's and Tokio's programs (`aspnet-techempower` and `tokio-techempower`
        of `benchmarks/suite/servers/build.py`) pass `conformance.py --part techempower`
        by all five ways on Linux and on Windows, before PostgreSQL with TechEmpower's
        settings, with a Sync behind each statement of `/queries`. ASP.NET Core's is
        without its entry's multiplexing, with which some requests were never answered
        (the design note).
  - [x] On Windows Tokio's two programs count the processors that they were given, by the
        mask of their process, and not the computer's 32: for their threads, for the
        passwords that the shop checks at once and for TechEmpower's connections. Seen
        with 2 and 3 processors (2026-12-29); no test repeats it. With 32 threads on 2
        processors 4 of 7 starts of the shop computed for half a minute before they
        listened, and with 2 none of 20; what computed there is not known.
  - [x] Each row was run for a second with the load tool's own check of every answer
        (2026-12-29): Tokio's and ASP.NET Core's programs on Linux and on Windows by all
        five ways, `/plaintext` with 16 requests at once, and vtr's shop on Linux by all
        but HTTP/3.
