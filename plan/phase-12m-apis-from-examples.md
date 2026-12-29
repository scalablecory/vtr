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
  - [x] The survey: what a program joins by hand in the guides and examples of the
        network, security, storage, time and I/O libraries, USB and the drivers; seven
        opportunities, each with its user and its target program; and who the user of each
        existing layer is. [Decision
        0261](../design/decisions/0261-each-layer-knows-its-user.md), a proposal
        (2026-12-26).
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
    - [x] Slice 2: the same on Windows, over `iocp` (`hal/windows/net-windows/`):
          `trains`, `fetch` and the programs of `net-linux`'s guide that stay on loopback,
          from the same sources. The concept says, and the contract suite tests on each
          system, that bytes already received win over a cancel that comes after the read
          began.
      - [x] A name under `.local` that no resolver here answers has a status of its own in
            `dns::connector` and in the errors of `network`, `tls-connect` and
            `web-client`, with a text that says that such names are found on the link.
      - [ ] `partial`: on Windows `web::client` and `tls::connect` refuse some sites that
            Windows itself trusts, those whose authority it would have to fetch. What
            Windows distrusts is refused, and it is asked for the others. Next after the
            merge, before anything else of 0261, in this order (the lead, 2026-12-26);
            what is known is under the `x509-windows` item.
        - [x] Every certificate of a verified path, the server's too, is looked up in
              Windows' lists of distrusted ones, without a request. A kind of hash that we
              do not know is a failure and never passed over. Its parser is fuzzed, and
              the vectors are of a list of our own making.
        - [x] The missing authority (the lead, 2026-12-26): where our verifier says
              `unknown_issuer`, Windows is asked once with `CertGetCertificateChain`, AIA,
              revocation and requests off, inside the handshake's step, and our verifier
              runs again with the root it names. Only a status of 0 and one simple chain
              to a self-signed end count, and a root that no list names. None is kept
              (0242 item 15): a program with an old list pays about 1 ms for each such
              connection. It costs up to some 60 ms of the loop's thread at a program's
              first unknown root. The guide says so, and that Windows then adds the root
              to its own list, as for every program that asks.
        - [ ] A root that Windows knows only over the network stays refused: asking for it
              would send a request to Microsoft from inside that call.
    - [x] A server that misbehaves on demand in `net::testing` (a list of steps: these
          bytes, a wait, a close, a reset, a byte a second): `net::testing::server`, of E.
      - [ ] It speaks TCP. `dns`' tests want one that answers datagrams: on the made-up
            network UDP reaches this machine alone.
    - [x] Slice 5: `net::machine<Card>` in `net-config`: card, frames, stack, addresses,
          the watch on the cable; a connect waits for the first address within its own
          limit, and its error says whether the cable, the address, the name server or the
          other end is missing (`net_machine_test`). It passes `network`'s contract in an
          image (`fridge_network_contract_qemu`), and the record's fridge is a program,
          an image and a test (`examples/fridge/`: `fridge_test`, `fridge_qemu`,
          `fridge_cable_qemu`, `fridge_server_qemu`).
      - [x] After each return of the cable the routers are asked again, and an IPv6
            address that none repeats goes, with its connections (`net_machine_test`,
            "carried to another network, its IPv6 connections end and its address goes").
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
      - [x] Its `machine_name` asks again whether the name is taken when the cable is
            back, with the same address too (RFC 6762 10.2, a MUST; `net_machine_test`,
            the names contract), with `vtr/net_config/name_on_machine.hpp`.
      - [x] `mdns`: when a second program on the same computer gives up the name that this
            one has too, the one that stays announces it again within the goodbye's second
            (RFC 6762 6.6, a MUST; `mdns_shared_test`). It needs an observer that tells its
            own messages apart. A bare stack has none, and no second program.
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
    - [x] `stack::end_connections()` in `netstack`, for `net::machine`: every connection
          ends with `connection_aborted` at this end. With the cable in, each sends the
          reset of an ABORT call (RFC 9293 3.10.5) while the address is still the
          machine's, and nothing later; with the cable out nothing is sent, as the
          machine drops the frames. A program that does not call it links nothing of it
          (its own source file; `netstack_ipv6_test`, "end_connections ends IPv4 and IPv6
          connections").
    - [x] `stack::look_at_link` and `stack::ask_routers_again` in `netstack`, for
          `net::machine`: no check and no question while the cable is out; when it is in
          again, up to three router solicitations, 4 s apart (RFC 4861 6.3.7), and DAD of
          the addresses whose check was interrupted, or of all on another link (RFC 4862
          5.4). Linked only by a call (its own source file; `netstack_ipv6_test`, the
          cases of `netstack_ask_routers_test.cpp`).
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
    - [x] Slice 1: `get`, `post` and `request` for `http` and `https`, `.within`, a stop,
          bodies in pieces and `text(limit)`; redirects by rules without I/O in `uri`,
          fuzzed; a plain connection kept. Its programs: `trains` and `fetch URL`, run
          against servers of Python and OpenSSL by name, and by hand against a public one.
    - [x] Its errors: one list of its own, each text saying which step failed and why.
          Decision 0096 has the rule for a call with a token.
    - [x] Kept HTTPS connections, each with its 64 KiB until 90 seconds after its last
          request, closed by a timer that keeps no program running
          (`libraries/io/executor/include/vtr/exec/quiet_timer.hpp`), and first of all
          when memory runs out.
      - [ ] An idle `tls-stream` gives its buffers back, so that a kept connection costs
            its keys and its socket alone.
      - [x] `web_client_bench`'s numbers for a kept https connection, in a quiet window:
            46.5 µs a page, against 2.15 ms on a new one (2026-12-28).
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
    - [x] Slice 4: `web::https{}` with HTTP/1.1, with a certificate of its own, and
          `web::kept_in(...)`, which keeps key and certificate in a file or in flash
          (`libraries/net/web-server/include/vtr/web/https.hpp`,
          `kept::value`), so that a browser trusts a device once.
      - [ ] Without memory for a frame of `tls-stream`'s sender, https ends the program or
            a connection waits for ever: TSM-1, the Linux lead's, with a patch.
      - [ ] `web_server_bench`'s numbers, in a quiet window, for the README.
      - [x] On Windows the server says when others can read a key's file that somebody
            else has made, and what to type (2026-12-28).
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
    - [x] Slice 3: `net::testing::made_up_network` is a `net::network` that a test makes
          up, with names, a clock, a date, a cable and an authority of its own
          (`libraries/net/network-testing/`). It passes the contract suite of the systems'
          networks. The office stays for programs on the native stack.
      - [x] A program for a `net::network` runs in `net::testing::office` too, on slice
            5's `net::machine` with a `net::testing::office_board`
            (`net_config_testing_test`, `net_machine_test`).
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
    - [x] Slice 6: `ntp::ask(net, name)`, once, in `libraries/net/ntp-keeper/`: on Linux,
          Windows, a machine without an operating system and a made-up network.
      - [ ] An image that asks on QEMU: it is compiled for the no-OS presets, and run on
            simulated cables (`door_diary_runs`).
      - [x] First numbers of `ntp_keeper_bench`, on a quiet machine: 242 and 69 ns, of the
            build before `held_back`. The two builds run in turn at a load of 2.5 gave
            241 and 248 ns, 67 and 68 ns, the best of four each.
      - [ ] `ntp::client::sample` lacks the server's root delay and dispersion, so no
            caller can say how good it is; with both, `ask` could stand on `query`. `ntp`
            is the Linux lead's.
      - [x] The computer's clock is read in nanoseconds (`unix_ns` beside `unix_ms`, on
            Linux, Windows and the made-up network): 0.5 ms less in each
            `compared_answer::error` (`ntp_keeper_trouble_test`).
      - [x] On a Linux without IPv6 `ask` reaches a server on IPv4, and says at once when
            it has IPv6 alone (`only_ipv6`; `net_linux_without_ipv6_test`).
        - [ ] On a Windows with IPv6 disabled such a server ends in `no_way` after
              `within`, as read in the code: `net-windows` does not say that the machine
              has no IPv6.
      - [x] `ask` tells why no question left this machine: its system refuses it, as its
            own firewall does (`held_back`, after a second instead of ten), has no room
            (`no_memory`), no IPv6, or no route. Tried on Linux with rules of iptables and
            nft and a route that prohibits, which `clock_check_runs` keeps.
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
    - [x] Slice 7: Linux, on a port shared with the system's own responder
          (`net_linux_links_netns`, and a program beside avahi:
          `net_linux_beside_avahi_*`).
      - [ ] Beside systemd-resolved it is not tested.
      - [x] `net_linux_links_netns` waits until the kernel tells of a link's carrier
            (2026-12-27). It counted links right after `ip link set ... up`, and failed on
            busy machines, in the Linux lead's outer tier too; a case that failed also
            left its link behind for the next. A program is right there: a link without
            its carrier does not count, and the change is told when it comes, which a case
            shows. With 16 programs that hold the kernel's lock of links, the old test
            failed 2 of 5 runs and the new one none of 5.
      - [x] A program with the computer's own name does not have the computer renamed when
            both start within a second (2026-12-27; numbers and reasons in the record's
            G). It says no address for seven seconds and asks who has the name; `now()`
            says so. `net_linux_beside_avahi_same-second` starts them up to 0.6 s apart in
            both orders. By hand, up to 1.2 s apart: none of 39 starts renamed the
            computer; 14 of 18 did with a program that did not know the name for its
            computer's, and so took it at once.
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
    - [x] Slice 7: Windows, on loopback alone (`net_windows_links_test`).
      - [x] On a real link, at the owner's home (2026-12-26, started by the owner):
            `porch_lamp_name`, with its port changed to 8090, was opened from a phone by
            `lamp.local`, and showed "on" after it was switched on the computer. The first
            start found port 8080 in use by another program: its message named no port and
            spoke to the programmer, which decision 0266's item 16 has changed.
      - [ ] Not looked at there: whether Windows' own responder answered too, a conflict,
            and two links at once. A second trial needs the owner's yes, since it sends to
            the home network.
    - [x] `web::found_as{"lamp"}`: `web::serve` has a name for as long as it lets anybody
          in, on Linux, Windows, a `net::machine` and in a test (`web_server_name_test`,
          `web_server_machine_test`, `porch_lamp_name_runs`).
      - [x] The certificate of `web::https` is also for `lamp-2.local` to `lamp-9.local`,
            which a rename gives (`web_server_https_test`, `web_server_name_test`).
      - [ ] Two servers that ask for one name can swap it over a restart, and browsers
            then warn: `net::machine_name` does not keep a name on disk (RFC 6762 9).
    - [x] `net::service_browser` over any network, and `net::find_services`, which asks
          once: each service once whatever links, families and types it comes by, with its
          texts, and `kind::printers` for every printer (`neighbors_services_test`,
          `neighbors_services_fuzz`, `net_machine_test`). On Linux avahi is the printer
          (`net_linux_printers_avahi`), on Windows one on the loopback interface
          (`net_windows_links_test`). The one on `net::machine` is the same class.
          A model of a network with strangers, takeovers, lost packets and refused memory
          (`neighbors_model.hpp`) agrees with it, with `most` and without: 30,000 random
          networks for each of eight settings, of 25 steps each. It forgives being late by
          a bounded time, and with refused memory what a refusal cost that device (some 120
          times in 10,000 networks).
      - [ ] EPZ-01: a neighbor that has a link-local IPv6 address alone is found, and
            `net.connect` does not reach it, as `io::ipv6_endpoint` does not say on which
            link an address is good (`plan/reviews/2026-12-27-ipv6-endpoint-zone.md`). The
            Linux lead's.
      - [ ] On a `net::machine` it asks over IPv4 alone: the native stack is not in the
            group of IPv6.
      - [ ] Two machines with one host name that offer one service name, each on a link of
            its own, are given as one, with one address.
      - [x] What a search costs an image: a fridge that finds by itself the hub to report
            to (`fridge_home_uefi`) has 66,384 bytes of code more than one that is told
            (`fridge_uefi`) on `kvm-x86_64`, and 66,296 on `qemu-aarch64`; it was 82,093
            and 79,148. All that is loaded: 82,496 and 78,572 bytes, of 95,548 and 88,808;
            the 58 functions more than before have unwind tables. `fridge_home_footprint`
            holds it, and `fridge_footprint` that who does not search has none. The random
            model prints the same to the byte with the code before and after, over 30,000
            networks for each of nine settings, and no benchmark takes more instructions
            (`mdns_browse_test`, `neighbors_services_test`).
        - [ ] What is left is the work itself, or not the browser's: IGMP some 5 KB,
              `net-config`'s port of the native stack 4 KB, `when_all` 3 KB. A second
              shape of the list, for one link and one family, is not built.
        - [x] `mdns::take_block` and `give_block` are `browse_table`'s own, in its
              `detail` namespace, and `neighbors` has a pair of its own.
      - [ ] A printer that speaks four ways over both families costs 6,152 bytes, one of
            one type over IPv4 1,841, for the texts and for a list over all links beside
            the tables. What less would do is not looked for.
      - [ ] On a `net::machine` a message over 2,048 bytes is not read (RFC 6762 17 allows
            9,000 with the headers). No printer that needs more was met.
      - [x] `find_services` with `most` says whether it left somebody out
            (`service_list::left_some_out`; `neighbors_services_test`).
      - [x] A search asks three times and not twice: it looks for 3.5 s when nothing else
            is said, not 2 s. Of 1000 searches for one printer that is there, over a radio
            that loses 1, 5, 10 or 20 % of the packets, 6, 26, 64 and 171 missed it in 2 s
            and 0, 5, 16 and 70 do in 3.5 s (0, 0, 2 and 23 in 7.5 s). A browser is as
            good at the same time. More questions in less time are not allowed: RFC 6762
            5.2 has a second between the first two, and then at least twice as long
            (`neighbors_services_test` at 10 %; the guide says the rest).
      - [x] RFC 6762 6.1: the browser reads an NSEC, and does not ask for an address, a
            place or a text whose owner has said that there is none, for two minutes at
            the most, each by itself (`mdns_browse_none_test.cpp`). The gain is for a
            service without a text, told of at once and not after 1.3 s, and for hosts
            whose address is missing. The ordinary printer, whose address comes with its
            name, is found no sooner.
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
    - [x] A computer that wakes from sleep, its links unchanged, asks again whether its
          name is taken, before it says anything (RFC 6762 8 and 10.2, MUSTs): two clocks
          tell the sleep (`neighbors_test`, `net_linux_links_netns`,
          `net_windows_links_test`).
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
      - [x] `web::password` lets in only who has the password that the server made, asked
        for by a page of the server's own, and a line has the beginning and the end of the
        certificate's fingerprint (decision 0266, items 1 to 11;
        `web_server_password_test`, `web_server_sign_in_test`, `web_server_sign_in_fuzz`).
        `porch_lamp_home` has a name, https and a password; its bytes and frames are in
        the record's item 19.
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
      - [x] `wav`, `audio-sample`, `serial-bus`, `i2c`, `spi`, `i2s`, `gpio`, `pwm`,
            `adc`,
        `acpi`, `regs`, `machine`, `nmea` and `timebase` have it, and `uefi`'s three and
        `devicetree`'s agree with it. `vtr/testing/error_texts.hpp` checks the texts in each
        one's test. `acpi`'s `init` returned a `bool` and has an `error` now.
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
      - [x] `fat_card`, `partition_file`, `whos_there`, `knock`, `dns_first`, `fetch`,
            `trains`, `x509_crypto_server` and four Windows examples end with it too.
            `fat_first` and `exfat_first` lost the file that they write, not stdout: each
            writes `card.img.part` (`camera.img.part`), gives it the good name when it is
            whole, and otherwise says so and ends with 1.
      - [ ] Not moved over, as others work there, though each returns 0 when its output is
            lost: the Linux lead's `http_fetch` and `quic_hq`, and `theme_lanes`, which
            prints a picture.
      - [x] Which examples need it (the PC's lead, 2026-12-26): one whose answer to what
            somebody typed goes to stdout. One that takes no word and no input and writes
            no file tells a story to a person, and is left as it is; `careless.py` counts
            them in one line that says so.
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
  - [x] The memory of the frames is named once, in the class whose members the coroutines
        are, and `vtr::start(shop, shop.order(), off)` takes its own frame there too
        (`coro_memory.cpp`). Not at the start: a coroutine takes its frame before `start`
        is called, and a hidden "current" allocator would be a load for every coroutine of
        every program.
  - [x] A started task that its owner can give up, without a new function (2026-12-26):
        the owner keeps a `vtr::task`, starts it with `handle().resume()`, and gives it up
        by assigning to it or by going. Each awaiter answers for itself: it lets go, or
        panics by name. A page that is followed by another one returns which, and the one
        who owns the pages loops, so the frame that runs has ended before the next begins.
        Both programs are in coro's guide: a shop's pages and a lamp that fades
        (`coro_give_up.cpp`).
    - [x] Closed without the change: a call that gives up any task, also from inside its
          own run. It was built twice, and a fresh reader broke each with programs.
          `vtr::start_owned(task)` walked the task's frames and counted whether all its
          waits were callbacks. A task that another one awaited by reference outlived the
          owner, two errors cancelled in the count, a wait through `open_scope` was not
          seen, and each answer looked through the thread's past peak of callbacks (98 us
          after 10,000). `vtr::start_in(variable, task)` counted from the table of
          callbacks and marked what ran. A run whose frame got the address of one that had
          ended went on after its owner, a part of a `when_all` that destroyed the owner
          left its sibling to run in freed memory, a coroutine that waited for two
          callbacks counted twice, and correct programs panicked from 25 joins within one
          another on. The one cause: whether a task may go was worked out from outside, by
          a count, where only each awaiter knows it. Nobody had asked for it by name. It
          is worth another look with a program that cannot return its next step.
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
    - [x] `usb`, `lan95xx` and `sd` panic by name when a coroutine is destroyed during its
          transfer or request, since the controller has its address, and so does an owner
          of one: a card, a bus of `sdio`, a stick, a disk, a keyboard, a hub, an ECM
          device and a LAN95xx.
      - [x] They see a coroutine that waits for its timer too: a keyboard's `run()`
            between two reads, and a hub's reset or enumeration between two looks at the
            port. A count in each says that somebody is inside; the keyboard's took a byte
            that was padding, the hub's was there.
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
- [x] `core` ([guide](../libraries/core/core/USAGE.md)): a library's error codes written
      once, loads that know where their bytes end, and an object that leaves its list by
      itself (decision 0256 items 1 to 8). Target example: examples/core_example.cpp, with
      png_size.hpp and core_sessions.cpp: the picture reader with its two errors declared
      in three lines and its numbers read from a span, and the chat sessions with no
      destructor. For: a parser, a driver or a library that runs on a board as well.
      - Holds 5: a code that `list_errors` leaves out does not compile, and is named.
      - Holds 4: `insert(at, s)` and `back()` keep a list in any order.
      - Holds 1: a load, a throw, an element that leaves its list and a loop over it are
        one short line each.
      - Holds 2: the kinds are thrown and caught by names that say what failed.
      - Holds 3: the same headers serve a program on an operating system and one without,
        and a library's own codes need no change where the kind is caught.
  - [x] A copy of an element that is in an `intrusive_list` or `intrusive_queue` is in none,
        and assigning to an element leaves its links alone. Before, erasing the copy cut the
        list at the original's neighbors.
  - [x] An `intrusive_queue` asserts that it is empty when it is destroyed, as
        `intrusive_list` does, and is not copied: a copy was two queues over the same
        elements (found with decision 0256).
  - [ ] `crypto` (`bytes.hpp`), `hyperv` (`storvsc_message.cpp`), `netstack`
        (`steering.hpp`) and `devicetree` each have a `load_be64` of their own, which
        `core`'s can replace.
- [x] `allocators` ([guide](../libraries/core/allocators/USAGE.md)): places for memory
      that combine in a line, a limit for strangers, and containers that hear of the end
      of memory (decision 0256 items 20 to 23).
      Target example: examples/allocators_example.cpp.
      - Holds 1: a container on two places for memory is one line, and so is a limit.
      - Holds 2: a container without memory throws `std::bad_alloc`, as the standard's do.
      - Holds 3: every allocator, one of the program's own too, goes under the same
        containers, coroutines and libraries.
      - Holds 4: two places as one, a limit for all and one for each, and an allocator for
        tests that counts and refuses.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] `coro`'s `testing/counting_frames.hpp` and `simulation`'s `faulty_allocator` count
        and refuse as `testing::counting<>` does; one of them could serve all three.
  - [x] `vtr::allocators` alone is enough to link: it brings the system's page source in a
        hosted build (decision 0113 item 5; `tests/consumer/`).
  - [x] `from_pmr::allocate` and `from_std::allocate` return `nullptr` when the resource
        or allocator under them throws, whatever it throws, as the concept promises. A
        full `monotonic_buffer_resource` ended the program before.
- [x] `buffer` ([guide](../libraries/core/buffer/USAGE.md)): text and bytes go into a
      lease at either end in one call, a lease is shared without planning for it, and lines
      from strangers have a reader (decision 0256 items 28 to 34).
      Target example: examples/buffer_example.cpp.
      - Holds 1: a header in front, memory that finds its way home and a message for many
        are one line each.
      - Holds 2: a lease, a slice and a chain do what their names say, and an empty lease
        is the one answer for "none left".
      - Holds 3: the code that takes a lease is the same for a card, a pool and a test.
      - Holds 4: a camera, a chat, a photo in packets and lines from strangers are each
        shown and tested.
      - Holds 5: what is refused stays with the caller, and no example works around a
        defect.
  - [x] `message.append("anna: lunch at 12")` and `page.append(line)`: text and bytes go
        into a lease in one call (decision 0251 item 8).
  - [x] A `line_reader` for lines from strangers. The same bytes get the same answer
        however they are cut; the limit is in bytes and exact; it holds the one lease it is
        made with, and never a packet; made without room it refuses every line and says so.
        Every text of up to seven letters is tried cut in every way, and
        `buffer_line_reader_fuzz` tries longer ones against the same plain reference.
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
  - [x] A `chain` that was moved from is empty, and a move onto itself changes nothing
        (found by a reader, 2026-12-24, as a read past the array in `consume`).
  - [x] A piece of no bytes takes no place in a `chain`: `push_back` lets it go and says
        true, full or not. Eight of them filled a `chain<lease, 8>` for good, and a loop
        over `segment(0)` never ended. The alternative, to refuse it, would have made each
        caller tell that refusal from a full chain.
  - [x] ThreadSanitizer finds no race in a correct program with `shared_slice`:
        `atomic_count` gives a reference up with one `acq_rel` operation, where it had a
        fence that TSan does not model. x86-64 has the same instructions; AArch64 has
        `ldaddal` for `ldaddl` and no `dmb ishld` for the last (clang-20, `-O2`).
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
  - [x] A primitive may be destroyed after it woke a task and before that task runs (found
        by a reader, 2026-12-24, as a use after free). The waiter keeps the executor, not
        the list; units and values that were handed over stay linked to their owner until
        they are taken, so an owner that goes first cuts them loose (16 bytes more in a
        `semaphore`, `mutex` and `channel`). A canceled event wait says `canceled` also
        when the event is set before it runs, a mutex destroyed under a guard panics, and
        `channel::lost()` counts a value that could not go back into a full channel. The
        alternative for the last, a place kept free for each value handed over, would
        make senders wait for a receiver that has yet to run.
  - [x] `sync::mailbox<T, N>`: a task awaits what other threads send, and what they threw;
        `sync::workers`: `co_await crew.run(work)` does the work on another thread and
        brings the answer back (decision 0283). Both run on `exec::program`, `uring::ring`,
        `iocp::port`, the network of `net::run` on Linux and Windows, a made-up network and
        a simulated world (`sync_machines_test`). The guide's program is a kitchen timer
        that reads the keyboard, not `sync_levels.cpp`, whose two threads have no loop.
  - [ ] A task awaits room in another loop's box: `sender::send` blocks its thread, and
        with it that thread's whole loop, so between two executors the sending side has
        `try_send` alone. Room is made on the other core, so the sender's own machine
        would need a doorbell in the box (decision 0283, "Consequences").
  - [ ] A mailbox between two cores of an image, where there are no threads: `mailbox.hpp`
        is an `#error` there that names the rings.
  - [x] The mailbox's and the workers' numbers on a quiet machine (2026-12-28,
        `sync_bench`, load 0.99 to 1.26): 22.4 ns a value on one thread and 153.4 between
        two, 19.4 µs for a `run` of nothing, 107.3 ns for a box made and gone. The guide
        says how long work must be to be worth a thread.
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
- [x] `telemetry` ([guide](../libraries/core/telemetry/USAGE.md)): numbers handed over
      where they are named, a page into a string, and how long things took (decision
      0256, items 14 to 19).
      Target example: examples/telemetry_cinema.cpp.
      - Holds 1: a part names its numbers where it hands them over, and a page is a string.
      - Holds 2: any sink, any emitter and any source can be the program's own.
      - Holds 3: a negative count and a fraction do not compile, and a dropped answer of
        `accumulate` draws a warning.
      - Holds 4: a histogram with fixed steps says how long things took.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] `gauge` and `metric` convert any number to a `std::uint64_t` in silence (found by
        a reader, 2026-12-24). A gauge has a sign now (text format 3); a signed variable
        as a count and a fraction do not compile (`telemetry_refused_*`).
- [x] `random` ([guide](../libraries/core/random/USAGE.md)): a secret in one line that
      cannot be forgotten, no silent copies, and the standard's algorithms (decision 0256
      items 9 to 13). Target example: examples/random_example.cpp, with cards.hpp and
      random_no_chance.cpp: the die and the pack with a key that is made or throws,
      `std::ranges::shuffle`, and an `int` from `between(1, 6)`.
      - Holds 1: a key, a throw of the die and a shuffle are one line each.
      - Holds 2: any source of chance, a key of one's own, and one key for each purpose.
      - Holds 3: a source with nothing to give throws, and a generator is not copied by
        mistake.
      - Holds 4: the standard's algorithms and distributions take a generator.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] `generator::between` is even and defined for every range of `int64_t` (found with
        this guide, 2026-12-24: over three quarters of 2^64 the lowest third came 149,750
        times in 300,000 draws). Ranges of 2^32 values and more draw as many bits as the
        width has, again when they pass it: fewer than two draws on average. The
        alternative, Lemire's method on 64 bits, needs a 128-bit product, which 32-bit
        targets lack. It is out of line: inlined, the wide case cost `hello_web` 453 bytes
        (x86-64), and one copy of the whole saves 1,822. `between(6, 1)` stays 6 and
        `below(0)` 0, documented: an empty range of jitter is a harmless setting, and a
        panic would end an image for it.
  - [x] Decided: `generator` and `derive` do not separate themselves from a key's other
        uses (decision 0256 item 13; found by a reader, 2026-12-24). `generator(secret)`
        gives exactly `siphash24_words(secret, {0})`, `{1}` and so on, 1000 of 1000
        compared, and `derive(secret, 7)` is the pair of codes for `{7, 0}` and `{7, 1}`:
        whoever uses one key for a generator and for codes that others see gives the
        generator's future away. A constant of its own in the words that each of them
        hashes would end that. The cost: every seeded sequence changes, and with it the
        expected values of the tests that hold one. In the tree nothing is affected:
        `netstack` derives a key for each purpose, and the others use theirs in one way.
        The guide and the README say that a key has one use.
- [x] `time` ([guide](../libraries/core/time/USAGE.md)): a timer that repeats without a
      calculation of its own. Target example: examples/time_blink.cpp: the lamp, with no
      `.ns`. For: a program with a loop of its own that has to know what is due next.
      - Holds 1: `due.repeat(light, 1_s, now)`, and `egg_timer egg(clock, 30_ms)`: a clock
        converts to a `clock_ref`, and one that is gone after the call does not compile.
        (`tls::clock_ref` is another type, of the calendar's time; it is as it was.)
      - Holds 2: any clock, and nodes that live wherever the program keeps them.
      - Holds 4: the system's clock is there for Linux and Windows.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] `minutes()`, `hours()` and the literals `12_min`, `250_ms`, and
        `time::system_clock` (decision 0252 item 18).
  - [x] `time::text(took)` says `2.500 ms`, and `time::timer_queue<pot>` gives a `pot`, with
        `first()` and `move` (decision 0252 item 18).
  - [x] A `timer_node` is neither copied nor moved (decision 0252 item 21; the copy of an
        armed one copied its links, found with this guide, 2026-12-24).
  - [x] A floating value makes and scales no duration: `seconds(0.5)`, `milliseconds(1.9)`
        and `seconds(1) * 0.5` do not compile (decision 0252 item 22; they were cut to
        whole numbers in silence, found by a reader, 2026-12-24).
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
  - [x] **Where an arena's memory comes from is plain in the first program.** The owner
        (2026-12-24), on the guide: "in the arena usage sample, it has an arena pulling
        from an arena. that doesn't make any sense to me as a realistic example. the arena
        would be pulling from potentially an object/buffer pool or gheap". Claude's
        reading: `arena_memory` is no arena but the place that pages come from (a buffer
        pool, else the default heap), and `alloc::arena party(memory)` does not say so.
        Wanted: a call that names the pool or the heap where the arena is made, a name for
        `arena_memory` that no one takes for an arena, and a first program that is a real
        use (a request whose arena takes its pages from the server's buffer pool) in place
        of the badges. The other guides that make an arena follow. Decision 0251.
  - [x] `rewind` takes a mark of another arena without a word (found by a reader,
        2026-12-24): `a.rewind(fresh.mark())`, with `fresh` empty and over the same
        memory, dropped all that `a` holds. It panics; decision 0251 item 7 says which
        marks of arenas that are gone only a Debug build notices, and which nothing does.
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
    - [x] With 1000 alive the cost was the four list moves a pair (a full slab gets a free
          buffer, the current one is full, and they change places). A buffer that comes
          back to a full pool is now the next one lent, wherever it lies, and no slab
          moves (2026-12-28). GCC 14, 20 bytes: 151.8 to 107.9 instructions a pair, 18.5
          to 13.1 ns. Quiet, 20 bytes: 8.6 ns against 9.5 for `new` in `pools_bench`, 12
          to 14 against 10 in `op_fair.cpp`. The same pool code; `op_fair` finds the next
          object with a division, and with that one line changed it has 9 to 10 too. So
          about as quick as `new`, no more. An object that comes and goes costs what it
          did. Images: 226 bytes
          in kvm-x86_64's hello_web, 232 in qemu-aarch64's. The alternative, one list for
          the whole pool, would not know when a slab is empty without a search.
    - [ ] With 100,000 alive about half of the time is address translation: in pages of 2
          MiB the pool takes 26 to 28 ns for 20 bytes, in those of 4 KiB 50 to 70, and
          `new` 28. The hosted page source (`hal/linux/allocators-hosted`) gives 4 KiB
          pages; `gheap` asks for huge ones itself. To settle there, not in `pools`: when
          a source that has given out many slabs may ask for huge pages.
    - [ ] The queue of 100,000 objects of 1500 bytes: 23 to 34 ns against 17 for `new`
          (2026-12-28, quiet). Neither guess holds: the pool misses the second
          cache 1.73 times a pair and `new` 1.63, and huge pages gain about 1 ns.
    - [x] The guide's table on a quiet machine, all columns on one day (2026-12-28).
  - [x] The times of `arena_bench` and `pools_bench` before and after decision 0251
        (`1a7571b73` against `c6da6d28b`; 2026-12-25, Ryzen 9 5950X, linux-clang, load
        0.93 to 1.11): no cost shown. The arena's inline calls and `rewind` are within
        1.1%, a page 11.0 and 11.3 ns, a run 15.2 and 14.6. In `pools_bench` the short
        loops moved both ways (a fixed pool's buffer 3.6 and 4.4 ns, a paged one's 5.3 and
        4.7, an object 5.3 and 5.7, an empty pool's refusal 1.3 and 1.5), but every
        function they run has the same instructions in both programs, 32 bytes further
        along in the second. Claude's reading: that is the code's place, not 0251; a run
        with the place held equal was not made.
  - [x] `fixed_buffer_pool<0, N>` does not compile, and a pool made with a size of 0
        panics; the first use divided by zero (found by a reader, 2026-12-24).
  - [x] A buffer that is handed out starts with the free list's words, the address of
        another buffer among them (found by a reader, 2026-12-24). Decided: `try_acquire`
        does not clear them (decision 0251 item 11: 22 bytes at each inlined call, and the
        rest of the buffer would still hold old bytes). A Debug build overwrites them.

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
  - [x] `exec::run(launch)` on Linux and Windows, `exec::run(machine, launch)` on a ring, a
        port, a board's machine and the simulator: no machine of the program's own, no
        executor to make, the result returned, and all that was left waited for, in place
        of `drain` and an assertion about `timers_` (decision 0252 item 12).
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
  - [x] `exec::run` over `sim::world` spun for ever when every task waited for something
        that cannot happen. The loop now asks its blocking source (`stalled`), and the
        world panics with the seed, the time, what waits for which device since when, and
        what to look at. `world::wait` itself still returns at once: about 60 hand-written
        test loops rely on that, which is why the panic is not there.
    - [ ] The message cannot name tasks that wait for each other (an event, a queue, a
          `when_all`): it counts those of `executor::spawn`. Naming them needs a list of
          live tasks in the executor, which a program that did not ask would pay for.
  - [x] `exec::run`, `world::run` and `sim_network::run` throw `out_of_space` when their
        starter's frame is refused. `run` waited for ever.
    - [x] `examples/storage-demo` and the examples of `sdhci`, `uring` (TCP), `iocp`, `rio`
          and `ioring` end when `start_detached` finds no memory. They waited for a task
          that never began. No test refuses them a frame.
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
- [x] `simulation` ([guide](../libraries/io/simulation/USAGE.md)): a test names what must
      be true and gets the seed that breaks it, with its story (decision 0275):
      `sim::search`, `sim::test_bench`, `sim::trial`, `sim::buffers`, a live
      `datagram_network::config()`. Target example:
      `libraries/io/simulation/examples/simulation_pizza.cpp`, the guide's first program,
      without a loop or a line of its own to print. `sd` and `usb` are tested with it (a
      card, an adapter, that go at any moment); for `netstack` there is a patch
      (`plan/reviews/2026-12-27-netstack-outage.patch`).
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
        - [x] "machine: a cable that loses every tenth frame costs time and nothing else"
          (`net_config_machine.cpp`, 5 seeds): 22 of 300 ended with an exception. A user
          meets it: at 5 % loss, an ordinary bad radio, 1 start in 100 failed. The causes:
          an answer that came after the server was asked again was refused, a lone server
          was asked twice, and a DHCP server had 30 s. Of 9000 starts now 1 in 75 fails at
          10 % with IPv4 alone and 1 in 700 at 5 %; with IPv6 beside it 1 in 1100 and 1 in
          9000 (`net_config_machine_lossy.cpp`, 900 starts at 1 % and 900 at 10 %).
        - [x] Beside it, by a reader of the repair: "no such name" was remembered though
          the first name server had not said it. One function decides now
          (`dns/detail/next_question.hpp`), held against a model over 52,871 small cases
          (`dns_rule_test`; of the first 35,676 of them 3464 were wrong before). A "no"
          that is not sure is held as a failure is, 1 s doubling to 30 s
          (`dns_failures_test.cpp`): with a dead first server a program that asks for a
          missing name each second waits 2 s 117 times in an hour. Before, it waited once
          and then had an answer that could be wrong for an hour.
        - [x] After a power cut a home router gives an address at once and says SERVFAIL
          or REFUSED until its line is up: a program's first connect failed after 5 s. A
          `machine` asks again within its `patience`
          (`net_config_machine_line.cpp`).
        - [x] A hundred lookups at once on a `machine`, or a thousand, are all answered.
          Before, 14 names were found and 86 lookups ended at once with "this machine has
          no socket or buffer free". Questions share up to 12 ports, 64 leave at once and
          then one each 0.5 ms, and one question serves all who want the same name
          (decision 0281; `dns_crowd_test`, `net_config_machine_crowd.cpp`).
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
        - [x] `web::client`'s `within` begins with the call, also on a machine whose first
          address may take 40 s in a bad network, and stays so: a program that says 10 s
          has an answer or an error after 10 s, whatever was slow. The alternative, a
          time that begins when there is a network, would have no end without one. The
          guide says it ("The time limit").
        - [x] "tcp: paced transfers under loss and reordering complete, both ways, every
          seed" (`tcp_test_pacing.cpp`) holds for 3000 seeds, and runs 300. It was the
          test's own: its `harness::connect()` took a SYN from the wire that had been
          lost, where now the client's timer sends the next. "random loss and reordering
          still deliver every byte in order" (`tcp_test_basics.cpp`) held for 3000 as it
          was, and runs 300 too. Neither takes `sim::search`: `simulation` links
          `netstack`, which links `tcp`, and five of `tcp`'s test builds compile their own
          copy of it.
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
        - [x] Three more of our own, in scratch programs with 300 seeds each. Three
          computers that want one name (`mdns`; 1, 10 and 20 % loss): each time every one
          ended with a name of its own, after 13.5 s at the most. A list of two printers:
          one of them was missing in 2, 20 and 38 of 300 at 1, 5 and 10 % loss, and in 1
          and 12 at 5 and 10 % when the search took 4 s instead of 2; the guide says so
          and names `within`. 9000 pages over a kept connection (`web::client`): no wrong
          page; 0, 3 and 13 failures at 1, 5 and 10 %.
        - [x] The name servers of the simulated office (`net-config-testing`) have a script
          and a delay each (`office::add_name_server`, 2026-12-28). Three that disagree, in
          all 128 mixtures of an answer, a no, a failure and silence: the machine takes the
          word of the first that can say.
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
      - [x] `virtual_clock::move_at_each_reading`: a clock that moves on at each reading, as
        a real one does, so that code which reads the time twice and needs both to agree fails
        in the simulator (2026-12-24; `simulation_contracts_test`; it finds the service
        browser's old spin). The network tests (dhcp, dhcp6, dns, linklocal, mdns, net-config,
        netstack, ntp, web) ran once with every simulated clock moving, by 1 ns and by 1 us a
        reading: nothing hung, and what failed asks for an exact time or an exact tie.
      - Holds 1: a test is what it says of its program: one line for the world, one for
        the search.
      - Holds 3: the code under test is the same over `uring::udp_socket` (run).
      - Holds 4: the network, its weather and the memory change while a test runs, and a
        broken run is told message by message.
      - Holds 5: a thousand runs take a few milliseconds.
      - Held by the release check: `vtr/sim/stream.hpp stream_config`.
      - Held by the release check: `vtr/sim/devices.hpp datagram_config`.
      - Held by the release check: `vtr/sim/devices.hpp link_config`.
      - Held by the release check: `tests/contracts_test.cpp`.
      - Held by the release check: `tests/lifetime_test.cpp`.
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
  - [x] A function that begins with an inlined call is classed by its own file, not by the
        inlined function's: `trace_names.py` takes the outermost entry of
        `llvm-symbolizer-20 --output-style=JSON`. In optimized Clang's
        `throw_trace_awaited` seven of 63 functions had another's file, `main` among them.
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

- [x] `unwind` ([guide](../libraries/core/unwind/USAGE.md)): a backtrace from an interrupt
      handler reaches the code that was interrupted, on every target (decision 0257 items
      12 to 15). Target example: `platforms/x86_64-uefi/demo/guides_panic_demo.cpp`, which
      prints a trace and crashes; `interrupt_hook_qemu` prints one from an interrupt.
      - Holds 1: an image has it without a line of code.
      - Holds 2: there is no call that anybody could forget or get wrong.
      - Holds 3: a program that wants more takes the same walk, or the readers alone.
      - Holds 4: the interrupted code on x86-64, 64-bit Arm and RISC-V too, as on
        Cortex-M. Where a caller can be wrong, on Arm, the trace says so.
      - Holds 5: `vtr::platform::print_trace()`, for 30 lines and a function that a
        program declared by hand.
  - [x] Every web application's image prints a crash's callers too, hello-web's among
        them: `vtr_app_uefi` (`cmake/vtr-app.cmake`), which builds them all, no longer
        passes `SHORT_CRASH_TRACE` (the Linux lead agreed, `plan/claims.md`). Its cost
        (`footprint.py diff --symbols`): hello_web .text +144 and .rodata +80 bytes on
        kvm-x86_64, .rodata +160 on qemu-aarch64; web_app_uefi +128 and +64, and
        +0 and +168.
  - [ ] A guide's example prints a trace from an interrupt. The HALs have no plain call
        for "interrupt me in 100 ms": the timer belongs to the idle source, and a program
        writes to its registers, as `tests/freestanding/interrupt_hook.cpp` does.
  - [x] `tools/symbolize/symbolize.py` prints `??` for an address before the image, such as
        `#3 0x0` in a log, and names the other frames (it ended in a Python traceback).
- [x] `cxxabi` ([guide](../libraries/core/cxxabi/USAGE.md)): `std::runtime_error` in an
      image (decision 0257 items 16 to 19). Target example: examples/cxxabi_image.cpp, the
      coffee machine without exception classes of its own, which `guides_qemu` boots.
      - Holds 1: it is the language; nothing of vtr's is in the example.
      - Holds 2: a throw with no memory and no slot left ends the program with that text.
      - Holds 3: the number and the size of exceptions have no limit to set.
      - Holds 4: `throw std::runtime_error("the pump does not turn");`. Its text takes no
        memory, and another's is copied.
      - Holds 5: the example includes only `<stdexcept>`.
  - [x] An exception that is large, or thrown while others are kept, comes from memory,
        and slots are left for when there is none (decision 0257 item 18), in place of a
        setting for the slots and a build that refuses a large one.
  - [x] An exception that nobody catches in an image is named with its text before the
        panic (decision 0257 item 20; `unwind_frames_uncaught_qemu`). It costs
        hello_minimal 282 bytes on x86-64 and 333 on 64-bit Arm.
  - [ ] An exception of another runtime that its handler rethrows, and that a handler
        inside the same one catches, is never deleted (`end_catch` in
        `libraries/core/cxxabi/src/runtime.cpp`): the inner handler's end takes it off the
        list as one in flight. No image has a second runtime. Count a foreign one's
        handlers in its record, as a native one's are.
- [x] `charconv` ([guide](../libraries/core/charconv/USAGE.md)): a number's text in one
      call (decision 0253 items 1 to 8). Target example: examples/charconv_first.cpp, with
      charconv_settings.cpp and charconv_requests.cpp: the form's sum, the clock and a line
      of a server's log with no array, length or cast.
      - Holds 1: a text, `cc::fixed(sum, 2)`, is an object that holds its characters.
      - Holds 2: a text has room for every value, and the length that `format_integer`,
        `format_fixed`, `format_double` or `format_float` returns cannot be dropped
        without a warning.
      - Holds 3: the integer half links none of the other.
      - Holds 4: a `float` has conversions of its own, and the time hardly depends on the
        number.
      - Holds 5: nothing is worked around.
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
- [x] `parse` ([guide](../libraries/core/parse/USAGE.md)): a parser with none of the
      library's bookkeeping in it (decision 0253 items 9 to 13). Target example:
      examples/parse_first.cpp, with mail_text.hpp and parse_stream.cpp: the mail read by a
      `step` that decides one thing and returns.
      - Holds 1: a `step` looks, takes and returns, and the library calls it again.
      - Holds 2: a broken rule is a panic with its name, a parser says itself how far it
        looks, and one that does not say whether its text may end does not compile.
      - Holds 3: one `step` serves a whole text, pieces and a stream.
      - Holds 4: a list of buffers, a buffer that is used again, the end of the input, and a
        test of every cut.
      - Holds 5: nothing is worked around.
  - [x] Closed without the change: a `step` that hands something out and then returns
        `need_more` does so twice, and only `check_parser` finds it. Two ways to tell the
        author at once were thought through (2026-12-28), and neither was built. **An
        object between the parser and its sink** that notes a call: a sink is an `auto&`,
        and parsers use its members (`settings.set(...)` in examples/parse_settings.cpp),
        which an object in between does not have, so correct parsers would stop compiling.
        It would also speak only when a cut goes through the wrong place, which
        `check_parser` tries without a peer, and end a server where a word came twice.
        **Comparing the parser's bytes** before and after the call: `mail_text` clears a
        flag and then asks for more, which is right since it does the same again.
  - [x] Closed without the change: a program that never calls `finish()` on its feeder is
        told nothing. The feeder sees only its own end, and that looks the same for a
        program that forgot, for one whose connection broke and for one that hung up on
        its peer; a message there would be wrong for the last two, which are ordinary
        ends. What would settle it is a call that reads a stream to its end and says
        `finish()` itself. Nothing in the tree reads a stream with a `step` yet, so it
        has no user (2026-12-28).
  - [ ] The first parser of a program costs 2,246 bytes with Clang and 2,570 with GCC, not
        the 1,120 to 1,500 that the record wanted; each further one 1,119 and 470.
- [x] `wide` ([guide](../libraries/core/wide/USAGE.md)) and `wide-text`
      ([guide](../libraries/core/wide-text/USAGE.md)): numbers in and out as with the
      built-in types (decision 0253 items 14 to 17). Target examples:
      examples/wide_limit.cpp, the factorial printed, and wide-text's
      examples/wide_typed.cpp, an account's number read from the command line. A second
      reader first called `wide` an informed demo, for the `u` that each constant needed;
      `x * 10` compiles now.
      - Holds 1: `wide::text(orders)` is an object that holds its characters.
      - Holds 2: `from_text` reads all of a text or refuses it, `to` has a value only when
        the number fits, and a signed variable next to a `UInt` does not compile.
      - Holds 3: any width, on processors of 32 and 64 bits and in constants.
      - Holds 4: the arithmetic is complete, with roots and checks for what does not fit.
      - Holds 5: nothing is worked around.
  - [ ] `std::format("{}", wide::text(x))` needs `.view()`, as `charconv`'s texts do.
- [x] `fmath` ([guide](../libraries/core/fmath/USAGE.md)): the answers that people want
      from the statistics, and `float` (decision 0253 items 18 to 21). Target example:
      examples/fmath_dice.cpp, the die in one call; fmath_poll.cpp is the poll, and
      fmath_tilt.cpp for a chip without `double`.
      - Holds 1: one call each, `chi2_test(red)` and `share_interval(52, 100)`.
      - Holds 2: a question without an answer gives an empty optional, and no compiler
        option is asked for: the bounds hold without it, and are tested so.
      - Holds 3: the same functions work in constants, hosted and in an image, for lists of
        any type of number.
      - Holds 4: C's functions for `double` and for `float`, and three answers that the
        standard library does not have. The third, `compare_shares`, was "Not now" in the
        record until the guide's second reader called the guide unfinished without it.
      - Holds 5: nothing is worked around.
  - [ ] Student's t distribution, for the average of a few measurements and for the range
        of a fit's answer.
  - [ ] `fmath.hpp` split by topic, before anything else is added to it.
  - [ ] Nobody has timed the functions for `float` on a chip without `double`; phase 15's
        boards can.
- [x] `linalg` ([guide](../libraries/core/linalg/USAGE.md)): a fit in one call, and answers
      that say when they are none (decision 0253 items 22 to 25). Target example:
      examples/linalg_first.cpp, the scale with `fit_line`, an optional and a limit in
      grams; with linalg_disk.cpp, points that come one at a time, and linalg_wire.cpp, in
      which `parse`, `charconv` and `linalg` work together. A second reader first called
      it an informed demo: the guide did not say that the scale of the weights matters,
      nor where `lstsq`'s answer is.
      - Holds 1: `fit_line(readings, grams)` is called like a function.
      - Holds 2: a fit is an optional, `typical_miss()` is in the unit of the
        measurements, and `nnls` says with `full_rank` whether its answer is the only one.
      - Holds 3: any small shape, points in a list of any length or one at a time,
        constants included.
      - Holds 4: amounts that cannot be negative, solvers and a Kalman filter's update are
        more than a reader expects of one header.
      - Holds 5: nothing is worked around.
  - [ ] How wrong one new answer of a fit can be (`typical_miss()` does not say it): it
        needs Student's t distribution, which `fmath` does not have.
  - [ ] A line's fit is 1,802 bytes of code with Clang and 2,023 with GCC (x86-64, `-Os`),
        where decision 0253 hoped for about 900.
  - [x] `nnls` ends where the data fit, and `lstsq`'s rank test ignores the columns' units
        and order. Of 199,998 exact problems 20,279 were reported as not converged and 12
        were wrong (branch `math-defects`, 2026-12-24; `linalg_test`).
  - [x] A NaN, an infinity and an overflow give `finite` false in both results
        (`linalg_test`).

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 12m, net::service_browser over any network, and net::find_services, which asks once:
  - [ ] No real printer was met. It needs the owner's yes, since it asks their home
        network.
- From phase 12m, web::password lets in only who has the password that the server made, asked for by a page of the server's own, and a line has the beginning and the end of the certificate's fingerprint (decision 0266, items 1 to 11; web_server_password_test, web_server_sign_in_test, web_server_sign_in_fuzz):
  - [ ] A phone, and a browser other than Edge, have not opened the page that asks.
