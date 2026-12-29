# Phase 12m: APIs from their examples: what is done

Moved word for word from [the open file](../phase-12m-apis-from-examples.md).

## Items

- Under "Shared: a finished layer over the protocols, and a user for each layer":
  - [x] The survey: what a program joins by hand in the guides and examples of the
        network, security, storage, time and I/O libraries, USB and the drivers; seven
        opportunities, each with its user and its target program; and who the user of each
        existing layer is. [Decision
        0261](../../design/decisions/0261-each-layer-knows-its-user.md), a proposal
        (2026-12-26).
- Under "A. The network as one object (record, "A. The network")":
  - [x] Slice 2: the same on Windows, over `iocp` (`hal/windows/net-windows/`):
        `trains`, `fetch` and the programs of `net-linux`'s guide that stay on loopback,
        from the same sources. The concept says, and the contract suite tests on each
        system, that bytes already received win over a cancel that comes after the read
        began.
    - [x] A name under `.local` that no resolver here answers has a status of its own in
          `dns::connector` and in the errors of `network`, `tls-connect` and
          `web-client`, with a text that says that such names are found on the link.
- Under "partial: on Windows web::client and tls::connect refuse some sites that Windows itself trusts, those whose authority it would have to fetch":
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
- Under "A. The network as one object (record, "A. The network")":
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
    - [x] Its `machine_name` asks again whether the name is taken when the cable is
          back, with the same address too (RFC 6762 10.2, a MUST; `net_machine_test`,
          the names contract), with `vtr/net_config/name_on_machine.hpp`.
    - [x] `mdns`: when a second program on the same computer gives up the name that this
          one has too, the one that stays announces it again within the goodbye's second
          (RFC 6762 6.6, a MUST; `mdns_shared_test`). It needs an observer that tells its
          own messages apart. A bare stack has none, and no second program.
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
- Under "B. web::client (record, "B. A page or an API by its URL")":
  - [x] Slice 1: `get`, `post` and `request` for `http` and `https`, `.within`, a stop,
        bodies in pieces and `text(limit)`; redirects by rules without I/O in `uri`,
        fuzzed; a plain connection kept. Its programs: `trains` and `fetch URL`, run
        against servers of Python and OpenSSL by name, and by hand against a public one.
  - [x] Kept HTTPS connections, each with its 64 KiB until 90 seconds after its last
        request, closed by a timer that keeps no program running
        (`libraries/io/executor/include/vtr/exec/quiet_timer.hpp`), and first of all
        when memory runs out.
    - [x] `web_client_bench`'s numbers for a kept https connection, in a quiet window:
          46.5 µs a page, against 2.15 ms on a new one (2026-12-28).
- Under "C. web::serve (record, "C. A web server in your own program")":
  - [x] Slice 4: `web::https{}` with HTTP/1.1, with a certificate of its own, and
        `web::kept_in(...)`, which keeps key and certificate in a file or in flash
        (`libraries/net/web-server/include/vtr/web/https.hpp`,
        `kept::value`), so that a browser trusts a device once.
    - [x] On Windows the server says when others can read a key's file that somebody
          else has made, and what to type (2026-12-28).
- Under "E. A test network with web servers in it (record, "E. The test network with servers in it")":
  - [x] Slice 3: `net::testing::made_up_network` is a `net::network` that a test makes
        up, with names, a clock, a date, a cable and an authority of its own
        (`libraries/net/network-testing/`). It passes the contract suite of the systems'
        networks. The office stays for programs on the native stack.
    - [x] A program for a `net::network` runs in `net::testing::office` too, on slice
          5's `net::machine` with a `net::testing::office_board`
          (`net_config_testing_test`, `net_machine_test`).
- Under "F. The time by name (record, "F. The right time, by name")":
  - [x] Slice 6: `ntp::ask(net, name)`, once, in `libraries/net/ntp-keeper/`: on Linux,
        Windows, a machine without an operating system and a made-up network.
    - [x] First numbers of `ntp_keeper_bench`, on a quiet machine: 242 and 69 ns, of the
          build before `held_back`. The two builds run in turn at a load of 2.5 gave
          241 and 248 ns, 67 and 68 ns, the best of four each.
    - [x] The computer's clock is read in nanoseconds (`unix_ns` beside `unix_ms`, on
          Linux, Windows and the made-up network): 0.5 ms less in each
          `compared_answer::error` (`ntp_keeper_trouble_test`).
- Under "Slice 6: ntp::ask(net, name), once, in libraries/net/ntp-keeper/":
  - [x] `ask` tells why no question left this machine: its system refuses it, as its
        own firewall does (`held_back`, after a second instead of ten), has no room
        (`no_memory`), no IPv6, or no route. Tried on Linux with rules of iptables and
        nft and a route that prohibits, which `clock_check_runs` keeps.
- Under "G. A name and the neighbors on Linux and Windows (record, "G. A name and the neighbors, on Linux and Windows too")":
  - [x] Slice 7: Linux, on a port shared with the system's own responder
        (`net_linux_links_netns`, and a program beside avahi:
        `net_linux_beside_avahi_*`).
    - [x] `net_linux_links_netns` waits until the kernel tells of a link's carrier
          (2026-12-27). It counted links right after `ip link set ... up`, and failed on
          busy machines, in the Linux lead's outer tier too; a case that failed also
          left its link behind for the next. A program is right there: a link without
          its carrier does not count, and the change is told when it comes, which a case
          shows. With 16 programs that hold the kernel's lock of links, the old test
          failed 2 of 5 runs and the new one none of 5.
- Under "Slice 7: Linux, on a port shared with the system's own responder (net_linux_links_netns, and a program beside avahi: net_linux_beside_avahi_*)":
  - [x] A program with the computer's own name does not have the computer renamed when
        both start within a second (2026-12-27; numbers and reasons in the record's
        G). It says no address for seven seconds and asks who has the name; `now()`
        says so. `net_linux_beside_avahi_same-second` starts them up to 0.6 s apart in
        both orders. By hand, up to 1.2 s apart: none of 39 starts renamed the
        computer; 14 of 18 did with a program that did not know the name for its
        computer's, and so took it at once.
- Under "G. A name and the neighbors on Linux and Windows (record, "G. A name and the neighbors, on Linux and Windows too")":
  - [x] Slice 7: Windows, on loopback alone (`net_windows_links_test`).
    - [x] On a real link, at the owner's home (2026-12-26, started by the owner):
          `porch_lamp_name`, with its port changed to 8090, was opened from a phone by
          `lamp.local`, and showed "on" after it was switched on the computer. The first
          start found port 8080 in use by another program: its message named no port and
          spoke to the programmer, which decision 0266's item 16 has changed.
  - [x] `web::found_as{"lamp"}`: `web::serve` has a name for as long as it lets anybody
        in, on Linux, Windows, a `net::machine` and in a test (`web_server_name_test`,
        `web_server_machine_test`, `porch_lamp_name_runs`).
    - [x] The certificate of `web::https` is also for `lamp-2.local` to `lamp-9.local`,
          which a rename gives (`web_server_https_test`, `web_server_name_test`).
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
- Under "net::service_browser over any network, and net::find_services, which asks once":
  - [x] What a search costs an image: a fridge that finds by itself the hub to report
        to (`fridge_home_uefi`) has 66,384 bytes of code more than one that is told
        (`fridge_uefi`) on `kvm-x86_64`, and 66,296 on `qemu-aarch64`; it was 82,093
        and 79,148. All that is loaded: 82,496 and 78,572 bytes, of 95,548 and 88,808;
        the 58 functions more than before have unwind tables. `fridge_home_footprint`
        holds it, and `fridge_footprint` that who does not search has none. The random
        model prints the same to the byte with the code before and after, over 30,000
        networks for each of nine settings, and no benchmark takes more instructions
        (`mdns_browse_test`, `neighbors_services_test`).
    - [x] `mdns::take_block` and `give_block` are `browse_table`'s own, in its
          `detail` namespace, and `neighbors` has a pair of its own.
- Under "G. A name and the neighbors on Linux and Windows (record, "G. A name and the neighbors, on Linux and Windows too")":
  - [x] A computer that wakes from sleep, its links unchanged, asks again whether its
        name is taken, before it says anything (RFC 6762 8 and 10.2, MUSTs): two clocks
        tell the sleep (`neighbors_test`, `net_linux_links_netns`,
        `net_windows_links_test`).
- Under "web-server (guide)":
  - [x] `web::password` lets in only who has the password that the server made, asked
    for by a page of the server's own, and a line has the beginning and the end of the
    certificate's fingerprint (decision 0266, items 1 to 11;
    `web_server_password_test`, `web_server_sign_in_test`, `web_server_sign_in_fuzz`).
    `porch_lamp_home` has a name, https and a password; its bytes and frames are in
    the record's item 19.
- Under "Shared: the errors of a small library say what happened":
  - [x] `wav`, `audio-sample`, `serial-bus`, `i2c`, `spi`, `i2s`, `gpio`, `pwm`,
        `adc`,
    `acpi`, `regs`, `machine`, `nmea` and `timebase` have it, and `uefi`'s three and
    `devicetree`'s agree with it. `vtr/testing/error_texts.hpp` checks the texts in each
    one's test. `acpi`'s `init` returned a `bool` and has an `error` now.
- Under "Shared: one call for the end of a program that prints, vtr::end_of_output in <vtr/core/output.hpp> (2026-12-26, from 12l's examples; the PC's lead chose form A below: what main returns stands in main)":
  - [x] `fat_card`, `partition_file`, `whos_there`, `knock`, `dns_first`, `fetch`,
        `trains`, `x509_crypto_server` and four Windows examples end with it too.
        `fat_first` and `exfat_first` lost the file that they write, not stdout: each
        writes `card.img.part` (`camera.img.part`), gives it the good name when it is
        whole, and otherwise says so and ends with 1.
  - [x] Which examples need it (the PC's lead, 2026-12-26): one whose answer to what
        somebody typed goes to stdout. One that takes no word and no input and writes
        no file tells a story to a person, and is left as it is; `careless.py` counts
        them in one line that says so.

## Batch 1, core

- Under "coro (guide)":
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
- Under "Awaiters that do not let go when the frame that waits is destroyed":
  - [x] `usb`, `lan95xx` and `sd` panic by name when a coroutine is destroyed during its
        transfer or request, since the controller has its address, and so does an owner
        of one: a card, a bus of `sdio`, a stick, a disk, a keyboard, a hub, an ECM
        device and a LAN95xx.
    - [x] They see a coroutine that waits for its timer too: a keyboard's `run()`
          between two reads, and a hub's reset or enumeration between two looks at the
          port. A count in each says that somebody is inside; the keyboard's took a byte
          that was padding, the hub's was there.
- [x] `core` ([guide](../../libraries/core/core/USAGE.md)): a library's error codes written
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
- [x] `allocators` ([guide](../../libraries/core/allocators/USAGE.md)): places for memory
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
  - [x] `vtr::allocators` alone is enough to link: it brings the system's page source in a
        hosted build (decision 0113 item 5; `tests/consumer/`).
  - [x] `from_pmr::allocate` and `from_std::allocate` return `nullptr` when the resource
        or allocator under them throws, whatever it throws, as the concept promises. A
        full `monotonic_buffer_resource` ended the program before.
- [x] `buffer` ([guide](../../libraries/core/buffer/USAGE.md)): text and bytes go into a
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
- Under "sync (guide)":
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
  - [x] The mailbox's and the workers' numbers on a quiet machine (2026-12-28,
        `sync_bench`, load 0.99 to 1.26): 22.4 ns a value on one thread and 153.4 between
        two, 19.4 µs for a `run` of nothing, 107.3 ns for a box made and gone. The guide
        says how long work must be to be worth a thread.
- [x] `telemetry` ([guide](../../libraries/core/telemetry/USAGE.md)): numbers handed over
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
- [x] `random` ([guide](../../libraries/core/random/USAGE.md)): a secret in one line that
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
- [x] `time` ([guide](../../libraries/core/time/USAGE.md)): a timer that repeats without a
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
- Under "arena (guide)":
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
- Under "object_pool is slower than the heap when objects go back in random order, and when a long queue of large ones goes back oldest first (2026-12-24, Ryzen 9 5950X, -O2, GCC 14, quiet, best of 9; Clang 20 alike)":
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
- Under "pools (guide)":
  - [x] The times of `arena_bench` and `pools_bench` before and after decision 0251
        (`1a7571b73` against `c6da6d28b`; 2026-12-25, Ryzen 9 5950X, linux-clang, load
        0.93 to 1.11): no cost shown. The arena's inline calls and `rewind` are within
        1.1%, a page 11.0 and 11.3 ns, a run 15.2 and 14.6. In `pools_bench` the short
        loops moved both ways (a fixed pool's buffer 3.6 and 4.4 ns, a paged one's 5.3 and
        4.7, an object 5.3 and 5.7, an empty pool's refusal 1.3 and 1.5), but every
        function they run has the same instructions in both programs, 32 bytes further
        along in the second. Claude's reading: that is the code's place, not 0251; a run
        with the place held equal was not made.
  - [x] A buffer that is handed out starts with the free list's words, the address of
        another buffer among them (found by a reader, 2026-12-24). Decided: `try_acquire`
        does not clear them (decision 0251 item 11: 22 bytes at each inlined call, and the
        rest of the buffer would still hold old bytes). A Debug build overwrites them.

## Batch 2, I/O and the runtime's corners

- Under "executor (guide)":
  - [x] `exec::run(launch)` on Linux and Windows, `exec::run(machine, launch)` on a ring, a
        port, a board's machine and the simulator: no machine of the program's own, no
        executor to make, the result returned, and all that was left waited for, in place
        of `drain` and an assertion about `timers_` (decision 0252 item 12).
  - [x] `exec::run` over `sim::world` spun for ever when every task waited for something
        that cannot happen. The loop now asks its blocking source (`stalled`), and the
        world panics with the seed, the time, what waits for which device since when, and
        what to look at. `world::wait` itself still returns at once: about 60 hand-written
        test loops rely on that, which is why the panic is not there.
  - [x] `exec::run`, `world::run` and `sim_network::run` throw `out_of_space` when their
        starter's frame is refused. `run` waited for ever.
    - [x] `examples/storage-demo` and the examples of `sdhci`, `uring` (TCP), `iocp`, `rio`
          and `ioring` end when `start_detached` finds no memory. They waited for a task
          that never began. No test refuses them a frame.
- [x] `simulation` ([guide](../../libraries/io/simulation/USAGE.md)): a test names what must
      be true and gets the seed that breaks it, with its story (decision 0275):
      `sim::search`, `sim::test_bench`, `sim::trial`, `sim::buffers`, a live
      `datagram_network::config()`. Target example:
      `libraries/io/simulation/examples/simulation_pizza.cpp`, the guide's first program,
      without a loop or a line of its own to print. `sd` and `usb` are tested with it (a
      card, an adapter, that go at any moment); for `netstack` there is a patch
      (`plan/reviews/2026-12-27-netstack-outage.patch`).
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
- Under "Five of our loops say more than is so":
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
- Under "throw-trace (guide)":
  - [x] A function that begins with an inlined call is classed by its own file, not by the
        inlined function's: `trace_names.py` takes the outermost entry of
        `llvm-symbolizer-20 --output-style=JSON`. In optimized Clang's
        `throw_trace_awaited` seven of 63 functions had another's file, `main` among them.
- [x] `unwind` ([guide](../../libraries/core/unwind/USAGE.md)): a backtrace from an interrupt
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
  - [x] `tools/symbolize/symbolize.py` prints `??` for an address before the image, such as
        `#3 0x0` in a log, and names the other frames (it ended in a Python traceback).
- [x] `cxxabi` ([guide](../../libraries/core/cxxabi/USAGE.md)): `std::runtime_error` in an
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
- [x] `charconv` ([guide](../../libraries/core/charconv/USAGE.md)): a number's text in one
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
- [x] `parse` ([guide](../../libraries/core/parse/USAGE.md)): a parser with none of the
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
- [x] `wide` ([guide](../../libraries/core/wide/USAGE.md)) and `wide-text`
      ([guide](../../libraries/core/wide-text/USAGE.md)): numbers in and out as with the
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
- [x] `fmath` ([guide](../../libraries/core/fmath/USAGE.md)): the answers that people want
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
- [x] `linalg` ([guide](../../libraries/core/linalg/USAGE.md)): a fit in one call, and answers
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
  - [x] `nnls` ends where the data fit, and `lstsq`'s rank test ignores the columns' units
        and order. Of 199,998 exact problems 20,279 were reported as not converged and 12
        were wrong (branch `math-defects`, 2026-12-24; `linalg_test`).
  - [x] A NaN, an infinity and an overflow give `finite` false in both results
        (`linalg_test`).
