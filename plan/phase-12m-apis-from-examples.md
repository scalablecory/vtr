# Phase 12m: APIs from their examples

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Added on 2026-12-23 with phase 12l, at the owner's request (quoted in full in
`plan/phase-12l-usage.md`): "for the ones where that isn't the case, we should put them
into a new phase for improving the APIs itself from the perspetive of a shippable highly
concise and understandable example."

Claude's reading: this phase takes each component that 12l graded "informed demo" and
reshapes its API until the example 12l wanted to write is the example it can write. The
example comes first, as a specification, as the collector's source does in 12i. Placement
is milestone M5c, decided by the lead (12l says why).

**Reached when** every component 12l graded "informed demo" has met the rubric of 12l
(regraded shippable, with its guide and examples rewritten to the new API), or has an
open item here that the lead closed with the reason, recorded in its guide's "Where it
stands".

## How each item runs

1. **The target example.** Written in the component's `examples/`, as its author would
   want to write it: 12l's first program and the real-world tasks, with no friction from
   12l's list. It is compiled and run in a test only once the API supports it.
2. **The API change, measured.** Each friction is closed in the library, with the
   project's invariants kept: pay-for-use (`footprint.py diff` on the programs that use
   the component and on one that links it without the changed part), no buffer waits
   (decision 0124), errors by decision 0096, three implementations of an I/O
   abstraction. A change to a public API's shape that other components share (an I/O
   concept, the executor, the error kinds) gets a decision record first.
3. **Callers converted** in the same batch: other components, the platforms, hello-web,
   the collector, the twins. The component's CHANGELOG names each breaking change.
4. **Regraded** by 12l's rubric. The guide and examples are rewritten to the new API, and
   the grade in 12l's index (libraries/USAGE.md) changes.

Work is batched by area, as in 12l. A batch starts once 12l's batch for that area has
graded its components. Batches whose components share an API (the web stack, the network
stack) go together.

## Items

- [ ] Shared: a finished layer over the protocols, and a user for each layer. The owner
      (2026-12-26): "i think the DNS API we have is really nice. while looking at usage
      examples, find opportunities for us to add a compositional layer that takes
      fine-grained protocol work and exposes it with a refined mondern easy to consume API.
      the underlying layers also need to look beautiful, but they may then have a different
      target consumer. it's important for each library to understand its user."
      Claude's reading: what `dns` does (messages without I/O, `dns::resolver` for who brings
      the servers and memory, `system_resolver` and `net::resolver` finished, all called
      alike) is the pattern to find elsewhere. The owner on the first three programs of the
      draft, the network as one object, a web client and a web server (2026-12-26): "this
      looks great."
  - [x] The survey: what a program joins by hand in the guides and examples of the network, security... (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] Of each guide the opening, the sections and the grade were read, and of the
          examples those that set something up: a join that only a later example makes by
          hand may be missing.
  - [ ] A. The network as one object (record, "A. The network"): one source for Linux,
        Windows, a computer without an operating system, and a test. Under it:
        `hal/linux/uring/`, `hal/windows/iocp/`, `libraries/net/netstack/`,
        `libraries/net/net-config/`, `exec::run(machine, launch)` (decision 0252 item 12).
        New: hal/linux/net-linux and hal/windows/net-windows, both with
        vtr/net/system_network.hpp, chosen in `cmake/vtr.cmake` as `x509-system` is.
        The network part of 12i A1's host type is this, and so is the `netstack` item's
        `net::machine<card_type>`: agree with the Linux lead first (`plan/claims.md`).
    - [x] Slice 1: the concept `net::network` (`libraries/net/network/`) with a contract
          test that each network runs; `net::system_network` and `net::run` on Linux
          (`hal/linux/net-linux/`), throwing why there are no sockets.
      - [x] A machine without IPv6 notices nothing (2026-12-27): connections, listeners and
            UDP sockets are IPv4 ones there (`net_linux_without_ipv6_test`: a filter that
            refuses the family, and a namespace with IPv6 switched off).
        - [ ] A kernel built without IPv6 was not at hand: the filter stands for it.
      - [ ] `network` has no guide of its own: `net-linux`'s shows its calls. Who writes a
            network for another system, or a library over the concept, has the headers.
    - [x] Slice 2: the same on Windows, over iocp (hal/windows/net-windows/): (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] `partial`: on Windows `web::client` and `tls::connect` refuse some sites that
            Windows itself trusts, those whose authority it would have to fetch. What
            Windows distrusts is refused, and it is asked for the others. Next after the
            merge, before anything else of 0261, in this order (the lead, 2026-12-26);
            what is known is under the `x509-windows` item.
        - [x] Every certificate of a verified path, the server's too, is looked up in Windows' lists of... (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] The missing authority (the lead, 2026-12-26): (done: plan/done/phase-12m-apis-from-examples.md)
        - [ ] A root that Windows knows only over the network stays refused: asking for it
              would send a request to Microsoft from inside that call.
    - [x] A server that misbehaves on demand in `net::testing` (a list of steps: these
          bytes, a wait, a close, a reset, a byte a second): `net::testing::server`, of E.
      - [ ] It speaks TCP. `dns`' tests want one that answers datagrams: on the made-up
            network UDP reaches this machine alone.
    - [x] Slice 5: net::machine<Card> in net-config: (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] `partial`: a machine with a DHCPv6 server's address alone, moved within ten
            seconds to a network with a router and a silent DHCPv6 server, keeps that
            address until its lease ends. DHCPv6's Confirm gets no answer there (RFC 8415
            18.2.3); the router's prefixes could tell.
      - [ ] The office of `net-config-testing` answers a name question from its nearer
            IPv6 address and not from the one asked at, and its router answers no
            solicitation. `udp6_socket` has no `send_from` as `udp_socket` has.
      - [ ] It has been tried with the simulated card and the e1000e of QEMU alone. The
            other cards with `link_up()` and `link_changed()` (`virtio`, `raspberry-pi`,
            `lan95xx`, `usb`'s ECM) have not run under it.
      - [ ] A machine with a fixed address, or without IPv6.
    - [ ] Slice 5: platform::pc in `platforms/x86_64-uefi/`: clock, interrupts, entropy
          and PCI bus in one object, where each image's `main` makes six parts by hand.
          The Linux lead's files. What it has to hold is `examples/fridge/pc_board.hpp`,
          which goes then (`net::board` is its concept); in `image.cpp` the line
          `static pc_board<e1000::e1000e_chip> pc;` becomes `static platform::pc pc;`,
          and the others stay as they are.
    - [ ] Four things that slice 5 found in `netstack` and works around (the Linux lead's
          files):
      - [ ] The stack takes a packet from the cable whose source is the machine's own
            address, when its Ethernet source is another card's (`stack_input.cpp` and
            `stack_ipv6.cpp` refuse multicast, broadcast and loopback sources; read, not
            tested). RFC 1122 3.2.1.3 rules out only some sources; a program that trusts
            its own address is what suffers. Wanted: dropped and counted, as
            `bad_source` is.
      - [ ] It has no loopback: `net::machine` reaches itself through a neighbor that
            does not exist (`net_config/detail/self_reach.hpp`).
      - [ ] A read whose token was requested before it began gives data that is there;
            `net::network` promises that too only for a cancel that comes later.
      - [ ] A listener on port 0 is not given a free port; `net::machine` looks for one.
    - [x] stack::end_connections() in netstack, for net::machine: (done: plan/done/phase-12m-apis-from-examples.md)
    - [x] stack::look_at_link and stack::ask_routers_again in netstack, for net::machine: (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] Other programs on a real card do not call it: an image that starts before its
            link is up sends its DAD and its solicitations into nothing, and has an IPv6
            address when the router next speaks by itself. The Linux lead's.
    - [ ] The guides' examples take `exec::run(ring, launch)` or the network in place of a
          ring, a clock and an executor of their own.
  - [ ] B. `web::client` (record, "B. A page or an API by its URL"): what 12i's B2 plans
        and the `http` item calls `http::fetch(url)`. Under it:
        `libraries/net/http/include/vtr/http/client.hpp`,
        `libraries/net/dns/include/vtr/dns/connect.hpp`,
        `libraries/security/tls-stream/include/vtr/tls_stream/stream.hpp`,
        `x509::system_anchors()`, `uri`. New: libraries/net/web-client, namespace
        `vtr::web`.
    - [x] Slice 1: get, post and request for http and https, .within, a stop, bodies in pieces and... (done: plan/done/phase-12m-apis-from-examples.md)
    - [x] Its errors: one list of its own, each text saying which step failed and why.
          Decision 0096 has the rule for a call with a token.
    - [x] Kept HTTPS connections, each with its 64 KiB until 90 seconds after its last request, closed by... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] An idle `tls-stream` gives its buffers back, so that a kept connection costs
            its keys and its socket alone.
      - [ ] A machine without a socket for the connect is told `nobody_answers`:
            `dns::connector` does not say why no attempt was made.
    - [ ] HTTP/2 where both sides offer it, once `http2`'s client reads bodies in pieces.
  - [ ] C. `web::serve` (record, "C. A web server in your own program"): what the `web`
        and `web-json` items ask for. Under it:
        `libraries/net/web/include/vtr/web/router.hpp`,
        `libraries/net/http/include/vtr/http/server.hpp`. New: libraries/net/web-server,
        namespace `vtr::web`.
    - [x] Slice 4: plain HTTP, on this machine only unless told, with the owner's limits
          as one option, none set unless told, and an end that answers the open requests
          (`libraries/net/web-server/include/vtr/web/serve.hpp`).
    - [x] Slice 4: web::https{} with HTTP/1.1, with a certificate of its own, and web::kept_in(...), which... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] Without memory for a frame of `tls-stream`'s sender, https ends the program or
            a connection waits for ever: TSM-1, the Linux lead's, with a patch.
      - [ ] `web_server_bench`'s numbers, in a quiet window, for the README.
      - [ ] `kept::value` copies the key in its own frames and does not wipe it: in
            `load_bytes` and `save`, in the results of `load` and `load_or`, and in the
            page of each call. Wiping there alone leaves the results, which `coro` moves.
            Proposed: `load_into(T&)` and `save_from(const T&)`, which work in the
            caller's object, a page that these two wipe, and `web::kept_in(place)`
            asking for them; the other calls stay as they are and cost nothing more. Gate
            `kept` whole after it, and report the lines of the step `users`.
    - [ ] For the Linux lead (`async-io`, `http`, `http2`, `platforms/web-host`): a server
          can stop taking connections for as long as one of its own stays open. After an
          accept without a free descriptor `io::accept_gate` waits for one of the server's
          connections to end, without a timer, when it has any. That is right when its
          connections hold the descriptors. When something else in the process, or another
          process (ENFILE), had taken them and gives them back, nothing of the server's
          ends, and nobody gets in while an events page or a kept connection stays open.
          Seen with a program that opened files up to its limit for a moment beside
          `web::serve`. That server now tells the gate that it has no connections, so it
          tries again after `accept_backoff`
          (`libraries/net/web-server/include/vtr/web/detail/server.hpp`, `active`), at the
          cost of ten failed accepts a second while there is none. All other servers over
          the gate still wait. A fix for all: `wait_for_close` gets a bound, the later of
          `accept_backoff` and, say, a second.
    - [ ] Every nested `co_await` in the tree: Clang places the frame of an awaited callee
          in its caller's, once per call site, side by side though only one runs at a
          time. Seen first in `http` (the Linux lead's), whose idle connection takes 12.0
          KiB with Clang and 6.4 KiB with GCC. Its locals are not the cause.
          `connection::run` is 5,712 bytes, 136 of them its own: `one_request` 4,344,
          `send_error` 648 and `finish` 584. `send_error` is in it three times and `send`,
          536 bytes, five times. GCC's `run` is 216 bytes. To see it:
          `tools/frames/frames.py list build/linux-clang/vtr/web-server/porch_lamp 'connection.*run' --nested`,
          with `libraries/net/web-server/examples/porch_lamp.cpp` as the program. A fix to
          check: one call site for the answers that refuse, or frames of the rare callees
          that are taken when they run.
    - [ ] HTTP/2, HTTP/3 and the certificate that follows the addresses, out of
          `platforms/web-host/`, with 12i's A1. The Linux lead's files.
  - [ ] D. `tls::connect` (record, "D. A secure stream from a name"). Under it:
        `tls-stream`, `dns::connector`, `x509::system_anchors()`. New:
        libraries/security/tls-connect, namespace `vtr::tls`.
    - [x] Slice 1: the stream as one object that owns transport, buffers and state;
          `tls::connect` and `tls::over(net, stream, name)`, `finish()`, and the mail
          example (`libraries/security/tls-connect/examples/mail_hello.cpp`).
    - [x] Trusting one exact certificate: `connect_options::exactly`, compared byte for
          byte in place of the chain, with its dates and its key still checked, and
          `web::client`'s option of the same name.
      - [ ] Whoever does not use it pays for it: 40 bytes in each client and 32 in each
            secure connection, for the fingerprint. Accepted for now: a connection has
            59,072 bytes, and the option is one that a program sets when it runs.
  - [ ] E. A test network with web servers in it (record, "E. The test network with
        servers in it").
    - [x] Slice 3: net::testing::made_up_network is a net::network that a test makes up, with names, a... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] A program that waits for what never comes ends the whole test program, and the
            tests after it do not run. An exception needs a way to destroy tasks that
            wait: `exec::executor` keeps no list of the frames that it spawned, and
            `exec::task_scope` and `sync`'s lists panic when they go with a waiter.
      - [ ] First numbers of `network_testing_bench`, on a quiet machine.
    - [x] Slice 3: its web server and the bad days of one (`web::testing::server`): an
          expired certificate, silence in the middle of an answer, a connection that is
          cut.
      - [ ] A server over TLS that plays steps and is no web server:
            `libraries/security/tls-connect/examples/lamp_app_test.cpp` keeps its own.
  - [ ] F. The time by name (record, "F. The right time, by name"): what the `ntp` item
        asks for as `client.query(name)` and `disciplined_clock`, and 12i's A1 as one NTP
        part for both native hosts. Under it:
        `libraries/net/ntp/include/vtr/ntp/full_client.hpp`,
        `libraries/net/ntp/include/vtr/ntp/pool.hpp`, `dns::named_pool`, and the join in
        `platforms/web-host/common/include/vtr/web_host/ntp_service.hpp`. New:
        libraries/net/ntp-keeper, namespace `vtr::ntp`. `ntp` is the Linux lead's.
    - [x] Slice 6: ntp::ask(net, name), once, in libraries/net/ntp-keeper/: (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] An image that asks on QEMU: it is compiled for the no-OS presets, and run on
            simulated cables (`door_diary_runs`).
      - [ ] `ntp::client::sample` lacks the server's root delay and dispersion, so no
            caller can say how good it is; with both, `ask` could stand on `query`. `ntp`
            is the Linux lead's.
      - [x] On a Linux without IPv6 `ask` reaches a server on IPv4, and says at once when
            it has IPv6 alone (`only_ipv6`; `net_linux_without_ipv6_test`).
        - [ ] On a Windows with IPv6 disabled such a server ends in `no_way` after
              `within`, as read in the code: `net-windows` does not say that the machine
              has no IPv6.
      - [x] ask tells why no question left this machine: (done: plan/done/phase-12m-apis-from-examples.md)
        - [ ] Windows' own firewall is not tried: which error it gives a program that it
              does not let out is read in the documentation alone (`WSAEACCES`).
    - [ ] Slice 6: `ntp::time_keeper`, after 12i's A2 has moved the clock to `ntp`; then
          HTTPS on a board, with it as the client's clock.
  - [ ] G. A name and the neighbors on Linux and Windows (record, "G. A name and the
        neighbors, on Linux and Windows too"): `net::machine_name` and
        `net::service_browser` over any `net::network`. Under it:
        `libraries/net/net-config/include/vtr/net_config/machine_name.hpp`, `iphelper`,
        the watch on Linux's interfaces in
        `platforms/web-host/linux/include/vtr/web_host/host_mdns.hpp`. The PC's, but for
        the last.
    - [x] Slice 7: Linux, on a port shared with the system's own responder (net_linux_links_netns, and a... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] Beside systemd-resolved it is not tested.
      - [x] A program with the computer's own name does not have the computer renamed when both start within... (done: plan/done/phase-12m-apis-from-examples.md)
        - [ ] While the program takes the name, from seven seconds after its start, a
              responder that starts just then still renames the computer (11 of 36 runs
              from 6.8 to 9.2 s; by `tools/netns/sweep.py` 13 of 55 from 8.4 to 10.4 s, none
              of 25 later). RFC 6762 leaves no way that was found: 6.2 demands every
              address, 8.2 the records in the probe, 8.3 the second announcement. An idea,
              not tried: a program on a machine that was itself started a moment ago
              waits longer, past the time in which its services start.
        - [ ] Avahi with a `host-name` of its own in its configuration is not known to be
              the computer's responder for that name.
        - [ ] What Windows' own responder does in the same second is not tried.
      - [ ] The name that `wait_for_name` and `name()` give lies in the link's frame, and
            is gone when the link is: a program that prints it later reads freed memory
            (found by a reader of the guide, seen on linux-asan). A copy, as `now().name`
            is, would end it.
    - [x] Slice 7: Windows, on loopback alone (net_windows_links_test). (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] Not looked at there: whether Windows' own responder answered too, a conflict,
            and two links at once. A second trial needs the owner's yes, since it sends to
            the home network.
    - [x] web::found_as{"lamp"}: (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] Two servers that ask for one name can swap it over a restart, and browsers
            then warn: `net::machine_name` does not keep a name on disk (RFC 6762 9).
    - [x] net::service_browser over any network, and net::find_services, which asks once: (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] EPZ-01: a neighbor that has a link-local IPv6 address alone is found, and
            `net.connect` does not reach it, as `io::ipv6_endpoint` does not say on which
            link an address is good (`plan/reviews/2026-12-27-ipv6-endpoint-zone.md`). The
            Linux lead's.
      - [ ] On a `net::machine` it asks over IPv4 alone: the native stack is not in the
            group of IPv6.
      - [ ] Two machines with one host name that offer one service name, each on a link of
            its own, are given as one, with one address.
      - [x] What a search costs an image: (done: plan/done/phase-12m-apis-from-examples.md)
        - [ ] What is left is the work itself, or not the browser's: IGMP some 5 KB,
              `net-config`'s port of the native stack 4 KB, `when_all` 3 KB. A second
              shape of the list, for one link and one family, is not built.
      - [ ] A printer that speaks four ways over both families costs 6,152 bytes, one of
            one type over IPv4 1,841, for the texts and for a list over all links beside
            the tables. What less would do is not looked for.
      - [ ] On a `net::machine` a message over 2,048 bytes is not read (RFC 6762 17 allows
            9,000 with the headers). No printer that needs more was met.
      - [ ] A service that switches between two hosts all the time has both asked for
            their addresses more often than RFC 6762 5.2 allows: 33 and 32 A questions in
            10 s. And a link-local address that comes while the host's other addresses are
            denied shortens one pause. Both are older than the reading of the NSEC.
      - [ ] A host that has many services and many addresses costs their product when it
            changes them: one that offers 4,000 services was not looked at further.
    - [ ] `partial`, RFC 6762: 5.5 and the QU bit of 8.1 on a system whose responder has
          the port too; 9, step 3 ("recommended"): a name found after a conflict is kept
          for the run and not on disk; 15.4 ("encourages"): it is not the one
          implementation of the computer.
    - [x] A neighbor that has IPv6 alone is found, by `find` too, whose address says its
          link when it is good there alone (`neighbors_services_test`).
    - [x] A computer that wakes from sleep, its links unchanged, asks again whether its name is taken... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] Seen with made-up clocks alone: no computer was put to sleep for it. Whether
            Windows' two clocks differ after its "modern standby" is not known.
    - [x] `neighbors` has its guide (`libraries/net/neighbors/USAGE.md`): the printers
          that are there, a page of what was found, what comes and goes, and a name.
  - [ ] The first paragraphs of some guides, or their first programs, are for somebody
        other than their reader, or for two (record, "The libraries that were read"):
        `dns`, `netstack`, `http`, `http2` and `http3`, `quic`, `web` and `web-json`,
        `ntp`, `tls-stream`, `uring` and `iocp`, `fat` and `exfat`, `usb`, `virtio`. Each
        says whom it is for and where the others go, as soon as there is such a place.
  - [ ] The rubric of 12l (`plan/phase-12l-usage.md`) judges a component by its own user,
        by the record's items 12 to 14: naming an expert excuses a program's length and
        nothing else, and no grade changes by it alone.
    - [ ] The `usage-guide` skill and `.claude/rules/readme.md` say the same.
- [ ] `net-linux` ([guide](../hal/linux/net-linux/USAGE.md)): new with decision 0261.
      Target example: examples/net_linux_first.cpp, which sends its line in one call.
      - `std::ranges::copy(std::as_bytes(std::span(coming)), words.append(coming.size()).begin());`
        breaks 1: wanted `io::write_text(*visitor, "somebody comes\n")`, of the `async-io`
        item.
      - Holds 2: each reason for no sockets, no name and no answer has a text of its own.
      - Holds 3: the program's functions take any network and any resolver.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `web-client` ([guide](../libraries/net/web-client/USAGE.md)): new with
      decision 0261. Target example: examples/fetch.cpp, over a connection that is kept.
      - "On Windows some https sites that Windows itself trusts are refused" breaks 4:
        wanted that Windows is asked for the authority that is missing (slice 2 above).
      - [x] The connection of an answer without a body is kept: the wire counts where
        heads end (`head_ends` in `detail/wire.hpp`), as `http::client` does not tell that
        bytes came behind one.
      - [x] An answer that comes while a large body goes out is read, and a no ends the
        sending (`send_and_listen` in `detail/exchange.hpp`).
      - [x] `web.post(address, web::file(name))`, or any source of pieces.
      - [ ] Both workarounds in `detail/` go when `http::client` has what
        `plan/briefs/windows-pc-notes.md` proposes ("Known gaps").
      - [ ] A POST that may be repeated (it carries a number of its own, an
        `Idempotency-Key`) has no way to say so. With one, `{.may_repeat = true}`, it would
        go over any kept connection and be asked again as a GET is. Without it a POST goes
        over a kept connection within a second only: on the made-up network, 20 ms there
        and back, one sent in the 20 ms around the server's own limit is lost, and never
        one outside them; a program with a fixed period of 5, 60 or 75 s meets such a limit
        each time, as servers have just these.
      - [ ] `web::testing::server` answers a path with the same each time: a test of a
        program that asks until a job is done wants `answers(path, {"running", "done"})`.
      - [ ] A `web::file` blocks the loop while the disk gives a piece: the tree has no
        file that is read beside the loop, by io_uring and IOCP.
      - "HTTP/2, proxies, cookies, compressed answers," breaks 4: wanted a `text()` that
        unpacks an answer from a service that compresses whether asked or not.
      - Holds 1: a page is one call with its address, and a client is one line.
      - Holds 2: each failure is thrown with a text that says which step failed.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `web-server` ([guide](../libraries/net/web-server/USAGE.md)): new with
      decision 0261. Target example: examples/porch_lamp_https.cpp, for strangers too.
      - "HTTP/2 and HTTP/3; TLS 1.2; a certificate from an authority." breaks 4: wanted
        `web::https{.credentials = web::from_files("site.pem", "site.key")}`.
      - "Without memory for a frame of its sender the program ends," breaks 2: wanted that
        the connection is closed, as over http (TSM-1).
      - "Several threads: a second server on the same port, in a thread of its own."
        breaks 4: wanted `web::threads{4}`. Decision 0285 item 9 (proposed) designs it
        otherwise, as a function beside `net::run` that starts the program once on each
        core: phase 12r, batch 7.
      - What its author would miss first for a device at home, in this order (2026-12-26):
        a name in place of an address (0261's G, joined to `serve` in one line); a
        password, since `from_everywhere` lets everybody on the network in; a short way to
        trust the device's own certificate, its fingerprint shown where it can be
        compared; TSM-1; then page text and live updates with less code. This is an
        agent's list. A limit on connections by default is not on it: "If nobody
        configures a limit, the expectation is the app will crash from OOMing" (the owner,
        2026-12-22).
      - [x] `/` leads to the first page of a table that has nothing there, the server's
        lines have that page's address, and a taken port is told by its number (decision
        0266, items 15 to 17; `web_server_front_page_test`, `web_server_test`).
      - [x] web::password lets in only who has the password that the server made, asked for by a page of the... (done: plan/done/phase-12m-apis-from-examples.md)
        - [ ] Copies of the password and of the cookie stay in `http`'s receive buffer,
          its arena and its response, and in the system's console buffer: nobody wipes
          them (`http`, the Linux lead's).
        - [ ] With a password a connection's frame has 13,448 bytes with Clang, against
          7,520 over https alone. Two changes in `http` bring it to 7,712 (decision 0266,
          item 19): `stream_request` stays out of the connection's frame, and `mixed`
          takes a handler that is not awaited; then `guarded_handler`'s call returns
          nothing for a table of plain functions.
      - [x] With `web::found_as` a server for everybody refuses the names of websites that
        only point to it, 421 (decision 0261; `web_server_name_test`).
      - [ ] The longest silent connection gives way to a newcomer when the places of
        `web::limits{.connections = ...}` are taken. Today one client can hold them all,
        for 30 s and again.
      - [ ] `web::serve` refuses to compile when only `web::events` handlers take an
        object of the program's ("no handler takes this object"): `web::binds_state` does
        not look at a stream's function (`web`, the Linux lead's).
      - Holds 1: a server is one call, with the program's own objects.
      - Holds 3: port, reach, limits, times, https and the key's place are options.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `ntp-keeper` ([guide](../libraries/net/ntp-keeper/USAGE.md)): new with decision
      0261: the time kept by itself, from several servers by their names. Target example:
      examples/door_log.cpp (new): the record's F, a door's logger that knows when it does
      not know the time.
      - "A clock that is kept right while the program runs, from several servers" breaks
        4: wanted `ntp::time_keeper time(net, {.servers = {...}})` (slice 6 above).
      - "NTS (RFC 8915): an answer that proves who gave it" breaks 4: wanted
        `ntp::ask(net, name, {.proven = true})`, after phase 13's NTS.
      - Holds 1: a question is one call with the server's name.
      - Holds 2: each failure is thrown with a text that says which step failed, and an
        offset says its direction.
      - Holds 3: the count of questions, the time limit, the port and a resolver of one's
        own are options; a machine without an operating system takes the same line.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `dns-over-tls` ([guide](../libraries/net/dns-over-tls/USAGE.md)): new with decision
      0284. Target example: examples/clinic.cpp, as it is.
      - "Session resumption: each connection has a whole handshake" breaks 4: wanted the
        ticket of the last connection, kept by `over_tls`, once `tls-connect` gives it out.
      - Holds 1: private names are one line, with what an operator publishes.
      - Holds 2: each reason why no server can be asked has a text of its own, which
        `main` prints whatever was connecting.
      - Holds 3: a server's own certificate, authorities, clock and port are options;
        another stream takes `kept_connections` or `question_stream`.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `tls-connect` ([guide](../libraries/security/tls-connect/USAGE.md)): new with
      decision 0261. Target example: examples/mail_hello.cpp, as the record's D has it.
      - `out.set_region(0, static_cast<std::uint32_t>(bye.size()));` breaks 1: wanted
        `io::write_text(mail, "a1 LOGOUT\r\n")`, of the `async-io` item.
      - `while (const auto line = lines.next(rest)) {` breaks 1: wanted
        `io::read_line(mail)`, of the same item.
      - Holds 2: each reason to refuse a server has a text and a kind of its own.
      - Holds 3: time limit, authorities, clock and protocols are options with defaults,
        and the resolver is one argument.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] One item per component 12l grades "informed demo", added by 12l's batch, holding
      its friction list (each friction the example line that shows it and the rubric
      point it breaks) and the target example's path.
- [ ] Shared: the errors of a small library say what happened. Several components give an
      `enum class error` and no text, so each program writes the same `switch`. Components
      whose guides show it cite this item instead of asking for it alone: `wav`
      ([guide](../libraries/media/wav/USAGE.md)), `audio-sample`
      ([guide](../libraries/media/audio-sample/USAGE.md)), `serial-bus`'s
      `device_error`, by way of `ti` ([guide](../hal/ti/USAGE.md)), the buses of batch 10:
      `serial-bus`, `i2c`, `spi`, `i2s`, `gpio`, `pwm` and `adc`, and `virtio`
      ([guide](../hal/virtio/USAGE.md)). `uefi`'s three `describe`s differ in what they
      return. Wanted:
      `describe(error)` beside each `enum class error`, the function that a decision 0096
      domain has already (`.claude/rules/errors.md`, "Throwing"), linked only when it is
      called.
      - The form, the same everywhere:
        `[[nodiscard]] constexpr const char* describe(error why) noexcept`, directly below
        its enumeration, in the same header and namespace, so that `describe(x.error())` is
        found by its argument. It returns a static text that ends in 0, never a null
        pointer: `printf` and an `error_domain` take it as it is, so when 13j's E9 makes the
        errors throw, the domain calls the same function. A `switch` with a case for each
        value and no `default`, so that a new value without a text is a compiler warning
        (an error here), and "unknown error" after it. A value that means that nothing went
        wrong ("none", "ok") has the text "no error".
      - The words: for the person who runs the program. What happened, then, if it is
        known, what to look at: "nobody answers at this address: check the wiring and the
        address pins". A cause that is not certain is asked or offered, not stated. One line
        without a full stop, no component's name in front (the caller knows whom it asked),
        no name of a register or of a value of the enumeration.
      - The cost: nothing until it is called. In an object file that includes the header and
        handles the error without the call there is neither the function nor a text
        (clang 20 and GCC 14, `-O0`, `-Og` and `-O2`).
      - The test, in the component's own: each value has a text of its own, and a value
        outside the enumeration gives "unknown error".
      - [x] wav, audio-sample, serial-bus, i2c, spi, i2s, gpio, pwm, adc, acpi, regs, machine, nmea and... (done: plan/done/phase-12m-apis-from-examples.md)
      - [x] The `init` errors of `e1000`, `nvme`, `virtio`, `xhci`, `dwc2`, `sdhci` and
            `cadence` have it, and their guides' own `why()` functions are gone.
      - [x] The libraries of `libraries/media/` and `libraries/time/`, and `bcm2835`,
        `rp2350`, `arm` and `rp1` have it too. `clocksim`'s `converter_fault` has none: it
        is a setting of the simulation, not an error.
      - [ ] The other libraries with an error enumeration and no text have none yet:
        `git grep "enum class .*error"` finds them. Each belongs to the work on its guide.
- [ ] Shared: register models where a user can include them. A model in a driver's
      `tests/` cannot be included by a program outside the repository, so nobody can test
      a program without the part. It is so for `virtio`
      ([guide](../hal/virtio/USAGE.md)), whose models are of devices.
      Done for `phy`: `<vtr/phy/testing/sim_mdio.hpp>`.
      Recommended: move each model to include/vtr/NAME/testing/ as it is. It is the tree's
      rule for a model that a second component uses (`.claude/rules/drivers.md`).
      - [x] The models of `ti`, `sciosense`, `skyworks`, `bcm2835` and `rp2350` are in their
        `testing/`. The GPSDO HAT's twin takes `ti`'s and `sciosense`'s from there.
      - [x] The models of `e1000`, `nvme`, `xhci`, `dwc2`, `sdhci`, `cadence` and `lan95xx`
            are there too.
      - [ ] `hal/rp2350/tests/dma_model.hpp` stays, as one include of the moved model:
        `.claude/rules/drivers.md` names that path as its example. Its sentence should name
        `hal/rp1/include/vtr/rp1/testing/rp1_model.hpp`, and the file goes in that commit.
      - [ ] The five components' models keep public members of one letter (`s`, a block's
        registers), which `tools/lint/ratchet.json` holds: their tests and examples use them.
      - The form: include/vtr/NAME/testing/PART_model.hpp (a simulated device keeps its
        name, sim_NAME.hpp), namespace `vtr::NAME::testing`, "Not for images." in its header
        comment, a line under the README's "Files". No header of the driver includes one.
        First the pure move in a commit of its own, then the rest.
- [ ] Shared: one call for the end of a program that prints, `vtr::end_of_output` in
      `<vtr/core/output.hpp>` (2026-12-26, from 12l's examples; the PC's lead chose form A
      below: what `main` returns stands in `main`).
      - [x] The call, hosted only: in an image it does not exist. `core`'s own guide has
            it in its first program.
      - [x] The 39 examples of the PC's components that asked `fflush` or `ferror` by hand
            end with it, and their guides show it.
      - [x] fat_card, partition_file, whos_there, knock, dns_first, fetch, trains, x509_crypto_server and... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] Not moved over, as others work there, though each returns 0 when its output is
            lost: the Linux lead's `http_fetch` and `quic_hq`, and `theme_lanes`, which
            prints a picture.
      - [x] Which examples need it (the PC's lead, 2026-12-26): (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] A program without an end is not helped: `nmea_where` on a live receiver goes
            on for days after the disk is full. It has to ask in its loop.

      The user is somebody who writes a command-line program and types `> sum.txt` behind
      it. When the disk is full, `printf` and `main`'s `return 0` both say that all went
      well. The examples had lines like these:

      ```cpp
      if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
        return std::perror("the sum cannot be written"), 1;
      return good ? 0 : 1;
      ```

      That was also not quite right. When a flush in the middle of the program has failed,
      the one at the end returns 0; and with an unbuffered output it always does. Only
      `std::ferror(stdout)` still knows. A person should not have to know that.
      - **A, taken: what `main` returns.** One line in place of three, in the same
        place, and it says what it does:

        ```cpp
        return vtr::end_of_output(good ? 0 : 1);        // charconv_first
        return vtr::end_of_output();                    // nmea_where, which returned nothing
        return vtr::end_of_output(same ? 0 : 1, 2);     // crypto_first: 1 is "not the same",
                                                        // so lost output has to be 2
        ```

        It flushes, asks `ferror` too, writes "the output cannot be written: No space left
        on device" to stderr, or "some of the output could not be written" when the reason
        is no longer known, and returns the second number (1 unless given) in place of
        the first. It does nothing for a `return 0` further up, nor for `std::exit`.
      - **B: a guard, `main`'s first line.** `vtr::fail_on_lost_output();`, or with `(2)`.
        Every way out is covered, `std::exit` too, and nobody can forget one. But it works
        from `std::atexit`: the status that `main` returns is no longer the program's,
        which a reader of `main` does not see; a handler cannot change the status but with
        `_Exit`, so what would run after it does not run. For a program with many ways to
        succeed.
      - **C: nothing in `main`;** including the header is enough, by a static object. The
        shortest guide, and the wrong one: an include with an effect, a global initializer
        that strict pay-for-use forbids, no way to say `crypto_first`'s 2 (it gave 1), and
        it is gone without a word when somebody tidies the include away.
      - Tried: the three examples in all three forms, with GCC and Clang into `/dev/full`,
        and on Windows with a standard output that cannot be written (`charconv_first` and
        `crypto_first`; `nmea_where` is not built there). Each returned 0 when all was
        well and failed with the reason when not. Windows says "Bad file descriptor" in
        that trial; a disk that is really full was not tried there. `crypto_first` for
        Windows grew by 28 KB, `charconv_first` by 0.5 to 1.
      - What others do. Python flushes at its end, reports the error and exits with 120
        (B, in the runtime); perl does the same with 1; `echo`, `awk` and `sort` fail with
        a message, GNU's by `atexit(close_stdout)` (B). These were run. Known but not run
        here: Rust's `println!` panics at the failed write, and Go's `fmt.Println` returns
        an error that hardly anybody reads, so a Go program is silent as in C.
      - A program that a person copies needs the header with it, as it needs the other
        `vtr` headers that it includes. `acpi` and `devicetree` stand without `core`, so
        their examples link a second library for this line, and their guides say so.
      - A header with an inline function and no source, though the lead's brief had one:
        `core` is header-only, and a source would make it an archive that every component
        links. No other header includes it.

Each batch of 12l appends its components' items under its own heading below.

### Batch 1, core

*3 done: [in full](done/phase-12m-apis-from-examples.md).*

- [ ] `coro` ([guide](../libraries/core/coro/USAGE.md)): a started task that its owner can
      give up. For: a program that has an event loop, whose answers come as callbacks.
      Target example: examples/coro_errors.cpp. The earlier target is what the guide's own
      programs do now: `coro_example.cpp`, `coro_memory.cpp` and this one.
      - `page.handle().resume();` breaks 1: the start of a task that stays in its variable
        is spelled with a raw handle.
      - Holds 2: a refused frame is thrown, whether the task's or the start's, and what a
        task throws goes to the one handler.
      - Holds 3: any allocator takes the place of `fixed_frames` with no other change.
      - Holds 4: a callback takes no allocation, and all frames may lie in memory of the
        program's own.
      - Holds 5: since `coro-gheap` (2026-12-24) a class that is no allocator is a compile
        error where it is named, so no example checks that itself.
  - [x] The memory of the frames is named once, in the class whose members the coroutines are, and... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] A started task that its owner can give up, without a new function (2026-12-26): (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] A `task` that empties its variable before it destroys the frame, on assignment
          and at its end, costs `hello_web` 1300 bytes of symbols on kvm-x86_64 (485 of
          them the assignment's) and 328 on qemu-aarch64 (288).
    - [ ] A callback's awaiter that is kept in a variable and awaited with an explicit
          `co_await std::move(named)` still compiles, and its coroutine can go on while it
          is being destroyed. Awaited by its name it does not compile.
    - [ ] The address sanitizer sees a freed frame until its memory is taken again. It
          does not see one whose address a new frame has got, nor a frame from another
          allocator than `default_pool`. Freed blocks held back for a while under it would
          show the first; the price is the tests that count blocks.
  - [x] A task that is destroyed while it waits for one made elsewhere takes that one with
        it: `co_await` takes the task by value (`coro_lifetime_test`).
    - [ ] A `task_awaiter`, `when_all`, `when_any` or `with_scope` that is kept outside of
          the frame that waits, and awaited there, still goes on when that frame is
          destroyed. The last three cannot be taken by value, since their tasks hold their
          address; `task_awaiter` could, but has to be an awaiter itself, as the I/O
          concepts ask. `detached.hpp` says so. No caller in the tree does it.
  - [ ] Awaiters that do not let go when the frame that waits is destroyed: the operation
        ends later and resumes a freed frame. None bites while a program lets its tasks
        run to their end; each does once a task is given up during that wait. Found by
        reading:
    - [x] usb, lan95xx and sd panic by name when a coroutine is destroyed during its transfer or request... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] `io::packet_device`'s contract lets a receive be abandoned, with the buffer
            kept until the device is done with it. `ecm_device` and `lan95xx::device`
            panic there, and their READMEs say so. Sized by reading on 2026-12-26, not
            built: the transfer, its halt clear and its cancel link move from the frame
            into the device, about 35 lines more and 70 touched in each driver, before
            tests. Each device grows by about 400 bytes, and each frame that receives
            shrinks by as much. A second receive at a time would be refused, as in the
            other drivers; now it is queued. A frame that the cancel no longer stops is
            best dropped: kept, its buffer could outlive its pool.
            Why it is not built (2026-12-26): no program would use it. netstack's receive
            loop and every demo end their receive with a cancel token, which both drivers
            obey, and a program that abandons one is told by name. It becomes worth its
            bytes with the first program that gives up a task that receives from one of
            these devices.
    - [ ] `tls-stream`: a read lends the state's receive buffer to the transport, and
          `~stream_state` asserts that no write runs, but not that no read does. It takes
          a state destroyed while a read waits.
    - [ ] The examples' own: `sim_bell` in `examples/multicore-http/sim.cpp` and
          `examples/multiqueue-http/sim.cpp`, and `later` in `throw_trace_awaited.cpp`,
          which a reader may copy.
  - [x] `co_await vtr::callback<int>([&](auto done) { ... })` waits for anything that calls
        back, takes a failure through `done.fail`, and drops a late or second call
        (decision 0252 item 14).
    - [ ] A wait through `callback` makes a frame larger than a hand-written awaiter does:
          `one_question` of `coro_cost` has 168 bytes against 112 (GCC, debug) and 80
          (Clang, optimized).
  - [x] `vtr::start(task, handler)` starts a task that nobody waits for, with the frame
        around it from memory that the program names, and one way to hear of a refusal
        (decision 0252 item 13).
  - [x] `vtr::fixed_frames<3, 512>`: frames in memory of a fixed size (decision 0252 item
        15).
  - [x] `const auto [cents, pieces] = co_await vtr::when_all(price(loop), stock(loop));`: the
        results of the tasks, and `when_all(std::allocator_arg, frames, ...)` for memory of
        the program's own (decision 0252 items 5 and 7).
  - [x] `running.destroy()` works in a `when_all` as well: the children that have not ended
        are destroyed with it (decision 0252 item 23).
  - [x] `vtr::coro` alone is enough to link: the page source comes with `vtr::allocators`
        in a hosted build (decision 0113 item 5; `tests/consumer/`).
- [ ] `gheap` ([guide](../libraries/core/gheap/USAGE.md)): what it has from the system is
      one number, a heap over one's own memory is one line, and Windows has a ready heap
      (decision 0256 items 24 to 26). What is left is the memory that a few small blocks
      keep.
      Target example: examples/gheap_cache.cpp.
      - "Small blocks that stay cost more" breaks 4: wanted a bound that sees the bytes in
        use and a `give_back()` that returns the 4 KiB pages on which nothing is left. The
        question for its design (batch 13a, 2026-12-24): what should bound the memory kept
        when a few small blocks stay? One in a hundred of 200,000 blocks of 100 to 1,999
        bytes stays (examples/gheap_linux_frugal.cpp of `gheap-linux`): 1.9 MiB of blocks
        keep 198 of 228 MiB, and 103 after `give_back()`; glibc keeps 12 to 15 after
        `malloc_trim(0)`. Decision 0205's item 10 holds as written, because it counts
        pages and not bytes. The blocks that stay lie on 1,534 pages of 64 KiB (95 MiB),
        each of which is in use, and that allows as many free ones again. Items 11 and 19
        say how pages go back and at what cost a call, and do not see inside a page. Two
        parts, each to be measured first: count the bytes in use in the bound, which would
        keep some 111 MiB here and return pages sooner in a load that swings; and let
        `give_back()` return the 4 KiB pages inside a page on which every block is free (the
        blocks that stay touch 2,243 of them, 9 MiB), whose free list then has to be
        rebuilt, since it lies in the free blocks.
      - Holds 1: allocating, freeing and giving back are one call each, with no object to
        make or pass, and the ready heaps need no setting up.
      - Holds 2: a container without memory throws `std::bad_alloc`, and `footprint()` is
        what the heap has now.
      - Holds 3: any pages and any source of entropy make a heap in one line.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] The game server's table in `gheap-linux`' README and guide (389 and 39 MiB resident)
        is from before its vectors reserved their room: take it again on a quiet machine.
  - [ ] `gheap::pages_in` belongs in `allocators`, beside `span_provider`, which joins
        nothing that comes back though its name does not say so; and a canary in its test
        kills the mutation that survives by a weak reason. (Self-review of 0256.)
- [ ] `gheap-windows` ([guide](../hal/windows/gheap-windows/USAGE.md)): the ready heap for
      a Windows process, new with decision 0256.
      Target example: examples/gheap_windows_burst.cpp.
      - "Large pages of 2 MiB" breaks 4: wanted large pages, where the account may have
        them; with `allocators-windows`' item.
      - Holds 1: the heap has a name and needs no setting up.
      - Holds 2: a refusal is a null pointer or `std::bad_alloc` when it is asked for, and
        `footprint()` is what the heap has in memory.
      - Holds 3: other `store_options` go in a type derived from `windows_heap_system`.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] Its benchmark beside `malloc` (`gheap_windows_bench`) waits for a quiet machine; the
        README has a first look on a machine at work.
- [x] core (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `crypto` (`bytes.hpp`), `hyperv` (`storvsc_message.cpp`), `netstack`
        (`steering.hpp`) and `devicetree` each have a `load_be64` of their own, which
        `core`'s can replace.
- [x] allocators (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `coro`'s `testing/counting_frames.hpp` and `simulation`'s `faulty_allocator` count
        and refuse as `testing::counting<>` does; one of them could serve all three.
- [x] buffer (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] No library, driver or application uses `share`, `chain` or `line_reader`
        (`git grep`, 2026-12-25; `io_vector` had no user either and is gone): only
        `lease.hpp` is included outside `buffer`. Use them where a body is sent to many, a
        head arrives in pieces or a peer sends lines, or remove them. hello-web's log page
        is no such place (decision 0256 item 34). Looked for again (2026-12-28) in
        `libraries/` and `hal/` without `http`, `http2`, `web`, `quic`, `tls*`, `netstack`
        and `async-io`: no place becomes simpler. What reads lines there gets one
        character at a time and keeps time between them (`serial-port`), checks a frame
        with a checksum (`nmea`, and `hatproto` over it), or has the whole text (`dns`'s
        `hosts` and `resolv.conf`, `topology-linux`, `log-linux`). No component there
        counts owners of a buffer, and none keeps a list of leases to read as one text.
        What is left are the components not looked at.
- [ ] `sync` ([guide](../libraries/core/sync/USAGE.md)): a task can await what another
      thread sends. Target example: examples/sync_levels.cpp: the sound thread's levels
      awaited by a task. For: a program of tasks on the executor, and with the rings for
      any two threads.
      - Holds 1: a thread that takes from a ring sleeps in one call, `levels.wait(bell)`.
      - Holds 2: a value that could not be sent is still the caller's, with `send` as with
        `try_send`.
      - "an awaitable cross-core channel is not provided" breaks 4: wanted a `channel`
        between two executors.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/rings_test.cpp`.
  - [x] A primitive may be destroyed after it woke a task and before that task runs (found by a reader... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] sync::mailbox<T, N>: (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] A task awaits room in another loop's box: `sender::send` blocks its thread, and
        with it that thread's whole loop, so between two executors the sending side has
        `try_send` alone. Room is made on the other core, so the sender's own machine
        would need a doorbell in the box (decision 0283, "Consequences").
  - [ ] A mailbox between two cores of an image, where there are no threads: `mailbox.hpp`
        is an `#error` there that names the rings.
  - [x] The mailbox's and the workers' numbers on a quiet machine (2026-12-28, sync_bench, load 0.99 to... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] `const auto turn = co_await site.take(stop);` gives its unit back by itself, and
        `mutex::lock(stop)` can be called off; a time limit goes around either (decision
        0252 item 16).
  - [x] `co_await m.lock();` without a name, which unlocks in the same statement, is a
        warning with GCC as with Clang, and so is a dropped `take` or `send` (item 19 of
        the decision; `sync_dropped_1` to `_3`).
  - [x] `channel::try_send` answers `sent`, `full` or `closed`, and leaves the value with
        the caller unless it was sent (item 20 of the decision).
- [ ] `log` ([guide](../libraries/core/log/USAGE.md)): set up in one line, nothing lost at
      the end, a value read by its name and type. Target example: examples/log_target.cpp
      (new): the greenhouse with a logger that writes its last lines itself, and a
      gardener who asks for `"degrees"` as a `double`.
      - `log::logger<log::config, log::sinks<console>> night(time::clock_ref(clock),`
        breaks 1: wanted `log::logger night(clock, console(screen{}));`.
      - `night.drain_some(64); // write what has been logged` breaks 3: wanted that the
        logger writes what is left when it ends.
      - `if (field.name == "degrees" && field.value.real < coldest_)` breaks 3: wanted
        `event.get<double>("degrees")`, an `optional`.
      - `events.template debug<heating, "{degrees} degrees">(degrees);` breaks 1: wanted a
        logger whose type does not name its sinks, and no `template`.
      - "Changing the level or categories at run time" breaks 2: wanted a level per
        category that can change, for those who choose it.
      - Holds 4: a console, a UART, a display, a recording and one's own sink are all here,
        and what a remote one needs (`send`) is.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] A logger with a sending sink cannot be flushed (found by a reader, 2026-12-24):
        `drain_some` does not compile with one ("no matching function"), and `log::drain`
        returns when it is stopped with events still in the rings. The program: a sink
        with `task<void> send(const log::record&, io::cancel_token)`, one `info`, then
        `drain_some(64)`. Wanted: `co_await log::flush(events, ex)`.
  - [ ] `config::core()` is trusted (found by a reader, 2026-12-24). A number not below
        `cores` indexes past `rings_` and crashes, unchecked: `my_number = 3` with `cores
        = 3`. Two threads with one number share a ring in silence and lose events: 20,000
        from each of two threads that both say 0. Check the range (one compare, in
        programs with `cores` above 1 only), and in a debug build remember which thread
        uses which ring. The guide's example checks the range itself.
  - [ ] Whether a `__float128` is a field depends on the compiler's options (found with the
        `__int128` fix, 2026-12-24). `std::floating_point<std::remove_cvref_t<T>> ||` in
        `field_arg` holds for it with `-std=gnu++23`, where `out.real` rounds it, and not
        with `-std=c++23`, where the call does not compile. Wanted: one answer. `json` has
        the same (Batch 3); a concept that names `float`, `double` and `long double` may
        serve both.
- [ ] `arena` ([guide](../libraries/core/arena/USAGE.md)): a list that grows in an arena,
      one way to say no, and late reads that a debug build shows. Decision 0251. The target
      examples are the guide's own: `arena_example.cpp`, `arena_large.cpp`,
      `arena_guests.cpp`.
  - [x] `alloc::arena_vector<T>`: a list that grows, in the order of its elements.
  - [x] `if (!x)` for all calls: `make_array` gives an `arena_array`.
  - [x] A Debug build overwrites what goes back.
  - [ ] `arena_memory`, the older name of `page_supply`, goes: convert `http`, `http2`,
        `http3`, `web`, `platforms/web-host`, `examples/` (`hello-web`, `web-app`,
        `https`, `reverse-proxy`, `multicore-http`, `hosted-http-client`),
        `tests/freestanding/` and `hal/bcm2835`'s test, then delete the alias from
        `arena.hpp`. First `libraries/net/http/tests/http_pipeline_client.cpp`, which
        people read (http3's examples, which people read too, name `page_supply`). It is
        the Linux lead's file.
  - [x] Where an arena's memory comes from is plain in the first program. (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] rewind takes a mark of another arena without a word (found by a reader, 2026-12-24): (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] An arena over a fixed pool fell back to the heap in silence when the pool was
        empty (found by a reader, 2026-12-24). The two are named apart: `then_heap` and
        `only`, with no default.
  - [ ] The guide says that clang-tidy warns falsely when an `arena_array` is returned as a
        `std::span`; and `arena_test.cpp` (994 lines) is split before it gets more cases.
- [ ] `pools` ([guide](../libraries/core/pools/USAGE.md)): bytes go into a buffer in one
      call, the pool says how many are out, and old bytes do not look new. Decision 0251.
      Target example: examples/pools_example.cpp, the guide's first.
      - "An object pool is slow with 100,000 objects alive." breaks 4: wanted one that is
        never slower than the general heap.
      - Holds 1: text goes in with `append(text)`, and `in_use()` says how many are out.
      - Holds 2: an empty lease or handle is the one answer for "none left".
      - Holds 3: a `buffer_pool&` is a pool that grows or one that does not.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] `letter.append(text)`, for text and bytes (`vtr::lease`).
  - [x] `envelopes.in_use()`, as an object pool has `live()`.
  - [x] A Debug build overwrites what comes back.
  - [ ] `object_pool` is slower than the heap when objects go back in random order, and
        when a long queue of large ones goes back oldest first (2026-12-24, Ryzen 9 5950X,
        `-O2`, GCC 14, quiet, best of 9; Clang 20 alike). One object given back and
        another taken, in ns:

        | Alive | Goes back | 20 B: pool, `new`, `gheap` | 1500 B: pool, `new`, `gheap` |
        |---|---|---|---|
        | 1 | the same | 6.3, 10.1, 11.3 | 5.1, 26.0, 11.8 |
        | 1000 | the oldest | 9.7, 9.9, 8.8 | 9.4, 16.7, 7.0 |
        | 1000 | any | 18.9, 10.2, 9.7 | 16.6, 18.6, 18.1 |
        | 100,000 | the oldest | 9.1, 10.0, 6.6 | 25.1, 16.9, 17.0 |
        | 100,000 | any | 56.8, 28.6, 20.3 | 115.1, 91.5, 59.2 |

        `INTENT.md` names pools for things of one size that are reused constantly, so both
        count: a queue of packets is the second. A slot of 20 bytes takes 64.
        **Oldest first:** measured, the pool turns slower than `new` between 20,000 and
        30,000 objects of 1500 bytes, which is where they outgrow the 32 MiB of L3 that
        this machine's cores share; `new` stays at 18 ns, and both make the next object
        where the last one was.
        The probes are `op_fair.cpp` and `op_queue.cpp` in `research/object-pool-order/`,
        with the numbers in the `results-` files there. Every allocator must construct the
        same object: a first measurement zeroed the pool's and not the heap's.
    - [x] With 1000 alive the cost was the four list moves a pair (a full slab gets a free buffer, the... (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] With 100,000 alive about half of the time is address translation: in pages of 2
          MiB the pool takes 26 to 28 ns for 20 bytes, in those of 4 KiB 50 to 70, and
          `new` 28. The hosted page source (`hal/linux/allocators-hosted`) gives 4 KiB
          pages; `gheap` asks for huge ones itself. To settle there, not in `pools`: when
          a source that has given out many slabs may ask for huge pages.
    - [ ] The queue of 100,000 objects of 1500 bytes: 23 to 34 ns against 17 for `new`
          (2026-12-28, quiet). Neither guess holds: the pool misses the second
          cache 1.73 times a pair and `new` 1.63, and huge pages gain about 1 ns.
    - [x] The guide's table on a quiet machine, all columns on one day (2026-12-28).
  - [x] The times of arena_bench and pools_bench before and after decision 0251 (1a7571b73 against... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] `fixed_buffer_pool<0, N>` does not compile, and a pool made with a size of 0
        panics; the first use divided by zero (found by a reader, 2026-12-24).
  - [x] A buffer that is handed out starts with the free list's words, the address of another buffer... (done: plan/done/phase-12m-apis-from-examples.md)

### Batch 2, I/O and the runtime's corners
- [ ] `executor` ([guide](../libraries/io/executor/USAGE.md)): a program is its tasks, and
      starting, ending and limiting them takes a line each. Target example:
      examples/executor_shop.cpp. That of decision 0252 became the guide's own programs:
      `executor_launch.cpp`, `executor_limit.cpp`, `executor_beacon.cpp`,
      `executor_engines.cpp` and this one, over real sockets.
      - `if (!m.init()) {` breaks 1: wanted a ring that throws when the kernel gives none,
        so that `exec::run(m, town);` is all. `hal/linux/uring` is the Linux lead's.
      - `if (!sent.status)` breaks 2: each step on a socket is followed by a question
        whether it was stopped. Wanted a way to say once that a stopped step ends the whole
        question.
      - `static paged_buffer_pool<> buffers(256);` breaks 1: wanted
        `co_await stream->write("a lamp?", stop);`, with no pool and no copy of the
        program's own.
      - `const auto [counted, percent] = co_await when_all(count_down(ex), fill_tank(ex));`
        breaks 2: a task that returns nothing has a place in the results, and needs a name.
        Wanted the results of those that have one (against it: the place of a result would
        no longer be that of its task).
      - "Waiting for a signal, such as Ctrl-C" breaks 4: wanted
        `co_await exec::interrupted(ex)`, beside the service in a `when_any` (found by the
        second reader, 2026-12-25).
      - Holds 3: the same tasks run on Linux, on Windows, in an image and in a test; only
        the machine under them changes.
      - Holds 4: time limits, races, scopes and services on one thread, with no allocation
        after a task's start, and no lock.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/exec/event_loop.hpp loop_config`.
      - Held by the release check: `tests/timer_owner_test.cpp`.
  - [x] exec::run(launch) on Linux and Windows, exec::run(machine, launch) on a ring, a port, a board's... (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] No image boots with `exec::run(machine, launch)`: `vtr_freestanding_probe` links
          it on the no-OS presets, and the demos under `platforms/` still use the old `run`.
    - [ ] The panic of a program that threw while spawned tasks run gives their number, not
          their names (see the item on `stalled` below).
  - [x] A limit around a task in one call: `io::within` takes a call that returns a `bool`,
        an optional or nothing (decision 0252 items 4 and 10).
  - [x] `exec::when_any(calls)` and `exec::first_answer(calls)` give the winner's result, and
        a task that was only stopped wins no `first_answer`; `exec::when_all(calls)` gives
        all results.
  - [x] `exec::with_scope` stops its tasks and waits for them, however it is left.
  - [x] exec::run over sim::world spun for ever when every task waited for something that cannot happen. (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] The message cannot name tasks that wait for each other (an event, a queue, a
          `when_all`): it counts those of `executor::spawn`. Naming them needs a list of
          live tasks in the executor, which a program that did not ask would pay for.
  - [x] exec::run, world::run and sim_network::run throw out_of_space when their starter's frame is refused. (done: plan/done/phase-12m-apis-from-examples.md)
    - [ ] hello-web's `sim/` (`hyperv_link.hpp`, `memory_test.cpp`, `twin_pages.cpp`)
          still ignores its answer (`uring`'s `udp_echo.cpp`, which did too, is removed).
  - [x] The stall threshold does not see what a task does before its first wait. Its
        comment, the README and the guide say so. Timing the first step would cost every
        spawn 17 instructions (Clang, +6 %; GCC 15, +2 %), threshold or not.
  - [x] A lone task that computes and yields held up timers. A yield now ends the pass once
        those that were ready have run: 324 ms became 9 ms, with 5 ms between the yields.
        A pass that resumes one task costs 1 % more under Clang and less under GCC.
    - [ ] With 64 and more such tasks the 1 ms sleep is as late as before (639 ms at 64,
          5.3 s at 1,000), since each ready task has its turn first. Letting a woken timer
          go before the queue would change the order every test's trace depends on.
  - [ ] The end of the old forms (decision 0252): one call for one thing. Each old form is
        converted and retired, or narrowed to a use that the new one has not, one by one:
        `exec::task_scope` (to `with_scope`, or kept for a scope that is a member),
        `vtr::start_detached` with a hook (to `vtr::start`), `exec::when_all` and
        `exec::when_any` with a source (to the calls), `semaphore::acquire` with `release`
        (to `take`). Who converts: the Linux lead the network libraries, the hosts, the
        platforms' demos and the applications; this lead `coro`, `executor`, `sync`,
        `storage`, `platform` and the drivers under `hal/`. `git grep` for the name lists
        the callers.
- [x] simulation (guide): (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] The loops over seeds of our own, 117 in 36 components on 2026-12-28, take
        `sim::search` when somebody next works on them. Not all of them should:

        | Loops | Where | What to do |
        |---|---|---|
        | 5 | one each of `net-config` and `tcp`, two of `quic`, one of `http3`: the item below | first: they break within 300 seeds |
        | 8 | `netstack` (2 to 20 seeds) | the patch has an outage that they miss, and that `tcp`'s own tests do not |
        | 27 | `ntp` (12), `quic` (4), `http3` (3), `linklocal` (3), `mdns` (2), `neighbors` (2), `http2` (1) | convert when somebody is there: those of them that were tried hold for 300 seeds |
        | 10 | `net-config` (7), `tcp` (2), `net-config-testing` (1) | the same, with a `sim::trial`; their machines are fixtures of their own |
        | 16 | the applications' twins, `hello-web` (6) and six others | keep the few seeds, a run is long; a `sim::trial` for the story |
        | 2 | `network-testing` | its searches end the program at a bad seed; `sim::search` need not |
        | 30 | `block`, `drive`, `exfat`, `fat`, `kept`, `flash`, `partition` | leave: they cut the power at every write, where a seed only makes the bytes, and with 1,000 seeds nothing was lost in them (two of `fat`'s were ended after 15 minutes, with no failure until then). What they could not ask, days on end on one card, `drive_bad_days_test` asks with a `sim::search` |
        | 19 | `gpsdo`, `clocksim` and four others, `sync`, `random`, `hyperv`, `hyperv-board` | leave: numbers in, numbers out, and no messages to tell of |

        Those of `mdns`, `neighbors` and `net-config` were to be done with the batch of
        2026-12-28, which did not come to them; its own new tests have searches.

        And 140 files make a `virtual_clock` by hand, 73 with a loop of their own that ends
        with their task: a `sim::test_bench` is both.
      - [ ] Five of our loops say more than is so. 19 of them, all over a lossy network,
        ran in a scratch copy with 300 seeds in place of their 2 to 16 (three of
        `net-config` with 60; 2026-12-27, g++-14); 14 held. What the five were:
        - [x] "machine: a cable that loses every tenth frame costs time and nothing else"... (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] Beside it, by a reader of the repair: (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] After a power cut a home router gives an address at once and says SERVFAIL or REFUSED until its... (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] A hundred lookups at once on a machine, or a thousand, are all answered. (done: plan/done/phase-12m-apis-from-examples.md)
          - [ ] One lost packet is lost for all who wait for a name, until it is asked
            again after 2 s: with a request each 100 ms, a limit of 1 s and a server that
            takes 20 to 100 ms, 504 to 543 lookups fail. When a second lookup waits for an
            open question, its repeat could leave after 0.5 s: the same packet from the
            same port, one of the three askings and not a fourth, the last wait longer by
            as much. By a sum none would fail then, and a lookup alone would pay nothing.
            It needs a way from the lookup that joins into the wait inside
            `resolver::ask`, and a server must not count as silent after 0.5 s.
          - [ ] A question could keep its port until its end, and none would move: all
            four faults that readers found in the hand-over between ports could not exist
            then. The price is a weaker bound under a flood, 4.65 s for a port's age in
            place of 2.0 with 12 ports, 9.6 in place of 3.3 with 4. If a fifth fault turns
            up there, take the moving out in place of a repair.
          - [ ] `neighbors` has a copy of `mdns`' `take_block` and `give_block`: 1,034
            bytes more in an image with both (`fridge_home_uefi`), half of what its
            search's limit was raised by; the rest is the NSEC records. One pair in
            `allocators` would give them back. Then the limits in
            `examples/fridge/CMakeLists.txt` go down by as much.
        - [ ] A router without a line that gives an address of its own for every name:
          nothing in the answer tells it from a right one, and a machine remembers it for
          as long as it says. Is there a router that does so, and with what TTL? Not
          looked for yet.
        - [ ] What is left of these: "nobody answers there" in 1 to 3 starts of 1000 at 10
          %. `dns::connector`'s `attempt_timeout` of 5 s is three SYNs for an address.
        - [x] web::client's within begins with the call, also on a machine whose first address may take 40 s... (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] "tcp: paced transfers under loss and reordering complete, both ways, every seed"... (done: plan/done/phase-12m-apis-from-examples.md)
        - [ ] "quic lossy link" (`connection_test.cpp`, 12 seeds) and "quic tls: lossy
          links" (`tls_test.cpp`, 6) say more than is so at 10 % loss: in seed 101 the
          client's first four packets, at 0, 1, 3 and 7 s, all fail, and the handshake
          ends at the library's 10 s. No fault: 3 of 10,000 at 10 % loss, none at 5 %.
          Beside it a small fault of the endpoint, QBL-01: a damaged first packet keeps a
          slot for 10 s and shuts its client out. Both wait as a patch for the Linux lead
          (`plan/reviews/2026-12-27-quic-bad-link.patch`, the text beside it).
        - [ ] "http3 server: answers_acknowledged..." (`http3_streams_test.cpp`, 16 seeds)
          says more than is so at 30 % loss: nine probes in a row found no way there and
          back, each after twice the time, and the tenth was due after the idle timeout
          of 30 s (seed 95; 72 and 175 are the same, and end). No fault: it is RFC 9002
          6.2.1's rule, the client had everything, and none of 3000 runs at 10 % took
          over 1.7 s. A polite stop is bounded: with the network dead after the last
          answer, `serve` returned after 5.1 to 7.0 s. The patch gives the test 100 seeds
          at 10 %.
        - [x] Three more of our own, in scratch programs with 300 seeds each. (done: plan/done/phase-12m-apis-from-examples.md)
        - [x] The name servers of the simulated office (net-config-testing) have a script and a delay each... (done: plan/done/phase-12m-apis-from-examples.md)
      - [ ] A search has no limit in real time: a run that computes for ever ends with the
        test runner's limit, and its seed is not named. 60 s for a run was considered; it
        would be the one answer that depends on the machine.
      - [ ] Several threads for a search: 200,000 evenings take 0.7 to 0.9 s on one thread
        and 0.25 s on eight. A rule that adds to a variable of its test would have to
        promise that it does not. Nobody asks for it yet.
      - [ ] A fuzz input as the dice of a run, each byte a draw, so that coverage guides
        it. It changes what `sim::rng` draws, on which every test's trace depends.
      - [ ] Code that takes a `buffer_pool&` goes past `sim::buffers`, whose `try_acquire`
        it does not call. A pool whose free buffers a test can take away would do for it.
      - [ ] `if (!paper) { // no memory now, perhaps in a second` breaks 2: wanted a
        `receive_from` that answers `no_buffer_space` for an empty lease. Today it waits,
        and the next datagram comes truncated to nothing, a success of size 0; the
        guide's own shop baked a pizza for one. The `datagram_socket` concept does not
        say what an empty lease does, so the cure is async-io's, for every backend.
- [ ] `async-io` ([guide](../libraries/io/async-io/USAGE.md)): a protocol reads a line and
      writes text over any `byte_stream` in one call each. Target example:
      examples/async_io_target.cpp (new): the greeting with `read_line` and `write_text`,
      no cast, no buffer taken by hand and no code mapped to an outcome.
      - `text = {reinterpret_cast<const char*>(got.bytes().data()), got.size()};` breaks 1:
        wanted `got.text()`.
      - `while (!text.contains('\n')) {` breaks 4: wanted
        `co_await io::read_line(stream, buffers, longest_name, stop)`; `io::reader` reads
        lines over the `stream` prototype, which a `byte_stream` becomes only through
        `byte_stream_as_stream` and a buffer source.
      - `answer.append("hello, ");` breaks 1: wanted
        `co_await io::write_text(stream, buffers, "hello, ", name, "\n")`.
      - `co_return ended_by(read.status.error());` breaks 2: wanted a read and a write
        result whose type holds only its values (`canceled`, `no_buffer_space`, and
        `write_all`'s `io_failure`).
      - `co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(100), {});`
        breaks 1: wanted `co_await io::accept_each(listener, loop, welcome)`, the accept
        loop's back-off without `accept_loop`'s policy of five members.
      - `vtr::uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});`
        breaks 1: wanted `io::ipv4_address::loopback()`, as IPv6 has.
      - The empty lease of a `receive_from` (`simulation`'s item above) is this
        component's to say, for every backend.
      - Holds 3: the same `greet` runs over io_uring and a scripted stream, unchanged.
      - Holds 5: no example reaches into `detail/` or works around a defect.
- [ ] `throw-trace` ([guide](../libraries/core/throw-trace/USAGE.md)): one call prints
      where an exception was thrown. Target example: examples/throw_trace_target.cpp
      (new): the bakery's order with `vtr::throw_trace::print(e);` and no header of its
      own, each line with file and line number where the program has its debug
      information. The API is decision 0257's.
      - "A hosted program that opts in and links libstdc++ statically" breaks 4: wanted a
        capture for it, `vtr::throw-trace-capture-static` (0257 item 9; tried in 12
        combinations of compiler, linker and static form, not built).
      - Holds 1: one call prints, and one line of CMake gives it the names and lines.
      - Holds 2: asking gives the trace or nothing, and a forgotten capture does not link.
      - Holds 3: the same calls work in an image, on Linux and on Windows, and for tasks.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] `print(e)` and `print(e, line)` write the exception, its trace with files, lines
        and inlined functions, its causes and its tasks, on Linux, on Windows and in an
        image (`throw_trace_print_test`, `throw_print_detached_qemu`).
  - [x] `print` and `find` take a `std::exception_ptr`, so any exception in `catch (...)`.
  - [x] Every throw has a trace however many are held: the hosted table grows
        (`throw_trace_test`, `throw_trace_linux_test`).
  - [x] A function that begins with an inlined call is classed by its own file, not by the inlined... (done: plan/done/phase-12m-apis-from-examples.md)
  - [x] A throw waits for no other thread on Linux: the table of traces has no lock, so a
        child of `fork()` that throws, and a signal handler that calls `find`, get on
        whatever other threads were doing (`throw_trace_linux_test`).
  - [x] An exception that leaves a detached task, a `noexcept` function or a thread is
        printed with its trace before the program ends, where the program calls
        `print_uncaught()` (`throw_trace_print_test`, `throw_print_terminate_qemu`).
  - [x] `vtr_trace_names` says when it configures that an LLVM tool is missing, with the
        package's name, and that a link with `-s` leaves nothing to write.
  - [ ] A 32-bit image prints addresses alone: it has no table of names and lines, which
        `tools/image-builder/elf2efi.py` writes for UEFI images only. `symbolize.py` names
        them afterwards.
  - [x] A coroutine without parameters is `bill()` in GCC's builds as in Clang's: GCC's
        clone takes the frame's pointer, and `trace_names.py` names the coroutine itself.

- [x] unwind (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] A guide's example prints a trace from an interrupt. The HALs have no plain call
        for "interrupt me in 100 ms": the timer belongs to the idle source, and a program
        writes to its registers, as `tests/freestanding/interrupt_hook.cpp` does.
- [x] cxxabi (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] An exception of another runtime that its handler rethrows, and that a handler
        inside the same one catches, is never deleted (`end_catch` in
        `libraries/core/cxxabi/src/runtime.cpp`): the inner handler's end takes it off the
        list as one in flight. No image has a second runtime. Count a foreign one's
        handlers in its record, as a native one's are.
- [x] charconv (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `std::format("{}", cc::fixed(x, 2))` needs `.view()`: a formatter in a header of its
        own, for hosted programs, where decisions 0005 and 0038 allow `<format>`.
  - [ ] GCC 14 says nothing of a pointer kept from a text that is gone
        (`const char* s = cc::fixed(x, 2).c_str();`); Clang does. GCC has no attribute for
        it: look again with the next one.
  - [ ] `theme`'s `finding.hpp` and theme-studio's `link.cpp` and `paste.cpp` may take
        `digits`, `hex` and `fixed` in place of an array and a length; none has to.
  - [ ] The Linux lead's callers may take the one-number texts (decision 0253 item 3) in
        place of an array, a length and a `string_view`; none has to: `log`
        (`log/text.hpp`, `detail/text_impl.hpp`), `json` (`detail/writer_impl.hpp`),
        `color` (`hex.hpp`), `http` (`detail/request_head.hpp`,
        `detail/server_response.hpp`, `handler.hpp`), `http2` (`detail/server_answer.hpp`),
        `mdns` (`detail/responder_impl.hpp`, twice) and `web` (`fetch.hpp`,
        `src/time_page.cpp`). Compare the image's size with each: a text object has a
        length and a zero that a bare array has not.
- [x] parse (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] The first parser of a program costs 2,246 bytes with Clang and 2,570 with GCC, not
        the 1,120 to 1,500 that the record wanted; each further one 1,119 and 470.
- [x] wide (guide) and wide-text (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] `std::format("{}", wide::text(x))` needs `.view()`, as `charconv`'s texts do.
- [x] fmath (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] Student's t distribution, for the average of a few measurements and for the range
        of a fit's answer.
  - [ ] `fmath.hpp` split by topic, before anything else is added to it.
  - [ ] Nobody has timed the functions for `float` on a chip without `double`; phase 15's
        boards can.
- [x] linalg (guide): (done: plan/done/phase-12m-apis-from-examples.md)
  - [ ] How wrong one new answer of a fit can be (`typical_miss()` does not say it): it
        needs Student's t distribution, which `fmath` does not have.
  - [ ] A line's fit is 1,802 bytes of code with Clang and 2,023 with GCC (x86-64, `-Os`),
        where decision 0253 hoped for about 900.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 12m, net::service_browser over any network, and net::find_services, which asks once:
  - [ ] No real printer was met. It needs the owner's yes, since it asks their home
        network.
- From phase 12m, web::password lets in only who has the password that the server made, asked for by a page of the server's own, and a line has the beginning and the end of the certificate's fingerprint (decision 0266, items 1 to 11; web_server_password_test, web_server_sign_in_test, web_server_sign_in_fuzz):
  - [ ] A phone, and a browser other than Edge, have not opened the page that asks.
