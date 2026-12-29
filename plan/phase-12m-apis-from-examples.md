# Phase 12m: APIs from their examples (M5c)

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
      - [ ] No real printer was met. It needs the owner's yes, since it asks their home
            network.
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
        - [ ] A phone, and a browser other than Edge, have not opened the page that asks.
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
    - [ ] TSM-1 (`plan/reviews/2026-12-26-tls-stream-out-of-memory.md`): `tls-stream` without
          memory for its sender ends the program or hangs. The patch beside the review waits
          for the Linux lead's word (`plan/claims.md`); with it, web-server's https case for
          an empty pool comes in.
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

### Batch 3, the web stack

- [x] `json` ([guide](../libraries/formats/json/USAGE.md)): enumerations by their names
      (`json::names`, `json_names.cpp`), and memory of the right size declared from the
      struct (`json::room<plan, 512>`, `json_board.cpp`). The earlier target is
      `json_first.cpp` now (decision 0255). For: a program that takes JSON from people and
      other programs, and knows what should be in it.
      - Holds 1: no size is worked out by hand, and an enumeration is one function.
      - Holds 4: settings, lists, maps and enumerations, with a heap and without; what is
        missing (a tree, comments) is said on the guide's first page.
      - Holds 2: a mistake is one call from its line, its place and a text, and a type
        that cannot be read is named when it is compiled.
      - Holds 3: the member's type chooses the heap (`std::string`, `std::vector`) or the
        caller's memory (`std::string_view`, `std::span`).
      - Holds 5: no example reaches inside the library or works around a defect.
  - [ ] `json::names` refuses a forgotten value when it is compiled, as `list_errors` does
        (`core/detail/enumerators.hpp`); and `json_number_test` no longer names the last
        error code.
  - [x] `json::read<settings>(text)` fills `std::string`, `std::vector` and `std::map`;
        `json::members()` takes the names from the struct, and `or_default` lets a member
        with its default be absent (decision 0255 items 1 to 5).
  - [x] `place_of` and `explain` give the line and show it; `to_text` and `string_sink`
        write to a `std::string`, and `writer_options::indent` indents (decision 0255).
  - [x] `find`, `more`, `read_next`, `read_at` and `each` take parts of a text.
  - [x] `json::most_memory<T>(bytes)` bounds what a stranger's text can fill, held by
        `json_memory_test` to every byte asked of `operator new`.
  - [x] The reader hands a number out only when what ends it is there; `-3` of a cut-off
        `-3.5` was one (branch `usage-formats`, 2026-12-24; `json_reader_test`).
  - [x] `basic_writer::value` of a `__float128` does not compile, whatever the compiler's
        options (`json_gnu_test`; `log`'s is open in Batch 1).
- [x] `uri` ([guide](../libraries/net/uri/USAGE.md)): a site checked once at the start,
      and one part of an address exchanged or left out in one call; graded shippable. Its
      examples are uri_links.cpp and `uri_login.cpp` (decision 0255).
      - [x] `const uri::site home("https://shop.example/");` throws at the start for a
            misspelled address and says what is wrong with it; `home.within(link)` keeps a
            link on it (`uri_text_test`).
      - [x] `uri::with_host(link, "cdn.example")` exchanges the server; the old port, name
            and password go with the old host (`uri_text_test`).
      - [x] `uri::without_fragment(link)` in place of the example's `find('#')`
            (`uri_text_test`, `uri_links_runs`).
      - Holds 1: the first program is one call for each question, with no memory to size.
      - Holds 3: the same calls serve a server, a crawler and a board; only the memory for
        the results is the program's choice.
  - [x] `with_query`, `with_path`, `encode` and `normalize` put an address together, also
        from a span of parameters, into a `std::string` or an arena (decision 0255 items
        12 and 13).
  - [x] `same_origin` and `resolve_same_origin` say whether a link stays on the site, held
        to a real browser's answers by `uri_browser_test` (items 15 and 16).
  - [x] `explain` shows the place and the reason of a refusal, never a password (item 17).
  - [x] `text`, `host()` and `userinfo()` replace the steps through `decode` and
        `parse_authority` (item 18).
- [x] `field-coding` ([guide](../libraries/net/field-coding/USAGE.md)): `writer` cannot
      leave the buffer, and `read_integer` and `read_text` read one after another
      (decision 0255 items 19 to 22). Shippable, as a fresh reader graded it;
      `field_coding_write.cpp` is the target example. `hpack`, `qpack` and the calls that
      they use are not edited.
- [ ] `hpack` and `qpack` on `field-coding`'s `writer`, or numbers that say not to:
      `insn.py` and `footprint.py diff` of `hello_web` before and after. They still check
      sizes by hand and write through pointers. The Linux lead decides (decision 0255).
- [ ] `web-json` ([guide](../libraries/net/web-json/USAGE.md)): the API and one line that
      serves it, and an error from inside a function as readable as the library's. Target
      example: examples/web_json_target.cpp (new): today's `house.hpp` and a `main` of
      three lines. Most of what is left is `web`'s and `platforms/web-host`'s, so it waits
      for phase 12g or is agreed with the Linux lead (the questions of decision 0255).
      - `static vtr::fixed_buffer_pool<16384, 64> requests;` breaks 1: wanted `web::run`
        as a library that a program outside this repository can link, and which listens to
        this machine only unless told otherwise. First, because half of the first program
        is this.
      - `return web::insufficient_storage();` breaks 2: wanted
        `return web::problem{"no room for a ninth", ""};` with a status.
      - "Only the body's own `check()` is asked" breaks 4: wanted that each member's is,
        with its pointer, `/wishes/3/wanted`.
      - Holds 3: a list's type, its bound and a route's limit are each one word in the
        struct or the route.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] A body's `check()` is asked before the function, and what it finds is a 422 with
        its text and pointer; a public `check()` of another form does not compile
        (decision 0255 item 24).
  - [x] `std::string`, `std::vector`, `std::map` and `std::span` in a body, a full heap a
        503, and `std::vector`, `json::bounded` and `std::array` as results (items 23,
        25).
  - [x] `web::testing::ask(app, "GET", "/rooms")` tests a table without a server (item
        26).
  - [ ] A list as the whole body, `[...]`, is refused when it is compiled.
  - [ ] With g++-14 and `-fsanitize=undefined`, a table with a `{...}` path does not
        compile: "non-constant condition for static assertion", from
        `libraries/net/web/include/vtr/web/detail/table.hpp` (found 2026-12-25; Clang is
        fine). It is `web`'s, the Linux lead's.
- [ ] `http2` ([guide](../libraries/net/http2/USAGE.md)): a client whose response bodies are
      read in pieces, as `http`'s are, over the same buffers as the server; one call that
      serves a handler over both versions.
      Target example: examples/http2_target.cpp (new): the station served over HTTP/1.1
      and HTTP/2 by one call, and asked for a log of a million rows by the client, read as
      it comes, with no storage sized in advance and no buffer size chosen for the client.
      - `vtr::http2::serve(*h2, executor, executor, connections, answers, handler, h2_config,`
        breaks 1: wanted `http2::serve(listener, handler)`, the rest defaulted (as `http`'s
        item).
      - `executor.spawn(vtr::http::serve(*h1, executor, executor, connections, answers, handler, h1_config,`
        breaks 1: wanted one call for both versions, given a TLS listener.
      - `std::vector<std::byte> room(paths.size() * 65536); // each body's, 64 KiB` breaks
        4: wanted a response body read in pieces, as `http::client::read` does.
      - `vtr::paged_buffer_pool<> client_buffers{16384 + 9}; // a whole frame and its header`
        breaks 5: wanted the client taking frames in pieces as the server does, or a
        failure that says why.
      - `const char* said(http2::outcome result) {` breaks 2: wanted `to_string(outcome)`.
      - "A streamed write that finds no response buffer is not answered" breaks 5: wanted
        the stream reset, or answered 503 before its head, at once and counted.
      - Holds 3: the simulator, the pools, the limits and the handler kinds are a type or
        a field away, and the handler is `http`'s.
- [ ] `http3` ([guide](../libraries/net/http3/USAGE.md)): an HTTP/3 server that is a call
      and a certificate, its QUIC endpoint (slots, TLS factory, ALPN, stream counts) made
      by the library for HTTP/3.
      Target example: examples/http3_target.cpp (new): the station served over HTTP/3 from
      a PEM certificate and key, in about fifteen lines, with no QUIC storage, slot,
      factory or stream count written by hand, its handler's row writes gathered into
      DATA frames, and tested by one call on simulated datagrams.
      - `vtr::http3::server<udp_socket, vtr::exec::executor, station> server(` breaks 1:
        wanted `http3::serve(socket, endpoint, handler)`, the rest defaulted.
      - `struct slots {` breaks 1: wanted `quic::server_endpoint<4> endpoint(credentials,
        entropy)`.
      - `quic_config.max_streams_uni = 4; // the client's control and QPACK streams, one spare`
        breaks 5: wanted the endpoint configured for HTTP/3 by the library.
      - `constexpr std::string_view alpn[] = {"h3"}; // what a client asks for to speak HTTP/3`
        breaks 2: wanted the HTTP/3 endpoint offering "h3" itself.
      - `std::optional<signer> read_key(const char* path) {` breaks 4: wanted
        `tls::read_key_pem(text)` beside `x509::read_pem`.
      - `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))`
        breaks 4: wanted writes gathered into DATA frames, as `http2`'s response buffer
        gathers them.
      - `struct bench {` breaks 1: wanted `http3::testing::ask(handler, requests)`.
      - "It is not a client and does not push" breaks 4: wanted `http3::client`, its
        bodies read in pieces.
      - `vtr::exec::run(executor, server.serve(endpoint, stop.token()), ring);` breaks 4:
        wanted `serve`'s stop to send GOAWAY, drain the requests begun within a bound and
        close each connection.
      - `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))`
        breaks 4 a second time: wanted a bound on a response's whole time and a limit of
        connections per address in `server_config`.
      - Holds 3: the handler kinds, the limits, the heap and `server_connection` for a
        loop of one's own are a type or a field away, and the handler is `http`'s.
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
- [ ] `web` ([guide](../libraries/net/web/USAGE.md)): `web::serve<site>(state, at)` in the
      library, so that a routed program outside the tree does not repeat `http`'s setup;
      text answers formatted into the arena; state that wakes its events routes.
      Target example: examples/web_target.cpp (new): the lamps, their switch and their
      changes in thirty lines, with no pool, no `snprintf` and no polling loop.
      - `vtr::http::serve(*listener, executor, executor, requests, answers, app, config,
        stats, connections, stop.token())` breaks 1: wanted `web::serve<site>(net, home)`,
        which `web-server` has now (0261, C): the guide's first program is to use it.
      - `return std::string_view(home.lamps[id].on ? "on\n" : "off\n");` breaks 1: wanted
        a result that takes the literal.
      - `size += each.name.size() + std::strlen(": off\n");` breaks 1: wanted
        `web::text(arena, "{}: {}\n", ...)`, the size found by the writer.
      - `} else if (quiet == 150) {` breaks 4: wanted an events route that sends its own
        keep-alive comment, so a vanished client is found without code in each handler.
      - `#include <vtr/web/testing/ask.hpp>` breaks 3: wanted `ask` in `web` itself.
      - `if (!co_await loop.sleep_for(vtr::time::milliseconds(100), events.stop()))`
        breaks 4: wanted a change that wakes every listener.
      - "The reason phrase of a status that `http` does not name" breaks 2: wanted every
        RFC 9110 reason, `http`'s `reason_phrase`.
      - "A coroutine handler that streams its response" breaks 4: wanted a route that
        writes its answer in pieces, as `http`'s streaming handler does.
      - Holds 5: the examples reach into no `detail/` and work around no defect.
- [ ] `http` ([guide](../libraries/net/http/USAGE.md)): a server started from a listener
      and a handler, with named body and response types, and a client that fetches a URL
      and keeps its answer's head itself. Target example: examples/http_target.cpp (new):
      the word counter, the report and the station's two questions in fifty lines, with
      no pool sized by hand, no template over unnamed types and no arena for the client.
      - `vtr::http::serve(*listener, executor, executor, requests, answers, counter,
        config, stats, connections, stop.token())` breaks 1: wanted
        `http::serve(listener, counter)`, the rest defaulted.
      - `vtr::uring::legacy::listen(ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});`
        breaks 2: wanted the server over `uring::tcp_listener`, the throwing form.
      - `template <class Body, class Out> vtr::task<void> stream(const
        vtr::http::request_head& request, Body& body, Out& out)` breaks 2: wanted
        `http::body_reader&` and `http::response_writer&`, types a reader can look up.
      - `config.limits.max_body = 1ull << 30;` breaks 3: a body the handler reads itself is
        held to the buffered kind's 64 KiB. Wanted: a limit the handler sets for its own.
      - `vtr::alloc::arena heads{memory};` breaks 1: wanted `co_await client.receive()`, the
        head kept by the client until the next request.
      - `vtr::to_string(head.error())` breaks 2: a timeout reads `canceled`. Wanted:
        `timed_out`.
      - "connection pooling or name resolution (the composition connects the stream)"
        breaks 4: wanted `co_await http::fetch(url)`, with redirects and cookies.
      - `bool run_until(Done done)` breaks 3: wanted `http::testing::bench` with
        `talk(request)`, so a test does not write the loop of the world.
      - `if (!piece && piece.error() == vtr::io::error::connection_reset) {` breaks 3: a
        cut-off body gets the handler's answer, an empty 200 unless it writes one. Wanted:
        the server's 400 (the sub-item below).
      - `config.body_timeout = vtr::time::seconds(600);` breaks 3: one deadline for the
        whole body, spent by a slow handler too. Wanted: a bound on progress beside it.
      - `if (!co_await out.write(std::string_view(line, static_cast<std::size_t>(n))))`
        breaks 3: a slow reader is bounded per buffer only. Wanted: a bound on the
        whole response or its progress.
      - Holds 5: no example reaches into `detail/`; the cut upload's 400 is written by the
        handler, which the friction above names.
- [ ] `qpack` ([guide](../libraries/net/qpack/USAGE.md)): a table from one object, buffers
      with lengths, a section written whole, streams whose cut instructions and owed
      acknowledgments the library keeps, and the blocked-stream limit counted. Target
      example: examples/qpack_target.cpp (new): today's three responses in thirty lines,
      with a section that arrives early, and no check a copied program can leave out.
      - `qpack::dynamic_table::slot slots[table_bytes / 32];` breaks 1: wanted
        `qpack::table_storage<4096> storage;`, not copyable.
      - `const std::size_t most = qpack::encoder::max_line_size(name, value);` breaks 5:
        `encode` writes through pointers without lengths. Wanted: spans, and a refusal.
      - `std::byte* const start = lines - prefix_used;` breaks 1: the prefix comes last and
        goes first. Wanted: a section writer that returns the whole section.
      - `const auto rest = in.subspan(*applied); // a cut instruction` breaks 1: both
        streams leave a cut instruction to the caller. Wanted: the library keeps it, within
        `max_partial` and `max_instruction_size`.
      - `if (++held > offered_blocked) {` breaks 5: the decoder does not count blocked
        sections (RFC 9204 2.2.1). Wanted: it counts and refuses the one past the limit.
      - `back += browser.decoder.insert_count_increment(to_server + back);` breaks 2:
        wanted one call that writes all the decoder owes.
      - "A decoded field may point into the table" breaks 5: wanted fields copied when
        asked, or a generation a debug build checks.
      - `const char* in_words(qpack::error why) {` breaks 2: wanted `qpack::describe`, as
        the first shared item has it.
      - "The encoder inserts with static name references or literal names only" breaks 4:
        ls-qpack's sections were about half the size from the second response on (11
        octets to 21, on the guide's responses with pylsqpack 1.1.3, part of it the
        guide's choice to keep the request id out). Wanted: inserts with a dynamic name
        reference, and Duplicate.
      - Holds 3: the table's size, the blocked streams and the list size are the program's,
        each a value; no OS, no allocation.
- [ ] `quic` ([guide](../libraries/net/quic/USAGE.md)): a client and a server each one
      object over today's sockets, streams that a coroutine awaits, storage sized by the
      config, and a close reason that says itself. Target example:
      examples/quic_target.cpp (new): the thermometer and both clients in forty lines,
      with no template argument, no C-style callback and no cast.
      - `using driver = quic::driver<vtr::uring::legacy::udp_socket, vtr::exec::executor>;`
        breaks 1: wanted `quic::driver client(socket, loop, datagrams);` over
        `uring::udp_socket`, the throwing form.
      - `using storage = quic::connection_storage<4, 4096>;` breaks 1: wanted storage from
        the datagram pool's pages, sized by the config's stream limits, which today must
        agree with it by hand.
      - `std::puts("connect refused: a config the storage cannot hold, or TLS failed to start");`
        breaks 2: wanted `invalid_argument` naming the limit, where `connect` says false.
      - `// in this coroutine's frame, which the connection and the session alone make 50 KiB.`
        breaks 5: wanted a connection small to hold, its state in its storage.
      - `static quic::tls_session* make(void* self, std::size_t i) noexcept {` breaks 1:
        wanted `quic::server server(socket, loop, {.slots = 2, .tls = scfg});`.
      - `while (c.poll_event(e)) {` breaks 1: wanted `auto stream = co_await
        connection.open_stream();` and `co_await stream.read_all(answer)`, beside the
        handler.
      - `answer.append(reinterpret_cast<const char*>(got.data()), *n);` breaks 1: wanted
        `c.read_text(stream, answer, fin)`.
      - `vtr::tls::alert_name(static_cast<vtr::tls::alert>(why.code - 0x100)));` breaks 2:
        wanted `why.describe()`, "TLS refused by us: bad_certificate".
      - "0-RTT, NEW_TOKEN issuance" breaks 4: wanted `client_tls::config{.early_data =
        true}` with a ticket.
      - Holds 3: the same connection runs over the harness's lossy link with the TLS
        double, and the driver takes any `io::datagram_socket`.
      - Held by the release check: `vtr/quic/connection.hpp config`,
        `vtr/quic/endpoint.hpp endpoint_config`, `tests/adapter_test.cpp`,
        `tests/codec_test.cpp`, `tests/connection_test.cpp`, `tests/endpoint_test.cpp`,
        `tests/misbehaviour_test.cpp`, `tests/protection_test.cpp`,
        `tests/recovery_test.cpp`, `tests/tls_test.cpp`.

### Batch 4, the network stack, lower layers

The five components below have one shape (decision 0240). `netstack` was another session's
and is not changed, so nothing that is new here is used by an image yet.

- [ ] `netstack` calls what `ip`, `udp`, `tcp` and `ethernet` have now, and its own copies
      go. Decision 0240 lists them ("`netstack`'s copies"). Each step is measured on
      `hello_minimal` and `hello_web`.
      - [ ] `make_isn`, `make_ts_offset` and `isn_hash6`: `tcp::make_first_numbers`.
      - [ ] `send_reset6` and its IPv4 twin: `tcp::refusal`.
      - [ ] The pseudo-header sums in `stack_udp6.cpp` and `stack_tcp6.cpp`: `udp::finish`,
        `udp::write_header`, and `tcp::parse` and `tcp::write_packet`.
      - [ ] The source checks before an ICMP error: `can_answer`.
      - [ ] The ARP steps of `send_ipv4`: `ethernet::resolver`, by its `find_hop`.
      - [ ] Both reassembly tables: `ip::fragment_table` with a store of leases, once it costs
        less. Tried with the IPv6 table alone on `kvm-x86_64`, it adds 1636 bytes to
        `hello_web` (decision 0240, "Evidence").
      - [ ] Then the overloads with a `bool` and loose ports in `ip`, `udp` and `tcp` go.
- [ ] `netstack` ([guide](../libraries/net/netstack/USAGE.md)): a time limit, received
      text and a machine put together are each one line. Target example:
      examples/netstack_board.cpp (new): a board that serves its page and sends its
      readings, its card, frames, pools and stack one declaration, each wait with a limit
      in its own call, with no cast to read text and no check before `append`.
      - `const exec::executor::deadline limit(loop, late, loop.now() + vtr::time::seconds(5));`
        breaks 1: wanted `co_await guest.read(std::move(request), loop.within(5s))`.
      - `const std::string_view text(reinterpret_cast<const char*>(head.data()), head.size());`
        breaks 1: wanted `request.text()` (shared with every guide that reads text from a
        lease).
      - `if (reply.tailroom() < hello.size())` breaks 2: wanted `if
        (!reply.try_append(hello))`; `append` asserts, so an empty pool is a panic unless
        checked first.
      - `stack({.secret = secret, .mac = mac, .ip = {address, 24, {}}}, limits, clock, frames,
        {})` breaks 2: wanted a `net::machine<card_type>` holding the card, its frames and
        the TCP pools, built from the configuration and the limits.
      - `small_stack::table_bytes<small_stack::protocols>(limits)` breaks 1: wanted
        `small_stack::table_bytes(limits)`.
      - `network.limits.connections = 2; // the laptop's own table: two connections at once`
        breaks 3: wanted `network.add_host(9, {.connections = 2})` in `simulation`'s
        `sim_network`.
      - "is not refused at once, and an address resolution that fails is reported to
        nobody" breaks 4: a defect, open in phase 12g ("From the netstack guide").
      - Holds 5: no example reaches into `detail/` or works around a defect; the 183 s
        lines of `netstack_trouble` show the defect as it is.
      - Held by the release check: `vtr/net/stack_config.hpp ipv6_config`,
        `vtr/net/stack_config.hpp stack_config`.
      - Held by the release check: `tests/ipv4_test_config.cpp`,
        `tests/ipv4_test_icmp.cpp`, `tests/ipv4_test_pmtu.cpp`, `tests/ipv4_test_tcp.cpp`,
        `tests/ipv4_test_udp.cpp`, `tests/ipv6_test_groups.cpp`,
        `tests/ipv6_test_icmp.cpp`, `tests/ipv6_test_mld.cpp`, `tests/ipv6_test_nd.cpp`,
        `tests/ipv6_test_slaac.cpp`, `tests/ipv6_test_tcp.cpp`, `tests/ipv6_test_udp.cpp`,
        `tests/steering_test.cpp`, `tests/tso_test.cpp`.
      - [ ] `examples/netstack_example.cpp`, frames in and out by hand, is the only check
        of a TCP segment to a stack without TCP (protocol unreachable) and of a fragment
        to one without reassembly; it stays as the program `netstack_udp_only` gates until
        a test of `netstack_ipv4_test` checks both and `netstack_sensor` takes the gate.
- [ ] `ethernet` ([guide](../libraries/net/ethernet/USAGE.md)): a frame is one call, and the
      way to an IPv4 neighbour another; IPv6 has none yet. Target example:
      `examples/ethernet_send.cpp`.
      - "`resolver` is for IPv4 only" breaks 4: wanted a resolver for IPv6 with the same
        calls (RFC 4861 7.2 and 7.3: solicitations, unreachability detection, router
        flags). `netstack` has one inside.
      - Holds 1: an answer, a question and a packet are one call each.
      - [x] `write_arp_reply`, `write_arp_frame` and `write_frame` write the whole frame and
        refuse a buffer that is too short (2026-12-24).
      - [x] `ethernet::resolver` says "send to this machine", "wait" or why not, and gives
        the questions to send (2026-12-24).
      - [x] `io::format(mac, chars)` (2026-12-24).
      - [x] VLAN tags: `write_frame` with a `vlan_tag`, and `parse_tag`. Not in `header`,
        which `netstack` parses for each frame (2026-12-24).
      - [x] `lookup` gives an expired neighbour's MAC address for as long as it is asked
        again, 4 s at most (RFC 4861 7.3.3's way, and Linux's), so a constant sender does
        not stall once a minute (2026-12-24).
      - [x] An entry that is being resolved is never evicted, so each one is answered or
        reported by `service`. `want_request` starts at most half of the entries, so that
        addresses that nobody has do not push out the neighbours in use (2026-12-24).
      - [ ] `netstack`'s comments at `drop_orphaned_pending`'s calls (`stack_frames.cpp`,
        `stack_input.cpp`) speak of evicted resolutions. There are none now: the call in
        `stack_frames.cpp` drops the frame of an address that was refused, and the one in
        `stack_input.cpp` finds nothing.
      - Holds 2: the fields are named as people name them, and a refusal has one meaning.
      - Holds 3: the size and the times are a number and a `config`, and the caller has the
        clock and the device.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/ethernet/ethernet.hpp config`.
- [ ] `ip` ([guide](../libraries/net/ip/USAGE.md)): graded shippable (2026-12-24): whole
      packets and pings of both families by the same names, and nothing left to know by
      offset. Target example: `examples/ip_ping.cpp`. Open are a test in `netstack` and what
      the release check holds.
      - [x] `parse_echo`, `write_echo`, `quoted_echo` and `icmp::seal` in place of message
        bytes (2026-12-24).
      - [x] `ip::verify` in place of `true`, and one `ip::error` with `describe`
        (2026-12-24).
      - [x] `net.can_answer(from)` and `v6::can_answer(from, me)` (2026-12-24).
      - [x] `subnet_broadcast()` is 255.255.255.255 on a /31 or /32, where a link has no
        address of its own for that (RFC 3021 2.2), so none of `netstack`'s four
        comparisons takes the peer for it (2026-12-24).
      - [ ] `netstack` has no test on a /31: that the peer is answered, and its address
        never sent to as a broadcast.
      - [x] `nd::parse_ns`, `parse_na`, `parse_ra` and `parse_redirect` refuse every type
        but their own (2026-12-24).
      - [x] The writers of whole packets refuse a buffer that is too small (2026-12-24).
      - [x] `ip::reassembler`, and `ip::fragment_table` for memory of the program's own
        (2026-12-24).
      - [x] The comments at the head of `ipv4.hpp` and at `error_info::transport` say what
        is so (2026-12-24).
      - Held by the release check: `vtr/ip/ipv4.hpp interface_config`.
      - Held by the release check: `tests/ipv6_test.cpp`.
- [x] `udp` ([guide](../libraries/net/udp/USAGE.md)): graded shippable (2026-12-24): a
      whole packet from a line of text, for both address families, and one read again with
      the reason for each refusal. Target example: `examples/udp_report.cpp`.
      - [x] `udp::write_packet`, and `udp::write_headers` for data that lies elsewhere.
      - [x] Endpoints in place of loose addresses and ports.
      - [x] `udp::parse(*outer, ip::verify::yes)`, whose error says why, and `checked`,
        false when the sender made no checksum.
      - [x] `ip::offload` in every writer.
      - [x] IPv6 by the same names.
- [ ] `tcp` ([guide](../libraries/net/tcp/USAGE.md)): graded shippable (2026-12-24): the
      network around a connection comes with it. Target example: `examples/tcp_page.cpp`
      with the server that it runs, `examples/page_server.hpp`. Open is only what the
      release check holds.
      - [ ] `tcp_web` serves one visitor at a time: one who connects and says nothing
        keeps the others out for 20 s, and a request with bare LF line ends gets no answer
        (tried, 2026-12-26).
      - [x] `tcp::testing::line`, which the tests' `harness` is made of (2026-12-24).
      - [x] `open_active(secret, me, peer, now)` and `open_passive` with the same, by
        `make_first_numbers` (2026-12-24).
      - [x] `ts_offset` has no default, so that forgetting it does not compile
        (2026-12-24).
      - [x] `tcp::write_packet(room, connection, out, from, to)`, and `tcp::refusal(segment)`
        (2026-12-24).
      - [x] A connection that ended has no timer left, whichever way it ended, and `abort`
        sends one reset; a second `abort` no longer takes back a reset that was not taken
        yet (2026-12-24).
      - [x] Keep-alive asks a peer in every state that has one, FIN-WAIT-2 included, and
        counts only what goes out. The same defect in the persist timer, unsent window
        probes counted with nothing left to send, is fixed too (2026-12-24).
      - [x] `limited_connection` has `close(now, limit)`, which reads and drops until the
        peer has ended its side, and `give_up_at`. Not `config::give_up_after`, of which
        every connection would keep a copy (2026-12-24).
      - Held by the release check: `vtr/tcp/tcp.hpp config`.
- [ ] `phy` ([guide](../libraries/net/phy/USAGE.md)): a link that is followed by the
      library. Target example: `examples/phy_follow.cpp`.
      - [x] `port.wait_for_link(clock, 5s)`; a task has a loop of three lines, with its
        executor's sleep (`examples/phy_task.cpp`) (2026-12-24).
      - [x] A PHY that is gone is `absent` from every call of `c22_phy` and `c45_phy` but
        the raw `read` and `write`, for no more reads while it is there (2026-12-24).
      - [x] `phy::link_follower`, which `examples/web-app/gem_link.hpp` uses. A PHY that
        lost its power is a link down there now, and is started again when it is back
        (`m1_sim_gem_phy_loss`) (2026-12-24).
      - [x] `c45_phy::status()` identifies the PHY by itself the first time (2026-12-24).
      - [x] `phy::describe(error)` (2026-12-24).
      - [x] `<vtr/phy/testing/sim_mdio.hpp>` (2026-12-24).
      - [ ] The include paths to `libraries/net/phy/tests` in `hal/cadence/CMakeLists.txt`
        and `examples/web-app/cmake/kernel.cmake`, and their two entries in
        `tools/check-deps/foreign-includes.json`, are needed no more.
      - "Vendor registers, PHY interrupts" breaks 4: wanted a place for a board's own step,
        when the first board needs one (phases 15 and later).
      - [x] The link before a restart of negotiation is not reported after it, though the
        PHY's registers hold it until the new one has begun (2026-12-24).
      - Holds 1: finding a PHY and starting it are one call each.
      - Holds 2: an error has a text, and a mode is a speed and a duplex by name.
      - Holds 3: a bus is any type with two functions.
      - Holds 5: no example reaches inside the library or works around a defect.

### Batch 5, the network services

- [ ] `dns` ([guide](../libraries/net/dns/USAGE.md)): a resolver made in one line that asks
      whom the machine asks, outcomes with texts, and no waiting for a server that is known
      to be dead. Target example: `hal/linux/dns-linux/examples/host.cpp`: the `host` of
      today's first program, `localhost` and the names of `/etc/hosts` included.
      - [x] On Linux `dns::system_resolver` of the new `dns-linux`, and on the native stack
        `net::resolver` of `net-config`, are a line to make and ask whom the machine asks
        (decision 0248; 2026-12-24; `dns_linux_test`, `net_config_test`).
      - [x] `dns::describe` for `status` and `connect_status`, which has `no_resources` now
        (2026-12-24; `dns_words_test`).
      - [x] `resolve(name, dns::family::ipv4, limit, stop)`: the name copied at the call, no
        record type that is no address, a limit without a deadline object (2026-12-24;
        `dns_words_test`).
      - [x] `dns::silent_last`: a dead server is asked last. Not "starts with the server that
        answered last": a company's first server knows names that the second does not
        (2026-12-24; `dns_order_test`).
      - [x] A reader for a hosts file, and `localhost`: `find_in_hosts`, `known_here`
        (2026-12-24; `dns_hosts_test`).
      - `vtr::uring::legacy::udp_socket_source sockets{vtr::uring::udp_socket_source{&ring}};`
        breaks 1: wanted `vtr::uring::udp_socket_source sockets(ring);`, once the resolver
        converts to decision 0096 (phase 13j, E9).
      - "Lookups must end before their resolver" breaks 2: wanted the resolver's own
        assertion, which names the lookup, in place of the buffer pool's. The two finished
        forms have one, `lookups_ == 0`.
      - `vtr::exec::executor::deadline limit(loop, stop, loop.now() + vtr::time::seconds(seconds));`
        breaks 1: wanted `connector.connect(host, port, vtr::time::seconds(10))`.
      - "merging concurrent identical lookups" breaks 3: wanted one query, for whose answer
        the later lookups wait. It is a security item, in phase 11d.
      - "in which the Linux sockets wait for TCP": wanted no frame from the default pool in
        a connect whose frames are the caller's. `uring::connect`
        (`hal/linux/uring/include/vtr/uring/net.hpp`) is a coroutine that takes no
        allocator.
      - `struct test_network {` breaks 4: wanted `dns::testing::network office;`.
      - [x] The `search` line in `system_resolver`, for a name without a dot; `resolver` and
        `net::resolver` complete none, and the guide's table says so (2026-12-24;
        `dns_linux_search_test`, `dns_search_test`).
      - [x] A server that no query can be sent to costs a lookup no time under `silent_last`;
        it took 2 s, an IPv6 server on a machine without IPv6 for one (2026-12-24;
        `dns_order_test`).
      - [x] One base for `net::resolver` and the two `system_resolver`s:
        `dns::machine_resolver` and `dns::searching_resolver` (2026-12-24).
      - "(4) addresses per answer" breaks 4: wanted `found.dropped`.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/dns/resolver.hpp config`.
- [ ] `dhcp` ([guide](../libraries/net/dhcp/USAGE.md)): a client that a program can ask to
      wait for an address, and why there is none. Target example:
      `libraries/net/net-config/examples/coffee_machine.cpp`: the coffee machine of today's
      test, with its test, in sixty lines: no class for the address, no counters compared, no
      server written.
      - [x] On the native stack `net::leased_address` (decision 0248) waits, says why there is
        no address, clears its hook, copies the host name and brings a server for tests
        (2026-12-24; `net_config_test`). The client did not change.
      - `auto socket = vtr::net::legacy::udp_bind(machine, dhcp::client_port);` breaks 1:
        wanted `dhcp::client client(machine, loop, host, buffers, {.seed = secret});`, once
        the client converts to decision 0096 (phase 13j, E9).
      - `{.seed = secret, .hostname = "coffee-machine"});` breaks 2: wanted a copy of the
        name's 63 bytes.
      - `start("the server has lost its records:");` breaks 3: wanted
        `config::reboot_attempts`, apart from `request_attempts`.
      - "Only the first name server of a lease" breaks 4: wanted `lease.dns_servers()`.
      - [ ] `dhcp_watch` tells its address while the cable is out: the server had answered,
        the cable went at 3 s, and the address came at 5.9 s (`tools/netns/cable_trial.py`,
        2026-12-27, one run). Not looked into. A guess: the probes for another user of the
        address (RFC 2131, 4.4.1) go out unheard and count as "nobody has it". To settle:
        should a client wait for its link before it calls an address its own, and does
        `net::leased_address` do the same?
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/dhcp/dhcp.hpp config`.
- [ ] `dhcp6` ([guide](../libraries/net/dhcp6/USAGE.md)): a client that says when its
      address may be used, and why there is none. Target example:
      `libraries/net/net-config/examples/coffee_beans.cpp`: one coffee machine for both
      families, which orders from a shop that it knows by name, with its test, no server or
      router written.
      - [x] On the native stack `net::any_address6` (decision 0248) waits until the address may
        be used, says why there is none, has the routers' name servers too, clears its hooks
        and brings a server and a router for tests (2026-12-24; `net_config_test`,
        `libraries/net/net-config/examples/sensor_on_ipv6.cpp`). The client did not change.
        By hand against dnsmasq (`libraries/net/net-config/tests/README.md`).
      - [ ] When the cable comes back while the address is still being checked, the client
        goes from `checking` to `confirming` and stays `bound()`, so the guide's
        `has_address` says yes for up to 11 s too early (read in the code, not run).
        Wanted: the client says itself whether the address may be used.
      - `auto socket = vtr::net::legacy::udp6_bind(machine, dhcp6::client_port);` breaks 1:
        wanted `dhcp6::client client(machine, loop, host, buffers, {.seed = secret});`.
      - "stored leases across restarts" breaks 4: wanted `dhcp`'s `lease_store`.
      - Holds 2: what the client meets has a counter with a name, and `net-config` the words.
      - Holds 3: the socket, clock, host, buffers and frames are the program's to choose.
        Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/dhcp6/dhcp6.hpp other_config`,
        `vtr/dhcp6/dhcp6.hpp config`.
- [ ] `mdns` ([guide](../libraries/net/mdns/USAGE.md)): a name in one line, and a way to
      find others. Target example:
      `libraries/net/net-config/examples/coffee_and_neighbors.cpp`: a coffee machine that
      gives itself a name, finds the grinder and follows the printers, with its test, in
      sixty lines, no class for the name or the search written.
      - [x] On the native stack (decision 0248) `net::machine_name` binds the port, joins the
        group, copies the services, throws with the `mdns::text_error` of a bad text, says
        why there is no name, and finds a neighbor's address. `net::service_browser` tells of
        each service that comes, moves or goes. The office for tests has neighbors that are
        switched off or lose their power (2026-12-24; `net_config_test`,
        `mdns_browse_test`). Of the responder only the hook `heard` is new.
      - [x] `config::reclaim_after` is refused in decision 0248: two machines with one name
        would take turns.
      - [ ] `mdns_first`, and `linklocal_first` with it, live on without a word when their
        device is deleted (`ip link del tap0`; tried, 2026-12-26). Wanted: the program
        ends and says so.
      - `class name_tag {` breaks 1: wanted a responder that takes its socket whole and
        throws its failures, with the conversion to decision 0096 (phase 13j, E9).
      - `if (!names.set_services(web_page)) {` breaks 2: wanted an exception that names the
        text, as `net::machine_name` throws, with the same conversion.
      - [x] Numbers from a quiet machine, in the READMEs: `mdns_bench` (a flood of
            invented
        services, 573 ns each), `net_config_bench` and `net_config_testing_bench`
        (2026-12-25).
      - [ ] The stack tells nobody of an IPv4 address, so a name and a lone browser look each
        second: an event in `netstack` like `set_ipv6_events`, the Linux lead's.
      - [ ] `receive_from` of the native stack with an empty lease takes the datagram, gives no
        bytes of it and says success, where `no_buffer_space` is expected (found 2026-12-24;
        `net-config` looks at its lease first). The Linux lead's.
      - [x] The browser finds what has IPv6 alone, and has the texts of a service (TXT):
        `neighbors`, decision 0261 (G).
      - Holds 3: the socket, clock, buffers, frames and times are the program's to choose.
      - Holds 4: a name, its services and the search for others, with `net-config`.
      - Holds 5: no example reaches inside the library.
      - Held by the release check: `vtr/mdns/responder.hpp config`.
- [ ] `neighbors` ([guide](../libraries/net/neighbors/USAGE.md)): new with decision 0261
      (G). An address that prints by itself, and an endpoint that knows its link.
      Target example: examples/printers_target.cpp (new): prints the printers and connects
      to each, also to one that has a link-local address alone.
      - `vtr::io::text(printer.address).c_str());` breaks 1: wanted `printer.address);`.
      - "A connection to a neighbor that has a link-local IPv6 address alone" breaks 4:
        wanted an endpoint that knows its link (EPZ-01).
      - Holds 2: a list, a change and an error each say what they are, and what stands in
        the way is a sentence that a person can act on.
      - Holds 3: how long, how many, which links, and a network of the test's own are an
        option or a type away.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `linklocal` ([guide](../libraries/net/linklocal/USAGE.md)): an address from a server
      or one's own, in one object. Target example:
      `libraries/net/net-config/examples/router_comes_later.cpp`: today's hour with a router
      that comes and goes, in twenty lines, no class written.
      - [x] `net::any_address` (decision 0248), which also tells the server to answer to all
        (2026-12-24; `net_config_test`). The guide's own class is gone.
      - [ ] `platforms/web-host` still has its copy (`native_link_local.hpp`,
        `link_local_dhcp_host`): the Linux lead's, with decision 0248's table "What waits
        for the Linux lead".
      - `vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);`
        breaks 2: wanted that `net::link_local_host_adapter` does it, or that the agent
        tells of its absence.
      - `machine.set_address_lost_hook(nullptr, nullptr);` breaks 2: wanted that the host
        adapter sets the hook and takes it back, as `net-config`'s
        `vtr::net::address_loss_report` does.
      - Holds 1: the agent alone is an object, a hook and one `run`.
      - Holds 3: the host, clock, secret and waiting times are the program's to choose.
      - Holds 4: the agent claims, defends and replaces; beside a server, `net::any_address`.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `ntp` ([guide](../libraries/net/ntp/USAGE.md)): a client that asks `pool.ntp.org` and
      reads the system clock without a line of the program's, and objects that copy what
      they are given. Target example: examples/ntp_target.cpp (new): today's first program
      by name, in twenty lines, and a program whose clock the full client steers without a
      callback written.
      - `const vtr::ntp::server_config config{.seed = vtr::random::key{host, 7}};` breaks
        5: `client` and `server` keep a pointer to their config, so `{.seed = key}` in the
        call compiles and the server then drops every request (found writing the guide;
        README hazard "A config passed as a temporary is dropped"). Wanted: the config
        taken by value, as `full_client` and `pool` take theirs, or the rvalue overload
        deleted. First, because it is a silent failure.
      - `struct system_clock {` breaks 1: wanted `vtr::ntp::system_clock`, the system's
        UTC through the leap table, for Linux and Windows.
      - `const char* in_words(ntp::query_error why) {` breaks 2: wanted
        `ntp::describe(found.error())`, as the first shared item has it.
      - `std::puts("usage: ntp_first ADDRESS");` breaks 3: a name takes a `dns::resolver`, a
        `dns::named_endpoint` and `run_named`. Wanted: a client given a resolver once, and
        `client.query("pool.ntp.org")`.
      - `auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::any(), 0});` breaks
        1: wanted the socket without `legacy`, with the conversion to decision 0096 (phase
        13j, E9).
      - `vtr::exec::run(loop, ask(ring, loop, {*address, ntp::port}, secret, status), ring);`
        breaks 1: wanted `exec::run` that returns a `task<int>`'s value (the executor's).
      - `clock.steer.apply(change, clock.raw.tai_now());` breaks 1: wanted a
        `ntp::disciplined_clock<Raw>` that `full_client` steers itself.
      - `ntp::duration::ratio(-5, 2)` breaks 2: wanted `ntp::duration::seconds(2.5)`;
        `from_seconds` is in `filter.hpp`.
      - `const ntp::query_error ended = co_await client.run({addr(2), ntp::port}, &heard, &log, stop);`
        breaks 2: `run` says nothing of a poll without a sample. Wanted: a callback with
        its `query_error`.
      - "A full client whose clock is before 1972 sends nothing" breaks 2: wanted a count
        and an event.
      - "A long outage makes the next poll late" breaks 4: wanted a `max_poll_interval`
        default that recovers within the hour.
- [ ] `net-config` ([guide](../libraries/net/net-config/USAGE.md)): a device's program
      needs a board that somebody else wrote. Target example: `examples/fridge/image.cpp`:
      the fridge's `main` without a header of its own for the PC below it.
      - "a board that comes with the library" breaks 4: wanted `static platform::pc pc;`,
        slice 5's other half (the Linux lead's files).
      - [x] The PC as a board on a TAP device was five copies in the examples of
        `net-config`, `dhcp`, `dhcp6`, `linklocal` and `mdns`, 564 lines together. It is
        `desk-board` now (decision 0271), and each program shows the network stack that it
        makes: the seven programs with their headers had 909 lines, and have 463;
        `fridge_first` had 135 with its header, and has 16.
      - Holds 1: the device's own code is `report`, and it is the one that runs on Linux.
      - Holds 2: each failure says in words which part is missing.
      - Holds 3: the parts can be taken alone, and a test's office takes the same program.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `desk-board` ([guide](../hal/linux/desk-board/USAGE.md)): a device's program that
      moves from the desk to its board with one line. Target example:
      `hal/linux/desk-board/examples/plant_pot_image.cpp`: the pot's image with a board
      that nobody has to copy.
      - `static pc_board<vtr::e1000::e1000e_chip> board; // one with an Intel network card`
        breaks 4: wanted `static platform::pc board;` from a library, as `net-config`'s
        item above wants it.
      - Holds 1: a `main` is the board and the device, and a trouble is a sentence with
        its cure.
      - Holds 2: each refusal at the start is an error of its own, and names what to type.
      - Holds 3: the card, the switch and the board can be taken alone, and the simulated
        office takes the same program.
      - Holds 5: no example reaches inside the library or works around a defect.
      - [ ] `netstack` keeps its IPv4 neighbors when the cable was out for less than
        `cable_patience` (`v6` marks its own as old in `stack_ask_routers.cpp`). With
        another machine at the old address (here a TAP device made again, on a board a
        router that was changed) the first answer takes 5.12 s: asked at once 0.03 and
        0.21 s, asked a second later 5.12 s twice. A PC has it too (2026-12-27,
        `plant_pot_uefi` on QEMU's e1000e behind a TAP device, the cable out by
        `set_link`, one run each; the seconds until curl on the new neighbor had the
        page):

        | Cable out for | Asked after its return | Another machine there | The same one |
        |---|---|---|---|
        | 2 s | at once | 0.69 s | 1.03 s |
        | 2 s | 1 s | 5.12 s | 0.01 s |
        | 2 s | 3 s | 3.01 s | 0.01 s |
        | 6 s | at once | 0.61 s | 1.02 s |
        | 6 s | 1 s | 5.14 s | 0.01 s |
        | 6 s | 3 s | 3.01 s | 0.01 s |

        Wanted: ask for each neighbor again when the cable is back.
      - [ ] Linux turns a device off a moment before it deletes it. A program that looks
        between the two says "tap0 is down. Turn it on: ...", which cures nothing, and
        right after it "there is no tap0. Make it: ...". Seen once, on a busy machine
        (2026-12-27); `plant_pot_first.py` passes over that line. Wanted: `down` is told
        when a second look, some 100 ms later, finds it so still (`network_card` has no
        timer of its own).
      - [ ] A device that is another user's (`not_allowed`) has met no real second user: a
        namespace here has one.
      - [ ] The guide's lines with `sudo`, outside a namespace, and a browser there, have
        not been typed.
- [ ] `net-config-testing` ([guide](../libraries/net/net-config-testing/USAGE.md)): an
      office that ends a test by itself, and whose cable is a part of it. Target example:
      `libraries/net/net-config-testing/examples/office_unplugged.cpp`: the ticket
      machine's own cable is pulled and plugged in again, on a cable that loses frames, and
      the test ends in one line.
      - [x] `std::abort();` at the end of a test broke 5: `office.finish(stop);` stops the
        tasks, waits, and ends the program with a reason when one stays (2026-12-25).
      - `o.network.seg.config().loss = 0.1;` breaks 2: wanted `o.cable.loss = 0.1;`.
      - [x] "pulling the program's own cable" broke 4: `office.unplug();` and
        `office.plug_in();` (2026-12-25).
      - [x] The defects that the guide's second reader found by reading, each shown by a
        test first: a refused neighbor leaves no machine with an address behind;
        `laptop_finds` throws `invalid_argument` to its caller; the 31st neighbor is
        refused, a neighbor skips a number that is taken, and `office.add_machine(100)`
        refuses one (2026-12-25; `net_config_testing_test`).
      - [x] A task that goes round without waiting is a panic that says so, after a million
        turns without the clock moving (2026-12-25).
      - [ ] A task that never gives the loop a turn still hangs the test: nothing outside
        it runs. A limit of the test's own ends it.
      - [x] The benchmark's number in the README holds with `pluggable_card`: 57 µs again
        on a quiet machine (`net_config_testing_bench`, 2026-12-25).
      - [ ] `simulation`'s `network.add_host` refuses a number that a host of the network
        has: today only the office checks, for its own machines (the 12m hosts-table
        self-review, 2026-12-25).
      - Holds 1: an office is one line, and so is each trouble.
      - Holds 3: seeds, limits, manners and the time between them are the test's to choose.
      - Holds 4: the bad days of the server, the neighbors and the machine's own cable are
        each a line, and what such a test cannot tell is in the guide.
      - Holds 5: no example reaches around a defect, and a test ends in one line.


- [ ] `crypto` ([guide](../libraries/security/crypto/USAGE.md)): a file locked and a
      message checked in one line each, in which the nonce, the comparison and the source
      of chance are nobody's choice. Target example: examples/crypto_backup.cpp, and
      examples/crypto_webhook.cpp: both are the programs that this item asked for.
      - [x] `if (!chance.fill(nonce))` broke 5: `crypto::box(key, chance).lock(name, content)`
            draws it (0242 item 2), and a key cannot be empty (item 1).
      - [x] `return crypto::equal(right, *sent); // not ==, see below` broke 5:
            `hmac<sha256>::verify(secret, body, tag)` (0242 item 4).
      - [x] A secret kept in a file by a program without a network: `secrets`, with
            `secrets-linux` and `secrets-windows` (decision 0279). A key is read, or made
            and kept, in one call; `crypto_backup`, `x509_device`, and the key of a web
            server on `net-linux` and `net-windows` are kept by it (2026-12-28).
        - [x] `net-windows` says whether others can read or change a server's key, and the
              web server prints the two `icacls` lines that help; a test types them, for a
              path and an account's name with spaces (2026-12-28).
          - [ ] Not tried: the lines for a disk without rights, and for a file of another
                user of the computer.
        - [x] One lock for `net-windows` and `secrets`: `secrets::lock`, whose file stays in
              the folder (2026-12-28).
        - [ ] The case of `secrets_windows_test` that makes symbolic links has not run: it
              takes an administrator or Windows' developer mode.
        - [x] Closed without the change: a refusal that names its file. It would need an
              exception class that owns a string, and decision 0096 lets a library derive
              none. `catch (const state_conflict&)` is the contract, and a comfort in
              `main` is not worth its first exception. The guide says to name the path
              before the `try` and to print it, as its programs do (2026-12-28).
        - [x] Tests run the mends that messages name, and then the program again:
              `chmod 600` in `secrets_key.py`, the `icacls` lines in
              `secrets_windows_test`. `crypto_backup.py` starts its program from two
              folders (2026-12-28).
          - [ ] `chown USER FILE` and `icacls FILE /setowner USER`, which a refusal names
                for another user's file, are run by none: they take an administrator.
        - [x] The first page of the guide has `path_for`, `read_or_make_key` and `read_key`
              alone, with a thermometer that signs its readings (`secrets_key`); the other
              names come behind it (2026-12-28).
        - [ ] The stores that systems have for passwords (Windows' DPAPI, the Secret
              Service of a Linux desktop).
      - [x] A file locked with a passphrase: `passphrase_box`, over Argon2id (RFC 9106),
            whose memory the caller can give, and BLAKE2b (decision 0279, 2026-12-28).
        - [x] A vault is the guide's program for it, `crypto_vault`: the passphrase is
              asked for twice when the file is made, after a sentence that a forgotten one
              cannot be recovered, and nothing of it is on the command line or the screen;
              `secrets::lock` and `secrets::replace` are around each change. Its test
              types carelessly, from two folders and in two windows (2026-12-28).
      - [x] A user's password is kept as a line of text, and checked at a login, in one
            call each: `crypto::keep_password` and `check_password`, in the form that
            Argon2's reference implementation writes. In a server `passwords::keeper` does
            both in slices of half a millisecond, one login at a time (decision 0282,
            2026-12-28). `web-server` does not use it: decision 0266 item 3 is where that
            is decided.
        - [ ] A line of another cost takes another time: one with more memory than the
              keeper has says "no" in 70 ms where a name that nobody has takes 30, and in
              36 when the keeper was given memory for it. The guide and the README say so
              (`passwords`, "Known hazards").
        - [ ] A large block of memory goes back to the system in one call, and the loop
              stands still for it: 19 ms for 256 MiB, only for a line with more memory
              than the keeper has. The page heap has no call that gives a block back in
              pieces.
        - [ ] Checks on other cores, and `secrets`' blocking calls, in a server: `aside`,
              which runs a function in a thread and resumes who awaits it on its own loop,
              by the doorbell of `uring` or `iocp`. As many threads as processors, or
              `.threads`; `.most_waiting` when somebody configures it. The function owns
              what it captures, a caller who stops waiting leaves at once, and the
              destructor waits for what still runs. `keeper`'s two calls stay as they are.
              Not begun: one core checks some 30 passwords a second, and nobody has
              asked for more.
      - [ ] "An AEAD over a message in pieces" breaks 4: wanted a box in pieces that
            notices a missing end; a construction of its own, so with a decision record.
      - [x] `digits += std::format("{:02x}", std::to_integer<int>(b));` broke 1:
            `crypto::hex` and `crypto::from_hex<N>` (0242 item 5).
      - [x] `byte_view bytes(std::string_view text)` broke 1: the functions take text as it
            is (0242 item 5).
      - [x] `const auto maker = crypto::ed25519::signer::from_seed(seed.view());` broke 3:
            `ed25519::key::generate(chance)` and `view()`, of which a signer is made (0242
            item 1).
      - [x] `using system_entropy = vtr::random::getrandom_source;` broke 3:
            `random::system_source`, by `vtr::random-system` (0242 item 8).
      - "Not independently reviewed" breaks 4: wanted a review by people outside the
        project. It is not work for a session: the owner decides when to ask for one.
      - Holds 1: a file is locked, and a message checked, in one line each.
      - Holds 2: an unsafe public key is refused, and a dropped answer draws a warning.
      - Holds 3: the source, the room for the result and the cipher below are a type away.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/crypto/hmac_drbg.hpp hmac_drbg_config`, and the
        names of `tests/aead_test.cpp`, `tests/aes_gcm_test.cpp`, `tests/ct_test.cpp`,
        `tests/drbg_test.cpp`, `tests/ecdsa_test.cpp`, `tests/ed25519_test.cpp`,
        `tests/hash_test.cpp`, `tests/mp_test.cpp`, `tests/rsa_test.cpp`,
        `tests/x25519_test.cpp`.
      - [x] The check for overlapping bytes (decision 0242 item 3) costs no time that
            shows (2026-12-25): a seal of 64 bytes takes 87.2 ns at cfca41241 and 87.3 at
            36a483949, for 29 instructions more on 1,080.
- [ ] `x509` ([guide](../libraries/security/x509/USAGE.md)): a certificate file read as it
      lies on the disk, errors that name the certificate, and a device's own certificate in
      one call. Target example: examples/x509_first.cpp, and examples/x509_device.cpp: both
      are the programs that this item asked for.
      - [x] "reading PEM files (only DER)" broke 4: `x509::read_pem(text)`, and
            `x509::system_anchors()` in the new `x509-linux` and `x509-windows` (0242 items
            14 and 15).
      - "A revoked certificate validates until it expires" breaks 4: wanted a decision
        first: decision 0046 leaves revocation out.
      - [x] `std::println("for {}", std::string_view(reinterpret_cast<const char*>(name.value.data()),`
            broke 1: `for (std::string_view name : cert.dns_names())` (0242 item 16).
      - [x] `std::println("{}: {}", what, answer ? "trusted" : x509::to_string(answer.error()));`
            broke 2: `verify_chain_for` says at which certificate (0242 item 9). Its date is
            the caller's to print, since the caller has the certificate.
      - [x] `std::vector<std::byte> own_certificate(const signer& key, crypto::hmac_drbg& chance,`
            broke 1: `x509_crypto::own_certificate(name, key, chance)` (0242 item 11).
      - [x] `bool is_signed = true;` broke 5: a signer can say no to `issue` now, which
            throws (0242 item 12).
      - "Not independently reviewed" breaks 4: as for `crypto`.
      - Holds 1: a file, a server's chain and a device's certificate are one call each.
      - Holds 2: a refusal names the line of the file, or the certificate of the chain.
      - Holds 3: the verifier, the signer, the clock and the trusted ones are the
        program's.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: the names of `tests/certificate_test.cpp`,
        `tests/der_test.cpp`, `tests/hostname_test.cpp`, `tests/limbo_test.cpp`,
        `tests/path_test.cpp`.
- [ ] `x509-crypto` ([guide](../libraries/security/x509-crypto/USAGE.md)): whether a
      certificate's holder signed a text, asked in one line. Target example:
      examples/x509_crypto_document.cpp: it is the program that this item asked for.
      - [x] `[[nodiscard]] bool signed_by(const x509::certificate& sender, std::string_view text,`
            broke 5: `x509_crypto::signed_by(certificate, text, signature)`, with one
            algorithm for each kind of key and a look at keyUsage and extKeyUsage (0242
            item 10).
      - [x] `std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }`
            broke 1: `signed_by` takes text as it is (0242 item 5).
      - [x] `vtr::x509_crypto::verifier signatures;` broke 1:
            `x509_crypto::verify_chain_for` takes no verifier (0242 item 9), and
            `x509::verify_chain` a `const` one (item 13).
      - "It does not ask whether a certificate was withdrawn, either" breaks 4: as for
        `x509`.
      - "Not independently reviewed" breaks 4: as for `crypto`.
      - Holds 1: each question is one call, without a verifier or an algorithm.
      - Holds 2: a wrong signature, a certificate that is not for signing and a key that
        cannot be checked are told apart, and a dropped answer draws a warning.
      - Holds 3: a program links only the algorithms that it names.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: the name of `tests/verifier_test.cpp`.
- [ ] `tls` ([guide](../libraries/security/tls/USAGE.md)): the loop around `receive` as one
      call, the room a step needs as a type, and alerts with sentences. Target example:
      examples/tls_target.cpp (new): the first program's two sides in memory, in half
      its lines.
      - `bool feed(E& e, bytes& in, bytes& to_peer, bytes& app, const char* who) {` breaks
        1: wanted `tls::pump(connection, in, out, on_event)`.
      - `bytes out(2 * tls::max_record + 4096);` breaks 1: wanted `tls::step_room<P>`.
      - `std::printf("%s failed: %s%s\n", who, tls::alert_name(st.error),` breaks 2:
        wanted `tls::describe(alert, from_peer)`.
      - `std::byte alert[] = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},`
        breaks 1: wanted `tls::testing::alert_record`.
      - "TLS 1.2 and earlier" breaks 4: wanted client certificates; TLS 1.2 only where a
        decision record says so.
      - "Not independently reviewed" breaks 4: as for `crypto`.
      - Holds 3: the provider names every algorithm linked; no step allocates or waits.
      - Holds 5: no example reaches inside the library or works around a defect of it.
      - Held by the release check: `vtr/tls/client.hpp client_config`,
        `vtr/tls/server.hpp server_config`.
      - Held by the release check: the names of `tests/connection_test.cpp`,
        `tests/fuzz_seed_test.cpp`, `tests/handshake_test.cpp`, `tests/interop_peer.cpp`,
        `tests/key_schedule_test.cpp`, `tests/peer_test.cpp`, `tests/quic_test.cpp`,
        `tests/record_test.cpp`, `tests/ticket_test.cpp`, `tests/trace_test.cpp`.
- [ ] `tls-stream` ([guide](../libraries/security/tls-stream/USAGE.md)): a client from a
      name and the system's authorities in three lines, one object whose end is one await,
      and strings written as strings. Target example: examples/tls_target.cpp (new): the
      first program's line and answer, with the platform's generator, clock and
      authorities, and its buffers from one type.
      - `struct wall_clock {` breaks 1: wanted `tls::system_clock`.
      - `auto random = vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});`
        breaks 1: wanted `tls::client_config::from_system(trust, name)`.
      - `std::ifstream file(argv[4]);` breaks 1: wanted `x509::read_pem_file(path)`
        (`x509::system_anchors()` exists for the system's list).
      - `struct connection_buffers {` breaks 1: wanted `tls::stream_buffers::storage<>`.
      - `auto stream = tls_stream.handle();` breaks 1: a dropped handle closes, and the end
        is three steps. Wanted: one object, whose graceful end is one `co_await`.
      - `vtr::exec::executor::deadline limit(loop, give_up, loop.now() + time_limit);`
        breaks 2: no wait has a limit unless given a token. Wanted: a time limit in the
        stream's configuration.
      - `std::printf("connected: TLS 1.3, cipher suite 0x%04x\n", client.cipher_suite());`
        breaks 2: wanted `tls::suite_name`.
      - `out.set_region(0, sizeof line - 1);` breaks 1: wanted
        `io::write_all(stream, "hello from vtr\n")` (async-io's).
      - "TLS 1.2 and earlier, and client certificates" breaks 4: wanted client
        certificates; TLS 1.2 only where a decision record says so.
      - `auto key = signer::from_private(example::leaf_key()); // the P-256 key's 32 bytes`
        breaks 1: wanted a PEM key reader.
      - "Not independently reviewed" breaks 4: as for `crypto`.
      - Holds 3: every buffer is the caller's, sized before the first connection.
      - Holds 5: no example reaches inside the library or works around a defect of it;
        `tls_first` runs against OpenSSL servers with credentials made for each run.
      - Held by the release check: `tests/stream_test.cpp`.

### Batch 7, storage

Decision 0245 (proposed) has the design for the frictions about a place that a program owns,
a card with its volume, and a file kept whole. Where it differs from a wish below, it says why.

- [ ] `kept` ([guide](../libraries/storage/kept/USAGE.md)): keep a log in flash or on a disk
      as easily as one value.
      Target example: examples/kept_log.cpp (new): the lift's log, with no checksum, padding
      or erase in sight.
      - [x] One value: `vtr::kept::value<T>(medium, {.name = "..."})` with `load`, `save` and
            `claim`, on blocks and in flash. Three broken saves in a row lose nothing, in a
            model of the cells (`kept_power_test`, `kept_search.py`).
      - `std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);`
        breaks 1: wanted `flash::simulated_chip chip({.units = 2});`.
      - "Many keys, a log" breaks 4: wanted `kept::log<entry> box(chip, {.name = "rides"});`.
      - [ ] The promise in flash rests on a model of half written cells. Cut the power of a real
            chip (a phase with hardware).
      - [x] A half written copy that the medium cannot read: `load()` gives the good one beside
            it, and `may_be_older()` is true when that can be an older value than the last
            finished save's (`kept_unreadable_test.cpp`, `kept_power_test`; decision 0245
            items 3 and 4). It took a new format on blocks, with a mark behind each copy.
      - [x] In flash a copy whose bytes went bad later, and can be read, makes
            `may_be_older()` true as well: its marks are looked for without its size. The sweep
            over power cuts has no false alarm (`kept_unreadable_test.cpp`, `kept_power_test`).
      - [ ] A copy whose marks went bad with it looks like a save that was cut, on both media:
            the older value comes with no word.
      - [x] The guides of `flash` and `block` teach no store of their own: `flash` compares
            writing over the settings with `kept`, `block` writes a system image that never
            starts by half (`block_image_test`).
      - [x] `kept_bench` is measured on a quiet machine (its README, "Benchmarks").
      - [ ] `kept` was run on the devices in memory and on a file on Linux only: not on a
            `spi-nor` chip's model, a card's, or a disk of QEMU's.
      - Holds 2: each failure is thrown, with a text that says what to do.
      - Holds 3: the same three calls on every block device and every flash device.
      - Holds 5: no example reaches inside the library or works around a defect of it.

- [ ] `drive` ([guide](../libraries/storage/drive/USAGE.md)): take the card that somebody
      puts in, with FAT or exFAT, by one object, and learn when another one comes.
      Target example: examples/drive_first.cpp (it is there): the washing room's coins on
      either kind of card. `any-drive` has the one for a card of a kind that nobody knows.
      - [x] `vtr::any_drive drive(card, clock, {.ours = log});` takes either kind (item
            `any-drive` below; decision 0262).
      - [x] `co_await drive.changed(stop)` waits until a card is put in, and tells each
            once (`drive_changed_test`). `sd::card`, `sd::high_speed_card` over `sdhci`,
            and `usb::stick` can tell; a device that cannot does not compile.
      - [x] `list("/logs")`, `read(path, at, memory)`, `make_directory` with its parents
            and `remove` (`drive_tree_test`, with 720 to 1,760 power cuts for each that
            writes).
      - [x] Dates of files from a clock, `free_bytes()`, and calls of several coroutines
            that take turns (`drive_tree_test`).
      - [x] A look-up's frames take 5.1 KB with Clang where they took 18.
      - [x] A drive over a block device that neither finds its medium (`find_medium()`)
            nor says that it stays (`medium_stays`) does not compile.
            `sd::high_speed_card` had lacked the first, and only a QEMU run showed it.
      - [x] A card that was at a PC while the drive was open keeps what the PC wrote
            (`any_drive_away_test`: at each command of a call, in slots with the wire,
            without it, and with one tied to ground), also from the user of `volume()`
            over an `sd::card`. Between two calls an exchange is no failure.
      - [x] `erase_and_format()` leaves other systems' partitions (`drive_guests_test`),
            and `erase_whole_disk()` is for who means all of it. A disk whose table is
            damaged, or whose beginning nobody knows, is refused with `may_hold_files`.
      - [x] `remove()` and `keep()` take no file of a card that was put in for the open
            one (`any_drive_away_test`); a card that is exchanged in a USB reader keeps
            its files also when the reader says only "reset" or its answer is lost
            (`any_drive_reader_test`).
      - [x] `erase_and_format()` takes a blank medium that it has looked at (up to 39 MiB),
            or one whose single partition for files holds a whole FAT, exFAT or NTFS volume
            with no other system's mark beside it, and refuses the rest (decision 0267;
            `drive_erase_test`, `drive_theirs_test`).
        - [ ] Data only between the places that are looked at is erased, and so is a system
              that is not in `foreign_marks.hpp` behind a volume that is still whole.
        - [ ] The places of md, LVM, ZFS, btrfs, LUKS, GEOM, DRBD and Apple's marks are from
              their documents and headers: no image of the real tools was tried (they are
              not on the PC).
        - [ ] A program that never erases grew by 864 bytes of code, 0.5 % (`drive_size_1`
              against main at 6fa764adf): most of it tells a first copy of a table that
              cannot be read from a damaged one, and notes the type of the partition.
        - [x] The 38.9 KB of symbols by which an image that erases with a drive had grown are
              gone: `kernel_guides_note_demo` has 42.0 KB less (sized symbols, 746,070 to
              704,054 bytes) and `kernel_guides_card_log_demo` 32.1 KB (390,127 to 358,055),
              both on qemu-aarch64-kernel. `storage_demo_uefi`, which calls only
              `fat::format()`, is as it was (431,391). The new rows of `drive`'s README and
              `drive_size_table` hold it. That is without `VTR_ASYNC_FRAMES`; with it
              `footprint.py diff` says 46.2 KB, 35.0 KB and nothing.
          - [x] A boot region's name is judged in the block that was read, without a copy:
                5.2 KB less on qemu-aarch64-kernel. On x86-64 the copy was 48 bytes of
                code.
          - [x] One coroutine reads for `is_whole_volume()`, `find_foreign_mark()` and
                `find_data()`, and plain code judges (`look.hpp`): 2.6 KB less, not the 6
                to 7 that were estimated. `begin_format()` reads for itself: its reads
                stand between writes.
          - [x] An erasing call links only the steps that it takes: 34.2 KB less in
                `kernel_guides_note_demo`, whose `erase_whole_disk()` never judged a disk
                and had all the code that does. `make_format()` in its caller was tried and
                dropped: 0.4 KB less, for 1.3 KB of frame held during the whole call.
          - [ ] A program with an `any_drive` still links all three ways of erasing, since
                `erase_with()` chooses at run time. No image has one.
          - [x] A disk that has another size after `look()` than before was exchanged, and
                the answer of `is_whole_volume()`, `find_foreign_mark()` and `find_data()` is
                `error::io`: nothing is known. A drive keeps one size for the whole look and
                was never affected. An exchange for a card of the same size only the device
                can tell.
          - [x] `is_whole_volume()` judges block 0 by `volume_in()` again when it is read a
                second time, so that another card's block with 0 reserved sectors, 0 FATs or
                no jump at its beginning is no whole FAT volume (`partition_format_test`).
          - [ ] `drive_exfat_fuzz` tried 4,553 inputs in 60 s, too few for its "clean" to
                mean much (`drive_fuzz` 18,989, `partition_fuzz` 483,333).
      - [x] `partition_to_erase()` and `erase_partition(shown)`: a person sees what would go,
            and just that goes (`examples/drive_erase.cpp`).
      - [x] A format that is cut at any byte of any write is known as begun, or the medium is
            as it was (decision 0267 items 7 and 8; `partition_format_test`,
            `drive_erase_test`).
        - [ ] An exFAT volume with a damaged second boot region, cut within the first write
              of its format, asks a person again. No reading can tell it: the first region is
              torn, the second was damaged before, and the sum over either is wrong. Only
              one more write, a sound second region before the mark, would, and it changes
              what a cut can leave. Asking is the safe answer meanwhile.
      - [ ] `open()`, `append()` and `keep()` mount an old FAT volume that holds together,
            also when another system uses the disk now: a file goes into clusters that the
            FAT calls free. Every system does so (the lead, 2026-12-26: it stays); the README
            names the hazard.
      - [x] A card detect that is tied to ground costs one call after an exchange, which
            writes nothing to the next card (decision 0267 item 12; `any_drive_away_test`).
      - [x] A name in every alphabet costs no search for each of its letters: a `load()`
            took 10 to 29 % more instructions than on 2026-12-25, a `keep()` 19 to 22 %,
            and now 4 to 6 % fewer and up to 1 % more (`drive_bench` with
            `tools/perf/insn.py`).
      - [x] `drive_bench`, with `free_bytes()` of 32 GB, and `any_drive_bench` are
            measured on a quiet machine (their READMEs, "Benchmarks").
      - [x] The 8 to 9 % that a `keep()` took longer than on 2026-12-25 were mostly the
            machine: the two binaries run in turn on a quiet one (8 rounds, pinned) differ by
            1 % on an open drive and 3 % on a closed one, and a `load()` is 5 % faster.
      - [x] A device with neither way to tell an exchange is refused by the compiler
            (`drive_unusable_*`).
      - [ ] `raspberry-pi`'s `card_slot` and the BCM2835's SDHOST cannot tell that a card
            came: the board's wire for it is not read, so `changed()` does not compile
            there.
      - [x] A card that cannot read a sector after a cut, two cuts in a row, a card with
            another life before, a clone: `drive_bad_days_test` lives such days at random
            and holds that nothing that was safe is lost without a word. A volume that
            writes never reads from a copy, and one that reads from a copy never writes.
        - [x] A card without the first block of its exFAT or FAT32 volume is read by the
              copy (`open_from_copies()`) and never written: `repair_from_copies()`
              refuses it, since nothing on a disk proves whose it is by now (decision 0245
              item 20; `drive_copies_test`). The person copies the files off and formats.
              The list marks what may be a deleted file, and gives the name that a cut
              `keep()` was for; `any_drive` says when the other volume may have the
              program's file too.
        - The three open items that follow are not planned: this is not a recovery tool
          (the lead, 2026-12-28, after the owner's "the purpose of this repo is not SD
          card recovery").
        - [ ] No copy: the first block of FAT12 and FAT16, a sector of a directory or of a
              file, exFAT's only FAT, which holds the chain of its root. What was in it is
              lost, and is said. Also a sector of both FATs, or the first block and a
              sector of the first FAT together.
        - [ ] A disk of 4096-byte sectors under blocks of 512 loses eight blocks at a cut,
              and refuses to write a part of them: the table's second copy helps no more.
        - [ ] A card that was cut, or whose drive was held open when it met the lost
              sector, is marked as in use, and then the second FAT is held to the weaker
              rule of a cut: a sector of it that is older than one cut could pass.
        - [x] `free_bytes()` over a FAT sector that cannot be read counts by the second
              FAT after `mount_from_copies()`, and says `reads_copy` on another volume
              that is only read (`fat_lost_directory_test`).
        - [x] Without tail calls (GCC at `-O0`) the stack does not grow with a file's
              length: the loops of `fat` and `exfat` start a task only for a sector that
              is not in the cache (`fat_stack_test` and `exfat_stack_test` compare 90 and
              900 clusters).
      - `vtr::fat::drive fat(small_card, {.ours = coins});` breaks 1: the reader has to
        know why a drive wants a file's name. The old wish, a drive that makes a mark of
        its own, is closed without the change: a mark such as `/vtr-drive.txt` is one that
        every program with this library would take for its own, and then repair a
        stranger's card without a question. Without `.ours` a used card stays at
        `needs_repair` until a person answers; with it, no file has to be invented, for
        the log is the mark.
      - `co_await drive.remove(std::string(directory) + "/" + std::string(file.name));`
        breaks 1: wanted `co_await drive.remove(file.path());`.
      - Holds 2: each failure is thrown, with a text for the person at the machine.
      - Holds 3: the same calls on every block device, over FAT, exFAT or either.
      - Holds 4: what a program with files on a card does is one call each.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `any-drive` ([guide](../libraries/storage/any-drive/USAGE.md)): keep files on
      whatever card somebody puts in, FAT or exFAT, by one object, and learn when another
      one comes. Target example: examples/drive_any.cpp (it is there): the orchard gate's
      log, and the people who change its cards.
      - [x] `vtr::any_drive` has the calls of `drive` and looks at each which of the two
            is there; a new volume is FAT up to 32 GB and exFAT above (`any_drive_test`).
      - `co_await drive.append(log, ""); // makes the file, and so the card ours` breaks
        1: the reader has to know why. A mark by the drive itself: see `drive`.
      - "Telling a card that is exchanged in a USB reader" breaks 4: wanted that `changed`
        asks the reader (TEST UNIT READY, and its unit attention).
      - Holds 2: each failure is thrown, with a text for the person at the machine.
      - Holds 3: the same calls on every block device.
      - Holds 5: no example reaches inside the library or works around a defect of it.
      - [ ] No real card, slot or stick was tried.
      - [x] A program that only reads links no code that writes (`drive_reads_footprint`).
            `kernel_guides_note_demo` holds three copies of a drive, a type of device each,
            and each had grown by about 15 KB (the search beside a damaged partition, the
            exchange of a card, the repairs). One copy only asks `holds()`.
      - [ ] A program with two types of device has nearly all of a drive's code twice:
            342.0 KB of code where one type has 191.7 (a `fat::drive` that calls `append()`,
            Clang 20 at `-O2`, a probe of 2026-12-26). The linker's `--icf=all` takes only 11
            of it. One device type in front of both (a virtual call and a coroutine frame for
            each request) makes it 196.0 KB, and costs a program that does not use it nothing.
            Proposed for `block`, as a class that a program names itself. The probe's has
            only reads, writes and flushes: what tells that a card was exchanged
            (`find_medium`, `medium_sign`, the counts of media) has to go through it too, or
            a drive would write to the wrong card. `kernel_guides_note_demo` would be its
            first user.
      - [ ] One type for "the medium I knew", which the drive and both file systems keep
            each in its own way.
      - [x] No other loop on `done()` has the fault of `exec::run` (Clang's elided frame with
            tail calls; `bug-reports/clang/002-elided-frame-tail-call/`): of 727 sources with
            coroutines, built by Clang 20 at `-O2`, 54 have an elided frame, and the tail
            calls left beside one touch no frame. The look was at the code after all
            inlining, and at no program outside the tree.

- [x] `block` ([guide](../libraries/storage/block/USAGE.md)): graded shippable (2026-12-27):
      a program tried against a power cut at each of its writes in three lines, and blocks
      written in one. Target example: `examples/block_first.cpp`, the system image, written
      through every cut of a run, with no buffer, lease, loop or count of writes.
      - [x] `block::write(disk, block, bytes)`, `read` and `flush` on any
            `io::block_device`, not members: the disk gets a copy in pages, never the
            caller's bytes, so a task can be destroyed. The price is in the guide.
      - [x] `block::simulated_disk disk({.blocks = 8})`, whose queue and log grow.
      - [x] A failure of the one-line calls is thrown, a full queue too, so there is no
            result to drop. The lease calls still return one.
      - [x] The loop that runs the disk is `vtr::exec::run(task, disk)`.
      - [x] `block::at_every_cut(before, write, look)` counts the writes, and `ok()` is false
            when there were none. A task that waits for something else panics.
      - [x] `block::slice_of(file, first, count)` throws.
      - [x] A place on a disk that knows its owner by name is `vtr::kept`'s.
      - [x] A time for each request was not built (the lead agreed, 2026-12-27): nobody in
            the tree waits for one, a made-up time says nothing of a real disk, and the
            guide sends the reader to the real one.
      - [x] The disk in memory keeps no more than the contract: a flush covers completed
            writes, a failed flush loses some of what it covered
            (`memory_options::failed_flush_loses`), and a cut tears the write on its way also
            without a write cache (`block_power_test`).
      - Holds 3: the disk under the code can be a file, a card or a drive.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `partition` ([guide](../libraries/storage/partition/USAGE.md)): find a partition by
      its name and open it in one line each, and make a card's table on the card. Target
      example: `examples/partition_first.cpp` with `door.hpp`: the device's settings
      partition, found, opened and made, with no buffer or wrapper. Decision 0272.
      - [x] `partition::describe(error)` has a text for each error, by the shared item on
            errors; the guide's list uses it in place of a function of its own.
      - [x] `partition::identify(disk, buffer)` has another answer for a blank disk, a file
            system without a table, a GPT without its mark and an MBR without partitions
            (decision 0245 item 11). It took the guide's list from one answer to these.
      - [x] `partition::read_table(disk)` and `identify(disk)` take any disk, with no
            buffer and no wrapper; a disk that throws is read by its second copy too. The
            forms with a buffer stay for `drive` and the images, which answer with codes
            until 13j's E9.
      - [x] `table.find("settings")`, `part.on(disk)`, `part.name_text()` and
            `part.type_name()`; `partition::open(disk, "settings")` is the first two with
            the refusals that a program needs that writes there.
      - [x] `partition::make_table(disk, parts, chance, prepare)` in place of a
            `write_gpt`: it writes on a blank disk only, does nothing where just this
            table is, and the same call finishes after a power cut. `erase_whole_disk` is
            a person's word.
      - [x] `partition::repair(disk)` writes a damaged copy anew from the sound one.
      - [ ] `make_table` and `repair` heal a first sector of 4096 bytes that cannot be read
            also on a drive with blocks of 512 that refuses to write a part of it: they
            write blocks 2 to 7 before block 0. `simulated_disk` takes such a write, so
            nothing shows it; it wants an option of `torn_blocks_fail` first.
      - `.unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D01"),` breaks 1: wanted
        `build_gpt(image, 512, chance, parts)`.
      - "Changing a table that is there" breaks 4: wanted
        `partition::add(card, {.name = "photos"})`, where there is room.
      - [x] Two sound copies of a GPT with other partitions are reported:
            `table::copies_differ`.
      - [x] `build_mbr` over a FAT or exFAT volume clears its boot sector: the table and the
            volume were both found (`whose_disk_test`).
      - [x] `table::primary` and `table::backup` say whether a copy is sound, damaged,
            unreadable or of another disk, so a program offers no repair for a failed read.
      - [x] `build_gpt` refuses a partition past the end of the disk, two that overlap and a
            type of zeros, with nothing written.
      - [x] `build_mbr` refuses a fifth entry, and each that the reader would refuse or not
            see, with nothing written.
      - [x] Each dropped partition is compared with the kept ones, so what is given overlaps
            nothing. Two dropped ones are not compared: that would take memory for all, and
            nobody is given them (the header and the README say so).
      - Holds 2: each error and each state of a copy has a text, and what makes a table
        refuses with nothing written.
      - Holds 3: how many partitions are kept is the program's to say.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `sd` ([guide](../libraries/storage/sd/USAGE.md)): use the card in a slot, and see it come
      and go, without knowing what a controller wants.
      Target example: examples/sd_log.cpp: the weather station, which writes to whatever
      card is in the slot, with one kind of error.
      - [x] A program that writes now and then needs no wait for a card and no memory of the
            last one: a `fat::drive` looks at the card in each call (`find_medium()`, which
            is `init()`).
      - `if (const auto found = co_await card.init({}); !found) {` breaks 2: wanted
        `co_await card.init();`, which throws.
      - [x] A card's block is read into any memory, in one line: `block::read(card, 0, bytes)`,
            where a program needed a type with `alignas(4)` before.
      - [x] `sd::card` in its usual form is under a file system, and the partition is found by
            the drive.
      - [x] A drive waits for a card: `drive.changed()`, over `card.medium_sign()`.
      - `if (!card.ready()) { // what the program remembers is of a card that is gone`
        breaks 4: wanted `co_await card.changed()` without a drive too. `exchanged()`
        alone misleads: it is true only from the second failure on, also for the same card
        when it could not be read just then, and false again after an `init` that failed.
      - `struct never_idle {` breaks 4: wanted one in the library.
      - "SPI mode, card removal events" breaks 4: wanted both.
      - "UHS modes (1.8 V signalling, tuning)" breaks 4: wanted 1.8 V where the board has it.
      - [x] A locked card is `read_only` where the slot's owner says that it has the wire:
            `sd::obeys_lock`, over `sdhci::host::write_protected()`. The SDHOST controller
            has no register for it.
      - Holds 1: a block is one call with its number and any memory.
      - Holds 3: the controller is the program's to choose.
      - Holds 5: no example reaches inside the library or works around a defect of its code.
- [ ] `sdio` ([guide](../libraries/storage/sdio/USAGE.md)): write the driver of a radio chip
      with its registers and frames, and leave the starting anew to the library.
      Target example: examples/sdio_target.cpp (new): the frames of the guide, with no lease,
      no dropped result and no loop around `start`.
      - `(void)co_await bus.start(); // could only say "canceled", and nobody can cancel here`
        breaks 1: wanted `co_await bus.start();`.
      - `const vtr::exec::executor::deadline until(loop, wait.source(),` breaks 4: wanted
        `co_await bus.wait_interrupt(mask, 1s, stop)`.
      - `(void)co_await radio.read(frames_at, sdio::addressing::fixed, 2, vtr::lease::borrow(head));`
        breaks 1: wanted `co_await radio.read<std::uint16_t>(frames_at)`.
      - `vtr::task<void> receive(vtr::exec::executor& loop, bus_type& bus, Take take,` breaks
        4: wanted `sdio::keep_running(bus, receive_once)`.
      - `struct never_idle {` breaks 4: wanted one in the library.
      - "It is not a driver of any function" breaks 4: wanted a driver for the Raspberry Pi's
        Wi-Fi chip.
      - "high speed (50 MHz)" breaks 4: wanted the faster modes.
      - [ ] The simulated card is kinder than a real one with a lost answer to a read: it
            sends no data then, so its queue keeps the frame. A real card may have sent it.
            `damage_block` shows the worse case: a frame of 1799 bytes that never was, out of
            two real ones (tried).
      - [x] A token that has already stopped ends every operation with nothing sent, also
            when the bus is free.
      - Holds 2: a failure is thrown, and its text tells a card that is gone, one that did not
        answer in time and one that refused apart.
      - Holds 3: how a chip's frames look is the program's to say.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `flash` ([guide](../libraries/storage/flash/USAGE.md)): keep a log in raw flash through
      any power cut, beside the settings, in one line.
      Target example: examples/flash_target.cpp (new): the thermostat's settings and the
      lift's log on one chip, with no checksum, padding or erase in sight.
      - [x] Settings are `vtr::kept`'s: the guide has no store of its own any more.
      - `class black_box {` breaks 4: wanted `kept::log<entry> box(flash, {.name = "rides"});`.
      - `vtr::task<void> create() {` breaks 4: wanted that `kept::log` owns its erase
        units, by a name, as `kept::value` does. The log takes the whole chip today.
      - `std::vector<std::byte> memory(step());` breaks 1: wanted
        `co_await flash.program(place, next)`, which pads.
      - `vtr::lease bytes = vtr::lease::borrow(memory);` breaks 1: wanted the same line.
      - `written.status.value();` breaks 2: wanted a result that the compiler does
        not let a program drop. A request without memory stays a value (decision 0124).
      - `std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);`
        breaks 1: wanted `flash::simulated_chip chip({.units = 2});`.
      - `break; // it has no step of this number` breaks 4: wanted
        `flash::at_every_cut(save, look)`.
      - "A filesystem, wear levelling" breaks 4: wanted a store that spreads the erases.
      - [x] `memory_device` draws the value of a half written cell anew at each reading, which
            is the easiest case for a store that reads several times. Wanted: cells that keep
            their value until the next start (`unspecified_reads::settle_at_start`).
      - [x] A store that holds with such cells: `kept`, by decision 0245 item 3. The settings
            that the guide had before lost 126 of 4800 double cuts there.
      - Holds 3: the chip, its units and the places on it are the program's to choose.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `spi-nor` ([guide](../libraries/storage/spi-nor/USAGE.md)): write an image to a flash
      chip and check it, on any board with a bus.
      Target example: examples/spi_nor_target.cpp (new): the board's new program, written and
      checked, with no buffer pool and one kind of error.
      - `vtr::paged_buffer_pool<> buffers{vtr::spi_nor::whole_page_buffer};` breaks 1: wanted
        `spi_nor::device chip(loop, line);`.
      - `const auto opened = co_await chip.open();` breaks 2: wanted `co_await chip.open();`,
        which throws.
      - `inline const char* maker(std::uint8_t code) {` breaks 4: wanted `chip.id().maker()`.
      - `vtr::task<outcome> put(Flash& flash, std::uint64_t offset, std::span<const std::byte> image) {`
        breaks 4: wanted `co_await flash::write_checked(chip, offset, image)`.
      - `struct never_idle {` breaks 4: wanted one in the library.
      - "Two and four data lines" breaks 4: wanted a bus and a driver that use them.
      - "changing the protection" breaks 4: wanted `co_await chip.unprotect()`.
      - [x] An operation that an `open` cuts in two ends with `state_conflict` (`closed`),
            also when the new `open` has succeeded by then, and sends nothing to a wrong
            place (`spi_nor_reopen_test`).
      - [ ] A chip over 16 MiB without commands for four address bytes is left in that mode by
            `open` alone, so the board cannot start from it until it was without power.
            Wanted: a way to leave the mode, and the board's reset wired to it.
      - [x] Bit 5 of the status register alone is no protection on the W25Q128JV, by its data
            sheet; `protection()` gives the bits.
      - [ ] Other parts where bit 5 says "the other end" are still read-only with it, until
            the program leaves the bit out of `protection_bits`: no other sheet was read.
      - Holds 3: the bus, the board and the place on the chip are the program's to choose.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `fat` ([guide](../libraries/storage/fat/USAGE.md)): write a text at the end of a
      file, or replace a file safely, in one line each, on a volume that needs nothing but
      its card. Target example: examples/fat_station.cpp (it is there): the station's log
      and its settings on a card, dated, repaired after a power cut, with no buffer, lease
      or error switch.
      - [x] `fat::drive` (library `drive`, decision 0245 items 7 to 18): `append`, `keep` and
            `load`, which find, mount and repair the card by themselves, and say what stands
            on a disk without FAT. A power cut leaves the old file or the new one, and no
            line of an earlier call missing (`drive_files_test`).
      - [ ] A drive has one of FAT's hazards still: on a card that tears a sector, the size of
            the file that an `append` is changing can come out too small, and the lines of
            earlier calls go with the repair. `last_repair()` counts it.
      - [x] No cut leaves an empty file under a short name (`STATIO~1.NEW`): `keep` makes the
            file beside by `volume.create(path)`, whose entry is whole before it counts, for
            one flush more (`fat_rename_test`, `drive_files_test`).
      - [ ] `open()` with `.create` can still leave one: 3 of 800 cuts.
      - [x] A drive runs on a card of QEMU's (`sdhci-pci`, aarch64 `virt`), over FAT and
            over exFAT: 220 boots each, ended by killing QEMU at a random moment of
            `append` and `keep` in turn, and each next boot found every line and setting
            of a call that had returned. The kill loses no write that QEMU had answered,
            so it is weaker than `drive_files_test`'s cuts. It found that
            `sd::high_speed_card` had no `find_medium()`, so a drive never looked for that
            card (`sd_volume_test`). No image keeps the trial.
      - [ ] A drive was not run on a real card or a stick.
      - `constexpr const char* mark = "/cellar-log.id";` breaks 1: a log of many files
        needs a file by which the drive knows its card. That the drive makes one itself is
        closed without the change (item `drive`).
      - `vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));`
        breaks 1: wanted `co_await volume.write(file, file.size, line);`.
      - `std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here`
        breaks 1: wanted `fat::volume volume(card);`.
      - `using card_type = vtr::block::legacy::memory_device<>;` breaks 1: wanted
        `vtr::block::memory_device`; it goes with 13j's E9.
      - `(co_await volume.mkdir("/2026")).value();` breaks 2: wanted a thrown
        `vtr::failure` that says `no space` by itself (E9 as well; the text is there,
        `fat::describe`).
      - `while (const auto entry = co_await volume.next(place))` breaks 2: wanted an empty
        `std::optional` at the end.
      - [x] The volume of an ordinary card is found by the drive: `find_volume` with its three
            objects is gone from the guide.
      - [x] A card without FAT says what stands on it (`drive::error`).
      - [x] The loop, the mount and the repair after a failed save are in the drive's
            `append` and `keep`.
      - [x] A volume lets go of a card that was pulled out: `volume.abandon()`.
      - [x] A volume that needs a repair gets it when the program's own file is on it
            (`.ours`), and else when a person says so (`repair()`).
      - [x] Settings are kept whole by `drive.keep`, without two files that take turns.
      - [x] `volume.rename(from, to)`: a power cut leaves one name or both, never neither
            (`fat_rename_test`; decision 0245 item 16). A directory keeps its place.
      - "timestamps from a clock" breaks 4: wanted `fat::volume volume(card, clock);`. A
        drive has it.
      - [x] Names are compared in every alphabet, as other systems do, for a volume that
            asks for it: `volume<D, sectors, all_letters>` (`fat_names_test`; decision
            0262).
      - [x] An operation's frames take 4 KB at most with Clang, where they took 18
            (`tests/frames.json`).
      - [x] `volume.free_bytes()`, counted once for a mount (`fat_space_test`).
      - "coroutine frames come from the default pool" breaks 3: wanted
        `co_await volume.open(std::allocator_arg, frames, path)`.
      - Holds 5: no example reaches inside the library or works around a defect of its code.
- [ ] `fat` keeps synced data when a power cut tears a directory sector, where its caller
      asks for it (`repair_options`); the plain `repair()` does not. The programs and
      numbers are in `research/fat-torn-sector/` and `libraries/storage/fat/tests/README.md`.
      - [x] A log whose size was torn (`lost`): `repair_report::tails` and `tail_bytes` count
            the files whose chain was longer than their size, a `repair_note` names each,
            and `keep_tails` keeps the bytes. An append that was never synced leaves the
            same trace, and nothing on the volume tells the two apart.
      - [x] A new file in a deleted one's slot (`blocked`): the slot's old claim is cleared
            in a write and flush of its own, only when it has one, whoever deleted the file.
      - [x] A first cluster that is itself mixed (`mixed`): `shared_clusters::copy` settles
            every case of the sweep with all older files intact.
      - [x] A cut during `format` leaves nothing that mounts and is not clean.
      - [x] The README's guarantees 3, 5 and 8 say what holds and what an option has to ask
            for.
      - [x] `mixed` no longer happens under this library: a cluster's number reaches the
            device while its entry claims nothing (size 0, or deleted), for a write and a
            flush more at the first bytes of a file, a new directory and a truncation to 0,
            none for an append. 0 of 5000 cuts cross-linked or refused in each of ten
            sweeps, which gave up to 68 before.
      - [x] Entries behind a directory's end mark, left there by a cut that lost the sector
            before them, do not come back when new files move the end.
      - [ ] A repair of an entry damaged by something else than a power cut writes a new
            cluster and size in one write, so a second cut, during that repair, can still
            mix the number. Not seen in a sweep: found by reading `check_settle.hpp`.
      - [ ] A size torn so that it needs as many clusters as the chain has leaves no trace
            at all: the synced bytes past it are hidden and no report counts them.
      - [x] After `format` over an exFAT volume, whole or cut short, `exfat` finds no backup
            boot sector of the old volume (`fat_exfat_format_test`). With one FAT and a short
            root directory it mounted the old volume over the new one, after a whole format
            too.
      - [ ] A repair that copies counts only the clusters that are free before it: on a
            nearly full volume it fails with `no_space` though lost clusters would do.
      - [x] A `mount()` whose coroutine frame was refused can be called again.
      - [ ] An operation that a device error or a refused frame breaks off leaves clusters
            that no file has, or a chain longer than its file, until a `repair()`: of the
            single failed requests, 13 of 16 of a truncate to a longer size, 2 of 4 of a
            `remove`; of GCC's refused frames, 12 of 33 of a `mkdir`. No file loses bytes.
            The table is in `libraries/storage/fat/tests/README.md`, `fat_step_test`.
- [ ] `exfat` ([guide](../libraries/storage/exfat/USAGE.md)): append to a file, record
      through a power cut and replace a file safely, in one line each, on a volume that
      needs nothing but its card.
      Target example: examples/exfat_target.cpp (new): the camera's clips and the recorder's
      night on one card, dated, repaired after a power cut, with no buffer, lease, table of
      letters, record format or error switch.
      - [x] `exfat::drive`: `append`, `keep` and `load` as `fat::drive`'s, with the same tests.
            A cut that tears a directory sector hides the file until the repair that the next
            call makes, and the repair can leave bytes behind the last safe line that are not
            the file's (the `drive` README's hazard); `last_repair()` says so.
      - [x] A writable mount that asks for a repair has written nothing, also when the bitmap,
            the table of letters or the root is not allocated.
      - `std::vector<std::uint32_t> letters(exfat::upcase_room); // and which letters are alike here`
        breaks 1: wanted `exfat::volume volume(card);`.
      - `vtr::lease bytes = vtr::lease::borrow(piece);` breaks 1: wanted
        `co_await clip.append(second);`.
      - `using card_type = vtr::block::legacy::memory_device<>;` breaks 1: wanted
        `vtr::block::memory_device`; it goes with 13j's E9.
      - `(co_await volume.mount(card, sectors, letters)).value();` breaks 2: wanted a thrown
        `vtr::failure` that says `no space` by itself (E9 as well; the text is there,
        `exfat::describe`).
      - [x] A file is replaced whole by `drive.keep`, without the loop after a lost write, and
            a rename that was broken off is finished by the next call.
      - `if (!entry && entry.error() == exfat::error::not_found)` breaks 2: wanted an empty
        `std::optional` at the end.
      - [x] The volume on an ordinary card is found, and repaired when it is the program's, by
            the drive.
      - `struct record_head {` breaks 4: wanted
        `exfat::journal log(volume, "/Recordings/1.rec");`, which opens at the last whole
        record.
      - "timestamps from a clock" breaks 4: wanted `exfat::volume volume(card, clock);`. A
        drive has it.
      - "coroutine frames come from the default pool" breaks 3: wanted
        `co_await volume.open(std::allocator_arg, frames, path)`.
      - [x] An operation takes 6 KB of coroutine frames at most with Clang, where it took
            22: a lookup's name is no longer copied from frame to frame
            (`tests/frames.json`).
      - [x] `volume.free_bytes()` (`exfat_space_test`), and a volume that this library
            formats has the specification's whole table of letters.
      - [x] A file whose length needs more clusters than the volume has is `corrupt` where
            its zeros begin, not zeros without end (`exfat_check_test`; `drive_exfat_fuzz`
            found it as a hang).
      - [ ] A repair's bitmap is two bits for each cluster at once: by arithmetic 250 KB for
            a card of 128 GB with clusters of 128 KB, and 1 MB with clusters of 32 KB, which
            the card's format decides. Find out whether it can go over the volume in parts,
            in as many passes as the memory asks for.
      - Holds 5: no example reaches inside the library or works around a defect of its code.
- [ ] `exfat` keeps synced data when a power cut tears a directory sector. The numbers are in
      `libraries/storage/exfat/tests/README.md`.
      - [x] A set whose checksum alone is wrong comes back in `repair()`, with every synced
            byte and an end that is not sure; `repair_report::recovered` and a `repair_note`
            say so. A lookup before the repair fails with `corrupt`.
      - [x] The same for a directory whose set was updated in place.
      - [x] Sets behind a directory's end mark do not come back when new files move the end.
      - [x] A cut during `format` leaves nothing that mounts and is not clean.
      - [x] A file marked read-only is not written; `set_time()` holds over a mount and
            refuses a time that exFAT cannot write.
      - [ ] A length damaged otherwise than by a torn write can be too short, and a file
            without a chain then loses what lies past it in `repair()`; before, the whole
            file went. Nothing on the volume tells the two apart.
      - [x] `mount()` takes the backup boot region only while sector 0 has exFAT's name, as
            `fsck.exfat` does: not when another file system, a partition table or zeros
            stand there, over a card whose old backup in sector 12 is still sound.
      - [ ] `repair()` frees the clusters of a chain past its file's length without a note
            (`chains_cut` counts them); `fat` names them and can keep them.
      - [x] A repair's coroutine frames fit a board with 64 KB: 14 KB with Clang, which took
            58 (phase 12h, "The same cause in storage").
      - [x] A `rename`, or a directory's growth, that a device error or a refused frame
            breaks off leaves no file under two names on a volume that takes writes
            (`exfat_step_test`); a `mount()` broken off can be called again.
      - [ ] That cost an image that creates files 1,132 bytes of symbols
            (`kernel_xhci_storage_demo`, qemu-aarch64-kernel; `.text` +2,048, which grows in
            steps of 2 KB).
      - [ ] An operation broken off so leaves clusters that no file has, or a chain longer
            than its file, until a `repair()`: of the failed requests, 18 of 24 of an
            append, 9 of 12 of a truncate, 6 of 8 of a `remove`; of GCC's refused frames,
            72 of 108 of an append. No file loses bytes. One cause of the long chains:
            `release_tail` frees the clusters before it ends the chain. The table is in
            `libraries/storage/exfat/tests/README.md`, `exfat_step_test`.
      - [ ] A device that fails the first sync of a `rename` makes the volume ask for a
            repair also where the write itself failed and the new name never reached it.
- [ ] A type for volumes that are only read, `fat` and `exfat` alike (an image that reads
      its assets): today one mounted read-only pays for the write code's state (104 bytes
      more in `fat` since a file's first cluster is written in two steps), and a program
      learns only at run time that a write is refused. Wanted: a `volume` whose `write`,
      `mkdir` and `sync` do not exist.
- [x] `sd`'s card reports the lock switch: `geometry().read_only`, for a host that is an
      `sd::obeys_lock`.
- [x] `fat` and `exfat`: a `sync()` that succeeds after a failed one is true (decision
      0241): the volume writes again what it still has, and says `writes_lost` when it has
      not. Before, the file was gone after the second, good `sync()` and a power cut in 102
      of 640 runs (`fat`) and 72 of 448 (`exfat`). The dirty flag is on the disk while the
      volume takes writes (`fat_flush_test`, `exfat_flush_test`).
      - [ ] A volume does not hear of a flush that failed for another volume on the same
            device, unless the program calls `other_flush_failed()`. `partition::slice`
            could pass it on (decision 0241, item 9).
      - [x] A drive's `remove()` or `keep()` that had returned could be undone by a later
            cut, after one failed flush in it: its second try believed what the disk
            showed. `take_unsafe()` names what is in question, the drive keeps it, and its
            next call that writes sends it again (decision 0241, item 11;
            `drive_flush_test`).
      - [x] exFAT: one lost sector of the root directory put every file of the card out of
            reach, for `mount_from_copies()` too, as it was before (95 of 3,000 cuts).
            It passes over such a sector and says that names may be missing
            (`exfat_copies_test`).
      - [x] `fat`'s `mount_from_copies()` passes over a lost sector of a directory too,
            and says that names may be missing (`fat_lost_directory_test`).
      - [x] exFAT: with the FAT's first sector lost, which has the root's chain,
            `mount_from_copies()` gives the files of the root's first cluster and says
            that names may be missing (`exfat_lost_test`).
      - [x] exFAT: with sector 0 and a sector of the bitmap both lost, the files are read
            by `mount_from_copies()`, and no repair takes the disk (`exfat_lost_test`).
      - [x] The sentence of `io` names the calls that help when a sector is lost for good.
      - [ ] After a failed flush a device may show what it lost. A repair by another
            program, one that was started again meanwhile, or a program that keeps two
            copies in files, believes it: no cure is known (both guides, "When `sync`
            fails").
      - [x] Every call on a `fat::volume` or an `exfat::volume` that is not mounted says
            `invalid_argument` (`fat_unmounted_test`, `exfat_unmounted_test`).
- [x] Whose disk is it? `whose_disk_test` puts each writer (MBR, GPT, FAT with one and two
      copies, exFAT) over the finished disk of each other one and over a blank disk, whole
      and with a power cut at each write, and asks every reader: the new owner alone finds
      the disk, or after a cut at most one. It found an MBR over a FAT or exFAT volume.
      - [x] `sd` is tested with `exfat` and with an MBR and a GPT (`sd_table_test`).
- [x] `take_free_blocks`, which was copied in five cost examples, is one helper of
      `allocators`' testing headers (`free_blocks.hpp`): `block` does not depend on the pool.

### Batch 8, time

- [x] `nmea` ([guide](../libraries/time/nmea/USAGE.md)): `nmea::receiver` gives a position
      in degrees and a point in time, each in one call and with how good it is, from the
      bytes and the pulse (decision 0249); `decode<gga>(s)`, `degrees`, and decoders for
      VTG, GLL, GST and TXT. Examples: `nmea_where.cpp`, `nmea_clock.cpp`, `nmea_pulse.cpp`.
      - [x] A sentence that cannot be written, or decoded, says why in words.
      - Holds 3: the port, the length limit, a decoder of one's own and a machine without
        an operating system change a type or a line.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/nmea/framer.hpp framer_config`.
      - Held by the release check: `tests/fields_test.cpp`, `tests/framer_test.cpp`,
        `tests/pstm_writer_test.cpp`, `tests/sentences_test.cpp`.
- [x] `stability` ([guide](../libraries/time/stability/USAGE.md)): `steadiness` owns the
      past it looks back on, takes its sample interval as a time and offsets with holes,
      and gives each span a range that holds the truth 19 times in 20; `left_alone` does
      the same for a clock without its reference (decision 0249). Examples:
      `stability_first.cpp`, `stability_holdover.cpp`, `stability_known.cpp`.
      - [x] A `holdover` whose history is too small says `history_too_small`, and
        `reset` begins again.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/confidence_test.cpp`,
        `tests/total_edf_test.cpp`, `tests/windowed_test.cpp`.
- [x] `servo` ([guide](../libraries/time/servo/USAGE.md)): `clock_steering` and
      `controller`, a loop set up by names and units, that says for how long it is at its
      limit and what it refused; `knob` and `between_steps` (decision 0249). Examples:
      `steer.cpp`, `servo_valve.cpp`, `servo_knob.cpp`, `servo_between.cpp`.
      - [x] `knob.learn(code, rate)` keeps the slope through a month at one setting; the
        level follows the oscillator as it ages.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `oscillator` ([guide](../libraries/time/oscillator/USAGE.md)): `crystal` learns a
      crystal's rate over the temperature, says how sure a prediction is and whether that
      temperature was ever seen, and `compared_to` can be set alone; `steadiest<2>` chooses
      over a span in seconds, in 16 KB for each oscillator (decision 0249). Examples:
      `oscillator_first.cpp`, `oscillator_alone.cpp`, `oscillator_choose.cpp`,
      `oscillator_known.cpp`.
      - Holds 3: another crystal, thermometer, comparison, span and number of oscillators
        are an argument each.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/oscillator/model.hpp model_config`.
- [x] `timebase` ([guide](../libraries/time/timebase/USAGE.md)): a moment is printed as a
      date and a time of day, in UTC or at a fixed offset from it; and four units whose
      direction is a word (decision 0249). Examples: `timebase_first.cpp`, without a
      division, and `timebase_wall.cpp`, a timer's moment to the nanosecond.
      - [x] A time that cannot be converted says why in words.
      - Holds 3: another satellite system, counter width, rate or format is a name or a
        template argument.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `robust` ([guide](../libraries/time/robust/USAGE.md)): `outliers<31>` owns its
      window, takes a `double` and is told its limit in standard deviations; `creep` finds
      a small lasting change, says by how much and since when, and leaves a NaN out and
      counts it (decision 0249). Examples: `robust_first.cpp`, `robust_creep.cpp`,
      `robust_trouble.cpp`.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `estimation` ([guide](../libraries/time/estimation/USAGE.md)): a filter for a clock
      that takes times and errors, and leaves out what cannot be, with a way back.
      - [x] `clock_filter`, in units and without a matrix: it leaves out what cannot be,
        and finds a clock that somebody set with the eighth reading (decision 0249).
        Examples: `estimation_network.cpp`, `estimation_set.cpp`.
      - [ ] "Extended and unscented filters" breaks 4: wanted the extended filter. No
        program in the tree needs one; the first that does brings its test.
      - Holds 3: the number of states, the matrices, the noise and the gate are the
        caller's.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `clocksim` ([guide](../libraries/time/clocksim/USAGE.md)): oscillators by the name
      of their kind, each number with its source; `step(s(1), {.steered = rate})`; outages
      that come again; and `clocksim::bench`, a whole board whose receiver can fail
      (decision 0249). Examples: `clocksim_first.cpp`, `clocksim_board.cpp`.
      - [x] `gps.add_outage(hour * 3600, hour * 3600 + 60)` says whether it was kept, and
        the compiler insists on a look.
      - Holds 3: every noise, fault and receiver property is a field, and the program under
        test is the caller's own.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/hat_loop_test.cpp`, `tests/hat_test.cpp`.
- [x] `gpsdo` ([guide](../libraries/time/gpsdo/USAGE.md)): a quartz by the name of its
      kind, a loop that keeps its own steering, and errors that are not squared.
      Example: `libraries/time/gpsdo/examples/gpsdo_three.cpp`, the ensemble's time, the
      steered quartz's and the raw receiver's, each with how good it is.
      - [x] `gpsdo::clock` (decision 0249): the first program names what stands on three
        data sheets, the clock knows what the DAC did and the steps of its timer, and
        finds a lasting error by itself. `good_to` holds in 28 of 30 situations; the guide
        names the two others.
      - [x] `gpsdo::ensemble_clock` (decision 0249): several receivers and second clocks
        beside a `clock`, in the same words: `gpsdo::receiver{.jitter = ns(2.1)}`, two on
        one roof with `.under("roof")`, and no `q1` or square in a program. Each of its
        three times is within its `good_to` 97 times in 100 or more in ten situations.
      - [x] Two receivers that drift apart: the quartz names the right one, or `fault()` is
        `blame::either` and `good_to` has the parting in it (decision 0249, item 8).
      - [x] Why `gpsdo_bench`'s "discipline update" takes 102.1 ns on a Ryzen 9 5950X and
        1,352 ns on the i7-4810MQ (2026-12-16): `fmath::sqrt` was an integer root until
        2026-12-23. The sources of 2026-12-16 take 518 ns on the 5950X, and 114 ns with
        today's `fmath`; "ensemble update" 1,027 and 395 ns. No subnormal number is in it.
      - [x] `gpsdo_bench`'s "discipline update" closes its loop and checks that it keeps the
        lock. Before, its phase ramped and the loop went round lock, holdover and recovery.
        - [x] Its number from a quiet machine, in the README's table (2026-12-25).
      - [x] What a second costs a Cortex-M33 with its doubles in software, counted by QEMU
        (`cm_gpsdo_second`): 163,000 instructions for `gpsdo::clock` and 1,843,000 for an
        `ensemble_clock<3>`, 0.11% and 1.2% of 150 million. The integer roots are 28% and 7%
        of them. The RP2350's double-precision coprocessor is not used, and at this share
        it is not worth a library of its own.
      - [x] `ensemble_clock<3>` took 21 KiB of stack when its clock locked, and overflowed the
        16 KiB of a microcontroller. It takes 9.3 KiB.
      - [ ] "receiver time-jump detection from receiver messages" breaks 4: wanted
        `clock_reading::jumped`, once a receiver in the tree reports it.
      - Held by the release check: `vtr/gpsdo/capture.hpp converter_config`,
        `vtr/gpsdo/capture.hpp density_config`, `vtr/gpsdo/capture.hpp frequency_config`,
        `vtr/gpsdo/clock_ensemble.hpp member_config`,
        `vtr/gpsdo/clock_ensemble.hpp group_config`,
        `vtr/gpsdo/clock_ensemble.hpp clock_ensemble_config`,
        `vtr/gpsdo/compensation.hpp feedforward_config`,
        `vtr/gpsdo/compensation.hpp calibration_config`,
        `vtr/gpsdo/compensation.hpp dither_config`,
        `vtr/gpsdo/discipline.hpp discipline_config`,
        `vtr/gpsdo/ensemble.hpp ensemble_config`, `vtr/gpsdo/pps.hpp pps_config`,
        `tests/capture_test.cpp`, `tests/clock_ensemble_test.cpp`.
- [x] `hatproto` ([guide](../libraries/time/hatproto/USAGE.md), decision 0249): records
      that say what they are (`frame->as<hatproto::epoch>()`), times in units and how good
      they are (`second->good_to()`), `text_reader` for a Pi with only the serial line,
      and two programs for the Pi, `hatproto_watch` and `hatproto_say`.
      - [x] The board's firmware sends `$PVTRX` ("PPS was at your clock X"), within 1 ns of
        the simulator's own count over two hours, and does what `$PVTRC` asks with `BAUD`,
        `DELAY` and `OUTPUT`.
      - [ ] The firmware refuses `SAVE`, `SURVEY` and the two 10 MHz outputs, sends no
        `cross` record and no marker, and reads no `config` records:
        `platforms/rp2350-gpsdo-hat/README.md`, "Not supported".
      - [ ] `rp2350_board::release_rstidx()` takes index 0 to be one period after the
        timer's value at the release. Every coarse window needs it exact, and the timer is
        not known to a tick against the reference's edge. The twin gives it exactly, so
        only the board on the chip's register models (item F5), or a bench, can show it.

### Batch 9, platform, the machine

- [x] `machine` ([guide](../libraries/platform/machine/USAGE.md)): graded shippable
      (2026-12-24): a console in one line, and transfers whose buffer stays with the
      device until the driver says that it is done or stopped (decision 0250). Target
      example: `examples/machine_dma.cpp`, a disk driver on a model of a cache that the
      library brings, and a disk that does not answer.
      - [x] `machine::console_on<uart>`. The four HALs keep theirs, which hold several
        cores apart.
      - [x] `transfers_.device_writes(buffer)`, `give`, `received(512)`: the mapping, the
        two barriers and the refusal of a buffer that shares a cache line.
      - [x] `machine::testing::cached_memory<8192>`; the tests of `dwc2` keep their own.
      - [x] `machine::board_check<my_board, machine::has_dma, machine::has_console>`.
      - [ ] No driver in `hal/` uses `transfers`: each has a ring and its own record of
        what is in flight. It has run against models only.
      - [x] `tests/freestanding/device_probe.cpp` instantiates `transfers`, over coherent
        memory and over memory behind a cache (2026-12-25).
      - Holds 3: the board, the port and the domain are types of the user's own.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `regs` ([guide](../libraries/platform/regs/USAGE.md)): graded shippable
      (2026-12-24): registers and fields said once, and named without `.template`
      (decision 0250). Target example: `examples/regs_hello.cpp`, the serial port, with a
      wait that has its bound built in, and a model whose FIFO is a lambda.
      - [x] `static constexpr bit<5> fifo_full{};` inside `flags`, with the access of the
        register or of the bits that its type names as flags.
      - [x] `uart.get(flags::fifo_full)`, and `set` with several fields in one write.
      - [x] `wait_until(uart, flags::fifo_full, false, 5ms, clock)`, on any clock.
      - [x] The use of a flag that `fields` does not list is refused by the compiler.
      - [x] A model's hooks are lambdas, `on_read` and `on_write`.
      - [x] The faults of the simulated space have a text, `describe(first.kind)`.
      - [x] `set` of a read-only field or a flag is refused inside `modify`, for a
        callback that takes `auto&`; one that takes `value<R>&` can still do it.
      - [x] `at(dma, channels{}, 3)`, one of several groups of registers.
      - [ ] The drivers use the older form, fields that are types, and `modify` with
        `value<R>&`. Both forms are kept until they are converted; new drivers use values.
      - Holds 3: the bench, a trace, a fixed address and one found at run time are each
        another bus, and the driver does not change.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/asm_probe.cpp`.
- [x] `devicetree` ([guide](../libraries/platform/devicetree/USAGE.md)): graded shippable
      (2026-12-24): the questions that every image asks, answered in one call each
      (decision 0250). Target example: `examples/devicetree_board.cpp`, the free memory
      too, from a boot loader's pointer.
      - [x] `node.text("model")`.
      - [x] `tree.memory()`, `tree.cpus(out)` and `tree.console()`.
      - [x] Devices in use only, unless asked with `dt::every`.
      - [x] `tree.dma_address(node, address, size)`.
      - [x] `for (dt::node node : tree.nodes())`, and the same for `children()` and
        `compatible(name)`.
      - [x] `dt::blob::at(address, limit)`.
      - [x] `tree.usable_memory(also)`, or the reason why there is no answer.
        - [ ] No image starts by the new calls yet: they are tested on the trees of QEMU's
          machines and on built ones, not on a real board's.
      - Holds 3: a file, a boot loader's pointer and a fuzzer's bytes go in the same way.
      - Holds 5: an interrupt or a rate that the tree does not say is no answer.
  - [x] Fixed: `blob::interrupt` reads `interrupts-extended`, before `interrupts` when a
        node has both, and follows a nexus that is a device's interrupt parent
        (`tests/devicetree_references_test.cpp`; four new seeds for the two fixes).
  - [x] Fixed: `blob::clock_rate` has no answer behind a clock controller; it gave the
        rate of the controller's own clock. `examples/web-app/rpi.cpp` says so on its
        console, and phase 15d has the item for a Pi's own firmware.
- [x] `acpi` ([guide](../libraries/platform/acpi/USAGE.md)): graded shippable
      (2026-12-24): every table that is there, and the near memory of a processor
      (decision 0250). Target example: `examples/acpi_machine.cpp`, the tables of
      `examples/q35-tables.bin` by name, and its two nodes with their memory and
      processors.
      - [x] A translation that captures, `basic_tables`.
      - [x] `for (acpi::table table : pc)`, with `table.name()`.
      - [x] `for (acpi::entry record : acpi::entries(madt))`.
      - [x] `pc.memory_nodes()` and `pc.processor_nodes()`.
      - [x] `acpi::search(mapped, address)`.
      - [x] `pc.list_processors(out, boot)`, which says whether its list is complete.
      - [x] `pc.interrupt_input(4)`, for a legacy interrupt.
        - [ ] No image uses the new calls yet: they are tested on the tables of one QEMU
          machine and on built ones, and `search` has not run on a machine with a BIOS.
      - [x] `init` returns why there are no tables, and `describe` has a text for it.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `pci` ([guide](../libraries/platform/pci/USAGE.md)): graded shippable (2026-12-24):
      from a kind of device to its mapped registers and interrupts in three calls, and a
      reset that gives back what the device held (decisions 0246 and 0250). Target
      example: `examples/pci_start.cpp`, a disk started, and started again after a reset
      by the same call.
      - [x] `device.kind()`, `device.is(pci::kind::nvme)` and `pc.first(pci::kind::nvme)`.
      - [x] `device.bridge()->secondary`, and `if (const auto msix = device.msix())`.
      - [x] `pc.open(place, {.bar = 0, .least = 0x1000})`, or a reason: batch 15's
        `pci::host`.
      - [x] `pci::reset_below(port, storage, now, sleep)`, also where the firmware gave
        the addresses. The table of MSI-X is not saved: the driver sends its interrupts
        again, and the result counts who has to.
        - [ ] `reset_below` has run on the simulated space only: no QEMU machine and no
          real card has been reset by it, and no driver in `hal/` calls it.
        - [ ] It does not restore extended capabilities (AER masks, latency tolerance).
      - [x] A `topology_view` on memory of the caller's.
      - [x] `sim_config` keeps the registers from before the program's first write.
      - [x] `pci::enumerate(access, first_bus, visit)`.
        - [ ] `host::all` begins at bus 0; no platform here has another.
      - Holds 3: a file, a window and a simulated machine are one `config_access` each.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/pcie_test.cpp`, `tests/topology_test.cpp`.
  - [x] Fixed: `secondary_reset` waits for a device whose vendor reads 0000, and
        `subtree_restore` waits for the devices behind a switch, a level at a time;
        `restore` says how many functions did not answer.
- [x] `topology` ([guide](../libraries/platform/topology/USAGE.md)): graded shippable
      (2026-12-24): sets that can be gone through, and the groups that share a cache in one
      call (decision 0250). Target examples: `examples/topology_workers.cpp` and
      `examples/topology_nodes.cpp`, with no loop up to `max_cpus`.
      - [x] `for (unsigned id : workers)`, and `ours - its_core`.
      - [x] `for (cpu_group group : pc.groups(workers, 3))`, each worker in one group, which
        says whether its cache is known.
      - [x] `machine::uniform({.packages = 1, .cores = 16, .threads = 2})`, and an
        `add_cpu` that counts as `add_cache` does.
      - [x] `topology-linux` answers for a container's limit on time, `cpu_time()`, and for
        the node of a network card, `node_of_interface("eth0")`.
        - [ ] Both are tested on files in the kernel's shape only, not in a container that
          has a limit, nor on a machine with two nodes.
      - [ ] `examples/multicore-http/main.cpp` still goes through its sets with loops up to
        `max_cpus`, and does not ask for a limit on time.
      - Holds 2: the plans read as what they decide, and a wrong list is refused whole.
      - Holds 3: a machine from Linux, from a test or from a kernel is the same struct.
      - Holds 5: what does not fit is counted, and a guess says that it is one.
  - [x] Fixed: `max_caches` holds the caches of 256 cores (832; it was 64, full after some
        21 cores), and `topology-linux` tells cores apart whose `core_id` Linux repeats in
        each cluster of an Arm package. Both are shown on fake sysfs trees, not on such a
        machine.
- [ ] The AArch64 platforms ask `devicetree` for memory, processors and console (decision
      0250, items 14 to 18) in place of their own loops, which differ: `aarch64-kernel` uses
      a memory node that is marked disabled, and `aarch64-uefi`'s `processor_ids` starts a
      processor twice if the tree lists it twice. Read from the code; no machine with such a
      tree is known. After batch 9, with its own check on QEMU. `rtc_seconds` reads a clock
      that the firmware marks disabled, on purpose: it needs `dt::every`.
- [ ] `topology` knows at most 256 processors, a number fixed when it is compiled; more are
      counted and left out, so a larger server uses a part of itself. `plan/rules.md`
      ("Between embedded and general purpose") wants a size that depends on the machine to
      be a run-time value. Not in batch 9 (decision 0250, "Not now"): `cpu_set` is a value
      with its bits inside, and a `machine` holds its lists inside, so both need memory from
      somewhere, also in a kernel that has no heap yet. `topology-linux` and
      `examples/multicore-http/` use both.

### Batch 10, platform, the buses

- [x] `serial-bus` ([guide](../libraries/platform/serial-bus/USAGE.md)): a chip's driver
      reads like its data sheet (decision 0274; `vtr/serial_bus/driver.hpp`,
      `vtr/serial_bus/pin_spi.hpp`): registers with a number and a type, one error type,
      an address in front of data, and waits with a limit.
      `examples/serial_bus_eeprom.cpp` and the drivers of `hal/ti`, `hal/skyworks` and
      `hal/sciosense` are written with it.
      - [x] Its errors have a text for each value.
      - [x] A transfer whose result is dropped is a compiler warning.
      - [ ] `sb::spi_device flash(bus, {.chip_select = 0, .max_hz = 1'000'000});` breaks
            2: without `max_hz` it compiles, and is refused when it runs. Wanted a
            compiler error, as in `spi` below.
      - Not built, with the reasons in 0274: a transaction of two spans in the controllers
        (a second loop in each cost 104 to 374 bytes; `sb::write` copies instead),
        `bus.recover()` (a controller that can free its lines does it before it answers)
        and a full-duplex `exchange` (no driver in the tree needs one).
      - Held by the release check: `vtr/serial_bus/serial_bus.hpp spi_config`.
      - Holds 1: a register is a line that names it, and an error is returned as it came.
      - Holds 3: the bus and the delay are types that the caller gives.
      - Holds 4: the wait, the scan and a bus on pins are calls, with their limits.
      - Holds 5: the simulated bus calls a chip as a wire would, faults included.
  - [x] `rp2350`'s I2C looks at the lines after an abort that finished, as its contract said
        (`give_up`, `hal/rp2350/include/vtr/rp2350/i2c.hpp`). The datasheet (12.2.10.4)
        says only that the controller issues the STOP and flushes its FIFO, not that the
        lines are free. A device that still held SDA made the next transaction fail.
- [x] Shared: a bus's operation has no program around it (decision 0243, rule 2;
      `vtr/exec/run.hpp`). `exec::run` takes the task, the event sources and, where there
      is one, the executor, and gives back the task's result. It moves the time of the
      simulated controllers of `i2c`, `spi`, `i2s`, `pwm` and `adc`, needs no source that
      can sleep, and panics when a simulation can go no further. The guides of those five
      and of `gpio` are written with it.
- [x] Shared: the same lines on a Pico 2, and a stuck wire on a Pi 3 (decision 0243, items
      13 to 15), on register models. The boards are in 15b and 15d.
      - [x] `i2c::immediate` and `spi::immediate`: a synchronous bus as an asynchronous
            one (`i2c_immediate_test`, `spi_immediate_test`). The chip models of `hal/ti`
            serve a program's own tasks under them (`ti_tasks_test`).
      - [x] `rp2350::gpio_bank` and `rp2350::timer_clock`: its pins waited for, and its
            timer as a clock (`rp2350_tasks_test`); with them a program for a Pico 2 that
            does what the guides do (`hal/rp2350/examples/rp2350_house.cpp` on the models,
            `rp2350_house_pico2.cpp` for the chip).
      - [x] `bcm2835::bsc` looks at its two lines before a START and after a STOP, and
            answers `bus_stuck` (`bcm2835_bsc_lines_test`), for a program that gives it the
            lines. Without them a Pi 3 whose SDA is held low reads zeros.
      - [ ] There is no `rp2350::board`, as 0246's `raspberry-pi` has for a Pi. A person
            with both boards meets these differences: 1. a Pico 2 program begins with some
            25 lines of addresses, reset bits and clocks; 2. a start that fails is `false`
            or an error there, and an exception on a Pi; 3. nothing says that the image is
            on the wrong board; 4. a loop polls at full speed there, and has no named
            interrupts to sleep for; 5. a transaction on a bus holds the core, 0.12 ms for
            a register at 400 kHz; 6. a Pi's `gpio_bank` needs a flag for pins that can be
            waited for, and the Pico's never does.
            - [x] `pico2::computer` (`hal/pico2`, decision 0276): one object that is given
                  the list of what a program uses, with outputs, the timer and the sleep,
                  and a simulated Pico 2 (`pico2_computer_test`).
            - [x] The start-up and the file for the board (`platforms/rp2350-pico2`,
                  `vtr_pico2_image`): `pico2_blink.uf2`, and the start-up on QEMU's
                  `mps2-an505` (`pico2_start_ok_qemu`). Nothing has run on a board.
            - [x] Inputs, I2C and text on a serial port as parts of the list
                  (`pico2_wires_test`), and the lamp of `ti`'s guide as a whole program,
                  `pico2_heat_lamp` (`ti_lamp_pico2_test`). Not on a board.
            - [x] PWM and the watchdog as parts of the list (`pico2_pwm_test`), and the
                  fan of `pwm`'s guide as a whole program, `pico2_cooler`
                  (`pwm_pico2_test`). Not on a board.
            - [x] Sound as a part of the list, `pico::i2s_out<20, 18>` (decision 0278):
                  `play_a440` of `i2s`'s guide runs on it as it is, and its timer for tea,
                  `pico2_tea_timer`, is a whole program (`pico2_sound_test`,
                  `rp2350_i2s_test`, `i2s_pico2_test`). A late program is heard as
                  silence and told; the record has each way to leave with its test. Not on
                  a board.
                  - [ ] Whether a DMA channel started after an abort counts a FIFO's
                        requests anew, and whether its READ_ADDR counts what has arrived,
                        only the chip can say. If not, samples are lost or heard twice
                        after a cancel, and the driver tells it (`rp2350_i2s_test`).
                  - [ ] Sound in, from a microphone with I2S: the PIO has no program for
                    it.
                  - [ ] A second `i2s_out` in one list, on PIO1. Nobody has asked for it.
            - [ ] The GPSDO HAT's start-up leaves an earlier program's DMA, second core
                  and pins running after a debugger's restart.
                  `rp2350::end_earlier_program`, which the Pico 2's start-up calls, is
                  written for both.
            - [x] `sim_space::add` of `regs` panics when its slots are full (`regs_test`): a
                  model can no longer lack a register without a word. No model in the tree
                  did.
            - [x] `rp2350::clocks` is made from the chip, `clocks(mapped_chip{})`, which
                  finds the six blocks itself. The GPSDO HAT's firmware is 32 bytes longer
                  by it, in its board's constructor alone; the Pico's images 8 to 16 bytes
                  shorter.
            - [x] The ADC, SPI and the chip's own temperature sensor as parts of the list:
                  `pico::adc<26>`, `pico::temperature` and `pico::spi<18, 19, 16, 17>`
                  (`pico2_adc_test`, `rp2350_adc_test`, `pico2_spi_test`), and what a list
                  must not say is refused by the compiler (`pico2_refused_1` to
                  `pico2_refused_12`). `pico2_dimmer` is a knob and a lamp. Run on
                  register models only.
                  - [ ] An SD card on SPI is not supported. It would take the SPI mode in
                        `sd` (its own commands and answers, CRC7 for the commands before
                        CRC is off, tokens around a block); a select that stays low over
                        several transactions, or transactions of 512 bytes and more, where
                        `spi` has 64; ones on MOSI while the program reads, where the
                        driver sends zeros (the byte to send belongs in `serial-bus`'s
                        interface); and 74 clocks with the select high before the first
                        command.
                  - [ ] On the first board: how far the chip's temperature and a known
                        voltage are off, and how long the first reading after `start()`
                        is wrong. The header of `hal/rp2350`'s converter lists what the
                        datasheet leaves open.
            - [x] Text over the USB cable that powers the board (decision 0280):
                  `pico::usb_text` in the list, over the new `usb-device` and a driver of
                  the RP2350's controller. The program never waits for a computer, who
                  opens a terminal late reads the last 1,024 characters, and a panic's
                  words outlive the watchdog's restart (`pico2_usb_text_test`,
                  `pico2_start_kept_qemu`). `pico2_hello` is a first program with it. Run
                  on simulated hosts and register models only.
                  - [ ] First: a judge that is not ours, Linux's own USB host. No real
                        computer has met this device, and every check so far comes from our
                        own reading of the specifications. A program on 127.0.0.1 has the
                        device behind it (`usb_device::device` with `serial` over
                        `plain_controller`, then over the RP2350's driver on its model),
                        moved by a script on `testing/running_host.hpp`, and speaks the
                        USB/IP protocol of the kernel's `Documentation/usb/usbip_protocol.rst`:
                        each URB that comes becomes a control transfer or the INs and OUTs
                        of an endpoint. Then `cdc_acm` binds and `/dev/ttyACM*` is opened,
                        closed and read by `cat`, `screen` and a program without DTR.
                        - A small helper needs root: it loads `vhci_hcd` and `cdc_acm`, and
                          hands the connected socket to `vhci_hcd` by writing port, socket,
                          device id and speed (full) to its `attach` file in sysfs. It was
                          not tried: check the format and that the socket is the writer's
                          own. All else runs as a user in the group of the port.
                        - Skipped without the module, and started by hand by the lead,
                          never by a test: it adds a device to the computer that runs it.
                          Never with a real USB device.
                        - Linux's timing over a socket is not a cable's: what depends on
                          microseconds stays with the model's sweeps.
                        - What it answers: whether text of a closed port is kept, the echo
                          before a terminal switches it off, `-hupcl`, the empty packet
                          that says who reads, a program that comes back within a second.
                  - [x] Second: what somebody types, `text.read_line()` and `text.read()`
                        (`usb_device::typing`, decision 0280 items 12 to 15). A line is a
                        value of up to 80 characters, given whole or not at all. The board
                        asks at each opening whether the port echoes, and once more when
                        30 lines end within a second (`usb_device_typing_uses_test`,
                        `usb_device_typing_random_test`, `pico2_typing_test`).
                        `pico2_answers` is a program with it. Run on simulated hosts only.
                        - [ ] An echo that another program switches on in an open port
                              without an opening is noticed after up to about a hundred of
                              the board's own lines, and one that adds no CR and takes
                              over 30 ms never. Neither was seen on a real computer.
                        - [ ] The other uses of the port, a file or a protocol of bytes,
                              and typing on the serial wire of `text`: not built.
                        - [ ] `usb-device`'s guide has no example of `typing` for who
                              writes the part of another board.
                  - [ ] On the first board: the six questions in the README of
                        `platforms/rp2350-pico2`, "To try on the first board".
                  - [ ] The board does not see whether a cable is in (a Pico 2 has a pin
                        for it), draws what it draws while the computer sleeps, has no
                        serial number, and cannot be sent to its boot loader over USB.
                  - [ ] `usb_device_bench`'s numbers are older than the library's last
                        changes: taken again in the next quiet window.
                  - [ ] Other functions than text: CDC-ECM (a board that is a network
                        adapter), mass storage, HID; and DWC2's device mode, for a
                        Raspberry Pi Zero 2 W, under the same `usb-device`.
      - [ ] The pin banks of `bcm2835` and `rp1` have no test for a wait for low that begins
            while a wait for high ends. The one of `rp2350` lacked it too, and a mutant
            survived there.
      - [ ] 63 of the entries in `hal/rp2350/tests/mutations.json` were not run since they
            were moved; three of the 31 that were run had proved nothing before.
- [x] `i2c` ([guide](../libraries/platform/i2c/USAGE.md)): a register is read in one line,
      `co_await i2c::read_register<2>(chip, 0x00)`, and written in one (decision 0243;
      `vtr/i2c/chip.hpp`). `chip_at` binds a chip to the bus and to a pool that has its
      buffers, `when_ready` is the memory's wait for its chip, `vtr::from_be` makes the
      number, and `exec::run` gives back the task's result. The guide's programs are
      written with them. A program that polls too seldom is told `late`.
      - [ ] `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them`
            breaks 5: wanted the wrong order refused by the compiler.
      - [ ] `{.core_hz = core_hz, .restart_may_become_stop_start = true};` breaks 3:
            wanted the field in the chip's own configuration, not for the whole bus.
      - [ ] `read_register` costs 174 instructions more than the same `transfer` (943 to
            1117, Clang 20; 1600 to 1929, GCC 14: `i2c_bench` under `tools/perf/insn.py`).
            The transfer itself takes 0.12 ms at 400 kHz, and the guide says so.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/i2c/i2c.hpp device_config`.
      - Holds 3: one task runs on the simulated bus and on three families of controllers.
  - [x] The Pi's BSC says `late` when `poll()` came too late for a repeated START
        (`hal/bcm2835/include/vtr/bcm2835/bsc.hpp`), and `missed_restarts()` tells it from
        other faults. It was a success, with another register's bytes from a chip that
        forgets its register at a STOP. `restart_may_become_stop_start` allows it for chips
        that do not mind; QEMU needs it. A read that ended before any poll saw how it began
        is `late` too, since nothing shows whether a STOP came before it.
- [x] `spi` ([guide](../libraries/platform/spi/USAGE.md)): a command and its answer are one
      line, `co_await spi::command<3>(flash, 0x9f)`, and a command with its data another
      (decision 0243; `vtr/spi/chip.hpp`). `chip_at` binds a chip to the bus and to a pool
      that has its buffers, and `silent` tells an answer that no chip sent. The guide's
      programs are written with them.
      - [ ] A display's command with a picture behind it, larger than one buffer: "a chip
            select held across transactions" breaks 4: wanted `chip.hold()`.
      - [ ] `auto converter = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});`
            breaks 2: wanted a compiler error for a missing `max_hz`.
      - [ ] A command of several bytes, as a flash chip's reading wants: only `transfer`
            sends one. Wanted `spi::command<64>(flash, std::array{...})`.
      - [ ] `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them`
            breaks 5, as in `i2c` above.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/spi/spi.hpp device_config`.
      - Holds 3: the same task runs on the simulated bus and on a board's.
- [x] `i2s` ([guide](../libraries/platform/i2s/USAGE.md)): a sound is a function of frames,
      `co_await i2s::play(port, memory, fill)` with `frame = {sample, sample};`, and
      `co_await i2s::record(port, memory, look)` with
      `for (const auto [left, right] : block)` (decision 0274; `vtr/i2s/stream.hpp`). The
      tone and the meter are written with them, with no buffer and no second task.
      - [ ] `pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);` breaks 1:
            the addresses of the chip's blocks. Wanted: a board that knows its own.
      - [ ] `say(describe(vtr::exec::run(play_a440(*port, memory, gaps), controller)));`
            breaks 4: the Pi's controller has to be served about every millisecond. Wanted:
            one that takes the samples from memory by itself (DMA).
      - [ ] A second sound on a port that went on has `after_gap()` once although no call
            was late: it tells of the pause before it. `port.stop()` in the function's
            first call stops nothing, and later on the port starts again for the block in
            hand. Both are said in `stream.hpp`; a port that tells whether it runs would
            settle them.
      - [ ] On the BCM2835's register model, with halves of 16 frames and a clock that
            goes away, a player that begins again at once is ended once more with
            `stopped` by the recording's failure, which comes later in the same pass. Not
            seen with halves of 480 frames.
      - Holds 2: what ended a sound is returned, with a text for each.
      - [x] The guide's programs are run by `exec::run` (decision 0243), and need no loop
            of their own.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/i2s/i2s.hpp stream_config`.
      - Holds 3: one task plays on the simulated port and on a board's.
      - Holds 5: a gap is reported in both directions.
- [x] `gpio` ([guide](../libraries/platform/gpio/USAGE.md)): a button is
      `gpio::button button(pin, time);` and `co_await button.pressed()` (decision 0243;
      `vtr/gpio/button.hpp`), and a wait with a limit is one line with `io::within`. The
      guide's programs are written with them and with `exec::run`.
      - [x] A long press, a double press and a repeat while a button is held are made of
            `co_await button.released(stop)` (decision 0274; `examples/gpio_dimmer.cpp`).
      - [x] `pressed()` and `released()` are awaiters, without a frame of their own.
      - [x] Its errors have a text each.
      - [ ] `pi::gpio_bank<registers, true> pins(registers(0x3f20'0000)); // true: with edges`
            breaks 1: a bare `true`. Wanted: a bank whose pins have edges when a program
            waits for one, as `rp2350`'s do.
      - Holds 2: a wait says how it ended, and each error has a text.
      - Holds 4: a button, a long press and a wait with a limit are calls.
      - Held by the release check: `vtr/gpio/gpio.hpp pad_config`, `tests/asm_probe.cpp`.
      - Holds 3: a capability that a chip lacks does not compile, and a write is one store.
      - Holds 5: an edge between two waits is kept.
- [x] `pwm` ([guide](../libraries/platform/pwm/USAGE.md)): a waveform is said as people
      say it, `pwm::pulse(milliseconds(20), microseconds(1500))` and
      `pwm::duty(25'000, 0.30)` (decision 0243; `vtr/pwm/say.hpp`). The guide's programs
      are written with them and with `exec::run`.
      - [x] How the wire is connected is said once, `pwm::attach_inverted(timer, 0)`
            (decision 0274; `vtr/pwm/inverted.hpp`).
      - [ ] `pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);` breaks 1: the
            addresses of the chip's blocks. Wanted: a board that knows its own.
      - [x] The guide's fan reads its TMP117 with `ti::tmp117::thermometer`, which asks for
            the chip's identity before it writes to it. It is a program for a Pico 2 too
            (`pico2_cooler`, `pwm_pico2_test`).
      - [x] Its errors have a text each.
      - Holds 2: a waveform is said in hertz and parts, or as a pulse.
      - Holds 4: what a servo, a lamp and a fan need is there; the rest is in "Not
        supported".
      - Holds 3: one set of calls for each controller, and `quantize` asks without acting.
      - Holds 5: the simulated timer cut no pulse in 1151 changes at random times.
- [x] `adc` ([guide](../libraries/platform/adc/USAGE.md)): a reading is in volts,
      `co_await adc::read_volts(input)`, and so is a series, `adc::measure(input, memory,
      1000)`, which is whole or `samples_lost` (decision 0243; `vtr/adc/volts.hpp`). The
      guide's programs are written with them and with `exec::run`, without an adapter for
      the simulated converter's time.
      - [ ] `adc::samples<100> memory; // before the converter, which writes to it` breaks
            5, as in `i2c` above.
      - [ ] What is in front of the pin is undone at each use. Wanted
            `adc::read_volts(input, adc::divided_by(2))`.
      - [x] Its errors have a text each.
      - Holds 3: the channel brings its scale, so one task runs on any converter.
      - Holds 5: a hole in a capture is reported.
- [ ] `usb` ([guide](../libraries/platform/usb/USAGE.md)): from a port to a keyboard in one
      call. Target example: examples/usb_target.cpp (new): what is typed on a keyboard that
      comes and goes, directly in the port or behind a hub, in one loop over keys.
      - `const auto speed = co_await vtr::usb::reset_root_port(host, time, stop);` breaks 1:
        wanted `const auto device = co_await usb::meet(host, time, stop);`.
      - [x] `co_await keys.pressed(stop)` gives the next key of every keyboard, which may
            come and go meanwhile (`usb::keyboards`, decision 0246, item 13;
            `usb_keyboards_test`).
      - [x] A program with keyboards or scanners alone needs one object:
            `usb::any_keyboard` and `usb::any_scanner`, whose `read_line()` gives whole
            lines and says when one was lost (decision 0273; `usb_any_keyboard_test`,
            `usb_any_scanner_test`, `usb_scanner_runs`). `usb::sockets` runs a taker that
            has work of its own (`runs_in_sockets`).
        - [ ] No real scanner has been used with it.
        - [ ] A keyboard beside a stick still runs two objects, and ends both in the right
              order: `beside.spawn(usb.run(end.token()));`. To put the sockets into
              `usb::keyboards` made `close()` 352 bytes larger there (a prototype).
      - [x] A request that outlives the library's own limit says `timed_out`, not
        `canceled`, and the guides' programs no longer tell the two apart themselves.
      - `alignas(64) std::array<std::byte, 4096> memory{};` breaks 4: wanted a device that
        brings its own.
      - `const char* say(vtr::io::error why) {` breaks 2: wanted an error for an empty port
        and another for a reader without a card.
      - Held by the release check: `tests/hid_test.cpp`, `tests/recovery_test.cpp`.
      - Holds 3: the same task runs on a board's controller and a simulated one.
      - Holds 5: a device pulled out at a random moment ended every wait, in 60 runs.
      - [x] A device in any socket, directly or behind hubs, comes to the program by itself
            (`usb::sockets`), and a stick in any of them is one block device (`usb::stick`),
            over `xhci` and `dwc2` alike (`usb_sockets_test`, `xhci_sockets_test`,
            `dwc2_sockets_test`).
        - [ ] No real hub, keyboard or stick has been used with them. On QEMU
              `usb::sockets` runs with a keyboard and a stick behind a hub
              (`kernel_guides_desk_qemu`, `kernel_guides_note_qemu`). No hub of USB 3 was
              tried but the model's.
      - [x] A file on whichever stick is plugged in: `fat::drive` on `usb::stick`
            (`libraries/platform/usb/examples/usb_note.hpp`, `kernel_guides_note_qemu`).
        - [ ] Over DWC2 the contract breaks a hub at every third of its requests only, to
              stay under a minute with AddressSanitizer.
  - [x] `hid::keyboard::start()` releases the keys that were down when the keyboard was
        pulled out (`libraries/platform/usb/include/vtr/usb/hid_keyboard.hpp`). It kept
        them, and the first press of such a key was lost.
  - [x] On a Raspberry Pi 1 to 3 the DWC2 waits for its writes to memory before a transfer
        counts as done. The BCM2835 ARM Peripherals manual (15.2, USB_GAHBCFG) gives bit 4 as
        "Wait for all outstanding AXI writes to complete before signalling (internally)
        that DMA is done", and bits 2:1 as an inverted burst length; the driver wrote
        Synopsys's burst type there, which left the wait off and made bursts of 1.
    - [ ] Not seen on a board: QEMU ignores these bits. Phase 15's first Pi runs the USB
          demos with it.

### Batches 11 and 12, audio, signals and pictures

Decision 0247 has the design for the eleven audio and signal components, a twelfth,
`audio`, on top of them, the two parts it is built in, and which of the wishes below it
does not follow. Not `color`, `theme` and `text-grid`.

- [x] Part one of 0247, items 1 to 13 (2026-12-24): units, files, named filters, effects and
      the chain.
- [x] Part two of 0247, items 14 to 20 (2026-12-24): loudness by BS.1770-6 and the peak
      between the samples, the player, `switcher`, `hold_back` and `contour::enhancer`.
      `contour_wav` keeps the lower calls; the record says why.
  - [ ] The EBU's test signals 7 and 8, and the recordings of ITU-R BS.2217, are not tried
        against `loudness`: they have to be fetched, and their licences looked at.
  - [ ] No loudness range (LRA, EBU Tech 3342).
- [x] First numbers of `audio_bench` and `audio_meter_bench`, on a quiet machine, in the
      READMEs of `audio` and `audio-meter` (2026-12-25), and those of `contour_bench`.

- [ ] `color` ([guide](../libraries/media/color/USAGE.md)): hex in and hex out, and a
      blend that names its space once. Target example: examples/color_target.cpp (new):
      the tints of a brand color with the contrast of each, in five lines from `"#c2185b"`
      to hex, with no pixel format and no hue set by hand.
      - `decode<b8g8r8x8, srgb>(one)` breaks 2: wanted `from_hex(one)` for a color kept as
        `0xrrggbb`. (Hex text and `0x1f78b5_srgb` came with 12g's (j6a), in `hex.hpp`.)
      - `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: wanted no line.
      - `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: wanted
        `mix<oklch>(blue, yellow, t)`.
      - `shade[0] += step; // lightness` breaks 2: wanted a name for each coordinate.
      - "wants lookup tables for 8- and 10-bit inputs, which the library does not build
        yet" breaks 4: wanted a table that the library builds for a pixel format; a
        `gamut_map` takes about 20 us for a color that does not fit.
      - Holds 3: another space, white, number type or pixel format is another template
        argument or a struct of the user's own, and no call changes.
  - [ ] Defect: greys and white converted to Oklch come out with a chroma of 1e-8 to 4e-8
        and hue 89.88, not hue 0 as the README had it, so `mix` turns a tint of
        `color<srgb>{0.9f, 0.1f, 0.2f}` peach (`#f4a971` halfway to white) instead of pink
        (`#fd9e99` with the hue missing). A test of greys in every polar space would show
        it. CSS Color 4 treats a chroma this small as a missing hue.
- [ ] `theme` ([guide](../libraries/media/theme/USAGE.md)): a theme that costs a large
      program nothing to compile, and nothing to share. Target example:
      examples/theme_target.cpp (new): two files that share a theme, with no struct filled
      by hand.
      - `consteval app_colors pick(theme::mode now)` breaks 1: wanted `struct app_colors :
        theme::table<ground, text, accent, lane> {};`, filled by the library.
      - "Compiling a theme takes seconds" breaks 4: wanted under half a second. Most of it
        is Oklch arithmetic in `fmath`, step by step in the compiler's interpreter.
      - Holds 2: one object has both modes, and `colors[accent][now]` reads as what it is.
      - Holds 3: a color, a rule, a role, a set or a requirement of the program's own is one
        more call on the recipe. Holds 5: no example works around anything.
- [x] `wav` ([guide](../libraries/media/wav/USAGE.md)): graded shippable (2026-12-24): a
      sound to a file and back in one call, a recording of any length, a long file block by
      block, and all of it without files too (0247 item 6; the target program is
      `examples/wav_chime.cpp`).
      - [x] `load`, `save`, `open` and `create`; `input` and `output` over a source and a
            sink of the program's; `from_bytes` and `to_bytes`.
      - [x] The reader takes a length of 0xFFFFFFFF and a last pad byte that is missing.
      - [x] Its errors have a text each.
      - [ ] A recorder that was switched off can leave a header that says 0 bytes of
            sound, with all of it behind. `open` takes that for an empty file:
            `filter_hum` writes 0.0 seconds and ends with 0 (tried, 2026-12-26). Wanted:
            read to the end when the file's own size is 0 too, as with 0xFFFFFFFF, and an
            error or a flag when `data` says 0 and bytes follow.
      - The plan had a loop over the file's blocks; `each_block` is a call in its place,
        since a file that is cut off ends a loop as a whole one does.
      - Held by the release check: `tests/test.cpp`.
- [x] `audio-sample` ([guide](../libraries/media/audio-sample/USAGE.md)): graded shippable
      (2026-12-24): bytes cut anywhere, and the way down to fewer bits with dither (0247
      items 3, 4 and 7; the target program is `examples/sample_pipe.cpp`).
      - [x] `decoder`, `encode` with a `dither`, and `name(format)`.
      - [x] Its errors have a text each.
      - Held by the release check: `tests/test.cpp`.
- [x] `audio` ([guide](../libraries/media/audio/USAGE.md)): graded shippable (2026-12-24):
      effects by name, for a sound that plays or a whole recording (0247 items 1, 12, 13, 16
      to 19, 23 to 25 and 27; the target program is `examples/audio_fade.cpp`, a garden that
      fades from rain at one sample rate to birds at another).
      - [x] `loudness_of`, `true_peak_of`, `player` and `hold_back`.
      - [x] `limiter{.ceiling = -1_dB}`, which turns down only the peaks.
      - [x] `to_rate(48_kHz)`, and a `player` that takes sounds of any rate.
      - [ ] Echo and reverb want memory of the caller's in a chain (0247, "Not now").
      - [x] Its times in the README, from a quiet machine (`audio_bench`, 2026-12-25).
      - Held by the release check: `tests/audio_chain_test.cpp`.
- [ ] `audio-process` ([guide](../libraries/media/audio-process/USAGE.md)): a box with
      named knobs that turn while it plays. Target example: examples/process_target.cpp
      (new): the telephone in stereo, in one object that holds its memory, its strength
      turned during the song, and the fuzz as a function given to it.
      - [x] `workspace<Sections, Channels>` holds the memory (0247 item 19). As one object with
            knobs, the telephone is a chain of `audio`.
      - `if (!effect.bind(telephone, 1, memory, 1, 2.5)) // all of it, 2.5 times as loud`
        breaks 2: wanted `bind(telephone, {.channels = 1, .strength = 1, .gain = 2.5}, memory)`.
      - `bool aliases(const void*, std::size_t) const noexcept { return false; } // and borrows nothing`
        breaks 1: wanted a stage that is only `process`, or only a function.
      - `const double mix = 0.85, volume = 0.5; // 15 % of the guitar stays as it was`
        breaks 4: wanted `box.set_strength(0.5)`, which glides there.
      - Holds 3: filters, channels, block sizes and a stage of one's own each change one
        argument or type.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/test.cpp`.
- [ ] `audio-dynamics` ([guide](../libraries/media/audio-dynamics/USAGE.md)): a band that
      works as soon as it is made, on blocks. Target example: `examples/band_steady.cpp`: a
      booming note held with one object and one call for each block.
      - [x] `hold_back` in a chain of `audio`, on as soon as it is written, and
            `workspace<Channels, Groups>` for the band by itself (0247 item 19). `amount`
            keeps its default of 0: `contour_wav` relies on it.
      - [x] `config::bass_notes(73)` and `config::hiss()`, the same as `audio`'s
            `holding::bass_notes()` and `holding::hiss()`, whose `.notice` says how soon a
            note counts. The numbers are proposals, for ears to judge.
      - [x] `duck` in a chain of `audio`: `music.process(block, voice)`.
      - `band.reset(); // else each later frame is refused too` breaks 5: wanted the frame
        refused and the next one welcome.
      - Holds 2: a chain's band has a pitch, a level and a time with units, and the fields
        of `config` have their unit in the name.
      - Holds 4: detection in the band, linked channels, an onset kept, a controller for
        another sound, and its gain to look at.
      - Held by the release check: `tests/control.cpp`, `tests/test.cpp`.
- [x] `audio-meter` ([guide](../libraries/media/audio-meter/USAGE.md)): graded shippable
      (2026-12-24): blocks in, decibels out, and loudness as it is measured today (0247
      items 14 and 15; the target program is `examples/meter_match.cpp`).
      - [x] `loudness` by BS.1770-6, `true_peak`, and `meter<N>` with `rms_db()` and
            `peak_db()`.
      - [ ] A longer filter in `true_peak`, if it costs little: a reader with 400 samples
            finds up to 1.3 dB more in noise up to half of the rate.
      - [x] `audio_meter_loudness_test` takes 39.5 s on linux-aarch64 under emulation, where
            it took 115.7 (2026-12-25); the host presets run the full sweep.
      - [x] `loudness` at 96 kHz takes 809,200 instructions for 10 ms, where it took 3,030,310
            (2026-12-25): the standard's low-pass, several samples at a time and without the
            taps that are 0. The README says why that rate costs more.
      - [x] `true_peak` takes 599,110 instructions for 10 ms at 48 kHz, where it took
            1,917,768 (2026-12-25): its sums are made for several samples at a time.
      - [x] The times of `audio_meter_bench`, `signal_resample_bench` and `audio_bench` in the
            READMEs are from a quiet machine, after all of them got faster (2026-12-25).
      - Held by the release check: `tests/test.cpp`.
- [ ] `audio-transition` ([guide](../libraries/media/audio-transition/USAGE.md)): "play
      this now", as one call. Target example: `examples/change_many.cpp`: a player whose
      button is pressed at any time, the last press winning, with no class of the
      program's own.
      - [x] `switcher`, whose wish waits, and `shape::equal_power` (0247 item 18).
      - "A failed `process` is sticky until `reset`" breaks 5: wanted the sample silenced
        and counted, as in `audio`.
      - [x] The switcher works out from the filter how long it runs unheard, by
            `signal-filter`'s `time_constant`, as `audio`'s chain does.
      - Holds 1: two calls are all there is, `play` and `process`, and the memory is inside.
      - Holds 2: a strength, a gain, a fade and a shape are named fields.
      - Holds 4: a wish at any time, several filters, any effect of the program's own by way
        of `processor`, and fades for like and for unlike sounds.
      - Held by the release check: `tests/test.cpp`.
- [x] `gain-curve` ([guide](../libraries/media/gain-curve/USAGE.md)): graded shippable
      (2026-12-24): a level in, a factor out, silence included (0247 item 11; the target
      program is `examples/curve_voice.cpp`).
      - [x] `leveler`: `gain(level)`, with `.makeup_db` in its settings. A type of its own,
            since `audio-dynamics` keeps a `compression` for each band and has no use for a
            make-up gain.
      - Held by the release check: `tests/test.cpp`.
- [x] `signal-envelope` ([guide](../libraries/media/signal-envelope/USAGE.md)): graded
      shippable (2026-12-24): a follower that is given sound and asked how loud (0247 item
      10; the target program is `examples/envelope_needle.cpp`).
      - [x] `follower`: a sample or a block of several channels, `level_db()`, and a hold.
      - [x] `ahead`, the gain of a limiter as a part of its own (0247 item 26).
      - Held by the release check: `tests/test.cpp`.
- [x] `signal-resample` ([guide](../libraries/media/signal-resample/USAGE.md)): new, and graded
      shippable (2026-12-24): a signal at another sample rate, block by block (0247 items 21
      and 22; the target program is `examples/resample_card.cpp`).
      - [x] `resampler`: `process`, `end`, `needed` and `window_seconds`, all memory inside.
      - [x] Its times in the README, from a quiet machine (`signal_resample_bench`,
            2026-12-25).
      - [x] From 192,000 to 48,000 it takes 3,374,087 instructions for 10 ms, where it took
            5,037,270 (2026-12-25): a place that is a row of the table takes that row. Its new
            times wait with those of `audio-meter`.
      - [ ] A processor without a floating-point unit wants a shorter filter.
      - Held by the release check: `tests/signal_resample_test.cpp`.
- [x] `signal-filter` ([guide](../libraries/media/signal-filter/USAGE.md)): graded shippable
      (2026-12-24): a filter that keeps its own state (0247 item 9; the target program is
      `examples/filter_heart.cpp`).
      - [x] `chain<N>`: `clean(sample)`, and `change(sections)` while it runs.
      - Held by the release check: `tests/section_test.cpp`.
- [x] `filter-design` ([guide](../libraries/media/filter-design/USAGE.md)): graded shippable
      (2026-12-24): the filters that people ask for by name, and a look at what they do
      (0247 item 8; the target program is `examples/design_equalizer.cpp`).
      - [x] The filters by name with named fields, `butterworth_low_pass<4>` and its like,
            `bilinear` told the pitch to keep, and `response_db`.
      - Held by the release check: `tests/test.cpp`.
- [ ] `contour` ([guide](../libraries/media/contour/USAGE.md)): one object, whose knobs
      are a listener's. Target example: `examples/contour_first.cpp`: a recording with
      much more deep bass, and room made for it, in one line.
      - [x] `enhancer`, with its two knobs from 0 to 1, `yellow`, `orange` and `red`, and
            `room` (decision 0260).
      - `vtr::audio::apply(*band, vtr::audio::gain(-vtr::contour::room(orange)), orange);`
        breaks 3: the room is for the worst tone, so most recordings get softer than they
        must. Wanted: a call that makes just the room that this recording needs.
      - Holds 1: one line in a chain, or around a whole file.
      - Holds 2: a setting is one word, and the middle stays as loud as it was.
      - Holds 4: the knobs turn while the music plays, from no change at all to the most.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/dynamics.cpp`, `tests/test.cpp`.
  - [ ] How strong the default is, and whether the treble's curve is right, is for the
        owner's ears (`examples/contour_listen.cpp` writes files to hear). Phase 13d,
        section 5, has it.
- [ ] `text-grid` ([guide](../libraries/media/text-grid/USAGE.md)): text at a place, more
      letters, and what was drawn. Target example: examples/grid_target.cpp (new): a
      thermostat on a small display, its temperature changed in place, "Küche" in its
      title, and only the rows that `paint` names sent.
      - "glyphs beyond the font" breaks 4: wanted Latin-1 at least, as an option, and a
        font of the program's own.
      - "Cursor movement, escape sequences" breaks 4: wanted
        `screen.put(3, 10, "21.4 °C", {});` in rows kept free of the log.
      - `if (!std::ranges::equal(now, old)) {` breaks 5: wanted
        `for (const auto rows : screen.paint()) display.send(rows);`.
      - `const char32_t c = tg::font_8x16::code_points[screen.at(row, column).glyph];`
        breaks 2: wanted `screen.text(row)`.
      - `const framebuffer_view view{` breaks 2: wanted
        `framebuffer_view view(pixels, {.width = 480, .height = 160}, rgb_888);`, which
        would also check the size of `pixels`.
      - `log::logger<log::config, to_screen> logger{vtr::time::clock_ref(clock), to_screen(sink)};`
        breaks 1: wanted `auto logger = log::to(clock, sink);`.
      - Holds 3: another display is another view, and the log and its task are added
        without a change to the grid.
- [ ] `raster` ([guide](../libraries/media/raster/USAGE.md)): a drawing said once, and shapes
      with corners. Target example: examples/raster_target.cpp (new): the tide gauge of
      `examples/raster_file.cpp` with its line told once, and an arrow at its last value.
      - `line.stroke(places, 3, raster::ends::round);` breaks 1: the program says it twice,
        once to count. Wanted: a call that takes the drawing and a way to get memory, such as
        `raster::shape line(width, height, draw, get_bytes);`.
      - "corners (a curve is always smooth" breaks 3: wanted `shape.fill(corners)`.
      - Holds 2: a line is one call with its places and its width, and a share is a number
        from 0 to 1.
      - Holds 4: dashes, ends, areas and columns are there for who asks, and pixels of any
        kind.
      - Holds 5: no example reaches inside the library or works around a defect.

### Batches 13a to 13c, the Linux, Windows, firmware and hypervisor backends

- [x] `uring`'s `tcp_echo.cpp`, which accepted again at once after every refusal (a spin
      at the descriptor limit), is removed with `udp_echo.cpp`: the guide's servers take a
      bounded count (`uring_first`) or pause after a refusal (`async-io`'s examples).
- [ ] `uring` ([guide](../hal/linux/uring/USAGE.md)): one loop object instead of a ring,
      a clock and an executor, a ring that throws why it cannot start, and failures that
      name what failed. The loop and the text are `iocp`'s item's too.
      Target example: examples/uring_target.cpp (new): the two hundred visitors and the
      disk note, with `uring::loop`, text read as text, and a missing image that says so.
      - [ ] `tap_device` (`hal/linux/uring/src/tap.cpp`, the Linux lead's):
        `interface_gone` takes `EIO` for a deleted interface, and Linux also gives it for
        a write to one that is only down. The device then sends nothing for the rest of
        its life, and nobody is told. Shown with `dhcp_watch` on `tap0`:
        `ip link set tap0 down; sleep 1; ip link set tap0 up`, after which dnsmasq never
        hears it again. A device that is opened before it is up is lost by its first frame
        in the same way, and `open` makes one that does not exist where the program may.
        The guides warn of the first, and their machines refuse the second. Wanted: `EIO`
        is that frame's, and `open` refuses a missing one.
      - `vtr::exec::executor loop{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `uring::loop loop;`.
      - `if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here`
        breaks 2: wanted `uring::ring ring;` that throws `unsupported` or
        `permission_denied`, as the sockets throw; today both read `io_failure`.
      - `listener.close(); // the server's accept then ends closed` breaks 1: wanted
        `io::accept_each` (`async-io`'s item) with a stop token.
      - `vtr::lease answer = buffers.try_acquire();` breaks 2: wanted `no_buffer_space` from
        `receive_from` for an empty lease, which today takes the datagram as no bytes.
      - `std::memset(rest.data(), 0, rest.size()); // a pool's buffer holds what it held before`
        breaks 1: wanted `block.append_zeros(n)`.
      - `std::printf("  failed: %s\n", f.what());` breaks 2: wanted "no such file:
        missing.img" where it reads "I/O failure".
      - `co_return std::string(reinterpret_cast<const char*>(text.data()), text.size());`
        breaks 1: wanted `got.buffer.text()` (`async-io`'s `got.text()`).
      - "files other than as block devices (`block_file`): no byte-granular file I/O"
        breaks 4: wanted `co_await uring::read_file(ring, path, buffers)`.
      - "Unix sockets, and files other than as block devices" breaks 4: wanted
        `uring::unix_listener::listen(ring, "/run/app.sock")`.
      - Holds 3: the same conversation runs on the native stack and the simulator through
        `async-io`'s concepts; IPv6, multishot accept and the exchange stream are a type
        away.
      - Holds 5: no example reaches into `detail/` or works around a defect.
      - Held by the release check: `tests/block_file_test.cpp`, `tests/tap_test.cpp`.
- [ ] `iocp` ([guide](../hal/windows/iocp/USAGE.md)): a server in twenty lines, with text
      sent as text, a time limit in one object, and names instead of addresses. Most of it
      belongs to `async-io` and `executor`, and `uring` gains the same.
      Target example: examples/iocp_target.cpp (new): the order desk with its time limit
      and its end at Ctrl+C, and no class or loop that is there for the library.
      - `std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),`
        breaks 1: wanted `co_await to.write("coming", stop);`.
      - `vtr::exec::executor loop{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `iocp::loop loop;`.
      - `loop.spawn(io::accept_loop(d.door, loop, doorman{d}, {}));` breaks 1: the policy
        is a class with five functions, two members beside it, and a `try` around
        `spawn`. Wanted `loop.spawn(io::accept_each(door, loop, serve));`.
      - `io::linked_cancel_source stop(closing.token()); // when the desk closes, or`
        breaks 1: wanted
        `io::time_limit stop(loop, vtr::time::milliseconds(200), closing.token());`.
      - `const std::jthread other([&] {` breaks 4: wanted
        `co_await iocp::run_elsewhere(port, cook);`.
      - `std::signal(SIGINT, &on_signal);` breaks 4: wanted `co_await iocp::ctrl_c(port);`.
      - "It does no name resolution" breaks 4: wanted
        `co_await iocp::connect(port, "example.com", 443);`.
      - No option of `udp_options` for the receive buffer's size breaks 4: `rio`'s example
        `rio_bursts.cpp` calls Winsock's `setsockopt` itself. Wanted
        `iocp::udp_socket::bind(port, at, {.receive_buffer = 4 << 20});`, and the same in
        `uring` if it lacks it.
      - "A link-local IPv6 address (`fe80::`) is out of reach" breaks 4:
        `io::ipv6_endpoint` has no scope number, and both `iocp` (`src/port.cpp`) and
        `uring` (`src/net.cpp`) give the system 0. From reading, not run. Right for the
        native stack, which has one interface; a PC has several.
      - "A port belongs to one thread" breaks 3: wanted a listener that shares its
        connections out among the ports of several threads.
      - Holds 2: a failure throws a kind that says what happened, and a cancel is a value.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `rio` ([guide](../hal/windows/rio/USAGE.md)): a batch is one call, and the engine of
      a UDP server takes no numbers.
      Target example: examples/rio_target.cpp (new): the game server, its news to all
      players in one `co_await`, and receives that grow with the bursts.
      - `loop.spawn(tell(p.at, news));` breaks 1: wanted
        `co_await socket.send_batch(packets);`, without a coroutine for each packet.
        `io::datagram_socket` would gain it, for `sendmmsg` or io_uring on Linux too.
      - `rio::engine engine(port, {.buffer_size = 0, .close_wait = vtr::time::seconds(1)});`
        breaks 1: both numbers are for TCP. Wanted `rio::engine engine(port);`.
      - "A datagram without a posted receive is lost, and nobody counts it" breaks 3:
        wanted receives that grow when `dry` does, up to a limit.
      - "Receiving several datagrams coalesced into one buffer" breaks 3: wanted a
        measurement on a network card.
      - Holds 2: a failure throws a kind that says what happened, and what is expected is
        a value.
      - Holds 4: the UDP socket of `iocp` and the simulated one take the same calls.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `iphelper` ([guide](../hal/windows/iphelper/USAGE.md)): a watch that takes a
      doorbell, and a test in which the network changes.
      Target example: `hal/windows/iphelper/examples/iphelper_watch.cpp`: a responder that
      follows the machine from one network to the next, name servers included.
      - [x] `read_name_settings`: the servers of all adapters, IPv6 ones too, and the suffixes
        in Windows' order (2026-12-24, for `dns-windows`; `iphelper_test`).
      - [x] `iphelper::change_watch watch(bell);` over what has a `ring()`, so that
        `iphelper` does not depend on `iocp` (`iphelper_names_test`).
      - [x] Its examples print an address with `io::text(address).c_str()`.
      - [x] `name_settings_watch names(bell);` rings for a change of the name servers or
        suffixes alone (`iphelper_names_test`, with the change made up). `dns-windows` has
        it, so a new server is asked within a second and not after ten. Where Windows
        refuses the watch or ends it, names are found as before and `watching()` is false
        (`dns_windows_test`).
      - [ ] "a real change, since the tests alter no setting" breaks 5: wanted a test in a
        virtual machine whose network it may change, for both watches. Until then nobody
        has seen Windows report a new name server to `name_settings_watch`.
      - [ ] `name_settings_watch` rings for any value written under its keys; wanted: only
        when the servers or suffixes are really others.
      - Holds 1: a watch takes the doorbell and nothing else.
      - Holds 4: addresses, connections, routes, name servers and suffixes.
      - Holds 2: a failure throws a kind that says what happened, and "none" is a value.
      - Holds 3: the default connection, a VPN's included, takes no option, and one that
        the user names is another call that gives the same number.
- [ ] `gheap-linux` ([guide](../hal/linux/gheap-linux/USAGE.md)): a heap with other limits
      in one line, and names for the containers on it.
      Target example: examples/gheap_linux_target.cpp (new): the game server on a heap for a
      container of 64 MiB, declared in one line.
      - Holds 2: the heap says what to do next (`more`), and what it has from Linux
        (`footprint()`).
      - `using thing = std::basic_string<char, std::char_traits<char>, on_heap<char>>; // a chest, a door`
        breaks 1: wanted `vtr::gheap::string`, and `vector`, for the ready-made heap.
      - `static vtr::gheap::store_options options() noexcept { return {.memory_target = 64 << 20}; }`
        breaks 3: wanted the options as a template argument of a `linux_heap`.
      - "NUMA placement; a heap for each CPU" breaks 4: wanted memory from the thread's own
        socket.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `allocators-hosted` ([guide](../hal/linux/allocators-hosted/USAGE.md)): a region that
      gives itself back and chooses its own page.
      Target example: examples/mmap_target.cpp (new): the radio, with a region that takes a
      size and nothing else.
      - `from_linux.deallocate(sound->memory, page);` breaks 1: wanted
        `const vtr::alloc::region sound(64 << 20);`, the same as for `allocators-windows`.
      - `const std::size_t page = std::max(from_linux.page_size(),` breaks 1: wanted
        `allocate_huge(bytes)`, which chooses.
      - Held by the release check: `tests/mmap_provider_test.cpp`.
      - Holds 2: a refusal is a value that says why.
      - Holds 3: the call stays the same for other pages: `hugetlb_provider` and the
        provider for Windows take the same calls.
      - Holds 4: any alignment, large pages, and memory given back inside a region.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `log-linux` ([guide](../hal/linux/log-linux/USAGE.md)): graded shippable
      (2026-12-26): a logger to standard error in one line, which outlives its reader.
      Target example: `hal/linux/log-linux/examples/stderr_log.cpp`: the server whose
      reader stands still, and then goes.
      - [x] `log::console_logger lg;`, the same class as in `log-windows`
        (`log_linux_logger_test`).
      - [x] No write raises SIGPIPE, whatever the program does about it
        (`log_linux_logger_test`).
      - [ ] What a line through a pipe costs is not measured: `log_linux_bench` has it,
        and wants a quiet machine.
      - Holds 2: lost lines are counted, and the log says how many.
      - Holds 3: waiting or not is one word, and any descriptor will do.
      - Holds 4: pipes, terminals, sockets and files, with colours where they belong.
- [ ] `malloc-shim` ([guide](../hal/linux/malloc-shim/USAGE.md)): a message that says which
      block was misused.
      Target example: examples/malloc_shim_target.py (new): the notebook, whose message has
      the block's size.
      - `vtr panic: gheap: a freed block was written to (page.hpp:...)` breaks 2: wanted the
        block's size, and who freed it. In `gheap`, so for every program on it.
      - "The C library's other calls about its heap (tuning, statistics)" breaks 4: wanted
        this heap's numbers from `mallinfo2`.
      - [ ] `malloc_shim_bench` has one thread only. With eight, a loop that is not in the
        tree gave 14.7 ns a pair against glibc's 12.3: put it in the benchmark, then see why.
      - Holds 1: the program changes in nothing, and one variable starts it.
      - Holds 3: preloaded or linked, it is the same heap.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `random-linux` ([guide](../hal/linux/random-linux/USAGE.md)): graded shippable
      (2026-12-26): a generator is there with its secret or not at all. Target example:
      `hal/linux/random-linux/examples/getrandom_example.cpp`: the passwords, with no key of
      zeros and no `if`.
      - [x] `generator::from(source)`, in `random`, throws when the source refuses
        (`random_test`). The web app's root generator on Linux uses it. The images' global
        ones keep `seed_from`: they are there before the processor's generator can be asked,
        and an image that gets no secret stops.
      - Holds 1: one type without options, and one line to link.
      - Holds 3: a test takes another source in its place.
      - Holds 4: it fills any buffer, and Linux's generator needs nothing else.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `dns-windows` ([guide](../hal/windows/dns-windows/USAGE.md)): Windows' own rules for
      single domains, too. New with batch 5 (0248 item 10).
      Target example: `hal/windows/dns-windows/examples/dns_windows_host.cpp` as it is, given
      a name that only the VPN's servers know.
      - [x] The object, with the servers and suffixes of the adapters that are up
        (`iphelper::read_name_settings`), the hosts file and `localhost` (2026-12-24;
        `dns_windows_test`, and by hand names of the Internet on Windows 11).
      - "It does not know the rules for single domains" breaks 4: wanted the policy table
        read, and each name asked of the servers that it says.
      - "Questions go out as they are" breaks 4: wanted a word when Windows is set to encrypt
        them, or encryption here too.
      - "a real change of network" breaks 5: wanted a run in the virtual machine, whose
        network a test may change.
      - [x] Names under a suffix that ends in `.local`, as a company's, are asked of the
        servers (2026-12-25; `dns_windows_test`), as in `dns-linux` below.
      - [x] Numbers from a quiet machine, in the README: `dns_windows_bench` (2026-12-25).
      - [ ] Not tested: a Windows whose IPv6 is off. `dns_linux_family_test` has the shared
        code.
      - Holds 1: a line to make, and one for a lookup.
      - Holds 2: each outcome has a text, and a file that cannot be read an exception that
        names it.
      - Holds 3: other settings and another hosts file are an argument, and on Linux the
        object has the same calls.
- [x] `dns-linux` ([guide](../hal/linux/dns-linux/USAGE.md)): graded shippable
      (2026-12-25): a service of a Kubernetes cluster is found by its short name. New with
      batch 5 (0248 item 10). Target example: `hal/linux/dns-linux/examples/host.cpp`, given
      `db.shop` with the settings of a container in Kubernetes.
      - [x] The search list, for a name without a dot (2026-12-24; `dns_linux_search_test`).
      - [x] IPv4 sockets where there are none for IPv6, as in some containers (2026-12-24;
        `dns_linux_family_test`, with a filter of system calls and with IPv6 switched off in a
        network namespace).
      - [x] `options ndots`: a name with fewer dots goes through the search list first
        (2026-12-24; `dns_linux_search_test`).
      - [x] Names under a search domain that ends in `.local` are asked of the servers, so the
        target example finds `db.shop` with a cluster's settings (2026-12-25; `host_runs`,
        `dns_linux_search_test`, `dns_search_test`, `dns_windows_test`). It asks
        them alone, a deviation from RFC 6762 3 that the owner accepted (0248 item 10).
      - [ ] Not tested: a real Kubernetes cluster. A scripted server stands for one.
      - [ ] Not tested: a kernel built without IPv6. The filter stands for one.
      - [x] Numbers from a quiet machine, in the README: `dns_linux_bench` (2026-12-25).
      - [x] A hosts file of 100,000 lines, as those that block advertisements have, kept
        the executor's core for 2.65 ms at each lookup, on Windows too: a long file has a
        table now, made in steps when the file is read (`dns_hosts_table_test`,
        `dns_linux_test`, `dns_windows_test`; 2026-12-25; 0248 item 10).
      - [x] Numbers from a quiet machine for that table, in the README: the new cases of
        `dns_linux_bench` (2026-12-25).
      - Holds 1: a line to make, and one for a lookup.
      - Holds 2: each outcome has a text, and a file that cannot be read an exception that
        names it.
      - Holds 3: other files are an argument, and on the native stack `net::resolver` has the
        same calls.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `x509-linux` ([guide](../hal/linux/x509-linux/USAGE.md)): an authority that is only
      partly trusted counts in part. New with batch 6 (0242 item 15).
      Target example: examples/x509_linux_first.cpp as it is; only its answer gets truer.
      - "An authority that is only partly trusted counts in full" breaks 4: wanted
        Mozilla's dates, from p11-kit's files where a system has them
        (`/usr/share/pki/ca-trust-source`), since the PEM file has no place for them.
      - "Not reviewed for production use" breaks 4: as for `crypto`.
      - Holds 1: one call without options.
      - Holds 2: its failure is an exception with a sentence, and never an empty list.
      - Holds 3: another file is an argument, and Windows a word in CMake.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `throw-trace-linux` ([guide](../hal/linux/throw-trace-linux/USAGE.md)): a trace
      printed by one call.
      Target example: examples/interpose_target.cpp (new): the bakery, without a function
      that prints.
      - Holds 1: one call prints, as for `throw-trace` (decision 0257).
      - "A statically linked C++ runtime (`-static-libstdc++`, `-static`)" breaks 3: wanted
        a capture for it, as an image without an operating system has one.
      - Holds 2: a program that cannot have it does not link, or says so when it ends.
      - Holds 4: every throw is traced, those of the C++ library too.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `topology-linux` ([guide](../hal/linux/topology-linux/USAGE.md)): graded shippable
      (2026-12-24): the machine as this program may use it, a limit on time included
      (decision 0250). Target example: `examples/discover.cpp`: the workers, with a loop
      over a set of processors, and no more of them than the container has time for.
      - [x] `for (unsigned cpu : pc.one_per_core())`, in `topology`.
      - [x] `cpu_time()`, in processors.
      - Held by the release check: `tests/linux_test.cpp`.
      - Holds 2: what Linux does not say is counted, and a refusal to pin is `false`.
      - Holds 3: a machine that you do not have takes the same calls, from a description or
        from a copy of its files.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `ioring` ([guide](../hal/windows/ioring/USAGE.md)): a file that a program can make
      and let grow, opened by its path.
      Target example: `hal/windows/ioring/examples/ioring_first.cpp`: the page checker, on
      a file that the ring made.
      - [x] `ioring::block_file::open(ring, path, {.block_size = page_size});` with a
        `std::filesystem::path`, wide text or UTF-8 (`ioring_open_test`).
      - [x] A missing file, one that another program holds, a folder and a refused
        permission have a code of `ioring::error` and a sentence each
        (`ioring_open_test`). `iocp` is as it was: the codes of files are `ioring`'s own.
      - [x] `ioring::block_file::create(ring, path, {.blocks = 256});` and `grow`
        (`ioring_open_test`).
      - [x] Who has no blocks is told where to go (2026-12-26): a text is read with
        `std::ifstream`, and a log goes to `log-windows` with the file's handle, whose
        thread writes it.
      - [ ] "Files that are not made of blocks" breaks 3: a server on one thread cannot
        send a file of 1234 bytes from the disk. Wanted
        `co_await file.read_at(offset, std::move(buffer));`, as Asio's
        `random_access_file` has it. That is a second kind of file on the ring, and its
        contract would have to hold for `uring` too: to be decided before it is built.
      - [ ] `uring::block_file` on Linux still takes a `const char*` and makes no file:
        the same shape there is wanted.
      - Holds 1: a path opens a file, and a path with a size makes one.
      - Holds 2: a refusal says what is wrong with the file.
      - Holds 4: making, growing, durable writes, and going past the cache.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `random-windows` ([guide](../hal/windows/random-windows/USAGE.md)): graded shippable
      (2026-12-26): a generator is there with its secret or not at all. Target example:
      `hal/windows/random-windows/examples/bcrypt_example.cpp`: the vouchers, with no key of
      zeros and no `if`.
      - [x] `generator::from(source)`, in `random`, as for `random-linux`.
      - Holds 1: one type without options, and one line to link.
      - Holds 3: a test takes another source in its place.
      - Holds 4: it fills any buffer, and Windows' generator needs nothing else.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `audio-effect` ([guide](../libraries/media/audio-effect/USAGE.md)): a knob that
      chooses among names. New with phase 13d section 6 (decision 0254). Target example:
      examples/audio_effect_first.cpp with `enum class voice { film, music }` as a third
      field, and its names where the stops of a number are.
      - "Knobs that are neither a number nor a switch, such as a choice among names"
        breaks 4: wanted a knob over an `enum`, stored as its place in the list.
      - `audio_effect::knobs(&warm::bass, "bass", 0, 12, &warm::gentle, "gentle");` breaks
        1: wanted the field's own name, with C++26's reflection; the compilers here have
        none.
      - Holds 2: a mistake in the struct is a sentence of the compiler, each with a test.
      - Holds 3: the same struct plays in a program and, on Windows, as a DLL.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `audio-effect-windows` ([guide](../hal/windows/audio-effect-windows/USAGE.md)): a
      DLL that Windows loads, installed by one command. New with phase 13d section 6,
      whose items are the work; decision 0254 has the order. Target example:
      examples/night_knobs.cpp with `audio_effect::default_output()` for the engine's store.
      - "Windows has not loaded an effect of this library yet" breaks 4: wanted the run on
        the virtual machine.
      - "Installing: no INF files, no signature, no program that does it" breaks 4: wanted
        `install.hpp`, after that run.
      - "**Not tested:** no memory at all (`E_OUTOFMEMORY`), the store of a real output"
        breaks 3: `default_output()` exists, and wanted is a run with the store of a real
        output, without administrator rights.
      - Holds 1: a struct, two lines and a line of CMake are the whole DLL.
      - Holds 2: what goes wrong is an exception with a sentence, or a line in the log.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `x509-windows` ([guide](../hal/windows/x509-windows/USAGE.md)): Windows is asked for
      the authority that is missing. New with batch 6 (0242 item 15).
      Target example: examples/x509_windows_first.cpp as it is; only its answer gets truer.
      - "A good server can be unknown here" breaks 4: `tls::connect` has Windows look for
        the missing authority on this computer. Wanted: also one that it has to fetch. A
        decision first: it asks Microsoft's server, so it blocks, and tells it something.
        - What is known (Microsoft's pages on `CertGetCertificateChain` and
          `CERT_CHAIN_PARA`, read 2026-12-26; nothing was tried). vtr calls no such
          function: `system_anchors()` lists two stores, with no flag to set, and checks
          chains itself. So nothing is fetched for us, and nothing of ours waits for it.
        - `CertGetCertificateChain` does fetch: third-party roots, their lists and missing
          intermediates come from the network unless the caller sets
          `CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL` or
          `CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE`. "Most roots should be in a
          crypt32.dll resource", and those need no request.
        - What it costs: a request inside a call that blocks. On the executor's thread it
          stops every connection of the program, so it needs a thread of its own and
          `iocp`'s doorbell. Its limit, `dwUrlRetrievalTimeout`, is documented for
          revocation alone; no page read gives one for a root.
        - It is no rare case. On the first Windows 11 machine tried, `fetch
          https://example.com/` ended with "its certificate is from nobody that is trusted
          here" (2026-12-26). Its chain leads to SSL.com TLS ECC Root CA 2022, or by a
          cross-signature to AAA Certificate Services; the store of roots had neither.
          OpenSSL on Linux accepts the same chain. So `web::client` on Windows refuses
          sites that a browser opens there.
        - Tried in a virtual machine without a network (2026-12-26): for that chain the
          call, told to make no request, gave status 0 and the root, from Windows' own
          resource. It took 55.9 ms the first time, about 1 ms after that, and 15.7 ms in
          a new process. The root is then in the machine's AuthRoot. An issuer that nobody
          has gave 0x00010000, left the store as it was, and later cost 0.07 ms.
      - Microsoft's own list of distrusted certificates is read (2026-12-26). Its entries
        of 16 bytes are the MD5 of the public key's bits, the longer ones the hash of the
        signed part in the signature's own algorithm.
      - [x] A defect (found 2026-12-26, by comparing 66 roots of one PC with what Windows
            says of each): the end of an authority's trust was read also where its mark is
            empty, so two that Windows trusts for servers were left out and not counted.
            And the date beside an authority, from which on Windows does not trust new
            certificates of its, was ignored: five that were in the list have one for
            servers. Both mended in one commit; `x509_windows_compare` now finds no
            difference on that PC.
      - [ ] `x509-linux` does not read the dates that Mozilla has beside some authorities
            (its distrust-after), which the usual bundle of PEM does not carry. The list
            can hold them (`certificate_list::add` with a date).
      - "Not reviewed for production use" breaks 4: as for `crypto`.
      - Holds 1: one call without options.
      - Holds 2: its failure is an exception with a sentence, and never an empty list.
      - Holds 3: Linux is a word in CMake away.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `allocators-windows` ([guide](../hal/windows/allocators-windows/USAGE.md)): a region
      that gives itself back, and large pages.
      Target example: examples/virtual_target.cpp (new): the megabyte, given back at the
      end of its scope.
      - `windows.deallocate(*got, 1 << 21);` breaks 1: wanted
        `const vtr::alloc::region memory(1 << 20, 1 << 21);`. In `allocators`, over any
        provider.
      - "Large pages, which need a privilege" breaks 4: wanted large pages, where the
        account may have them.
      - Holds 2: a refusal is a value that says why.
      - Holds 3: the provider for Linux, `mmap_provider`, takes the same calls.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `log-windows` ([guide](../hal/windows/log-windows/USAGE.md)): a logger to the
      console in one line, and the last lines after a crash. Target example:
      `hal/windows/log-windows/examples/log_windows_first.cpp`: the four lines, with a
      set-up of one.
      - [x] `log::console_logger lg;`, the same class as in `log-linux`
        (`log_windows_test`).
      - [ ] "A crash that is not a panic loses the lines in the ring" breaks 4: wanted a
        handler for crashes that writes them.
      - Holds 1: one line sets it up, and it links and includes one thing.
      - Holds 2: lost lines are counted, and the log says how many.
      - Holds 3: the handle, the buffer's size and the way to write are options, and a
        program without them takes none.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `throw-trace-windows` ([guide](../hal/windows/throw-trace-windows/USAGE.md)): a trace
      printed by one call.
      Target example: examples/throw_trace_windows_target.cpp (new): the bakery, without a
      function that prints.
      - Holds 1: one call prints, as for `throw-trace` (decision 0257).
      - "The C++ runtime as a DLL (`/MD`)" breaks 3: that is Visual Studio's setting for a
        new program. Wanted a capture for it, or a reason in the message why there is none.
      - Holds 2: a build that cannot have it is refused, with the reason.
      - Holds 4: every throw is traced, those of Microsoft's library too, with file and line.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `hyperv` ([guide](../hal/hyperv/USAGE.md)): the machine in one object, devices that
      take their own memory, and an adapter that comes back by itself (decision 0265,
      items 5 to 10). Target example: `hal/hyperv/examples/boot_diary.hpp`: the diary with
      a machine made in one line, and no size chosen by hand.
      - [x] `hv::machine vm;` and `vm.run(program, controller);`, on the simulated host
            `hv::testing::machine` (`hyperv_guest_test`, `guides_hyperv_qemu`).
      - [x] `controller.start(vm.first(hv::scsi_class))`: memory from the machine, two
            equal rings and the bus's processor unless an option says otherwise.
      - [x] `io::must`, as in the item of `virtio`.
      - [x] Each text names its device: "the disk controller did not answer in time".
      - [x] `hv::kept_adapter`, a network card that outlives its adapters
            (`hyperv_kept_adapter_test`).
      - [x] `co_await hv::shutdown_requested(vm)` (`hyperv_shutdown_test`,
            `hyperv_shutdown_fuzz`).
      - [x] A real Hyper-V has run `machine` and `kept_adapter`: Windows 11's, on
            2026-12-26, two images, one run each. After 47 MB of writes without a flush
            `run` came back 0 ms after the program's end, with no trouble. The adapter was
            taken away at 20 s; its memory was settled after 1026 ms, of which our own
            `rescind_linger` is 1000, and no page stayed with the host. In the 3 s after
            it the host changed 0 bytes of the 464 pages, and 0 again after a stop under
            heavy sending. The adapter came back at 45 s and the network with it, and so
            it did in the second run after the stop. The guide's image kept its diary on
            the boot disk.
            - [ ] `shutdown_requested` has not run there: the runner of the Windows PC has
                  no polite stop, and the owner decides about a change to it. To look at:
                  a stop and a restart that Hyper-V asks for, whether the wish comes again
                  on a channel that was opened anew, and what Hyper-V shows when a yes is
                  not kept.
            - [ ] Whether the host sends out memory that it gave back: that needs a
                  capture on the host after a stop under heavy sending.
            - [ ] How long after a withdrawal the host still writes to an adapter's
                  memory. `rescind_linger` (1 s) assumes that it has stopped by then; a
                  simulated device that takes up to 3 s wrote to pages given back in 88 of
                  1,500 random machines. To measure: when the pages last change, under
                  heavy receiving, with the adapter taken away.
            - [ ] A second start of the guide's diary, which tells the time before.
      - [x] `vm.run(write_diary(vm, controller, where, say))`: a device tells its machine
            that it is there, and `run` has no list (decision 0269, items 1 to 4;
            `hyperv_device_test`).
      - [x] `co_await card.receive(stop)`, with a page of the machine's (decision 0269,
            item 8; `hyperv_kept_adapter_test`).
      - [x] Addresses, names and sockets in one object: `hv::board board(print);
            net::machine net(board);`, in the component `hyperv-board`, with
            [a guide](../hal/hyperv-board/USAGE.md) whose program is a clipboard for a
            network, and its image `examples/clipboard` (decision 0269, items 5 to 10;
            `hyperv_board_test`, `clipboard_day_runs`, `clipboard_qemu`).
            - [x] A real Hyper-V has run `clipboard_uefi` (2026-12-27, Windows build
                  26300, "Default Switch", 170 s): address and page, a text put and read;
                  the adapter taken away and another given, after which it has another
                  address, says its name again and still has the text; the 421 with its
                  link and its line.
                  - [ ] Not tried there: "Shut Down" (the runner has no polite stop),
                        `clip.local` looked up from Windows, two clients at once.
            - [ ] `int clipboard_machine(hv::board::print_line print, void (*restart)()) try {`
                  breaks 1: every image prints its failure and restarts by lines of its
                  own. Wanted: a platform that prints what `app_main` throws, and restarts
                  when it asks for it (`platforms/`, the Linux lead's).
                  - [x] `hv::run_machine("clip", program)` was wanted here, and is not
                        built (2026-12-27; decision 0269, "Left out"). On paper, three
                        images: the clipboard loses five lines of eleven; one without a
                        network has nothing to give it a name for; one that writes to its
                        disk after the network's goodbye needs the place between the
                        lines that the call would hide. `examples/fridge/image.cpp`
                        writes the same `catch` on another board, and `uefi_first.cpp`
                        and `virtio`'s images share nothing but that, so the lines are
                        no matter of Hyper-V. The alternative, a call for the clipboard
                        alone, would hide the restart and the error.
            - [ ] `web::result<web::no_content_t, ...>` does not compile, so the
                  clipboard's handler returns a bare `web::status`.
            - [x] A visitor for tests, who asks a server by its name from another computer
                  of the simulated office: `neighbor::ask` in `net-config-testing`
                  (2026-12-27, decision 0269 item 11; `net_config_testing_test`,
                  `clipboard_day_runs`). The example's own class is gone.
            - [x] `hyperv_board_bench` on a quiet machine: 67.2 ns a turn on 2026-12-27.
                  Before, 41.6 without the simulated office's turn: the second loop is 164
                  of the 340 instructions between them.
            - [ ] A host that falls silent in the middle of one network's life: the
                  program waits, and only the next `net::machine` joins the bus again.
            - [ ] Names that a router ends otherwise (`clip.fritz.box`) get a 421, and
                  `web::called` is the program's to say, not the person's at home.
      - [ ] hello-web's adapter has a recovery of its own beside `kept_adapter`
            (`platforms/web-host/hyperv/include/vtr/web_host/hyperv_adapter.hpp`, 274
            lines, with the pause, the memory and the restart that `kept_adapter` has
            too). What it has besides, its lines on the console and its counters, would
            stay. The file is the Linux lead's.
      - [ ] The other integration services: the heartbeat, by which Hyper-V shows that the
            machine is well, key-value pairs and backup.
      - Holds 2: the board's constructor throws with the reason as a text, and an adapter
        that goes later is a cable that is out.
      - Holds 4: the adapter, the shutdown request and the restart are there for a program.
      - Holds 3: the bus and the interrupts take any hypervisor, so the same program runs on
        the simulated host and in an image.
      - Holds 5: the simulated host is a public header, and no example works around a
        defect.
- [x] `uefi` ([guide](../hal/uefi/USAGE.md)): the answer to one call in one piece, and a
      program that needs no file of `memcpy` (decision 0265, items 11 to 13).
      Target example: `hal/uefi/examples/uefi_first.cpp`: one file, and its greeting
      read from the stick.
      - [x] `uefi::take_computer(*firmware, image)`: a `std::expected` with the memory map
            as `->memory` (`uefi_take_computer_test`).
      - [x] The three `describe`s return one kind of text.
      - [x] `uefi::read_file(*firmware, image, u"greeting.txt")`, in the firmware's memory
            or in an array (`uefi_read_file_test`, `uefi_read_file_fuzz`,
            `guides_uefi_qemu`).
      - [x] `c-functions`, the C functions that compiled code calls, in `libraries/core/`
            (`c_functions_test`, `c_functions_no_calls` on each no-OS preset).
      - [ ] `const auto say = [&](std::size_t size) { screen.write(std::string_view(text, size)); };`
            breaks 1: wanted `screen.print("clock:  %lld seconds since 1970\n", ...)`.
      - [ ] `extern "C" unsigned vtr_cpu_index() noexcept { return 0; } // this program has one processor`
            breaks 5: wanted a default that a platform with several processors replaces.
      - [ ] "writing a file, and a list of what is in a directory" breaks 4: wanted
            `uefi::write_file(*firmware, image, u"report.txt", text)`, and a list.
            What it writes to is somebody's stick, so it needs the rule of
            `.claude/rules/drivers.md`, "Demos that write".
      - [ ] Four platforms and `hal/wasm` have C functions of their own:
            `platforms/uefi-common`, `platforms/mps2-an505`, `platforms/riscv32-virt` and
            `platforms/rp2350-gpsdo-hat`, each in src/runtime.cpp. Those that are no
            faster than `c-functions` could link it. The platforms are the Linux lead's.
      - Holds 2: every answer that can fail is a `std::expected`, and each error has a
        text.
      - Holds 3: the retry rules take any firmware, so a test scripts one.
      - Held by the release check: `tests/exit_boot_test.cpp`, `tests/memory_map_test.cpp`.
- [x] `virtio` ([guide](../hal/virtio/USAGE.md)): `virtio::disk` and `virtio::card`, each
      a device that one call starts, and that nobody waits for without end (decision 0265,
      items 1 to 4). The start counter of `examples/virtio_first.cpp` and
      `examples/virtio_disk.cpp` is the target example.
      - [x] `io::must(...)`, in `async-io`: the value of one request, or a throw.
      - [x] `disk.start(place, {.interrupt = line})`, with the rings from the page heap
            (`virtio_disk_test`, `virtio_card_test`, `virtio_memory_test`,
            `guides_virtio_qemu`).
      - [x] `virtio::is_disk` and `virtio::is_card`.
      - [x] `describe(started.error())` says why a disk or a card does not start.
      - [x] `virtio::timed_disk` ends each request after `{.time_limit = seconds(30)}` with
            `timed_out`, and asks the device once a second, while it has work, whether it has
            given up (`virtio_timed_disk_test`, `guides_virtio_qemu`).
      - [x] The interrupt for a changed configuration: a disk without work that gives up is
            switched off within a second.
      - [x] The models are public, in a simulated machine
            (`vtr/virtio/testing/sim_pc.hpp`).
      - [ ] The storage demo (`examples/storage-demo/uefi.cpp`) and the web host write the
            search for the device's numbers and the start by hand: they could use
            `virtio::disk`, `is_disk` and `is_card`. The web host's file
            (`platforms/web-host/uefi/include/vtr/web_host/virtio_nic.hpp`) is the Linux
            lead's.
      - [ ] A disk that grows while the machine runs: the interrupt for it arrives already,
            and the new size is read at the next start only.
      - [ ] `static card_type card(m.pc, m.loop, buffers); // 32 KB, too large for most`
            breaks 1: nearly all of the object is the lists of the buffers that are in the
            card. Wanted: they lie beside the rings, in memory from the page heap.
      - [ ] A board for a virtual machine, so that an address, names and sockets are
            `net::machine net(board);` in place of the guide's four coroutines.
            `virtio::card` has what the concept `machine_card` asks for
            (`net_config/machine.hpp`); the board needs a component above `virtio` and
            `net-config`.
      - Held by the release check: `vtr/virtio/blk.hpp blk_config`,
        `vtr/virtio/net.hpp net_config`, `tests/blk_test.cpp`.

### Batch 14, CPUs and SoCs

- [ ] `aarch64` ([guide](../hal/aarch64/USAGE.md)): a coroutine run on a bare board by one
      call, and a crash that names its line.
      Target example: examples/aarch64_target.cpp (new): the greenhouse in ten lines, whose
      report says `watch` and the line of the bug.
      - `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `vtr::platform::run(watch(sensor));`, the same on every platform.
      - `const unsigned long long alarms = a64::interrupts_taken().timer - before;` breaks
        1: wanted a `print` that knows its arguments, as `log` does.
      - "GICv3 and the ITS" breaks 4: wanted a driver for it, for cloud servers.
      - `a64::print("%d degrees\n", sensor->celsius); // the bug: is there a thermometer?`
        breaks 4: a panic or a fault ends in `platform::finish(1)`, which turns the board
        off (`platforms/aarch64-kernel/src/board.cpp`), so nothing unattended comes back.
        Wanted: a program can choose `platform::reset()`, on every platform that has it.
        Design (Claude's, 2026-12-24; nothing is built):
        - One name, `vtr::platform::after_crash()`, `[[noreturn]]` and `noexcept`. It is
          what `vtr_panic_handler` (`platforms/uefi-common/src/runtime.cpp` and
          `trace.cpp` beside it) calls in place of `finish(1)`. The platform's own is a
          weak symbol that calls `finish(1)`, so a program that says nothing keeps today's
          end, at the cost of one jump.
        - A program chooses by defining it: `reset()`, then `finish(1)` in case the reset
          does not come. That is a choice at link time, so no flag is read in a crash.
        - A normal end (`app_main` returns) stays `finish(status)`: only a panic or a fault
          restarts. An image under test keeps the default, or QEMU would boot for ever.
        - A crash at every start restarts for ever. A pause before the reset (5 s, the
          clock read with interrupts off) keeps the report readable and the power supply
          calm. A count of restarts needs memory that survives a reset, which no platform
          here promises: left out, and said in the guide.
        - The report must be out before the reset. `finish` waits for nothing after its last
          line, and a reset would cut what is still in the serial port's FIFO: the pause
          covers it.
        - Platforms without `reset()` get it first, or refuse the definition at link time.
        - Tests: on `virt`, an image that panics once and is seen to boot twice (QEMU
          without `-no-reboot`, ended by the test after the second banner); on `raspi3b`
          the same through the PM block; and the size of an image that does not choose.
        - Set aside: a watchdog left running through `finish` (it needs a watchdog, and
          hides a crash as a hang); a run-time setting (state that a crash may have
          overwritten).
      - `bool bind_scanner() { return a64::bind_spi(interrupt, line, /*edge=*/false); }`
        (`arm`'s guide) breaks 2: a binding cannot be undone, and a second one of the same
        interrupt gives false, so a function that opens a device works once. Wanted: a
        binding that ends with its owner.
      - `a64::set_interrupt_sink(nullptr); // on every way out: `raised` ends here` (`arm`'s
        guide) breaks 2: whoever forgets it leaves a pointer to a dead object, and the next
        interrupt writes through it. Wanted: a sink that takes itself out, or `run` that
        sets it and takes it out; on `x86_64`, `cortex_m` and `riscv` as well.
      - Held by the release check: `tests/crypto_features_test.cpp`,
        `tests/drivers_test.cpp`.
      - Holds 2: in this guide's own programs, whose crash says the function and its line;
        the two calls of `arm`'s guide above are open.
      - Holds 3: another serial port, another interrupt controller and more cores are
        fields or one call.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] A crash names its function and its line through `tools/symbolize/symbolize.py`,
        and its callers (decision 0257 item 15; `kernel_guides_virt_qemu`).
- [ ] `x86_64` ([guide](../hal/x86_64/USAGE.md)): a coroutine run on a bare PC by one call.
      Target example: examples/x86_64_target.cpp (new): the strobe light in ten lines.
      - `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `vtr::platform::run(flash());`, as for `aarch64`.
      - `const long long late = (executor.now() - due).ns;` breaks 1: wanted a `print` that
        knows a duration.
      - "CPU hot-plug, a core stopping" breaks 4: wanted a core that can be stopped and
        started again.
      - Held by the release check: `tests/console_test.cpp`,
        `tests/crypto_features_test.cpp`, `tests/entropy_test.cpp`,
        `tests/tsc_math_test.cpp`.
      - Holds 2: a mistake of the four kinds is named, and a processor that lacks a part
        is refused by the part's name.
      - Holds 3: the timer is a type that the caller chooses; `hyperv` brings another.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `cortex_m` ([guide](../hal/cortex_m/USAGE.md)): a chip that can be bought.
      Target example: examples/cortex_m_target.cpp (new): the door alarm with a clock that
      the board brings, SysTick for one.
      - `cm::timer_clock clock;` breaks 3: wanted `setup` over a clock and a serial port of
        the board's, as `aarch64` takes a serial port in two functions.
      - `cm::set_interrupt_sink(&interrupts);` breaks 2: wanted that `run` sets it, or a
        panic at the first interrupt without one.
      - `cm::enable_line(meter_line); // the handler shut it` breaks 2: wanted that the next
        `wait` on the line opens it, on every machine (`riscv`'s `enable_line`, `aarch64`'s
        `rearm_spi`), so that nobody can forget it.
      - `constexpr unsigned meter_line = 0;` breaks 4: wanted `route_device_lines`, as
        `platforms/riscv32-virt` has it; the lines are one range of eight inputs.
      - [x] A device that held its line re-entered the handler for ever, and no coroutine
        ran to serve it (a water meter without its clear ran into the 55 s of
        `cm_guides_qemu`). The handler shuts the line now, and `enable_line` opens it
        (`cm_held_line_qemu`).
      - `vtr::exec::run(executor, house(executor, interrupts), idle, interrupts);` breaks 1:
        wanted `vtr::platform::run(house());`, as for `aarch64`.
      - "TrustZone partitioning (SAU, IDAU) and the MPU" breaks 4: wanted the MPU over
        address 0 and the program's code: a read through a null pointer gives a number
        today, and a write changes the program (seen in QEMU, 2026-12-24).
      - Held by the release check: `tests/drivers_test.cpp`.
      - Holds 5: no example reaches inside the library or works around a defect; the water
        meter's hook, which did, is gone.
- [ ] `riscv` ([guide](../hal/riscv/USAGE.md)): the RP2350's cores, and a fault by its
      function's name.
      Target example: examples/riscv_target.cpp (new): the robot's report says `paint`.
      - "Naming the place of a fault" breaks 2: wanted `tools/symbolize/symbolize.py` to
        read `mepc`, as for `aarch64`.
      - "The RP2350's external interrupt controller, Xh3irq" breaks 4: wanted its driver
        (phase 13f has it).
      - "Interrupt nesting and priorities" breaks 4: wanted the PLIC's priorities, which
        the driver sets all alike.
      - `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `vtr::platform::run(dry());`, as for `aarch64`.
      - Held by the release check: `tests/drivers_test.cpp`, `vtr/riscv/plic.hpp config`.
      - Holds 3: a serial port and an interrupt controller of the board's go in by one
        macro and one function.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `arm` ([guide](../hal/arm/USAGE.md)): a serial port that brings its own interrupt,
      and says where a character was lost.
      Target example: examples/arm_target.cpp (new): the till on `virt` with a port that is
      given its interrupt line and served by the run loop, in half the lines.
      - `port.set_kick([](void*) noexcept { a64::self_interrupt(line); }, nullptr);` breaks
        2: wanted an argument of the constructor.
      - `while (co_await raised.wait(line, stop))` breaks 1: wanted a port that is served
        without a coroutine of the program's own.
      - [x] `scanner = port.connect();` over an open stream gives an open one, where the move
        assignment closed the port that both shared; an overrun counts once, not twice; and
        `open` reads DR after it turned the FIFOs on, without which QEMU took no more
        characters (`accept_input` in `hw/char/pl011.c`), so that `kernel_guides_virt_qemu`
        hung in 1 of 5 runs under load (`arm_test`).
      - `if (!got.status || *got.status == 0)` breaks 2: wanted the bytes before the loss,
        then a value for it.
      - "Modem lines (RTS/CTS flow control, DTR, DSR, DCD, RI)" breaks 4: wanted RTS and CTS.
      - "parity and two stop bits" breaks 4: wanted them as fields of `open`.
      - Holds 3: the registers, the clock and the device that moves the bytes are types that
        the caller gives.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `bcm2835` ([guide](../hal/bcm2835/USAGE.md)): a Raspberry Pi 3 as one object that
      hands out its parts, and a firmware that can be asked at any time.
      Target example: examples/bcm2835_target.cpp (new): the Pi on the mast, whose program
      asks for its heat and its power supply while it works, without an address in it.
      - `registers(0x3f00'b880), words, 0xc000'0000, // where that processor finds address 0`
        breaks 1: wanted a `pi3` that reads the addresses, the DMA offset and the clock
        from the device tree, for `firmware`, `pm` and `thermal` as for the buses.
      - [x] `watchdog_start` refuses a time above `watchdog_max_ms` and starts nothing; it
        shortened it without a word.
      - [x] After a lost answer one question waits for it, and the next ones are refused at
        once; a second `firmware` object with a buffer of its own can ask meanwhile.
      - [x] `watchdog_start` takes a duration, never fires before it, and `pi::watchdog`
            has it without an address (decision 0273, `raspberry_pi_watchdog_test`).
        - [ ] QEMU's Pi starts again at once when it is started, so no image has tried it.
      - `mast::work_guarded(power, work);` breaks 4: after a crash `finish(1)` calls
        `pm::power_off()`, which replaces the running watchdog's count and boots the halt
        partition. Wanted: the restart designed under `aarch64`, above; here `reset()`
        goes through `pm::reset()`.
      - [x] The models are in `vtr/bcm2835/testing/`, for a program's own tests.
      - [x] A question to the firmware is awaited, and ended by the mailbox's interrupt:
            `co_await computer.temperature()` and `power_supply()` of a `pi::computer`
            (decision 0273, item 3; `raspberry_pi_computer_test`).
      - [x] A picture on the HDMI screen: `pi::screen` and `pi::text_screen`, in the guide
            of `raspberry-pi` (`raspberry_pi_screen_test`, `kernel_parcel_counter_qemu`).
      - No guide shows `rng`, `aux_uart`, `sdhost`, `dma` or `gpclk` at work (from the
        batch's intent review).
      - [ ] The mini UART gives lines through `serial::port` (`mini_uart_receiver`), but
            it has no object like `pi::serial_port`, and tells no damage but a BREAK.
      - Held by the release check: `vtr/bcm2835/aux_spi.hpp aux_spi_config`,
        `vtr/bcm2835/bsc.hpp bsc_config`, `vtr/bcm2835/dma.hpp dma_channel_config`,
        `vtr/bcm2835/spi0.hpp spi0_config`, `tests/aux_spi_test.cpp`, `tests/bsc_test.cpp`,
        `tests/dma_test.cpp`, `tests/firmware_test.cpp`, `tests/gpio_asm_probe.cpp`,
        `tests/gpio_test.cpp`, `tests/soc_test.cpp`, `tests/spi0_test.cpp`.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `rp1` ([guide](../hal/rp1/USAGE.md)): the pins of a Pi 5 from one call.
      Target example: examples/rp1_target.cpp (new): the quiz, whose `main` opens the chip
      in one line and prints the reason when it cannot.
      - `if (!found || !chip.start(bench.dev, *found, bench.rp1.windows()))` breaks 1:
        wanted `rp1::open(device, bridge, map)`, which gives a started chip or throws why
        not, with the pins as `chip.pins()`.
      - `rp1_tests::gpio_model wires(bench.rp1);` breaks 3: wanted `gpio_model.hpp`, and
        `fixture.hpp`'s bus with one chip on it, in `testing/`.
      - "QEMU has no Pi 5" breaks 4: wanted a start-up for the board (phase 15g).
      - [x] A lost chip is told: the poll that finds it ends the waits with `fault`, a pin's
        `level()` gives `fault`, and `gpio_bank::present()` asks an idle bank.
      - `lamp->write(false); // goes nowhere, and says nothing` breaks 2: `read()` is true
        when the link is lost, as an open button is, and generic code over `digital_input`
        and `digital_output` cannot ask. Wanted: the concepts of `gpio` have a form that can
        say `fault`, on every bank that sits behind a bus.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `pico2` ([guide](../hal/pico2/USAGE.md)): a program that can be asked something.
      Target example: examples/pico2_target.cpp (new): the lamp is switched by what
      somebody types into the terminal.
      - `auto [lamp, text] = computer.start(); // in the order of the list` breaks 2:
        wanted names that come from the list.
      - "What somebody types into the terminal: it is thrown away" breaks 4: wanted
        `co_await text.read_line(room)`.
      - "It has not run on a board yet" breaks 4: wanted a run on a board, with each of
        the three systems.
      - Holds 1: a list, `start()` and `run()`; nothing is copied without a meaning.
      - Holds 3: the serial wire, a number of one's own and the simulated board are a word
        away.
      - Holds 5: no example reaches into `detail/`.
- [ ] `usb-device` ([guide](../libraries/platform/usb-device/USAGE.md)): a board that is
      more than a port that talks.
      Target example: examples/usb_device_target.cpp (new): a device that answers what is
      typed, and one that is a network adapter.
      - "Text from the computer: what it sends is taken and thrown away" breaks 4: wanted
        `text.read()`.
      - "Network adapters (CDC-ECM), disks and keyboards: no function here does them yet"
        breaks 4: wanted a board that is a network adapter.
      - Holds 1: an identity, a controller and a function, and three calls.
      - Holds 2: the names are the reader's: a cable, a computer, text.
      - Holds 3: another controller or function is another type.
      - Holds 5: no example reaches into `detail/`.
- [ ] `rp2350` ([guide](../hal/rp2350/USAGE.md)): a signal of one's own in one step.
      Target example: examples/rp2350_target.cpp (new): the lights of the tank, whose
      `start` names the program, the pin and the time of a step, once each.
      - `block_.exec(0, pio::ins_set_pindirs_1); // the pin is an output` breaks 1: wanted
        `configure` to set the direction of the pins in `out_base` and `set_base`, and to
        take a `gpio` that it hands them over from.
      - `.clkdiv_int = 15, // 150 MHz / 15: a step is 0.1 us` breaks 3: it is right for
        one clock only. Wanted: the time of a step, with the divider from the running
        `clock_plan`.
      - [x] The models are in `vtr/rp2350/testing/`, for a program's own tests.
      - "every block is tested against a model written" breaks 4: wanted a start-up for a
        Pico 2, with the image definition that `platforms/rp2350-gpsdo-hat` has, and a run
        (phase 15b).
      - Held by the release check: `vtr/rp2350/clocks.hpp pll_config`,
        `vtr/rp2350/dma.hpp dma_config`, `vtr/rp2350/gpio.hpp pad_config`,
        `vtr/rp2350/pio.hpp sm_config`, `tests/clocks_test.cpp`, `tests/dma_test.cpp`,
        `tests/i2c_test.cpp`, `tests/pio_test.cpp`, `tests/spi_test.cpp`,
        `tests/target_probe.cpp`, `tests/timer_gpio_test.cpp`, `tests/uart_test.cpp`.
      - Holds 2: a wrong program does not compile, and a full place or a running helper is
        an error with a name.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `barrier` ([guide](../hal/barrier/USAGE.md)): a missing barrier that a test finds.
      Target example: examples/barrier_target.cpp (new): the same ring, whose test fails
      when any one of the three barriers is taken out.
      - "A missing `dma_rmb` is caught by no test" breaks 2: wanted a model of a device that
        sees loads as well as stores, or a checker of the compiled driver.
      - Holds 1: each barrier is one call without arguments.
      - Holds 3: there is nothing to replace; each processor has its own instruction.
      - Holds 4: the three are all that the nine DMA drivers here use.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `sifive` ([guide](../hal/sifive/USAGE.md)): a transfer that wakes the processor.
      Target example: examples/sifive_target.cpp (new): the flash chip's name read by
      `run`, with the processor asleep between the bytes.
      - "Nothing wakes a sleeping core" breaks 2: wanted the block's interrupt, or a
        `next_due()` that is due at once while frames are on their way. Today a plain idle
        source makes a transfer of up to 8 bytes last to its bound, 2 ms, and a longer one
        `timeout`: read in `spi.hpp` (`next_due`, `step`), and shown by no test.
      - `auto flash = controller.attach({.chip_select = 0, .max_hz = 50'000'000});` breaks
        2: wanted `chip_selects` without a default. It is 1, and a newcomer's program for a
        device on chip select 1 compiled and was refused.
      - "two and four data lines" breaks 4: wanted four, with `spi-nor`'s quad reads.
      - Holds 1: the block is a type, two numbers and a flag.
      - Holds 3: the registers and the clock are types that the caller gives.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] A `wait` that goes to sleep opens its line, on `cortex_m`, `riscv`'s PLIC, `aarch64`'s
      level SPIs and the Pi's controller, where the program had to call `enable_line`,
      `rearm_spi` or `rearm_irq` after each interrupt, and a forgotten call left the line
      silent. Decision 0237 has the rule, its exceptions, what was rejected and the measured
      cost. The wish is Claude's, from the friction of `cortex_m`'s guide.
      - Each machine that shuts lines has a source of its own (`cortex_m::interrupt_source`
        and so on). What makes a line one that is shut takes that type, so the plain
        `exec::interrupt_source` does not compile there.
      - Held by `executor_interrupt_gate_test`, `executor_interrupt_spin_test`,
        `cm_held_line_qemu`, `rv_plic_qemu`, `kernel_bcm_raspi3b_qemu` and
        `kernel_level_spi_virt_qemu`.
      - [ ] On a real PLIC, a completion for a source that nobody claimed (the first wait on
            a line) is shown harmless, or to bring one empty interrupt at most. The
            specification (1.0.0, "Interrupt Completion") does not say what a gateway does
            with it. QEMU's model accepts it; phase 15 has the board.

### Batch 15, device drivers

Decision 0246 has the design for `e1000`, `nvme`, `xhci`, `dwc2`, `sdhci` and
`lan95xx`, the order of the steps, and which of the wishes below were wrong.

- [ ] `designware` ([guide](../hal/designware/USAGE.md)): a block that the chip's library
      hands out ready, and a bus that serves itself.
      Target example: examples/designware_target.cpp (new): the freezer on a Pico 2, with
      the bus served by a task beside another one.
      - `{.clock_hz = clock_hz, .fifo_depth = 16}, wires);` breaks 1: wanted `rp2350` to
        hand out the block with its clock, its depth, its pins and its reset, as
        `rp1::i2c_block` does in part. 13f has the port of `rp2350`'s own `i2c_master` onto
        this driver, which is the place.
      - `while (!now.has_value())` breaks 3: wanted one task that serves any bus driver: it
        waits for the interrupt or `next_due()`, then calls `poll()`. Every driver of
        decision 0088 has this loop, and each program writes it.
      - `std::puts(done.status.error() == spi::error::unsupported ? "  too long for this select"`
        breaks 2: wanted an error that says too long, and the longest length from the device.
      - "no public register list" breaks 4: wanted a run of the sound and DMA blocks on a
        board (phase 15).
      - Holds 5: no example reaches inside the library or works around a defect.
      - [x] `start()` could only fail on the RP2040 and RP2350, whose IC_COMP_PARAM_1 reads
            0: `fifo_depth` in the configuration says what the block does not
            (`designware_i2c_test`).
- [ ] `sciosense` ([guide](../hal/sciosense/USAGE.md)): the time between two edges as a
      number, and a chip that says whether it is still there.
      Target example: the rangefinder and the gauge, with no arithmetic on periods.
      - `return periods * 100'000 + to.stop - from.stop;` breaks 1: wanted
        `tdc.picoseconds(from, to)`.
      - `controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});`
        breaks 1: wanted `as6500::tdc tdc(controller, 0, clock);`.
      - [x] A converter says whether it still has its settings: `tdc.check()` reads them
            back, and gives `restarted` when they are gone (decision 0243, item 12;
            `sciosense_test`, `examples/sciosense_faults.cpp`).
      - [x] A data line that is held low is `wrong_id` from `drain`, and gives no edge.
            Before, each `drain` gave 68 edges at period 0.
      - [x] The GPSDO HAT's firmware calls `check()` for a converter that gave no result in
            a whole second, and starts one that lost its settings again
            (`gpsdo_hat_twin_test`). It stayed silent until the image started again.
      - Holds 2: what the driver can see of a missing, restarted or held chip is an error
        with a text.
      - Held by the release check: `vtr/sciosense/as6500.hpp config`.
      - Holds 3: the bus and the delay are types that the caller gives, so `distance` runs
        on the model and on a board.
      - Holds 4: every setting of the four inputs, the queues and the clock has a name, and
        `gpsdo` goes on where a time scale is needed.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `skyworks` ([guide](../hal/skyworks/USAGE.md)): a plan taken from the export as it is,
      and a chip that keeps itself running.
      Target example: examples/skyworks_target.cpp (new): the chip started from an export's
      text, polled from a loop, trimmed and slid in a line each.
      - `auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6);` breaks 1: wanted
        `chip.dco(0, 20e-6)`.
      - `return moving.transform([](double) {});` breaks 1: wanted
        `output->offset()` for what was set, and no result to drop.
      - "the program holds the plan as a list of registers" breaks 4: wanted
        `chip.bring_up(si534x::clockbuilder(text))`.
      - `then(step::load, now_ms + 400); // the chip needs 300 ms from the end of the preamble`
        breaks 4: wanted `chip.poll(now)`, which also sees a supply that failed between two
        steps (the preamble's registers read back before the plan).
      - `const double step = seconds > 0 ? 1e-7 : -1e-7;` breaks 4: wanted
        `output->slide(25e-9)`.
      - Holds 2: a chip that lost its power is an error of the next step.
      - Holds 3: the bus and the delay are types that the caller gives, and the same steps
        run at once or from a loop.
      - Holds 5: no half-written divider is made active, whatever the bus does.
  - [x] A chip that lost its power is noticed by the next DCO step, which gives `restarted`
        and writes no numerator (decision 0243, item 11). Before, the step reported success
        and its bytes went to other registers. The look is DEVICE_READY and the sticky
        SYSINCAL, which makes a step 8 transactions instead of 2 (`skyworks_test`,
        `examples/skyworks_power.cpp`). That a real chip's start leaves the flag up is
        phase 15b's to see.
- [ ] `ti` ([guide](../hal/ti/USAGE.md)): a DAC that takes volts.
      Target example: examples/ti_target.cpp (new): the thermometer and the voltage, with
      the bench from public headers.
      - [x] Its two models are in `vtr/ti/testing/`, for a program's own tests.
      - `std::round(volts / reference * 65536)` breaks 4: wanted `dac.write_volts(3.3)`.
      - `{.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz}`
        breaks 1: wanted `dac8830::dac dac(controller, 0);`.
      - Holds 2: the calls (probe, measure, write) say what they do, and each error has a
        text for a person.
      - Holds 3: the bus and the delay are types that the caller gives, so the same
        program runs on the model and on a board.
      - Holds 5: no example goes around a defect, and the models are public.
- [ ] `e1000` ([guide](../hal/e1000/USAGE.md)): a card that starts in one call, and a
      cable that a program can wait for.
      Target example: examples/e1000_target.cpp (new): the socket tester on a PC and on
      the model, on public headers.
      - [x] `describe(started.error())` says why the card does not start, the model is
            `<vtr/e1000/testing/sim_nic.hpp>` for a program's own tests, and `nic_config`
            has `valid()` for its rings (the vectors depend on the chip: `init` checks them).
      - [x] `e1000::card` starts with one call, takes its memory itself, sleeps between
            interrupts and notices within a second that the card is gone (decision 0246,
            item 7; `e1000_card_test`, `guides_e1000_qemu`). `virtio`'s guide still has its
            `vm_card`: that driver is in hello-web's image.
      - [x] `co_await io::link_change(card, time, stop)` waits for the cable, for every
            packet device with `link_changed()` (`async_io_test`, `e1000_card_test`).
      - A frame that the card drops because no buffer waits is counted by the card and
        read by nobody: wanted it in `nic_stats`.
      - Holds 3: the same `check_socket` runs on the model and on both chips.
      - Holds 4: the same program sleeps until a frame comes, copies none, and names one
        chip, so its image has the code of one.
- [ ] `nvme` ([guide](../hal/nvme/USAGE.md)): a drive that starts in one call, has a time
      limit, and lets the processor sleep.
      Target example: examples/nvme_target.cpp (new): the report on each drive of a PC and
      the loading of a picture, without the guard, on public headers.
      - [x] `describe(started.error())` says why the drive does not start, the model is
            `<vtr/nvme/testing/sim_controller.hpp>` for a program's own tests, and `config`
            has `valid()`.
      - [x] `nvme::drive` starts with one call on a machine's `pci::host`, and takes its
            memory itself (decision 0246, item 5; `nvme_drive_test`, `guides_nvme_qemu`).
      - `vtr::lease blocks = vtr::lease::borrow(bytes); // room for bytes, none in it yet`
        breaks 1: a reader's first write failed for want of the `commit` after it. Wanted
        `write_blocks(place, bytes, block_write::fua)` on a span, for every block device.
      - [x] Each request to `nvme::drive` has a limit, `{.time_limit = seconds(30)}`, after
            which every request ends and the drive is switched off.
      - [x] `virtio`'s disk has such a limit too, as a type of its own,
            `virtio::timed_disk`, and its guide needs no guard (`virtio_timed_disk_test`).
      - [x] `nvme::drive` waits for as long as the controller reports (CAP.TO), and lets the
            rest of the program run meanwhile. `init` still counts register reads.
      - [x] The completions of `nvme::drive` come by MSI-X or MSI, `{.interrupt = line}`.
      - `using driver = nvme::legacy::device<drive, nvme::testing::host_dma>;` breaks 4:
        gone when `fat` takes a converted device (13j's E9).
      - `co_await vtr::when_all(load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),`
        breaks 1: wanted `block::load(disk, first, into)`, for every block device.
      - Holds 3: the same functions run on the model and on a PC.
- [ ] `sdhci` ([guide](../hal/sdhci/USAGE.md)): a board's slot in one object, and files on
      the card in one type.
      Target example: examples/sdhci_target.cpp (new): the door's log on a Pi's slot, on
      public headers, with one card type.
      - [x] `sd::card` says `not_connected` where nobody answers CMD8 and ACMD41, no longer
            `unsupported`, so an empty slot without card detect is called one.
      - `inline const char* why(vtr::io::error e) {` breaks 2: wanted
        `describe(met.error())`, the shared item on errors.
      - [x] `pi::card_slot slot(board)`, in the new component `raspberry-pi`, has the
            address, the pins, the clock and this chip's wait between two writes
            (decision 0246, item 16; `raspberry_pi_card_slot_test`,
            `kernel_guides_sd_qemu`).
      - [x] The examples for a machine sleep between interrupts, by `exec::on_line`.
      - [x] Files on the card with the one card type: `fat::drive` with `keep`, `load` and
            `append` (decision 0245; `hal/sdhci/examples/note_start.hpp`,
            `kernel_guides_card_log_qemu`).
        - [ ] A card of more than 32 GB has exFAT, and no `drive` takes it.
      - [x] `describe` of an `sdhci::init_error` says why the slot does not start, and the
            model is `<vtr/sdhci/testing/sim_sdhci.hpp>` for a program's own tests.
      - Holds 3: the same `report` runs on the model and on QEMU's Pi.
- [ ] `dwc2` ([guide](../hal/dwc2/USAGE.md)): the keyboards of a Pi's sockets in a few
      lines.
      Target example: examples/dwc2_target.cpp (new): the program that reads a keyboard
      in any socket, without its sink, its addresses or its board code, on public headers.
      - [x] `usb::sockets` starts the hubs and gives out the addresses, on every controller
            (decision 0246, items 9 to 12). `dwc2`'s own guide keeps the hub in the
            program's hand, for one that wants it so.
      - [x] `usb::keyboards` is every keyboard in every socket, `co_await keys.pressed()`
            (item 13; `usb_keyboards_test`, `raspberry_pi_usb_port_test`,
            `kernel_guides_desk_qemu`). It tells of presses, not of releases.
      - [x] `pi::usb_port usb(board)`, in `raspberry-pi`, is switched on and started by one
            call (item 17).
      - [x] The examples for a machine sleep between interrupts, by `exec::on_line`.
      - [x] `describe(started.error())` says why the controller does not start, and the
            model is `<vtr/dwc2/testing/sim_dwc2.hpp>` for a program's own tests.
      - [x] `dwc2_root_watch_test` takes 1.5 s on linux-gcc, not 18.2, and 4.8 s at `-O0`
            (the standalone build took 93 to over 120 s); `dwc2_next_port_test` 1.0 s, not
            8.3, and 4.4 s. A bed ends with its `run()`s. While nothing moves a turn is up
            to a millisecond, not a microframe, as on the other controllers' beds; that
            was the larger part. The time without frames now begins at every turn, not at
            every seventh. What an early end does not see, a watcher that acts after its
            `run()`, has a case of its own ("after a run that ended"), which the old end
            did not check: it let the time go by and looked at nothing.
      - "Isochronous transfers, high-bandwidth endpoints" breaks 4: wanted isochronous
        transfers, as for `xhci`.
      - Holds 2: a refusal, a device that is silent and one that is gone are told apart by
        their errors, and `text()` of the examples is one `switch` over them.
      - Holds 3: the same `list_sockets` runs on the model and on QEMU's Pi.
- [ ] `cadence` ([guide](../hal/cadence/USAGE.md)): a network card that sets its own speed,
      and a serial port that a program can wait for.
      Target example: examples/cadence_target.cpp (new): the list of a network's machines
      on the model and on a board, on public headers.
      - `using memory = vtr::aarch64::identity_dma; // the controller sees the processor's caches`
        breaks 4: wanted the GEM over `noncoherent_dma`, as the Pi's drivers have it.
      - `card.set_link(*link); // the controller has to send at that speed` breaks 1:
        wanted `co_await card.link_up(stop)`, the shared wait of `e1000`'s item
        (`io::link_change`, which the GEM does not fit: its cable is `phy`'s), with the
        transmit clock.
      - [x] The example for a board sleeps between interrupts, by `exec::on_line`
            (`kernel_guides_cadence_qemu`).
      - [x] `exec::on_line` takes a `gem_device` as it is: it calls `acknowledge()` after
            an interrupt, which lets the level interrupt go. `poll()` does not, or every
            round of the loop would read a register (`executor_on_line_test`,
            `kernel_guides_cadence_qemu`).
      - [ ] `exec::on_line` refuses, when it compiles, a device whose `acknowledge()` it
            cannot use. And one `run` for the takers of `usb::sockets` and a network,
            which a program now starts one by one.
      - [x] `describe(started.error())` says why the controller does not start, the model is
            `<vtr/cadence/testing/sim_gem.hpp>` for a program's own tests, and `gem_config`
            has `valid()`.
      - [x] `co_await port.read_line(room)`, for every serial port: `vtr::serial-port`
            over the receivers of the PL011, the mini UART and the Cadence UART (decision
            0273, items 7 to 10; `serial_port_test`, `serial_port_fuzz`, `cadence_test`,
            `kernel_scale_display_qemu` on the PL011).
        - [x] `co_await port.write("S\r\n")` does not hold the loop, and `ask()` gives the
              line that answers, over the PL011, the mini UART and the Cadence UART
              (decision 0273, items 13 and 14; `serial_port_write_test`,
              `serial_port_ask_test`, `raspberry_pi_serial_port_test`, the example
              `parcel_scale`).
          - [ ] A device that sends something behind each line's end (an ETX, a prompt)
                and then pauses gives `read_line()` one line and none after it. Wanted a
                field of `line_rules` that names the character; a guess would take the
                rest of a cut line for a line.
          - [ ] A device that says "wait" (XON and XOFF, RTS and CTS) is not heard.
          - [ ] No image boots `parcel_scale`, and no real UART has sent with it. Wanted
                a test on QEMU's Pi whose peer answers an `S`.
          - [ ] The Pi's header has one port. Wanted a second one, for a scale and a
                label printer at one Pi: a USB serial adapter as a `serial::receiver` and
                `serial::sender`.
        - [ ] A loop that stands still while a cable goes out and comes back in a line
              does not see the pause, and gives a line without its middle.
        - [ ] No real UART has been read with it, and the Cadence one in no image.
      - Holds 3: the same `who_is_here` runs on the model and on QEMU's ZCU102.
- [ ] `lan95xx` ([guide](../hal/lan95xx/USAGE.md)): a Pi's network socket as one object that
      finds its chip, its address and its cable by itself.
      Target example: examples/lan95xx_target.cpp (new): a PC woken over the network,
      without the card, the path and the keeper, on public headers.
      - [x] `pi::network_socket network(usb, board, time, buffers)`, in `raspberry-pi`, is
            the card, the path and the keeper in one: a taker of `usb::sockets`, beside
            keyboards and sticks, that asks the firmware for its address and starts the chip
            again (decision 0246, item 18; `raspberry_pi_network_socket_test`). The guide's
            examples use it.
        - [ ] No chip has run it. On QEMU's Pi it drives a CDC-ECM adapter
              (`kernel_guides_library_qemu`), which says nothing about `lan95xx`.
        - [ ] It asks a `pi::board` for the address, so an adapter with a LAN9500 on another
              board still needs the driver, a path and a keeper of its own.
      - [x] The example for a board is on `pi::computer` (decision 0273), and runs on the
            simulated Pi (`lan95xx_pi_runs`), where it was only compiled.
      - [x] `usb::sockets` runs the network socket, so a program awaits `sockets.run()`
            alone (`runs_in_sockets`, decision 0273, item 5;
            `raspberry_pi_network_socket_test`).
      - `usb::cdc::root_path` finds only a CDC-ECM adapter: an adapter with a LAN9500 that is
        plugged in without a hub has no path. Wanted the finder as a parameter, as
        `hub_path` has it.
      - [x] The example for a Pi starts `raspberry-pi`'s USB port, and sleeps between
            interrupts. It has run nowhere: QEMU's Pi has no such chip.
      - [x] The model is `<vtr/lan95xx/testing/sim_lan95xx.hpp>`, for a program's own tests.
      - [ ] `usb::cdc::supervisor::last_error()` keeps `canceled` when the keeper is stopped
            during an attempt, does not hold `no_buffer_space` when the pool had no scratch
            buffer, and is never cleared after a start that succeeded.
      - [ ] A chip that takes nothing of any frame (its transmitter answers NAK for good) is
            never started again: only `tx_timeouts` counts it.
      - [ ] `receive_room()` before the first start is smaller than after it (1526, then
            2048 at high speed), so a pool sized by it too early is refused later.
      - [ ] To check in the manual, or on a real Pi: MAC_CR.RCVOWN in half duplex (is it
            wanted set, so that the chip does not hear itself?), LED_GPIO_CFG (never
            written: do the socket's lamps work?), and HW_CFG.RXDOFF, which the driver
            expects to be 0 after a reset.
      - Holds 2: the keeper keeps the last error, and `to_string` says why the chip does not
        start.
      - Holds 3: the same `wake` runs on the model and compiles for the board.
- [ ] `raspberry-pi` ([guide](../hal/raspberry-pi/USAGE.md)), new with decision 0246: the
      parts of a Pi 3 as objects that start with one call.
      - [x] The board, the card slot and the USB port, on a simulated Pi and on QEMU's
            (`raspberry_pi_board_test`, `raspberry_pi_card_slot_test`,
            `raspberry_pi_usb_port_test`, `kernel_guides_desk_qemu`).
        - [ ] Nothing of it has run on a real Pi: the interrupts, the firmware's answers and
              split transactions for a slow keyboard behind the 3B's own hub (QEMU's hub is
              full speed, and makes none).
      - [x] `pi::network_socket`, step 7 of the record: the network and the keyboards of a 3B
            on one hub, on the simulated Pi with the chip's model and on QEMU's with a
            CDC-ECM adapter (`raspberry_pi_network_socket_test`,
            `kernel_guides_library_qemu`: a DHCP address and two web requests).
      - [x] A device's program in a screenful (decision 0273): `pi::computer` has the loop
            and its parts' interrupts, and with a screen, a barcode scanner, the box's
            heat, a serial port and a watchdog no program names an address or an interrupt
            (`raspberry_pi_parcels_test`, `raspberry_pi_scale_test`,
            `kernel_parcel_counter_qemu`, `kernel_scale_display_qemu`).
        - [ ] It has run in QEMU and on models only. The record lists what a real Pi has
              to answer.
        - [ ] After a crash the Pi switches off and the screen stays dark. Wanted: the
              restart designed under `aarch64`.
        - [ ] The images of the desk and of the library's desk, and the Pi examples of
              `dwc2`, `sdhci` and `usb`, still have a loop of their own and `board_lines`.
              Wanted: `pi::computer`, where the example is not about the driver itself.
              It is one change with `platforms/aarch64-kernel`: each example is a function
              that takes the executor, the idle source and the interrupt source, and an
              `app_main` in `demo/` makes those, binds the lines and calls it.
          - To change there: `demo/guides_desk_demo.cpp` (`pi_at_desk`),
            `guides_library_demo.cpp` (`pi_in_library`), `guides_usb_demo.cpp`
            (`list_usb_of_pi`), `guides_pi_demo.cpp` (`usb_pi.cpp`),
            `guides_note_demo.cpp` (`usb_note_pi.cpp`), `guides_card_log_demo.cpp`
            (`sdhci_log_pi.cpp`) and `guides_sd_demo.cpp` (`sdhci_pi.cpp`), which then
            call the example with a `pi::computer`. Those of the note and of the card's
            log write to the medium before that, through `guide_board`, and need the
            computer there too. Then the SOURCES and DEPS of these images in
            `CMakeLists.txt`; and in `tools/tidy_profiles.py` the files that become an
            `app_main` themselves, as `parcel_counter_pi.cpp` is.
          - What stays: `demo/guides_board.hpp`, which `guides_cadence_demo.cpp` uses, the
            tests and what each expects, and the platform's headers and start-up.
            `sdhci_pi.cpp` shows the driver itself and may stay on a `pi::board`.
      - [ ] A paint can cost a scan. A slow scanner behind the 3B's hub is read by split
            transactions, whose second half may come 250 µs late at most; after that the
            report is lost, and the scan is asked for again. The loop that serves them
            also paints. A page of 640 by 360 that scrolls is about 3.9 million
            instructions, and its top line about 180,000 (linux-clang, x86-64, from
            `text_grid_bench` under `insn.py`: 281,450 for a row of 128 characters). The
            first is longer than 250 µs on any Pi 3; the second is near it. No time was
            taken on a Pi.
        - A paint harms only when it begins between the two halves. One that follows a
          scanner's own report does not: 1,440 scans with one scanner and 2,880 with two,
          each painted at up to 600 µs a row, lost none on the simulated Pi. Not measured:
          a paint that a clock or the network starts, since the model wakes a program only
          where a frame begins.
        - [x] A read whose second half came late is in doubt, and the next packet's data PID
              settles it (`usb::pipe::in_doubt`, decision 0277; `dwc2_doubt_test`,
              `raspberry_pi_parcels_test`). A poll that is lost while nobody scans costs no
              scan any more.
          - [ ] Two reads in doubt with no report between them cannot be settled so, and
                count as a loss: the scan after them, within ten seconds, is asked for
                again although it may be whole. So does one before a scanner's very first
                report. With one split in 2,000 harmed, 183 questions for 2,400 scans
                (455 before; `raspberry_pi_random_scans_test` keeps the bound).
          - [ ] A hub may give a report in two parts (PID MDATA) when it crosses a
                microframe's end. Linux's and FreeBSD's drivers do not look for it, and no
                public text says what the core reports. A part that comes alone is a short
                report: the scan is asked for again, and is never wrong. Wanted: a look on
                a real Pi (decision 0273's list), and the second part fetched if it needs
                it.
        - [x] After a scan whose Enter was lost, the same code scanned once more is taken:
              two readings that agree (decision 0277, item 7; `usb_any_scanner_test`,
              `raspberry_pi_parcels_test`). A scanner's speed does not do: one that pauses
              in a code would pass half a number.
          - [ ] Another parcel scanned first, and a code of five characters or fewer, are
                still refused once after it.
        - Dearer: the splits served in the interrupt handler, which ends both. A paint in
          slices does not do alone: the smallest, one line of text, is near the limit.
      - Holds 3: the same `sit_at_desk` runs on the model and on QEMU's Pi.
- [ ] `xhci` ([guide](../hal/xhci/USAGE.md)): a port that gives its device in one call, and
      a change of a port that a program can wait for.
      Target example: examples/xhci_target.cpp (new): the watch, without its table of
      ports, its pause or its addresses, on public headers.
      - [x] `describe(started.error())` says why the controller does not start, and the
            model is `<vtr/xhci/testing/sim_xhci.hpp>` for a program's own tests.
      - [x] `xhci::controller` starts with one call, sleeps between interrupts, and gives
            its memory back when it is pulled out (decision 0246, item 7;
            `xhci_controller_test`, `kernel_guides_virt_qemu`, `guides_qemu`).
      - [x] Addresses, and a second sink for a hub, are not the program's any more:
            `usb::sockets` has both (items 9 to 11).
      - [x] `usb::root_watcher` (`vtr/usb/root_watch.hpp`) watches a controller's root
            ports, gives out the addresses and tries a device twice. It replaces the
            guide's `watch`, with its table of ports, and its wait of 5 s for each device
            that hangs. Built as designed below, but for these:
        - A second try gives way also to a device that was lost, and to another `run` that
          waits for address 0 while this try has it. Without the second, the bound of two
          `run`s did not hold.
        - A device that is gone is told before one that came, so a sink with room for one
          stick has let go of it when it shows at the other half of its socket.
        - What `connected` and `failed` throw comes out of `run`; the next `run` goes on.
        - Two readers had the guide's new part. The newcomer's program, a count of
          keyboards over two `run`s, compiled and printed what it should at its first
          run. The second reader found that a throw of `failed` for a lack of memory was
          taken for the watcher's own, and that a second try gave way to another `run`
          though its device had an address by then; both are fixed. It also found 17
          sentences or lines of the example that were wrong for a reader's program.
        - `sim_host` and the test model of `dwc2` answered a silent or a broken device as
          one that refuses. Both now tell the three apart.
        - What a program writes is `hal/xhci/examples/xhci_watch.cpp`, whole but for the
          bench. It prints each arrival and loss, "the stick: not connected" once the
          stick is pulled out, and "timed out" for a mute device:

          ```cpp
          // Tells what comes and goes, and reads one stick until it is pulled out.
          struct ports_sink {
            bench::driver& controller;
            vtr::exec::executor& time;
            vtr::io::cancel_token stop;
            usb::msc::disk<bench::driver, vtr::exec::executor> disk{controller, time};
            vtr::exec::task_scope reader{time};
            usb::device stick{};
            usb::place where{};

            void connected(usb::place at, const usb::device& found,
                           std::span<const std::byte> configuration) {
              std::println("port {}: {:04x}:{:04x}", at.port, found.descriptor.vendor,
                           found.descriptor.product);
              const auto storage = usb::msc::find_storage(configuration);
              if (!storage || reader.live() != 0)
                return;
              stick = found;
              where = at;
              try {
                if (reader.spawn(read_on(*storage)))
                  return;
              } catch (const vtr::out_of_space&) { // for the task itself
              }
              std::println("port {}: no memory to read it", at.port);
            }
            vtr::task<void> disconnected(usb::place at) {
              std::println("port {}: gone", at.port);
              if (at == where)
                co_await reader.join(); // from here on nothing uses `stick`
            }
            void failed(usb::place at, vtr::io::error why) {
              std::println("port {}: {}", at.port, to_string(why));
            }

            vtr::task<void> read_on(usb::msc::storage_function function) try {
              const auto ready = co_await disk.start(stick, function, stop);
              if (!ready) {
                std::println("the stick: {}", to_string(ready.error()));
                co_return;
              }
              vtr::lease block = vtr::lease::borrow(stick_memory);
              while (!stop.requested()) { // the first block, ten times a second
                block.clear();
                auto got = co_await disk.read_blocks(0, 1, std::move(block), stop);
                block = std::move(got.buffer);
                co_await time.sleep_for(milliseconds(100), stop);
              }
            } catch (const vtr::failure& lost) {
              std::println("the stick: {}", lost.what());
            }
          };

          vtr::task<void> watch(bench& on, vtr::io::cancel_token stop) {
            static ports_sink sink{on.controller, on.executor, stop};
            static usb::root_watcher ports(on.controller, on.executor, sink);
            vtr::lease scratch = vtr::lease::borrow(usb_memory);
            co_await ports.run(scratch, stop);
            co_await sink.reader.join();
          }
          ```

          With two devices at a time the call is
          `vtr::when_all(ports.run(one, stop), ports.run(two, stop))`, each `run` with a
          `scratch` of its own. The sink stays as it is.
        - Is it shorter? `watch` and `meet` were 62 lines, and only printed. The same on
          the watcher is about 20: `connected` without the stick, `disconnected` without
          the join, `failed`, and `watch`. The rest above uses the stick, which the old
          program did not do. No address, port loop, try or `meet` is left.
        - The sink. `connected` is a plain function, so it cannot keep the watcher from
          the ports: it copies `device`, starts a task and returns. `configuration` lies
          in `scratch` and is good until then. A request to a device that is gone ends
          with `not_connected`, which is how the task learns of it. `disconnected` may
          come while that task still runs, and returns only when nothing uses the `device`
          any more. Until then nobody gets its address, its port is left alone, and this
          `run` serves no other port, though it looks at them.
        - `failed(place, why)` comes once the tries are used up: `timed_out` (mute), the
          transfer errors, `io_failure` (a descriptor that does not parse),
          `message_too_long` (a configuration larger than `scratch`, not tried again) and
          `no_buffer_space` (no memory for a frame, or no address free). A device that
          failed for any reason but the last is asked nothing more until it is pulled out.
          `no_buffer_space` alone is not the device's fault: it is told once, uses up no
          try, and `run` tries that port again every 250 ms, so `connected` may still
          follow. A device that was never `connected` gets no `disconnected`, and of one
          that left during its try nothing is told.
        - `usb::place` is {the hub's address, 0 for the controller itself; the port}, two
          bytes, comparable, so that one sink can serve a hub's ports as well.
        - [x] The devices behind hubs come to one place too: `usb::sockets` (decision 0246)
              enumerates them, at an address of the bus below, and offers them to its takers
              with those of the root ports. `hub_watcher` keeps its own sink.
        - Address 0 and the addresses are kept by one object, `usb::shared_bus`: which
          device is at address 0 (hub and port), whether an enumeration holds it, a
          disable that a hub still owes, and 128 bits for the addresses in use. It passes
          requests on to the controller and is a `host_controller` itself. `root_watcher`
          has one, `bus()`, which a program gives to its `hub_device`s. A root port or a
          hub's port on it takes address 0 before its reset and lets go after SET_ADDRESS,
          or once the port is off; the others look again every 10 ms. Whoever is next
          first sends the disable that is owed. For all that goes through the bus this
          closes 13f's open hazard, with one record in place of the one planned there.
        - What the bus does not close: a hub or an enumeration that uses the controller
          past it. A record in the controller itself would catch that, but adds a field of
          about 32 bytes, and code, to every image with USB, with one device or many.
        - Addresses: the bus gives the highest one that is free, and takes it back after
          `disconnected`. The hubs' sinks choose theirs today; on the bus,
          `enumerate_port` refuses one in use (`invalid_argument`), so no two devices have
          the same. With all 127 in use the next device is `failed`. The hazard behind
          this, in any program today: a `device` that is kept after its address went to
          another one sends its requests, writes included, to that one.
        - Tries. The first has 1 s for all its requests together: a working device needs
          about 10 ms, and USB 2.0 9.2.6.4 allows 500 ms for one. The second has 5 s for
          each request, as today. It waits until every other port has been looked at and
          has had its first try, and gives way when another port has news; then it begins
          again. It gives way three times, and the fourth time runs to its end, so that
          one loose plug cannot put off a slow device for ever.
        - The ports are looked at every 100 ms, also during a try and during
          `disconnected`, by a second task beside it (`vtr::when_all`). So a failed device
          that is exchanged is found, unless its port was empty for less than 100 ms. The
          port alone does not tell: one that is off reads "connected, not enabled" before
          and after, and a USB 3 port is never off. For a device in use no gap is too
          short, since the driver ended it: `host.has(address)` on xHCI, a search in the
          slots, and a port that is off on DWC2.
        - A record of each port's changes in the driver would close those 100 ms, for
          about 32 bytes and a few instructions in every image with xHCI (a bit for each
          of 255 ports; an estimate, not built). Not worth it: a hand is slower, and a
          loose plug that settles has two tries.
        - The bounds, from plugging in until `connected`, while another device fails; the
          contract checks them. The device's own part is 0.1 s to settle, 0.06 s of reset
          and 0.01 s of requests. The 163 ms measured before were with a stick that is
          mute after its address.

          | The other device is mute | one `run` | two `run`s |
          |---|---|---|
          | from its first request | 1.5 s | 1.5 s |
          | after its address | 1.5 s | 0.4 s |
          | in its second try, either way | 0.4 s | 0.4 s |

          Each further device that fails at the same moment adds 1.2 s to one `run`. A
          device that is mute from the start holds address 0 for its 1 s, so a second
          `run` gains nothing there. A second try that has given way three times is not cut
          short: 5.4 s then, for a device that is mute.
        - `stop` ends `run` at once, also in a try. The devices stay and the sink is not
          told. When the controller has stopped, `run` ends after `disconnected` for each
          device. `stop.requested()` says which of the two it was.
        - A socket with a USB 2 and a USB 3 half is two ports. A stick that shows at the
          USB 2 one first is `connected` there only if it stays through the 0.1 s and the
          try; then it is `disconnected` there and `connected` at the other place. If it
          leaves earlier, the sink hears only of the second. A USB 3 hub is two devices,
          one at each, and stays so.
        - Memory. The object: two bytes for each port that the controller can have (255 on
          xHCI, 1 on DWC2), the bus and the counts, at most 640 bytes on xHCI and 128 on
          DWC2, on 64 bits (`static_assert`s in the tests). `run`'s frame while nothing
          happens: 192 bytes with Clang and 248 with GCC. A try takes frames of its own
          while it lasts, as `enumerate` does. Nothing else is allocated.
        - What `enumerate` has to give for it: a call at the moment its device has an
          address, as a compile-time rule whose default is today's code. An image that
          only enumerates, or has only a hub, stays at +0 bytes.
        - It needs a defect of `xhci` fixed (branch `xhci-exchange`): a USB 3 device
          exchanged between two polls kept its slot.
        - Proof: one contract over `usb`'s model, `xhci`'s and `dwc2`'s, for one `run` and
          for two: a device mute from its first request, and one mute after its address,
          each with the time until another port's device is reported; what the sink is
          told in each failing case; a mute device gets two tries and no third until it is
          pulled out; a port that flaps for good beside a slow device, which is met all
          the same; one that needs 900 ms for an answer and one that needs 3 s; a contact
          broken at each moment of a try; a failed device exchanged during another port's
          try; a second try that gives way; a stick that moves from the USB 2 to the USB 3
          port; a task that still uses its `device` when `disconnected` comes, and the
          address meanwhile; 127 addresses in use; two hubs and a root port at once; a hub
          that owes a disable; a stop in each step; a refused frame at each step; a
          controller that stops. Then `xhci_watch` on it, a boot with a stick plugged in
          while the image runs, frame budgets, and +0 bytes for an image that only
          enumerates.
        - Not in it: `rpi_usb.hpp`. Its supervisor already looks at the port every 250 ms
          and starts its one function again; a second watcher would do that twice. It may
          take the shorter first try later.
      - [x] No example has a `no_sleep` any more: `exec::run` asks each device for its next
            deadline, and those for a machine wait for an interrupt.
      - "Isochronous endpoints, streams, USB 3 hubs" breaks 4: wanted isochronous
        transfers.
- From phase 12g, the theme's lanes under protan vision:
  - [ ] The lanes against the status colours stay remarks under protan vision:
        0.0200 (light, lane 1 and info) and 0.0211 (dark, lane 3 and info),
        below 0.05; `clear_of` at 0.03 or 0.04 does not compile.
