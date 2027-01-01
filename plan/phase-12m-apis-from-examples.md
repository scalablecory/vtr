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
      - [ ] "HTTP/2 and HTTP/3; TLS 1.2." breaks 4.
      - [ ] A certificate from an authority (`web::from_files`) is read once, at the
        start, and lasts 90 days: whoever forgets the restart has a server that nobody
        believes. Wanted: the files are read again when they have changed, on every core.
      - [ ] A key's file that a group may read is refused, as Debian's `ssl-cert` (0640)
        and Kubernetes' `fsGroup` make them. `net::secrets::with_group` exists for a
        password's file; wanted: the same for `web::from_files`.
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
  - [ ] `audio-output` ([guide](../libraries/media/audio-output/USAGE.md)): the first
        simulator example allocates a fixed block to drive one callback, so it is a demo
        rather than a real playback session. Target example:
        `libraries/media/audio-output/examples/audio_output_first.cpp`.
      - `std::array<float, 64> block{}` breaks 1: the simulator example drives one block;
        a client gets its blocks from the backend. Wanted: a callback driven by the real
        endpoint after physical playback is available.
      - Holds 2: the two open outcomes and thrown VTR error kinds have distinct handling.
      - Holds 3: request defaults cover 48 kHz stereo and the simulator is one backend away.
      - Point 4 is addressed: capture, mixing, endpoint selection and no-OS I/O are
        explicitly unsupported.
      - Holds 5: examples use only public interfaces.
  - [ ] `audio-linux` ([guide](../hal/linux/audio-linux/USAGE.md)): the backend's null PCM
        probe confirms the ALSA path only. Target example:
        `hal/linux/audio-linux/examples/audio_linux_first.cpp`.
      - `endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1))`
        breaks 4: the endpoint cannot inject an unplug or blocked drain. Wanted: a
        fault-injectable ALSA model.
      - Holds 2: missing device and unsupported exact format remain open outcomes; system
        failures throw the audio-output domain.
      - Holds 3: the default endpoint is the no-options common case.
      - Holds 5: the example uses the public backend and output contract.
      - Holds 1: opening the default needs no application-specific configuration.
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

  Its whole text: [plan/adhoc/phase-12m-details.md](adhoc/phase-12m-details.md).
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

  Its whole text: [plan/adhoc/phase-12m-details.md](adhoc/phase-12m-details.md).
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

Each batch of 12l appends its components' items under its own heading below.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 12m, net::service_browser over any network, and net::find_services, which asks once:
  - [ ] No real printer was met. It needs the owner's yes, since it asks their home
        network.
- From phase 12m, web::password lets in only who has the password that the server made, asked for by a page of the server's own, and a line has the beginning and the end of the certificate's fingerprint (decision 0266, items 1 to 11; web_server_password_test, web_server_sign_in_test, web_server_sign_in_fuzz):
  - [ ] A phone, and a browser other than Edge, have not opened the page that asks.
