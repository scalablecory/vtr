# Phase 13g: Hyper-V and Windows (M9)

M9 (the owner, 2026-12-17; `plan/milestones.md`, "The milestones after M4"): 13g's
Hyper-V section on QEMU, 11c's Windows toolchain, IOCP, Registered I/O and I/O rings,
then the `hyperv-x86_64` composition on the owner's Windows machine and the Windows VM
runs. Split from phase 13b (the owner, 2026-12-13) as the virtual-machine targets; on
2026-12-17, when the phases were aligned with the milestones, its clouds section and
the VM targets the cloud images need (decision 0036's Arm items, virtio-console,
microvm) moved to phase 14 (M19), the Windows items came from 11c, and the owner's
Windows-machine items from phase 15. The minimal DHCPv4 server moved to phase 12c
(2026-12-14).

Order: the Hyper-V code and the Windows backends on this machine (QEMU/KVM, the
simulated host, Wine), then the owner's Windows machine, which needs both.

## Hyper-V, ahead of the real host (moved from phase 15, 2026-12-13)

Everything about Hyper-V that a development machine can build and test is here, so the
owner's Windows machine (the last section) only verifies it. The pinned QEMU
(11.1.4, decision 0049; 13h's Q1 makes it the one every test uses) with KVM provides:
- Hyper-V's enlightenments, through the `hv-*` CPU properties: the hypercall page, VP
  index, the reference TSC page, SynIC and synthetic timers;
- a VMBus (`vmbus-bridge`) whose one device is `hv-balloon`.

QEMU has no NetVSC or StorVSC, so those are tested against a simulated VMBus host, the
way the Raspberry Pi devices QEMU lacks are tested against register models.

- [x] Decision record 0200: the shape (`hal/hyperv`, x86-64 first, Arm64 Hyper-V a known
      limit until a host exists) and the sources. Of VMBus, NetVSC, RNDIS and StorVSC only
      RNDIS has a public specification; the record's table says how each of the rest is
      established. Other projects' drivers are research references, never copied.
- [x] Enlightenments on QEMU/KVM, in `hal/hyperv` (2026-12-22):
  - CPUID detection that refuses to run without the needed features;
  - the hypercall page;
  - the reference TSC page as a `time::clock`;
  - SynIC (message and event pages, SINT interrupts);
  - synthetic timers as the executor's timer source on Hyper-V.

  Each runs under `-cpu host,hv-...` (`hyperv_direct_qemu`, `hyperv_message_qemu`,
  `hyperv_smp_qemu`, with QEMU's `hyperv-testdev` for SynIC) and is refused by name
  without its property (`hyperv_absent_qemu`, `hyperv_without_*_qemu`). QEMU always offers
  hypercalls with any property, so the refusal of a missing hypercall page is a host
  test's (`hyperv_test`). From `research/vm-and-cloud-13g.md`:
  - [x] Hypervisor leaf discovery: `hal/x86_64` finds KVM's leaves by signature over the
        hypervisor range (QEMU moves them to 0x40000100 with any `hv-*` property on), for
        `kvmclock_tsc_hz` and the MSI extended-destination check, and takes the TSC
        frequency from MSR 0x40000022 where KVM's clock is absent and privilege bit 11
        allows it (`hyperv_no_kvm_leaves_qemu`, `hyperv_no_frequencies_qemu`).
  - [x] Without the x2APIC or the TSC-deadline timer, an image that uses the synthetic
        timers boots on them, over the memory-mapped APIC if it must
        (`hyperv_no_apic_features_qemu`, `hyperv_smp_no_apic_features_qemu`, and each
        feature hidden alone). Any other image panics as before (`no_x2apic_qemu`,
        `no_tsc_deadline_qemu`). Whether Hyper-V exposes either is for the real host.
  - [x] `hyperv_bench`'s first numbers, from a quiet machine (`hal/hyperv/README.md`).
  - [ ] Where no hypervisor presents KVM's leaves, as on a real Hyper-V,
        `find_hypervisor_leaves` executes 256 CPUIDs, each a VM exit, per call: 0.88 to
        1.05 ms over ten boots of `hyperv_demo` with `kvm=off`, against 0.02 ms with the
        leaves at 0x40000100 (2026-12-22, the Ryzen 9 5950X PC, KVM nested under Windows'
        hypervisor). A boot searches twice on the first core (the TSC frequency, unless
        CPUID leaf 0x15 gives it, and the x2APIC's MSI check) and once on each other core.
        On the real host, whose exits are not nested, one search took 130 to 134 us
        (`hyperv_demo`, three boots on the same PC). If it matters, search once a boot.
  - [ ] The MSI extended-destination ids under `hv-*` properties are checked only as far
        as finding KVM's feature leaf: no test starts a core with an APIC id over 255.
- [x] VMBus (decision 0201, `hal/hyperv`): version negotiation, channel offers, GPADLs,
      ring buffers and channel interrupts. Tested against QEMU's `vmbus-bridge` with
      `hv-balloon` as the channel (QEMU accepts protocol versions only up to 4.0, and only
      under KVM), and against the simulated host for what QEMU does not exercise, protocol
      5.x and 6.0 included (Azure uses 5.x). The host's messages are untrusted input: a
      fuzz target and seeds.
  - [x] The rings' benchmarks (`hyperv_bench`, "vmbus: ...") have their first numbers in
        `hal/hyperv/README.md` ("Benchmarks"), taken in a quiet window on 2026-12-22.
        Their loops were read as machine code first, and nothing in them is folded away.
  - [x] On a real host (Windows build 26300, 2026-12-22): version 6.0, offers, 1 and 100
        pages shared and taken back, answers held up, opens, closes, an unload and a
        reconnect (`hyperv_vmbus_demo`), a rescind with a channel in use and another offer
        after it (`hyperv_devices_demo`), a VM suspended for 20 s, and a reset. It refused a
        message whose input crossed a page, which is fixed (`hyperv_test`).
  - [ ] Versions 5.0 to 5.3 and 4.1, and hosts that are late or silent, have run against
        the simulated host only, which was written from the same notes as the driver.
  - [x] A device removed while its channel was busy, on the same host, by a probe that is
        not kept, three times (decision 0201, item 4). The host answered each GPADL_TEARDOWN
        posted after the rescind within 2 ms or so, and wrote nothing to the rings or the
        receive buffer in the 12 s after it, though 60 frames were in flight.
  - [ ] As that host does answer, the bus could post the teardown after a rescind too and
        take the answer as proof, with `rescind_linger` left for a host that is silent.
        Decision 0201, item 4, says why it does not today; its first ground has fallen.
  - [x] The channel carries a packet device (NetVSC, below) and a `block_device` (StorVSC,
        below). Both keep the buffers of packets in flight at a rescind until the channel
        is closed, as no completion for them may come.
- [x] NetVSC with RNDIS, as a packet device, passing the packet-device contract suite
      against the simulated host (link faults included). The host's packets are fuzzed.
  - [x] The driver (decision 0202, `hal/hyperv`'s `netvsc.hpp`): NVSP 6.1 to 4.0, the
        RNDIS it needs, 802.1Q tags, an MTU of up to 9000; the contract suite on three
        kinds of simulated host, the fuzz target, and
        `research/protocols/compliance/ms-rndis.md`.
  - [x] Three deviations from [MS-RNDIS] are accepted (decision 0202, a, b and d): a
        QUERY's offset of 20, which Hyper-V wants, where the document has 0; no RESET; and
        one bad received message is dropped and the device goes on, where the document
        wants HALT or RESET. The owner, asked on 2026-12-22 to accept them, told the PC's
        lead to decide; accepted by the lead, who extended "no RESET" to a keepalive that
        is refused or not answered.
  - [x] The driver's own KEEPALIVE ([MS-RNDIS] 3.1.2), after 5 s without a word from the
        host: one that is refused or not answered ends the device
        (`hyperv_netvsc_keepalive_test`).
  - [x] The first runs on a Hyper-V host (Windows build 26300, 2026-12-22; decision 0202,
        "On a real host") answer three questions. The host answers our keepalive, on an idle
        link, for a minute. The switch takes a driver that offers no send buffer. The host
        passes the three checks that [MS-RNDIS] asks for and no other guest makes: the
        channel of a message (3.1.5), and the reserved words of a PACKET (2.2.14) and of
        the INITIALIZE reply (2.2.9).
  - [ ] Those runs received one or two frames each. Received traffic in quantity, tags, a
        larger MTU and NVSP versions below 6.1 have not been seen on a real host.
  - [x] An image with VMBus and no adapter pays nothing for it: the adapter's error codes
        are a domain of their own (`netvsc_error.hpp`). `hyperv_vmbus_demo` on kvm-x86_64
        against 56cfd6265: +0 of `.text`, -16 of `.rodata`.
  - [x] Its benchmarks (`hyperv_netvsc_bench`) have their first numbers in
        `hal/hyperv/README.md` ("Benchmarks"), taken in a quiet window on 2026-12-22.
- [ ] StorVSC as a `block_device`, passing the block contract suite against the
      simulated host. Fuzzed likewise.
  - [x] The driver (decision 0203, `hal/hyperv`'s `storvsc.hpp`): several disks on one
        controller, blocks of 512 and 4096 bytes, flushes and forced writes; the contract
        suite on four kinds of simulated disk, the fuzz target. An image that does not name
        it pays nothing: `hyperv_vmbus_demo` on kvm-x86_64 against 174d84cdd, +0.
  - [x] Eight rules that no guest we read has are reviewed and accepted by the PC's lead
        (decision 0203, a to h).
  - [ ] A lease does not always come back with a failure, where the block contract says
        that it does (decision 0203, i). The lead raises it with the owner, as the
        contract is async-io's.
  - [x] On a Hyper-V host (Windows build 26300, 2026-12-22; decision 0203, "On a real
        host"): the boot disk read, a disk added, written, flushed, read back and taken
        away. Two rules were not too strict there, as no command that should succeed
        failed: a result is good only if the packet's own status is 0 too, and an adapter
        status of 0 is a failure.
  - [ ] Not seen on a real host: whether a live migration reports a reset, which would fail
        the next flush though nothing was lost; a host that refuses the flush of a disk
        without a cache, as every flush would fail there (both disks seen report a
        cache); whether a command that the host itself reports as timed out (adapter status
        0x09, 0x0b) is over, as the driver assumes; and what a disk says that was swapped,
        as only 28/00 and 3F/03 are taken for another disk.
  - [x] Its benchmarks (`hyperv_storvsc_bench`) have their first numbers in
        `hal/hyperv/README.md` ("Benchmarks"), taken in a quiet window on 2026-12-22.
- [ ] The image: a Generation 2 (UEFI) VM boots the existing x86-64 UEFI image, with
      the ESP wrapped in a GPT, from a VHDX disk. A VHDX writer goes in the image
      tooling, checked by `qemu-img check` and by booting the converted image on QEMU.
      Secure Boot (the Gen2 default) refuses the unsigned image. The bring-up procedure
      turns it off, and a decision on signing is recorded.
  - [x] The writer (`tools/image-builder/mkvhdx.py`, decision 0204), a boot from its file
        on a SCSI disk (`hyperv_vhdx_qemu`), and the steps on Hyper-V
        (`platforms/x86_64-uefi/README.md`).
  - [ ] A Hyper-V host has booted the file (Windows build 26300, 2026-12-22), in a VM that a
        script made. The README's steps by hand have not been followed there.
  - [x] The image stays unsigned until it has to run where Secure Boot cannot be turned
        off (decision 0204, item 5): a signature needs an account, a key and, for
        Microsoft's, a yearly audit. The PC's lead's decision, delegated by the owner on
        2026-12-22.
- [ ] A `hyperv-x86_64` composition of the M1 application:
  - on QEMU/KVM with the enlightenments and VMBus, as far as QEMU models them (its
    network on virtio-net until a real host exists);
  - its simulated twin, with NetVSC over the simulated host, in ctest with fixed seeds
    and link faults;
  - its footprint gate.

## Windows I/O backends (from phase 11c)

Moved from phase 11c on 2026-12-17, when the phases were aligned with the milestones: M9
is Hyper-V and Windows together. The owner's direction (2026-12-11): Windows is built
with clang and the Microsoft ABI, and tested in a Windows VM the owner provides, with
Wine for development in between (`plan/reviews/2026-12-11-gaps/`, files 03 to 08).

- From phase 11c (2026-12-17):
  - [x] The Windows toolchain (2026-12-22, decision 0210): Clang 20 with the Microsoft ABI
        and Microsoft's library, the `windows-clang` preset, built from WSL2. Tests run on
        Windows itself, on the owner's PC, which stands in for Wine and for the VM. `core`,
        `coro`, `executor`, `allocators`, `async-io`, `buffer` and `time` pass there, with
        the new `allocators-windows`. Clang 20 misplaces a caught object, and the object a
        coroutine returns, when it compiles for Windows; a compiler plugin prevents both
        (decision 0210 item 9).
    - [ ] `pools` in the registry's Windows list: `pools_test.cpp` forks. With
          `vtr::testing::panics` in place of its `dies`, as in `time_test.cpp`, all 45 cases
          of its three test programs pass on Windows (tried 2026-12-22, not committed).
    - [ ] The last-line tier's `standalone` stage (`tools/ci/run.py`) compiles nothing: it
          looks for a target named `tcp`, and the target is `vtr_tcp`. Run on `tcp` alone it
          reports success with no object file built (2026-12-22).
  - [x] IOCP (GAP-32; moved here from phase 14; 2026-12-22, decision 0211):
        `hal/windows/iocp`, TCP streams and listeners, UDP sockets, deadlines and the clock
        over a completion port. Each passes the shared contracts over IPv4 and IPv6, on
        Windows.
    - [ ] `iocp_bench` and `iocp_wait_bench` have no numbers: they need a quiet window.
    - [ ] The exchange stream contract does not run over it: iocp has no native exchange
          stream (uring has one). It could run through `byte_stream_as_stream`.
    - [ ] Another thread cannot wake the port: a doorbell over
          `PostQueuedCompletionStatus`, the counterpart of uring's (decision 0029).
    - [ ] Not tested, because this machine or the loopback-only rule cannot produce it: a
          layered socket provider, an accept without a free descriptor, multicast, a gather
          over 1 GiB, a wildcard port held against another program.
    - [x] The upper layers over it (this phase's exit criteria; 2026-12-22), no library
          edited: the tests of http, http2, tls, tls-stream, quic, dns, ntp and dhcp pass on
          Windows (but for those below), and `tests/windows/` runs each layer over iocp's
          sockets on loopback, also under a flood of port unreachables. iocp now reports
          those only when asked: Windows' default let one client delay an NTP or QUIC
          server's answers to the others by seconds.
      - [ ] Six test programs do not compile there (`windows_unported_tests` in
            `cmake/registry.json`), nor does `libraries/net/quic/examples/hq.cpp`: `fork`,
            `dirent.h`, and in dns and quic one line each that only libstdc++ or the Itanium
            ABI accepts. `vtr/dns/connect.hpp` (Happy Eyeballs) is therefore unusable on
            Windows until its `detail/race.hpp` changes.
      - [ ] The receive loops of `ntp/server.hpp` and `quic/adapter.hpp` wait up to a second
            after each `connection_refused`, which any peer can cause on a socket that
            reports them. A refusal needs no wait: each is reported once.
      - [ ] No Windows entropy component: `tests/windows/entropy.cpp` stands in for one
            (`random-linux`'s counterpart).
      - [ ] `tls_interop`, `https_interop` and the other tests against openssl, curl and
            h2spec do not run against the Windows programs, and two RFC 8448 checks of
            `tls_trace_test` are skipped there without libcrypto.
  - [x] Windows I/O rings (GAP-34; 2026-12-22, decision 0212): `hal/windows/ioring`, files as
        block devices on a ring that the completion port's loop serves. It passes the shared
        block contract on Windows, cached and unbuffered.
    - [ ] `ioring_bench` has no numbers: it needs a quiet window.
    - [ ] Not tested, because this machine cannot produce it: a Windows before 11 22H2 (its
          refusal is tested by asking for interface versions 1 and 2), a full disk, a disk
          that grants a cancel, a power cut after a durable write.
  - [x] Registered I/O (GAP-33; 2026-12-22, decision 0213): `hal/windows/rio`, TCP streams and
        UDP sockets over registered memory on the completion port's loop. Both pass the shared
        contracts over IPv4 and IPv6, on Windows, over loopback only. The probe in the gap
        review's `plan/reviews/2026-12-11-gaps/06-streams.md`, "a socket into a file", ran:
        one region registers with Registered I/O and with an I/O ring.
    - [ ] `rio_bench` has no numbers: it needs a quiet window. If TCP saves less than about
          10% there, the item is open again.
    - [ ] Nothing ran on a real network. That Windows resets a registered connection closed
          before its peer's end, and that the close avoids it, is measured on loopback.
    - [ ] Not tested, because this machine or the loopback-only rule cannot produce it: a
          Windows without Registered I/O, loss on the way, a multicast datagram's destination.
    - [ ] A file's blocks into a socket without a copy: one region can serve both, but the
          ring takes no registered buffers yet (decision 0212 item 9).
    - [ ] An idle connection with a read waiting holds a whole buffer. A receive of one byte
          first would hold 64 bytes, for one more request per message; not built.

## On the owner's Windows machine (from phase 15)

Moved from phase 15 on 2026-12-17: the Hyper-V bring-up and the Windows VM runs, which
need the owner's Windows machine. Like the hardware phases, they write no new drivers or
features; what the machine shows is fixed with a test that fails without the fix.

- From phase 15, Hyper-V and x86-64:
  - [ ] Hyper-V, on the owner's Windows machine: the `hyperv-x86_64` composition (13g)
        on a Generation 2 VM, verifying the enlightenments, VMBus, NetVSC, StorVSC and the
        out-of-band channel. Correct the simulated host where it was wrong. The KVM
        counterpart already runs in CI.
- From phase 15, The owner's items:
  - [ ] Windows (phase 11c): the IOCP, Registered I/O and I/O-ring backends, developed and
        tested under Wine in 11c, run their contract suites in the owner's Windows VM, the
        authority for Windows behaviour. What the VM shows is fixed with a test that fails
        without the fix. The owner's Windows machine also hosts the Hyper-V items above.

Exit criteria:
- the `hyperv-x86_64` composition runs on QEMU/KVM with the enlightenments, and its twin
  passes over NetVSC;
- every upper layer (http, http2, tls, quic, dns, ntp) runs unchanged on IOCP, and the
  Windows backends pass the contract suites under Wine and in the owner's Windows VM;
- the composition runs on a Generation 2 VM on the owner's Windows machine.
