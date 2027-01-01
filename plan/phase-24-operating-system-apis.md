# Phase 24: APIs from their examples, operating systems

The part of [phase 12m](phase-12m-apis-from-examples.md) for the Linux, Windows and firmware
backends. 12m says how an item runs and when a component has reached its goal; it holds here
unchanged. The hypervisors' components are in [phase 13g](phase-13g-virtual-machines.md).

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason.

## Items

### Batches 13a to 13c, the Linux, Windows, firmware and hypervisor backends (from phase 12m)

- [x] `uring`'s `tcp_echo.cpp`, which accepted again at once after every refusal (a spin
      at the descriptor limit), is removed with `udp_echo.cpp`: the guide's servers take a
      bounded count (`uring_first`) or pause after a refusal (`async-io`'s examples).
- [ ] `uring` ([guide](../hal/linux/uring/USAGE.md)): one loop object instead of a ring,
      a clock and an executor, a ring that throws why it cannot start, and failures that
      name what failed. The loop and the text are `iocp`'s item's too.
      Target example: examples/uring_target.cpp (new): the two hundred visitors and the
      disk note, with `uring::loop`, text read as text, and a missing image that says so.

  Its whole text: [plan/adhoc/phase-24-details.md](adhoc/phase-24-details.md).
  - [ ] `tap_device` (`hal/linux/uring/src/tap.cpp`, the Linux lead's):
    `interface_gone` takes `EIO` for a deleted interface, and Linux also gives it for
    a write to one that is only down. The device then sends nothing for the rest of
    its life, and nobody is told. Shown with `dhcp_watch` on `tap0`:
    `ip link set tap0 down; sleep 1; ip link set tap0 up`, after which dnsmasq never
    hears it again. A device that is opened before it is up is lost by its first frame
    in the same way, and `open` makes one that does not exist where the program may.
    The guides warn of the first, and their machines refuse the second. Wanted: `EIO`
    is that frame's, and `open` refuses a missing one.
- [ ] `iocp` ([guide](../hal/windows/iocp/USAGE.md)): a server in twenty lines, with text
      sent as text, a time limit in one object, and names instead of addresses. Most of it
      belongs to `async-io` and `executor`, and `uring` gains the same.
      Target example: examples/iocp_target.cpp (new): the order desk with its time limit
      and its end at Ctrl+C, and no class or loop that is there for the library.

  Its whole text: [plan/adhoc/phase-24-details.md](adhoc/phase-24-details.md).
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
      - [ ] A Linux program that panics while its standard error is a full pipe that
        nobody reads does not end: `vtr::panic` (`vtr/core/panic.hpp`) writes its text
        with a call that waits for room. The process stands there with its connections
        open, and whoever would start it again sees one that runs. Seen in
        `hello_web_linux` (2026-12-31): its test for a stalled reader fills the pipe,
        and the panic that followed never came out. The case to write: a child whose
        standard error is such a pipe panics, and has ended within a second. Windows has
        the same one ([phase 22](phase-22-windows.md), "hangs when it panics on a stuck
        console").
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

  Its whole text: [plan/adhoc/phase-24-details.md](adhoc/phase-24-details.md).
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
