# Phase 23: APIs from their examples, the network

The part of [phase 12m](phase-12m-apis-from-examples.md) for the network stack and its
services. 12m says how an item runs and when a component has reached its goal; it holds here
unchanged.

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason.

## Items

### Batch 4, the network stack, lower layers (from phase 12m)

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

### Batch 5, the network services (from phase 12m)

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
