# Phase 13g: Virtual-machine targets on QEMU: ticked items

The ticked items of [phase 13g](../phase-13g-virtual-machines.md), an open phase,
moved here on 2026-12-14 (plan/rules.md, "What a tick claims"), each with its
original text, in its original order, under the phase file's headings. The
phase file keeps a one-line stub for each. An "Under:" line names an open
parent that stayed in the phase file; an unticked sub-item of a ticked item
stayed there too, under its stub.

- Under: Open items of decision 0036, carried from phase 8... (open)
      - [x] `pl011` and `gicv2` moved to their own components (`hal/arm/<block>`) when the
        `raspi3b` platform becomes their second consumer. Done (decision 0059): one
        component, `hal/arm` (`vtr::arm`, target `arm`), holding both.

## Hyper-V, ahead of the real host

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
  - [x] An image with VMBus and no adapter pays nothing for it: the adapter's error codes
        are a domain of their own (`netvsc_error.hpp`). `hyperv_vmbus_demo` on kvm-x86_64
        against 56cfd6265: +0 of `.text`, -16 of `.rodata`.
  - [x] Its benchmarks (`hyperv_netvsc_bench`) have their first numbers in
        `hal/hyperv/README.md` ("Benchmarks"), taken in a quiet window on 2026-12-22.
- Under "StorVSC as a block_device, passing the block contract suite against the simulated host":
  - [x] The driver (decision 0203, `hal/hyperv`'s `storvsc.hpp`): several disks on one
        controller, blocks of 512 and 4096 bytes, flushes and forced writes; the contract
        suite on four kinds of simulated disk, the fuzz target. An image that does not name
        it pays nothing: `hyperv_vmbus_demo` on kvm-x86_64 against 174d84cdd, +0.
  - [x] On a Hyper-V host (Windows build 26300, 2026-12-22; decision 0203, "On a real
        host"): the boot disk read, a disk added, written, flushed, read back and taken
        away. Two rules were not too strict there, as no command that should succeed
        failed: a result is good only if the packet's own status is 0 too, and an adapter
        status of 0 is a failure.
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
- Under "The image: a Generation 2 (UEFI) VM boots the existing x86-64 UEFI image, with the ESP wrapped in a GPT, from a VHDX disk":
  - [x] The image stays unsigned until it has to run where Secure Boot cannot be turned
        off (decision 0204, item 5): a signature needs an account, a key and, for
        Microsoft's, a yearly audit. The PC's lead's decision, delegated by the owner on
        2026-12-22.
- Under "A hyperv-x86_64 composition of the M1 application":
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
- Under "hello-web on Hyper-V":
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

## On the owner's Windows machine (from phase 15)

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

## From phase 12m and the clouds

  - [x] `hyperv` ([guide](../../hal/hyperv/USAGE.md)): the machine in one object, devices
        that take their own memory, and an adapter that comes back by itself (decision
        0265, items 5 to 10). Target example: `hal/hyperv/examples/boot_diary.hpp`: the
        diary with a machine made in one line, and no size chosen by hand.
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
        - [x] `vm.run(write_diary(vm, controller, where, say))`: a device tells its
              machine that it is there, and `run` has no list (decision 0269, items 1 to
              4; `hyperv_device_test`).
        - [x] `co_await card.receive(stop)`, with a page of the machine's (decision 0269,
              item 8; `hyperv_kept_adapter_test`).
        - Holds 2: the board's constructor throws with the reason as a text, and an
          adapter that goes later is a cable that is out.
        - Holds 4: the adapter, the shutdown request and the restart are there for a
          program.
        - Holds 3: the bus and the interrupts take any hypervisor, so the same program
          runs on the simulated host and in an image.
        - Holds 5: the simulated host is a public header, and no example works around a
          defect.
- Under "hyperv (guide)":
  - [x] A real Hyper-V has run `machine` and `kept_adapter`: Windows 11's, on
        2026-12-26, two images, one run each. After 47 MB of writes without a flush
        `run` came back 0 ms after the program's end, with no trouble. The adapter
        was taken away at 20 s; its memory was settled after 1026 ms, of which our
        own `rescind_linger` is 1000, and no page stayed with the host. In the 3 s
        after it the host changed 0 bytes of the 464 pages, and 0 again after a stop
        under heavy sending. The adapter came back at 45 s and the network with it,
        and so it did in the second run after the stop. The guide's image kept its
        diary on the boot disk.
  - [x] Addresses, names and sockets in one object: `hv::board board(print);
        net::machine net(board);`, in the component `hyperv-board`, with
        [a guide](../../hal/hyperv-board/USAGE.md) whose program is a clipboard for a
        network, and its image `examples/clipboard` (decision 0269, items 5 to 10;
        `hyperv_board_test`, `clipboard_day_runs`, `clipboard_qemu`).
        - [x] A visitor for tests, who asks a server by its name from another
              computer of the simulated office: `neighbor::ask` in
              `net-config-testing` (2026-12-27, decision 0269 item 11;
              `net_config_testing_test`, `clipboard_day_runs`). The example's own
              class is gone.
        - [x] `hyperv_board_bench` on a quiet machine: 67.2 ns a turn on 2026-12-27.
              Before, 41.6 without the simulated office's turn: the second loop is
              164 of the 340 instructions between them.
- Under "Addresses, names and sockets in one object":
  - [x] A real Hyper-V has run `clipboard_uefi` (2026-12-27, Windows build
        26300, "Default Switch", 170 s): address and page, a text put and
        read; the adapter taken away and another given, after which it has
        another address, says its name again and still has the text; the 421
        with its link and its line.
- Under "int clipboard_machine(hv::board::print_line print, void (*restart)) try { breaks 1":
  - [x] `hv::run_machine("clip", program)` was wanted here, and is not
        built (2026-12-27; decision 0269, "Left out"). On paper, three
        images: the clipboard loses five lines of eleven; one without a
        network has nothing to give it a name for; one that writes to
        its disk after the network's goodbye needs the place between the
        lines that the call would hide. `examples/fridge/image.cpp`
        writes the same `catch` on another board, and `uefi_first.cpp`
        and `virtio`'s images share nothing but that, so the lines are
        no matter of Hyper-V. The alternative, a call for the clipboard
        alone, would hide the restart and the error.
  - [x] `virtio` ([guide](../../hal/virtio/USAGE.md)): `virtio::disk` and `virtio::card`,
        each a device that one call starts, and that nobody waits for without end
        (decision 0265, items 1 to 4). The start counter of `examples/virtio_first.cpp`
        and `examples/virtio_disk.cpp` is the target example.
        - [x] `io::must(...)`, in `async-io`: the value of one request, or a throw.
        - [x] `disk.start(place, {.interrupt = line})`, with the rings from the page heap
              (`virtio_disk_test`, `virtio_card_test`, `virtio_memory_test`,
              `guides_virtio_qemu`).
        - [x] `virtio::is_disk` and `virtio::is_card`.
        - [x] `describe(started.error())` says why a disk or a card does not start.
        - [x] `virtio::timed_disk` ends each request after `{.time_limit = seconds(30)}`
              with `timed_out`, and asks the device once a second, while it has work,
              whether it has given up (`virtio_timed_disk_test`, `guides_virtio_qemu`).
        - [x] The interrupt for a changed configuration: a disk without work that gives up
              is switched off within a second.
        - [x] The models are public, in a simulated machine
              (`vtr/virtio/testing/sim_pc.hpp`).
        - Held by the release check: `vtr/virtio/blk.hpp blk_config`,
          `vtr/virtio/net.hpp net_config`, `tests/blk_test.cpp`.
