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
  - [x] On a Hyper-V without KVM's leaves `find_hypervisor_leaves` executes 2 CPUIDs, each
        a VM exit, not 256 (`x86_64_hypervisor_test`): behind Hyper-V's leaves, KVM's can
        only be the next. The 256 took 130 to 134 us a search on the real host and about
        1 ms nested under KVM (2026-12-22, the Ryzen 9 5950X PC), twice a boot and once
        for each further core. Under a hypervisor that presents neither, all 256 are still
        asked.
  - [x] A device's MSI reaches cores with the APIC ids 257, 514 and 771, with `hv-*`
        properties and without (`msi_far_cores_hv_qemu`, `msi_far_cores_qemu`); where KVM
        does not offer extended destination ids, the start of such a core panics by name
        (`msi_far_cores_refused_qemu`). 2026-12-23. QEMU gives such ids to few cores by a
        sparse topology (`qemu_run.py --far-cores`).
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
  - [x] Versions 5.3 to 4.0 on that host (2026-12-23), each proposed alone by a probe that
        is not kept: agreed, an adapter opened, used and closed, and an unload (decision
        0201, "Evidence").
  - [ ] Hosts that are late or silent have run against the simulated host only, which was
        written from the same notes as the driver. This PC cannot show it: its host answers
        within milliseconds, and nothing in the runner makes it stop.
  - [x] A device removed while its channel was busy, on the same host, by a probe that is
        not kept, three times (decision 0201, item 4). The host answered each GPADL_TEARDOWN
        posted after the rescind within 2 ms or so, and wrote nothing to the rings or the
        receive buffer in the 12 s after it, though 60 frames were in flight.
  - [x] After a rescind too the bus posts the teardown and takes memory back only on the
        host's answer, 1 s after the rescind at the earliest, which OpenVMM needs
        (`hyperv_vmbus_test`). A silent host keeps the memory for good, and the device can
        come back all the same (decision 0201, item 4).
  - [x] Offers and shared memory beyond the caller's slots get pages of the bus's own
        (`hyperv_vmbus_growth_test`), so none is dropped while there is memory. An offer that
        is dropped is said on the console (`m1_sim_hyperv_host`).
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
  - [x] Traffic in quantity there, by the composition's image (2026-12-22): 984,000 frames
        received in one run, none dropped or malformed. The bytes sent were compared with
        what they should be, those received only counted
        (`platforms/hyperv-x86_64/tests/README.md`).
  - [x] The slots for frames are as many as the ring and the receive buffer can need, set at
        the start (`netvsc_slots::most`), and the sizes of both are the adapter's settings
        (`adapter_config`; `hyperv_netvsc_test`, `m1_sim_hyperv_host`). On the real host 60
        send slots had been too few: 282 frames refused under load, now none.
  - [x] The content of what is received there, end to end (2026-12-23): 256 MiB of random
        bytes came back from the test image's echo service as they were sent
        (`hv_traffic.py echo`; `m1_sim_hyperv_host` has the service in the twin).
  - [x] Why TCP sends segments again there, 1,545 in that echo (2026-12-23;
        `platforms/hyperv-x86_64/tests/README.md`, "Why TCP sends segments again there").
        The driver has no part in it, and nothing is lost: Windows holds its ACK while the
        whole send buffer is on its way, and the host reorders now and then.
  - [ ] A send buffer that follows use, for the Linux lead. A raw stream to Windows sends 167
        to 175 MB/s with the native compositions' 16 KiB (`native_tcp_tx`, and `tcp_tx` of
        the web host) and 334 to 359 with 64 KiB. hello-web does not follow: neither its
        large answers nor its requests a second gain clearly
        (`platforms/hyperv-x86_64/tests/README.md`, "hello-web and the send buffer"). A
        connection holds its buffer from the SYN on, so 64 KiB costs each idle one 48 KiB
        more, and the size stays 16 KiB (the PC's lead, 2026-12-23).
        An outline: `tcp::connection` takes and gives back its ring; `stack::write_now`
        leases one at the first byte, and the ACK that empties it gives it back; a refused
        lease is a new outcome of the write (`no_buffer_space`), with a case in the stream
        contract suite. The receive buffer of 128 KiB could follow at the first data.
  - [ ] What limits hello-web's large answers, for the Linux lead: found on 2026-12-23
        (`platforms/hyperv-x86_64/tests/README.md`, "hello-web's large answers"), not fixed.
        The patches were applied on main by the Linux lead (2026-12-23); the PC ticks each
        once it has run them there.
    - [ ] TLS and QUIC run portable AES-GCM on every host, since nothing passes them
          `crypto_features()`: 21 MB/s of HTTPS on KVM, 157 with it. `web-host-crypto.patch`;
          +256 of `.text` in `hello_web` on kvm-x86_64.
    - [ ] The silent default behind that: `cpu` is `{}` in the configs of TLS's server and
          client and of QUIC, and in `ticket_keys`, `aes_gcm` and QUIC's `packet_key`.
    - [ ] A server on a CPU without AES still prefers AES-GCM: it takes the first suite of
          its provider's list that the client offers, and does not look at `cpu`. Portable
          AES-128-GCM seals 16 KiB at 22.8 MB/s, ChaCha20-Poly1305 at 456.
    - [ ] The Linux process holds an answer's last segment until the client's delayed ACK, up
          to 48 ms: `io::no_delay` finds no `set_nodelay` on `uring`'s streams and does
          nothing, without a word. HTTP over loopback: 97 to 155 MB/s, 469 to 488 without
          Nagle's algorithm. `linux-nodelay.patch`.
    - [ ] A response buffer and a TLS record of 4 KiB: with 16 KiB, HTTP on Hyper-V goes
          from 168 to 207 MB/s to 252 to 314. The memory that it costs was not measured.
    - [ ] HTTP/3 gives 4 MB/s, whatever the cipher: a stream has at most its send ring of 8
          KiB on its way for each delayed ACK of the client. With a ring of 32 KiB lent
          to a long answer, 14.1 MB/s on Hyper-V (3.5 before), where the Python client is the
          limit, and 32 KiB more held afterwards: `h3-send-ring.patch`, whose README also says
          how the response buffers above could grow the same way. An upload has the same
          limit in the receive ring, which the patch leaves at 8 KiB.
    - [ ] QUIC copies its rings byte by byte, with a division for each: some 60% of the
          instructions of the Linux process during large HTTP/3 answers.
          `quic-ring-copy.patch`.
  - [ ] An object from ccache names the source files of the worktree that compiled it: the
        presets set `hash_dir=false` and nothing maps the source root. A test that matches a
        path in a trace then fails in another worktree (`coro_exceptions_detached_qemu`,
        2026-12-23; it passed once its object was compiled with `CCACHE_DISABLE=1`). The
        presets need `-ffile-prefix-map` for the source root; what reads the paths
        (`symbolize.py`, the images' name tables) must then expect them mapped.
  - [x] RACK's reordering window adapts to what the host reorders (2026-12-23; decision
        0234; `rfc8985.md` #6; `tcp_test_reordering.cpp`). In a model with a segment in a
        hundred late and none lost, 2 MiB take 710 ms in the mean, and took 2,881; with 1%
        and 5% lost it is 4% and 10% faster too. `hello_web` on kvm-x86_64: +1,024 of
        `.text`.
    - [x] Measured on the real host (2026-12-23): one echo of 256 MiB each, 2,253 segments
          resent in 4.2 s before and 2,026 in 3.9 s after. Earlier runs spread as widely, so
          that is no proof of a gain. Most resent segments there are tail loss probes, which
          the change does not touch.
  - [x] What segmentation offload would save NetVSC, measured and not built (2026-12-23;
        `platforms/hyperv-x86_64/tests/README.md`, "What segmentation offload would save"):
        at most 2 to 19% of the core's time in a one-way stream, during which the core is
        idle for a third of the time or more. Recommended: leave it out.
  - [x] TCP recovers from a loss after more than 2 GiB without one (2026-12-23; found with
        the item above): the mark of the last recovery compared as ahead of SND.UNA, so that
        only the retransmission timeout was left, and an ECN echo went unanswered.
  - [x] NVSP versions 6.0 to 1 on that host (2026-12-23), each proposed as the newest by a
        probe that is not kept (decision 0202, "On a real host").
  - [ ] Tagged frames and a larger MTU have not been seen on a real host. This PC cannot
        show it: the port can be made a trunk (`tools/hyperv`), but nothing on the Default
        Switch sends a tag, and its adapter says an MTU of 1500.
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
        as only 28/00 and 3F/03 are taken for another disk. That host refuses to swap an
        attached disk's file, and to attach a read-only one (2026-12-22). This PC cannot
        show the rest: it has no second host to migrate to, and its disks have a cache and
        do not time out.
  - [x] A disk that grows while it is attached is noticed at its next command (2026-12-23,
        on the real host; decision 0203, "On a real host"): the host answers it with a unit
        attention, and `changed()` is set. That it was not noticed was wrong: the demo had
        not printed `changed()`. A disk that nobody uses says nothing, by design: the driver
        does not poll. So `web_app_hyperv`, which reads its boot disk once, does not hear
        that it grew until another change has it look again.
  - [x] The devices demo writes to an added disk only if its first MiB and its last 64 KiB
        were read whole and are zeros (`testing/blank_disk.hpp`,
        `hyperv_blank_disk_test`). It took a disk for blank from blocks 0 and 1, so one
        with ext4 on the whole of it, whose superblock is at byte 1024, would have been
        written to. Data that lies only between the two parts is still not seen: the demo
        is for the test VM, whose runner makes the disk. On the real host (2026-12-23) the
        added disk was written and read back; grown afterwards, it is no longer blank and
        was only read.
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
        script made. The README's steps by hand have not been followed there: they need a
        person at Hyper-V's own tools, and here only the runner's script may use them.
  - [x] The image stays unsigned until it has to run where Secure Boot cannot be turned
        off (decision 0204, item 5): a signature needs an account, a key and, for
        Microsoft's, a yearly audit. The PC's lead's decision, delegated by the owner on
        2026-12-22.
- [ ] A `hyperv-x86_64` composition of the M1 application:
  - [x] on QEMU/KVM with the enlightenments and VMBus, as far as QEMU models them, its
        network virtio-net's (`m1_hyperv`, `m1_hyperv_shipped` from a VHDX,
        `m1_hyperv_no_bus`, and four boots refused by name);
  - [x] its simulated twin, with NetVSC over the simulated host, in ctest with fixed seeds
        and link faults (`m1_sim_hyperv`, and `m1_sim_hyperv_host` for what a host does to
        the devices);
  - [x] its footprint gate (`hyperv_x86_64_footprint`).
  - [x] On a real Hyper-V (Windows build 26300, 2026-12-22) it serves over NetVSC, keeps its
        connections through a disconnected switch and a suspended VM, and reset itself
        after an adapter was replaced (decision 0207; it no longer has to).
  - [x] Also there: an adapter that comes back with its own address costs no connection, the
        boot after the image's own reset serves, and with two cores it serves on one
        (`platforms/hyperv-x86_64/tests/README.md`).
  - [ ] Not seen on a real host: a channel that the host keeps, and a host that falls
        silent. Neither can be provoked there; the twin has them.
  - [x] An adapter replaced by another is served on with a lease of its own, no reset
        (2026-12-23; decision 0207, item 8; `stack::set_mac`, `dhcp::client::set_mac`). On
        the real host: 12.1 s without an answer, where it was a minute and a boot.
        `hello_web_hyperv` +800 bytes of `.text`, `hello_web` +0.
  - [x] A lease that ends by a NAK or by its time ends the stack's IPv4 connections at once,
        with an error and without a frame from the old address; an address that is replaced
        resets them first (2026-12-23; `stack::configure`, netstack's README, "Addresses
        that end"). It holds for every composition, not Hyper-V's alone.
  - [x] The twin runs what the image does from an end of the adapter to the reset (the
        cause, the minute, one reset: `serve_to_end` and `reset_after`,
        `m1_sim_hyperv_host`). `hyperv.cpp` hands it `platform::reset`, which only the
        real host has seen called there.
  - [x] The first numbers of `hyperv_guest_bench`, on QEMU and on Hyper-V, from a quiet
        window (`platforms/hyperv-x86_64/README.md`, "Benchmarks", 2026-12-22).
- [ ] hello-web on Hyper-V. The owner's direction (2026-12-22): "hello-web needs to support
      Hyper-V to the same degree it supports KVM/QEMU. this means display log."
  - [x] The firmware's framebuffer on a Generation 2 VM (Windows build 26300): 1024x768,
        found, drawn on and read back after `ExitBootServices`, beside a connected VMBus and
        after a rest (`hyperv_display_demo`; `hyperv_display_qemu` runs it on QEMU). That
        shows the memory, not the picture.
  - [x] One image of an unchanged `hello.cpp`, `hello_web_hyperv`, that takes its clock,
        timer, interrupts and network device at boot, on Hyper-V and on KVM (decision 0208):
        its twin over NetVSC (`hello_web_twin_hyperv`), its footprint gates, and hello_web's
        QEMU tests on both machines. The KVM image keeps its bytes.
  - [x] The time before NTP's, from Hyper-V's time synchronization service, read once at boot
        (decision 0209). The firmware's RTC gives the host's local time and says that its zone
        is unknown, so it is refused there.
    - [x] The event log names the host as the source of that reading, and the RTC elsewhere
          (`platforms/web-host/common/include/vtr/web_host/event_log.hpp`).
  - [x] The real host: each of hello-web's features seen there, or named as not seen.
    - [x] All but the picture (`tools/hyperv/hv_hello.py`, 2026-12-22, Windows build 26300;
          the table is in `platforms/hyperv-x86_64/tests/README.md`): HTTP/1.1, HTTP/2,
          HTTP/3, mDNS and the live log, an adapter that comes back or is replaced under
          load, a console that stalls. Named as not seen, for want of a router or a rival:
          SLAAC, DHCPv6, link-local IPv4, a name that is taken.
    - [x] The log on the display, in colour, at boot and after traffic, in Hyper-V's own
          pictures of the screen (2026-12-22).
    - [ ] After an image is cut off and boots again with other addresses, Windows can lead
          `vtr.local` to the dead ones, for 28 s in one try (2026-12-23,
          `platforms/hyperv-x86_64/tests/README.md`). Not known: whether Windows ignores the
          cache-flush bit of the new announcement, or does not get the announcement. A
          capture on the switch would tell.
  - [x] The runner's `screenshot` keeps Hyper-V's picture, and `hv_run.py` makes a PNG file of
        it: the whole length in four bytes, then the pixels (`tools/hyperv/README.md`).
- From phase 12g, netvsc's idle waits timed:
  - [ ] netvsc's loop times its idle waits too, but no QEMU test runs it (QEMU offers
        no network adapter on its VMBus): its mutation entry is an expected
        survivor in `platforms/hyperv-x86_64/tests/mutations.json`.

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
    - [x] `pools_test` passes on Windows from main's sources, as `pools`' other tests do
          (2026-12-23): `vtr::testing::panics` took the place of its `fork`.
    - [ ] At 5af52958e `crypto_aead_fuzz` and `tls_bench` do not link for Windows
          (`undefined symbol: __cpu_model`, from `__builtin_cpu_supports` in crypto's
          `fuzz/host_features.hpp` and in `tls_bench.cpp`), so `tools/ci.sh build-test
          windows-clang` fails at its build. `windows-crypto.patch`
          (`plan/briefs/windows-pc-patches/`) mends it.
    - [ ] `crypto`'s own tests do not run on Windows, though programs there encrypt with the
          CPU's AES: it is not in the registry's Windows list. All 23 pass there with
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
          portable (664 to 750) and 3.43 us with the CPU's instructions (3.39 to 3.45), with
          AES-256 889 us (880 to 919) and 4.00 us (3.93 to 4.03).
    - [ ] QUIC's ring copy has no number on Windows: no benchmark goes through the rings.
    - [x] The last-line tier's `standalone` stage (`tools/ci/run.py`) builds each library's
          `vtr_<name>` and fails a library with sources and no target (`plan/tools.md`
          E19, 11bfe48a1, 2026-12-23); before, it looked for a target named `tcp` and
          reported success with no object file built.
  - [x] IOCP (GAP-32; moved here from phase 14; 2026-12-22, decision 0211):
        `hal/windows/iocp`, TCP streams and listeners, UDP sockets, deadlines and the clock
        over a completion port. Each passes the shared contracts over IPv4 and IPv6, on
        Windows.
    - [x] `iocp_bench` and `iocp_wait_bench` have their first numbers (2026-12-22, quiet
          machine; `hal/windows/iocp/README.md`).
    - [ ] The exchange stream contract does not run over it: iocp has no native exchange
          stream (uring has one). It could run through `byte_stream_as_stream`.
    - [x] Another thread wakes the port through `iocp::doorbell` (decision 0214), an event
          tied to the port, the counterpart of uring's (decision 0029).
    - [x] An accept without a free descriptor (injected), an address not ours, multicast on
          the loopback interface and a gather over 1 GiB are tested (2026-12-23;
          `iocp_limits_test`). `multicast_loop` is the receiver's on Windows and the sender's
          on Linux; the header said the sender's.
    - [ ] Not tested, for each needs a change to the machine: a wildcard port held against
          another program (an inbound firewall rule for the test program, by an
          administrator, or Windows' dialog answered once), and a layered socket provider
          (one installed by an administrator, which every program's sockets then go through:
          better in a Windows virtual machine).
    - [ ] Random UDP ports are uneven: with seven ports that follow Windows' reserved
          ranges, 6% of 4,000 binds got one of them (2026-12-23). A resolver could choose
          its source port itself, from entropy.
    - [ ] Each outgoing TCP connection holds a local port of its own until its TIME_WAIT
          ends, out of 16,384. `SO_REUSE_UNICASTPORT`, which Windows documents for
          `ConnectEx`, shared none in a probe: 3,000 connections to two peers took 3,000
          ports. Whether it shares once ports run out is not known.
    - [x] The upper layers over it (this phase's exit criteria; 2026-12-22), no library
          edited: the tests of http, http2, tls, tls-stream, quic, dns, ntp and dhcp pass on
          Windows (but for those below), and `tests/windows/` runs each layer over iocp's
          sockets on loopback, also under a flood of port unreachables. iocp now reports
          those only when asked: Windows' default let one client delay an NTP or QUIC
          server's answers to the others by seconds.
      - [x] `http_test` and `http_request_parser_test` pass there from main's sources, and
            `libraries/net/quic/examples/hq.cpp` serves and fetches over iocp
            (`iocp_quic_hq_runs`), 2026-12-23.
      - [ ] The receive loops of `ntp/server.hpp` and `quic/adapter.hpp` wait up to a second
            after each `connection_refused`, which any peer can cause on a socket that
            reports them. A refusal needs no wait: each is reported once.
      - [x] The programs take their entropy from `hal/windows/random-windows`
            (2026-12-23).
      - [ ] `tls_interop`, `https_interop` and the other tests against openssl, curl and
            h2spec do not run against the Windows programs, and two RFC 8448 checks of
            `tls_trace_test` are skipped there without libcrypto.
  - [x] Windows I/O rings (GAP-34; 2026-12-22, decision 0212): `hal/windows/ioring`, files as
        block devices on a ring that the completion port's loop serves. It passes the shared
        block contract on Windows, cached and unbuffered.
    - [x] `ioring_bench` has its first numbers (2026-12-22, quiet machine;
          `hal/windows/ioring/README.md`): 2 to 8% saved with 32 transfers under way.
    - [ ] A ring's size is fixed when it is made, 256 transfers unless the program says
          otherwise, and one more is refused with `no_buffer_space`. `INTENT.md` ("Limits")
          wants no limit that nobody set. Windows cannot enlarge a ring, so transfers past
          its size would wait in the ring's own list, or in a further ring.
    - [x] A ring takes registered memory, a pool's, and its transfers use it without a change
          in the code above (2026-12-23; `INTENT.md`, "One concept over many ways of doing
          I/O"; decision 0212 item 9). `ioring_registered_test`.
      - [x] `ioring_bench`'s cases with registered buffers have numbers (2026-12-23;
            `hal/windows/ioring/README.md`): no gain on this machine.
        - [ ] The unbuffered read's are not from a quiet machine. The quiet run's were wrong:
              for about a second after a file is made its unbuffered reads go one at a time,
              through a completion port too, so the case that ran first took 87 us, not 7.
              The benchmark now waits. Why Windows does so is not known.
      - [ ] No pool registers memory with a ring as it grows, as rio's does with its engine.
            The two would share the growth, so it belongs beside `paged_buffer_pool`.
    - [x] A full disk, a write-protected volume, a network file and a cancel that is granted
          are tested (2026-12-23; `ioring_block_test`). The full disk is a block past the
          disk's end, which Windows refuses before it takes any room; the network and
          write-protected files are WSL's.
    - [ ] Not tested, for each needs a Windows virtual machine: a power cut after a durable
          write (the machine turned off in the test), and a Windows before 11 22H2 (an older
          image; its refusal is tested by asking for interface versions 1 and 2). Both need
          an administrator to make the machine, and a Windows licence or evaluation image.
    - [ ] Not tested, for this PC cannot produce it: a local disk that grants a cancel. A
          network file does.
  - [x] Registered I/O (GAP-33; 2026-12-22, decision 0213): `hal/windows/rio`, TCP streams and
        UDP sockets over registered memory on the completion port's loop. Both pass the shared
        contracts over IPv4 and IPv6, on Windows, over loopback only. The probe in the gap
        review's `plan/reviews/2026-12-11-gaps/06-streams.md`, "a socket into a file", ran:
        one region registers with Registered I/O and with an I/O ring.
    - [x] `rio_bench` has its first numbers (2026-12-22, quiet machine;
          `hal/windows/rio/README.md`): TCP exchanges save 11 to 22%, bulk TCP 2%, UDP bursts
          40%, so it is an option for busy servers with many small exchanges.
    - [x] Its memory and its completion queue grow with use, and its limits are optional
          (2026-12-23; `INTENT.md`, "Memory" and "Limits").
    - [x] What growth costs is measured (2026-12-23, quiet machine; `rio_growth_bench`), and
          a step is at most 2 MiB: it holds the loop for 71 us, where the step of 64 MiB
          before took 4.1 ms. Steps of 1 MiB would commit twice what they hold.
    - [x] The run of `rio_datagram_test` that failed and printed nothing (2026-12-23 00:58):
          very likely an exception that nothing caught. Windows had refused a bind to any
          port, `iocp` threw `out_of_space`, and Microsoft's runtime ends such a program
          without a word. The code of that time did so 6 times in about 935 runs under load.
          Since then such a bind is tried 8 times, and the harness names the exception
          (`testing_thrown`). No run crashed.
      - [x] A bind refused 8 times in a row, once in about 935 runs soon after a load that
            left 8,359 TCP ports in TIME_WAIT, ends with `out_of_space`, also where Windows
            says "in use" (2026-12-23; `iocp_port_test`).
      - [x] The 58 runs of 2,308 that never ended under load (32 programs at once for five
            minutes) were the tests' doing (2026-12-23). A run of the four TCP tests uses about
            30 ports, which stay taken for minutes, so the machine ran out of them. A failed
            connection then left the tests' accept waiting; after 20 s the test gave up,
            and `~port` waited for that accept for good (the stack of such a process,
            made with refused binds). Now the tests' pair ends with the connection's
            failure, and a port destroyed before an open socket's operation panics.
        - [ ] None of the 58 processes was itself looked at: they were gone, and that load is
              not to be repeated on the owner's PC. 382 runs with 7 or 8 programs at once,
              before and after the change, all passed.
    - [ ] Nothing ran on a real network. That Windows resets a registered connection closed
          before its peer's end, and that the close avoids it, is measured on loopback. A
          peer in WSL would do: it needs leave to use WSL's virtual switch, an inbound
          firewall rule for the test programs (an administrator), and root in WSL for loss
          and delay (`tc netem`). The same gives loss on the way and hops that ran out.
    - [x] A multicast datagram's destination is tested, on the loopback interface
          (2026-12-23; `rio_datagram_test`).
    - [x] A Windows without Registered I/O (before 8) is refused as `unsupported`, by injection
          only: this PC cannot be one. A program out of descriptors got the same answer, and
          now gets `out_of_space` (2026-12-23; `rio_failure_test`).
    - [ ] A file's blocks into a socket without a copy: one region can serve both, and the
          ring takes it (decision 0212 item 9), but the engine does not hand its regions out.
    - [x] An idle connection with a read waiting holds a slot of 1 KiB, not a buffer
          (2026-12-23; `stream_options::slot_bytes`, decision 0213 item 3). `rio_slot_test`.
          10,000 connections register 16 MiB, where buffers of 16 KiB took 192 (from the
          pool alone; 1,000 real ones agree).
      - [x] `rio_bench` has numbers with the slot (2026-12-23, quiet machine;
            `hal/windows/rio/README.md`): small exchanges and kept-alive bulk cost the same.
      - [ ] Bulk that follows one earlier bulk transfer, with both ends on one thread, takes
            17.3 us per 64 KiB against 14.5 without a slot. After 20 exchanges there
            is no such loss, and with a sender on its own thread it is 1%. A second
            receive posted during a flow closes it, but would leave a buffer posted on every
            connection that took an upload; tried, not kept.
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
        Eyeballs) compiles and passes its tests there, 2026-12-23. `windows_unported_tests`
        names the tests left out, each with its reason.
    - [x] web's default error page links and renders on Windows, with every cause of a nest
          and their classes (2026-12-23): throw-trace reads causes from the Microsoft ABI.
          `throw_trace_causes_test`, `windows_error_page_test`.
      - [x] Every throw has a trace on Windows, the awaiting coroutines included:
            `hal/windows/throw-trace-windows` replaces the static C++ runtime's functions at
            link time (decision 0230). `throw_trace_windows_test`, `web_error_test`,
            `dns_connect_trace_test`, 2026-12-23.
        - [ ] `throw_trace::captures` is true everywhere now. `web-no-traces.patch` was
              dropped (2026-12-23): remove the constant.
        - [ ] `tools/symbolize/symbolize.py` does not read a PDB, so a Windows trace is named
              with `llvm-symbolizer` by hand.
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
    - [ ] Not tried by hand: a user's own selection with the mouse in a console's window. The
          tests select all of a hidden window's text by its menu command, which stops the
          writes; Ctrl+C, closing the window, `std::exit` and a panic then end the program.
    - [ ] On a pseudoconsole whose terminal has stopped reading, a thread started meanwhile
          hangs, and a later `exit` with it, and Ctrl+C never arrives (decision 0214,
          evidence 6 and 10). Nothing in the program cures it but `TerminateProcess` or
          `abort()`; the web host is to start its threads first.
    - [x] The end of an output on a console that nobody reads never hangs: it did in up to
          21 of 72 runs on a busy machine, since `CancelSynchronousIo` waits for the call
          that the writer begins after its cancelled one (decision 0214, evidence 13).
          `log_windows_console_test`, 2026-12-26.
    - [x] `log_windows_bench` has its numbers (2026-12-23, quiet machine).
    - [ ] Not verified: that a panic's `abort()` leaves a dump. It is the reason for
          `abort()` over `TerminateProcess`, but it needs Windows' error reporting on.
    - [ ] A Windows program without this output hangs when it panics on a stuck console:
          `vtr::panic`'s print never returns, so the process neither ends nor leaves a dump
          (still there after 6 s on a pseudoconsole nobody reads, 2026-12-23).
  - [ ] A `ci.sh deps` run of this batch failed once in `tools/tests/test_tcp_control.py`
        ("successful collector reaps and reports packet cap and kernel drops", 1 != 0;
        2026-12-23 about 03:28, 1-minute load average 12.6 just after). It passed alone three
        times and in the next full run. `plan/tools.md` has the item for its cause.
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

## On the owner's Windows machine (from phase 15)

Moved from phase 15 on 2026-12-17: the Hyper-V bring-up and the Windows VM runs, which
need the owner's Windows machine. Like the hardware phases, they write no new drivers or
features; what the machine shows is fixed with a test that fails without the fix.

- From phase 15, Hyper-V and x86-64:
  - [x] Hyper-V, on the owner's Windows machine: the `hyperv-x86_64` composition (13g)
        ran on a Generation 2 VM there, with the enlightenments, VMBus, NetVSC, StorVSC and
        the out-of-band channel, on Windows build 26300, 2026-12-22 and 23
        (`platforms/hyperv-x86_64/tests/README.md`). The simulated host was corrected where
        it was wrong. The KVM counterpart already runs in CI. What that machine has not
        shown is open below, each with what it needs.
    - [x] The enlightenments (one core and four), VMBus (a channel on the bus's core and on
          another), NetVSC and StorVSC (one core): decisions 0200 to 0203 and 0207 say what
          was seen there and what was not.
    - [x] The out-of-band channel is the serial console, COM1 on a named pipe, one-way.
          That is enough: the owner's answer on 2026-12-23 was "yes" to the PC's lead's
          question "Is a log-only console enough for Hyper-V?". Each run there was read
          through it, and `m1_hyperv` reads it on QEMU. A pipe that nobody empties costs
          the image one wait of at most 300 ms, then a look at the port for each text
          (`machine_serial_line_test`, `console_stall_qemu`). On Hyper-V the image without
          that stopped answering while its reader stalled, and with it did not; a pipe that
          nobody connects holds nothing.
    - [ ] Not seen: the README's steps at Hyper-V's own tools
          (`platforms/x86_64-uefi/README.md`, "On Hyper-V"). Needs a person there.
    - [ ] Not seen: a host that answers late or not at all, or keeps a channel. Needs a
          host that can be made to; nothing in the runner does it, and no change to the
          runner is known that would. The simulated host has them.
    - [ ] Not seen: a tagged frame, and an MTU over 1500. Needs a change to the runner: a
          second machine on the switch that sends tags, and a switch with a larger MTU.
    - [ ] Not seen: what a live migration tells the disk driver. Needs a second host.
    - [ ] Not seen: a disk without a cache, and a command that the host itself reports as
          timed out. Needs other hardware (such a disk, and one that stalls), and a change
          to the runner to attach it.
    - [ ] Not seen: a disk swapped in place, and a write-protected one. Hyper-V refused
          both from the runner (`swap-disk`, `add-read-only-disk`). Needs a host that
          allows them, or another way to do it, and then a change to the runner.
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
