# Phase 22: Windows

vtr's programs on Windows, built with Clang and Microsoft's ABI: IOCP, Registered I/O, I/O
rings, the console, and a web host (the owner, 2026-12-23: "a windows web host should be
added with iocp/rio work"). From phase 13g.

**Reached when** hello-web runs on Windows from its one source with its tests, on IOCP and
on Registered I/O with numbers for both, and each gap below is closed or named in its
README.

## Items

### Windows I/O backends (from phases 11c and 13g)

The owner's direction (2026-12-11): Windows is built
with clang and the Microsoft ABI, and tested in a Windows VM the owner provides, with
Wine for development in between (`plan/reviews/2026-12-11-gaps/`, files 03 to 08).

- From phase 11c (2026-12-17):
  - [x] The Windows toolchain (2026-12-22, decision 0210): Clang 20 with the Microsoft ABI
        and Microsoft's library, the `windows-clang` preset, built from WSL2. Tests run on
        Windows itself, on the owner's PC, which stands in for Wine and for the VM.
        `core`, `coro`, `executor`, `allocators`, `async-io`, `buffer` and `time` pass
        there, with the new `allocators-windows`. Clang 20 misplaces a caught object, and
        the object a coroutine returns, when it compiles for Windows; a compiler plugin
        prevents both (decision 0210 item 9).
    - [x] `pools_test` passes on Windows from main's sources, as `pools`' other tests do
          (2026-12-23): `vtr::testing::panics` took the place of its `fork`.
    - [ ] At 5af52958e `crypto_aead_fuzz` and `tls_bench` do not link for Windows
          (`undefined symbol: __cpu_model`, from `__builtin_cpu_supports` in crypto's
          `fuzz/host_features.hpp` and in `tls_bench.cpp`), so `tools/ci.sh build-test
          windows-clang` fails at its build. `windows-crypto.patch`
          (`plan/briefs/windows-pc-patches/`) mends it.
    - [ ] `quic_on_demand_fuzz` and `quic_many_bench` don't link for Windows for the same
          reason (2027-01-01), so `check.py test --component-set quic -p windows-clang`
          fails at its build. `crypto_bench.cpp` and `load_secure_test.cpp` ask CPUID
          itself.
    - [ ] `crypto`'s own tests do not run on Windows, though programs there encrypt with
          the CPU's AES: it is not in the registry's Windows list. All 23 pass there with
          `windows-crypto.patch`, which adds it.
    - [x] `x509`, `x509-crypto`, the network stack (`ethernet`, `ip`, `udp`, `tcp`,
          `netstack`) and `simulation` are in the Windows list, and their tests pass there
          (2026-12-23). The stack's tests used `fork` and `mmap`; they use the harness's
          child calls and `vtr/testing/reserved_addresses.hpp`.
      - [ ] The footprint checks of the stack and x509 do not run there: a Windows program
            has no symbol table.
    - [x] AES-GCM on Windows has its first numbers (2026-12-23, quiet machine, AMD Ryzen 9
          5950X; `tls_bench` with `windows-crypto.patch`, the median of three runs, lowest
          and highest in brackets). Sealing a 16 KiB record with AES-128 takes 676 us
          portable (664 to 750) and 3.43 us with the CPU's instructions (3.39 to 3.45),
          with AES-256 889 us (880 to 919) and 4.00 us (3.93 to 4.03).
    - [ ] QUIC's ring copy has no number on Windows: no benchmark goes through the rings.
    - [x] The last-line tier's `standalone` stage (`tools/ci/run.py`) builds each
          library's `vtr_<name>` and fails a library with sources and no target
          (`plan/tools.md` E19, 11bfe48a1, 2026-12-23); before, it looked for a target
          named `tcp` and reported success with no object file built.
  - [x] IOCP (GAP-32; moved here from phase 14; 2026-12-22, decision 0211):
        `hal/windows/iocp`, TCP streams and listeners, UDP sockets, deadlines and the
        clock over a completion port. Each passes the shared contracts over IPv4 and IPv6,
        on Windows.
    - [x] `iocp_bench` and `iocp_wait_bench` have their first numbers (2026-12-22, quiet
          machine; `hal/windows/iocp/README.md`).
    - [ ] The exchange stream contract does not run over it: iocp has no native exchange
          stream (uring has one). It could run through `byte_stream_as_stream`.
    - [x] Another thread wakes the port through `iocp::doorbell` (decision 0214), an event
          tied to the port, the counterpart of uring's (decision 0029).
    - [x] An accept without a free descriptor (injected), an address not ours, multicast
          on the loopback interface and a gather over 1 GiB are tested (2026-12-23;
          `iocp_limits_test`). `multicast_loop` is the receiver's on Windows and the
          sender's on Linux; the header said the sender's.
    - [ ] Not tested, for each needs a change to the machine: a wildcard port held against
          another program (an inbound firewall rule for the test program, by an
          administrator, or Windows' dialog answered once), and a layered socket provider
          (one installed by an administrator, which every program's sockets then go
          through: better in a Windows virtual machine).
    - [ ] Random UDP ports are uneven: with seven ports that follow Windows' reserved
          ranges, 6% of 4,000 binds got one of them (2026-12-23). A resolver could choose
          its source port itself, from entropy.
    - [ ] Each outgoing TCP connection holds a local port of its own until its TIME_WAIT
          ends, out of 16,384. `SO_REUSE_UNICASTPORT`, which Windows documents for
          `ConnectEx`, shared none in a probe: 3,000 connections to two peers took 3,000
          ports. Whether it shares once ports run out is not known.
    - [x] The upper layers over it (this phase's exit criteria; 2026-12-22), no library
          edited: the tests of http, http2, tls, tls-stream, quic, dns, ntp and dhcp pass
          on Windows (but for those below), and `tests/windows/` runs each layer over
          iocp's sockets on loopback, also under a flood of port unreachables. iocp now
          reports those only when asked: Windows' default let one client delay an NTP or
          QUIC server's answers to the others by seconds.
      - [x] `http_test` and `http_request_parser_test` pass there from main's sources, and
            `libraries/net/quic/examples/hq.cpp` serves and fetches over iocp
            (`iocp_quic_hq_runs`), 2026-12-23.
      - [ ] The receive loops of `ntp/server.hpp` and `quic/adapter.hpp` wait up to a
            second after each `connection_refused`, which any peer can cause on a socket
            that reports them. A refusal needs no wait: each is reported once.
      - [x] The programs take their entropy from `hal/windows/random-windows`
            (2026-12-23).
      - [ ] `tls_interop`, `https_interop` and the other tests against openssl, curl and
            h2spec do not run against the Windows programs, and two RFC 8448 checks of
            `tls_trace_test` are skipped there without libcrypto.
  - [x] Windows I/O rings (GAP-34; 2026-12-22, decision 0212): `hal/windows/ioring`, files
        as block devices on a ring that the completion port's loop serves. It passes the
        shared block contract on Windows, cached and unbuffered.
    - [x] `ioring_bench` has its first numbers (2026-12-22, quiet machine;
          `hal/windows/ioring/README.md`): 2 to 8% saved with 32 transfers under way.
    - [ ] A ring's size is fixed when it is made, 256 transfers unless the program says
          otherwise, and one more is refused with `no_buffer_space`. `INTENT.md`
          ("Limits") wants no limit that nobody set. Windows cannot enlarge a ring, so
          transfers past its size would wait in the ring's own list, or in a further ring.
    - [x] A ring takes registered memory, a pool's, and its transfers use it without a
          change in the code above (2026-12-23; `INTENT.md`, "One concept over many ways
          of doing I/O"; decision 0212 item 9). `ioring_registered_test`.
      - [x] `ioring_bench`'s cases with registered buffers have numbers (2026-12-23;
            `hal/windows/ioring/README.md`): no gain on this machine.
        - [ ] The unbuffered read's are not from a quiet machine. The quiet run's were
              wrong: for about a second after a file is made its unbuffered reads go one
              at a time, through a completion port too, so the case that ran first took 87
              us, not 7. The benchmark now waits. Why Windows does so is not known.
      - [ ] No pool registers memory with a ring as it grows, as rio's does with its
            engine. The two would share the growth, so it belongs beside
            `paged_buffer_pool`.
    - [x] A full disk, a write-protected volume, a network file and a cancel that is
          granted are tested (2026-12-23; `ioring_block_test`). The full disk is a block
          past the disk's end, which Windows refuses before it takes any room; the network
          and write-protected files are WSL's.
    - [ ] Not tested, for this PC cannot produce it: a local disk that grants a cancel. A
          network file does.
  - [x] Registered I/O (GAP-33; 2026-12-22, decision 0213): `hal/windows/rio`, TCP streams
        and UDP sockets over registered memory on the completion port's loop. Both pass
        the shared contracts over IPv4 and IPv6, on Windows, over loopback only. The probe
        in the gap review's `plan/reviews/2026-12-11-gaps/06-streams.md`, "a socket into a
        file", ran: one region registers with Registered I/O and with an I/O ring.
    - [x] `rio_bench` has its first numbers (2026-12-22, quiet machine;
          `hal/windows/rio/README.md`): TCP exchanges save 11 to 22%, bulk TCP 2%, UDP
          bursts 40%, so it is an option for busy servers with many small exchanges.
    - [x] Its memory and its completion queue grow with use, and its limits are optional
          (2026-12-23; `INTENT.md`, "Memory" and "Limits").
    - [x] What growth costs is measured (2026-12-23, quiet machine; `rio_growth_bench`),
          and a step is at most 2 MiB: it holds the loop for 71 us, where the step of 64
          MiB before took 4.1 ms. Steps of 1 MiB would commit twice what they hold.
    - [x] The run of `rio_datagram_test` that failed and printed nothing (2026-12-23
          00:58): very likely an exception that nothing caught. Windows had refused a bind
          to any port, `iocp` threw `out_of_space`, and Microsoft's runtime ends such a
          program without a word. The code of that time did so 6 times in about 935 runs
          under load. Since then such a bind is tried 8 times, and the harness names the
          exception (`testing_thrown`). No run crashed.
      - [x] A bind refused 8 times in a row, once in about 935 runs soon after a load that
            left 8,359 TCP ports in TIME_WAIT, ends with `out_of_space`, also where
            Windows says "in use" (2026-12-23; `iocp_port_test`).
      - [x] The 58 runs of 2,308 that never ended under load (32 programs at once for five
            minutes) were the tests' doing (2026-12-23). A run of the four TCP tests uses
            about 30 ports, which stay taken for minutes, so the machine ran out of them.
            A failed connection then left the tests' accept waiting; after 20 s the test
            gave up, and `~port` waited for that accept for good (the stack of such a
            process, made with refused binds). Now the tests' pair ends with the
            connection's failure, and a port destroyed before an open socket's operation
            panics.
        - [ ] None of the 58 processes was itself looked at: they were gone, and that load
              is not to be repeated on the owner's PC. 382 runs with 7 or 8 programs at
              once, before and after the change, all passed.
    - [x] A multicast datagram's destination is tested, on the loopback interface
          (2026-12-23; `rio_datagram_test`).
    - [x] A Windows without Registered I/O (before 8) is refused as `unsupported`, by
          injection only: this PC cannot be one. A program out of descriptors got the same
          answer, and now gets `out_of_space` (2026-12-23; `rio_failure_test`).
    - [ ] A file's blocks into a socket without a copy: one region can serve both, and the
          ring takes it (decision 0212 item 9), but the engine does not hand its regions
          out.
    - [x] An idle connection with a read waiting holds a slot of 1 KiB, not a buffer
          (2026-12-23; `stream_options::slot_bytes`, decision 0213 item 3).
          `rio_slot_test`. 10,000 connections register 16 MiB, where buffers of 16 KiB
          took 192 (from the pool alone; 1,000 real ones agree).
      - [x] `rio_bench` has numbers with the slot (2026-12-23, quiet machine;
            `hal/windows/rio/README.md`): small exchanges and kept-alive bulk cost the
            same.
      - [ ] Bulk that follows one earlier bulk transfer, with both ends on one thread,
            takes 17.3 us per 64 KiB against 14.5 without a slot. After 20 exchanges there
            is no such loss, and with a sender on its own thread it is 1%. A second
            receive posted during a flow closes it, but would leave a buffer posted on
            every connection that took an upload; tried, not kept.
      - [ ] A connection goes on holding a buffer while idle after much data that got no
            answer, after a last receive that exactly filled the slot or a buffer, or when
            the next read was issued before the answer.
- [ ] A Windows web host (the owner, 2026-12-23: "a windows web host should be added with
      iocp/rio work"): `hello.cpp`, unchanged, as a Windows program
      (`plan/adhoc/app-host-proposal.md`, "The Windows host"). The first five sub-items
      touch no web host and may start now; the composition waits for phase 12i's A1.
  - [x] The doorbell, `iocp::doorbell`: another thread wakes the port (decision 0214,
        decision 0029's counterpart). `iocp_doorbell_test`, 2026-12-23.
    - [x] `iocp_bench`'s two doorbell cases have numbers (2026-12-23, quiet machine).
  - [x] An entropy component, `random-linux`'s counterpart: `hal/windows/random-windows`,
        over `BCryptGenRandom`. `random_windows_test`, 2026-12-23.
    - [x] `bcrypt_bench` has its number: 51 ns (2026-12-23, quiet machine).
  - [x] `web`, `web-json`, `json`, `log`, `mdns`, `http3`, `qpack`, `stability` and what
        they need are in the registry's Windows list, and `vtr/dns/connect.hpp` (Happy
        Eyeballs) compiles and passes its tests there, 2026-12-23.
        `windows_unported_tests` names the tests left out, each with its reason.
    - [x] web's default error page links and renders on Windows, with every cause of a
          nest and their classes (2026-12-23): throw-trace reads causes from the Microsoft
          ABI. `throw_trace_causes_test`, `windows_error_page_test`.
      - [x] Every throw has a trace on Windows, the awaiting coroutines included:
            `hal/windows/throw-trace-windows` replaces the static C++ runtime's functions
            at link time (decision 0230). `throw_trace_windows_test`, `web_error_test`,
            `dns_connect_trace_test`, 2026-12-23.
        - [ ] `throw_trace::captures` is true everywhere now. `web-no-traces.patch` was
              dropped (2026-12-23): remove the constant.
        - [ ] `tools/symbolize/symbolize.py` does not read a PDB, so a Windows trace is
              named with `llvm-symbolizer` by hand.
        - [ ] Not supported: the C++ runtime as a DLL, Microsoft's link.exe, and throws
              inside a DLL with a runtime of its own (decision 0230 item 3).
      - [ ] The page names an application's class there as Microsoft's `type_info` does,
            with `struct` and the namespace. A Windows host's symbols could shorten it.
    - [ ] Left out there for want of a means: `fmath_test` (its references need a long
          double wider than a double), `sync_model_test` and `sync_rings_test` (the model
          checker's fibers are ucontext's; Windows has fibers of its own).
    - [x] `web_arena_test` passes there from main's sources (2026-12-23).
  - [x] A console log sink that never blocks the loop: `hal/windows/log-windows`, a writer
        thread behind a ring, and a panic that never hangs on its console (decision 0214).
        `log_windows_test`, `log_windows_panic_test` and `log_windows_console_test`,
        2026-12-23.
    - [ ] Not tried by hand: a user's own selection with the mouse in a console's window.
          The tests select all of a hidden window's text by its menu command, which stops
          the writes; Ctrl+C, closing the window, `std::exit` and a panic then end the
          program.
    - [ ] On a pseudoconsole whose terminal has stopped reading, a thread started
          meanwhile hangs, and a later `exit` with it, and Ctrl+C never arrives (decision
          0214, evidence 6 and 10). Nothing in the program cures it but `TerminateProcess`
          or `abort()`; the web host is to start its threads first.
    - [x] The end of an output on a console that nobody reads never hangs: it did in up to
          21 of 72 runs on a busy machine, since `CancelSynchronousIo` waits for the call
          that the writer begins after its cancelled one (decision 0214, evidence 13).
          `log_windows_console_test`, 2026-12-26.
    - [x] `log_windows_bench` has its numbers (2026-12-23, quiet machine).
    - [ ] Not verified: that a panic's `abort()` leaves a dump. It is the reason for
          `abort()` over `TerminateProcess`, but it needs Windows' error reporting on.
    - [ ] A Windows program without this output hangs when it panics on a stuck console:
          `vtr::panic`'s print never returns, so the process neither ends nor leaves a
          dump (still there after 6 s on a pseudoconsole nobody reads, 2026-12-23).
  - [ ] A `ci.sh deps` run of this batch failed once in `tools/tests/test_tcp_control.py`
        ("successful collector reaps and reports packet cap and kernel drops", 1 != 0;
        2026-12-23 about 03:28, 1-minute load average 12.6 just after). It passed alone
        three times and in the next full run. `plan/tools.md` has the item for its cause.
  - [x] Name servers, interface addresses and their changes, from Windows:
        `hal/windows/iphelper`. `iphelper_test`, 2026-12-23.
    - [ ] A real change has not been seen by the watch: the tests alter no setting of the
          owner's PC. They check the calls Windows makes when a watch starts.
    - [ ] A change of the name servers alone is not reported. The Linux host reads its own
          once, at start.
  - [ ] The composition over `iocp`, on the hosts' shared set class (12i's A1).
  - [ ] The same over `rio`, chosen at build time, with numbers for both. Claude's
        reading (the proposal's): IOCP the default and Registered I/O a build choice.
  - [ ] hello-web's tests on Windows; each feature seen, or named as not seen.
- From the whole-repository review (placed by the lead, 2026-12-23):
  - [x] The Windows clock keeps one scale of the time library instead of asking for the
        frequency and dividing three times on each read, and Registered I/O streams queue
        their sends and commit once a pass, as datagrams do (WR-H6, S; 2026-12-23).
        `iocp_port_test` has the clock's bounds, `rio_batch_test` each way to leave a send
        behind.
    - [x] Numbers before and after from a quiet machine, in both READMEs (2026-12-23): a
          clock reading 23.9 to 21.2 ns; 16 small writes 7% faster, 64 KiB writes one at a
          time and bulk 17%; a lone small write and 16 large ones the same.
    - [ ] The 17% may come from both ends sharing one loop, where a later send finds the
          receive posted: measure with the peer on a thread or machine of its own.
    - [ ] rio's README compares `rio` with `iocp` as it was before the batches: take that
          table again.
    - [ ] An idle pass took 725 ns in some runs and up to 1,195 in others with the older
          clock: the cause is not known.

## The owner's part

What waits for the owner (a Windows virtual machine, a firewall rule, an administrator),
and holds up nothing.

- Windows I/O rings: `hal/windows/ioring`, files as
  - [ ] Not tested, for each needs a Windows virtual machine: a power cut after a durable
        write (the machine turned off in the test), and a Windows before 11 22H2 (an older
        image; its refusal is tested by asking for interface versions 1 and 2). Both need
        an administrator to make the machine, and a Windows licence or evaluation image.
- Registered I/O: `hal/windows/rio`, TCP streams and
  - [ ] Nothing ran on a real network. That Windows resets a registered connection closed
        before its peer's end, and that the close avoids it, is measured on loopback. A
        peer in WSL would do: it needs leave to use WSL's virtual switch, an inbound
        firewall rule for the test programs (an administrator), and root in WSL for loss
        and delay (`tc netem`). The same gives loss on the way and hops that ran out.
- From phase 13g, On the owner's Windows machine (from phase 15):
  - [ ] Windows (phase 11c): the IOCP, Registered I/O and I/O-ring backends, developed and
        tested under Wine in 11c, run their contract suites in the owner's Windows VM, the
        authority for Windows behaviour. What the VM shows is fixed with a test that fails
        without the fix. The owner's Windows machine also hosts the Hyper-V items above.
