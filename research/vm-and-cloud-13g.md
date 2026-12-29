# Phase 13g's Hyper-V and cloud items: sources, models and test plans

Groundwork for the two sections of [phase 13g](../plan/phase-13g-virtual-machines.md)
moved there on 2026-12-13, "Hyper-V, ahead of the real host" and "Clouds, ahead of the real
instances", and for the bring-up in [phase 14](../plan/phase-14-clouds.md). Each part gives
the sources ranked by authority, what a model must reproduce, a draft "To verify on
hardware/instance" list in the form [phase 13k](../plan/done/phase-13k-hardware-ready.md)'s
method asks for, the risks and an order. It is a starting point, not a decision: the
worker reads the cited sections before relying on a fact, and the decision record settles
what this note leaves open.

- **Observed:** 2026-12-13, at main `71ceaaeb`. QEMU 11.1.4 source
  (`~/.local/src/qemu-11.1.4`) and binaries (`~/.local/opt/qemu-11.1.4`), the build decision
  0049 pins. Linux UAPI and kernel headers 7.0.0-44 (`/usr/src/linux-hwe-7.0-headers-7.0.0-44`;
  the running kernel is 7.0.0-44, the libc UAPI headers in `/usr/include` are 6.8). Web
  pages as served on 2026-12-13, with their "updated" dates below.
- **Sources (primary, by part):**
  - Hyper-V: Microsoft, Hypervisor Top-Level Functional Specification, the web edition
    (learn.microsoft.com/virtualization/hyper-v-on-windows/tlfs; "No new TLFS PDFs will be
    published", the last PDF is v6.0b for Windows Server 2019), pages "Feature and Interface
    Discovery" (updated 2026-10-07), "Hypercall Interface" (2026-11-10), "Timers"
    (2025-12-16), "HV_PARTITION_PRIVILEGE_MASK" (2025-12-16); Open Specification Promise.
    [MS-VHDX] revision 8.0 (2024-04-23) and [MS-RNDIS], Microsoft Open Specifications.
    The Linux kernel's VMBus document (docs.kernel.org/virt/hyperv/vmbus.html).
  - AWS: the EC2 User Guide pages "Use the Instance Metadata Service" and "Instance launch
    behavior with Amazon EC2 boot modes"; the VM Import/Export guide's "Requirements" and
    "Import a disk as an EBS snapshot"; the kernel's ENA document
    (docs.kernel.org/networking/device_drivers/ethernet/amazon/ena.html).
  - Azure: "Azure Instance Metadata Service" (updated 2026-05-04), "Prepare Linux for
    imaging" (2026-09-09), "Create Linux images without a provisioning agent" (2026-07-29),
    "How Accelerated Networking works in Linux and FreeBSD VMs" (2026-10-08).
  - io_uring: the kernel UAPI header
    (`/usr/src/linux-hwe-7.0-headers-7.0.0-44/include/uapi/linux/io_uring.h`) and liburing's
    `io_uring_register(2)` man page ("Available since" lines), master on 2026-12-13.
  - Research references, read and never copied (licenses as their files state them):
    FreeBSD `sys/dev/hyperv` (BSD-2-Clause, "Copyright (c) 2016-2017 Microsoft Corp.",
    checked on `netvsc/if_hnreg.h`) and `sys/dev/mana` (BSD-2-Clause, checked on
    `gdma.h`); DPDK's ENA base (`drivers/net/ena/base`, BSD-3-Clause, Amazon, checked on
    `ena_defs/ena_admin_defs.h`); Microsoft's OpenVMM (github.com/microsoft/openvmm, MIT:
    a VMBus server and the Hyper-V devices in `vm/devices/{vmbus,net,storage}`, read only as
    a host-side reference); the Linux drivers (`drivers/hv`, `drivers/net/hyperv`,
    `drivers/scsi/storvsc_drv.c`, `drivers/pci/controller/pci-hyperv.c`, `drivers/net/
    ethernet/amazon/ena`, `drivers/net/ethernet/microsoft/mana`; GPL-2.0, the Hyper-V
    headers `include/hyperv/*.h` GPL-2.0); QEMU (`hw/hyperv`, GPL-2.0-or-later).
- **Reproduced:** partly, on this machine (8 cores, other agents' builds running; no
  timing was taken):
  - `qemu-system-x86_64 -device help`, `-device vmbus-bridge,help`, `-device
    hv-balloon,help`, `-device hv-syndbg,help`, and five short runs (`-S`, killed after 3 s)
    under KVM and TCG with `hv-*` sets, listed in section 1.4;
  - `qemu-img` on an 8 MiB raw image converted to fixed VHD and fixed VHDX (section 1.10),
    in a scratch directory, not kept.
  Nothing of vtr was built. Claims marked "a lead" are not checked first-hand and are not
  to be cited as a decision's justification (`research/register.md`'s rule); sizes (S, M,
  L) and durations are estimates.

Not read, and to be read by the worker first: the MANA overview page
(learn.microsoft.com, "Microsoft Azure Network Adapter (MANA) overview"); [MS-RNDIS]'s
message sections; the "Virtual Hard Disk Image Format Specification" (VHD, Microsoft,
2006) for the fixed-VHD footer; AWS's "Amazon EBS and NVMe" page and the IMDS
"Instance metadata categories" and "Query throttling" pages; the TLFS pages on SynIC
("Inter-Partition Communication") and "Virtual Processor Management" (VP index).

## Top findings

1. **vtr's KVM clock probe goes blind under the Hyper-V enlightenments.** QEMU moves KVM's
   CPUID leaves from 0x40000000 to 0x40000100 as soon as any `hv-*` property is on
   (`target/i386/kvm/kvm.c:2307-2315`, `kvm_base = KVM_CPUID_SIGNATURE_NEXT`; documented
   in `docs/system/i386/hyperv.rst:32-33`). `hal/x86_64/src/machine.cpp:39-66`
   (`kvmclock_tsc_hz`) and the extended-destination check at `:290-293` read only
   0x40000000, so under `-cpu host,hv-...` `reported_tsc_hz` falls back to timing a
   firmware stall, and `KVM_FEATURE_MSI_EXT_DEST_ID` is never seen. On Hyper-V the
   frequency comes from `HV_X64_MSR_TSC_FREQUENCY` (0x40000022) when privilege bit 11
   (AccessFrequencyRegs) is set. This belongs to 13g's enlightenments item; it is a
   latent defect today only for compositions run with `hv-*` (none yet).
2. **The x86-64 boot may refuse to run on Hyper-V.** `setup_local_apic`, called for the
   boot core (`machine.cpp:361`) and each other core (`hal/x86_64/src/smp.cpp:186`),
   panics without x2APIC or the TSC-deadline timer (`hal/x86_64/src/machine.cpp:284-287`). Whether Hyper-V and Azure
   expose either to a Generation 2 guest is not stated in the TLFS (a lead: Linux runs on
   Hyper-V with synthetic timers as its clockevent and does not rely on TSC-deadline). If
   either is absent, synthetic timers must become the executor's timer source *before*
   the timer setup that panics, not as an optional extra. First on the host list.
3. **Azure needs a "report ready" to the WireServer, or it reboots the VM.** "Failing to
   report ready to Azure will result in your VM being rebooted!" (no-agent page): a GET of
   `http://168.63.129.16/machine?comp=goalstate` (`x-ms-version: 2012-11-30`), three
   fields out of its XML, then a POST of a `<Health>` document to `?comp=health`. 13g's
   metadata item has no WireServer client and vtr has no XML reader. This is a 13g scope
   gap for the owner.
4. **Azure's accelerated-networking VF reaches the guest through Hyper-V's virtual PCI
   (`hv_pci`) over VMBus, not a PCI root complex,** and can be a Mellanox ConnectX
   (`mlx4`/`mlx5`) instead of MANA; "the VMs must include the drivers for all supported
   NIC types" for full speed, and the image works on NetVSC alone. A MANA driver
   therefore needs a VMBus PCI pass-through driver first (no public specification;
   references: Linux `pci-hyperv.c`, FreeBSD `vmbus_pcib.c`). 13g's MANA item does not
   mention it. Datapath switching is NVSP messages (`SET_DATAPATH` 129, VF association
   128 in FreeBSD's `if_hnreg.h`), and SYN, broadcast and multicast keep arriving on the
   synthetic path while the VF is active.
5. **QEMU's VMBus speaks only up to protocol 4.0 (Windows 10) and needs KVM.** It accepts
   any version 0 < v <= 4.0 (`hw/hyperv/vmbus.c:1579-1582`, `vmbus-proto.h:13-19`);
   Azure hosts offer 5.x, which changes the initiate-contact connection id (4) and takes
   the message connection id from the version response (`include/linux/hyperv.h:675-686`,
   versions to 6.0 at `:270-279`). The driver must negotiate down a list and the
   simulated host must offer 5.x, or the 5.x path is never tested before Azure. Under TCG
   `vmbus-bridge` reports "VMBus requires usable Hyper-V SynIC and VP_INDEX": the VMBus
   tests need `/dev/kvm` (present here).
6. **`qemu-img check` cannot check a VHD, and its probe calls a fixed VHD raw.** A fixed
   VHD from `qemu-img convert -O vpc -o subformat=fixed,force_size=on` gives `This image
   format does not support checks` (exit 63; the `vpc` driver has no `bdrv_co_check`), and
   `qemu-img info` without `-f vpc` reports `file format: raw` with the footer counted in
   the size. Azure's image check is therefore `qemu-img info -f vpc` plus `qemu-img compare
   -f raw -F vpc` against the source (exit 0: "Images are identical"), plus the writer's
   own footer checks. VHDX is checkable (`vhdx_co_check`, `block/vhdx.c:2187`; "No errors
   were found on the image").
7. **AWS's VM Import (`import-image`) checks for a supported OS and refuses ARM64,** so a
   vtr image goes through `import-snapshot` (VHD/VHDX, VMDK, raw) then `register-image
   --boot-mode uefi` (x86 instance types default to legacy BIOS; Graviton is UEFI only).
   Phase 14's AWS item should say so; 13g's image item says "raw for AWS", which fits.
8. **`IORING_REGISTER_NAPI` is not in the libc UAPI header vtr compiles against.**
   `hal/linux/uring/include/vtr/uring/ring.hpp:17` includes `<linux/io_uring.h>`, which is
   6.8 here (no NAPI, no `IORING_FEAT_RECVSEND_BUNDLE`); NAPI is 6.9, its static tracking
   mode later. The 13g item must define what it uses itself (from-scratch rule) and probe
   at run time, the way `op_supported` already does for `IORING_OP_SEND_ZC`.
9. **Secure Boot is the likely first failure on a real host,** not a driver: a local
   Hyper-V Generation 2 VM has Secure Boot on by default (a lead: the Microsoft Windows
   template), Azure's Gen2 default security type is Trusted Launch with Secure Boot (a
   lead), and the vtr image is unsigned. Phase 15 and 14 need the setting in their
   procedure.

## 0. What vtr has today

- KVM's pvclock is read once, for the TSC frequency only: `hal/x86_64/src/machine.cpp:24-66`
  (`pvclock_time_info`, `kvmclock_tsc_hz`: CPUID 0x40000000 "KVMKVMKVM", feature bit 3
  `KVM_FEATURE_CLOCKSOURCE2` of 0x40000001, MSR 0x4b564d01 written, the version-checked
  read of `tsc_to_system_mul` and `tsc_shift`, then the MSR cleared), with the shift and
  overflow checks in `hal/x86_64/include/vtr/x86_64/tsc_math.hpp:14-15` (`kvmclock_hz`)
  tested by `hal/x86_64/tests/tsc_math_test.cpp:7-16`. `reported_tsc_hz`
  (`machine.cpp:410-414`) tries CPUID leaf 0x15 first. The README line is
  `hal/x86_64/README.md:28`.
- No Hyper-V code, no VMBus, no VHD or VHDX writer (`tools/image-builder/` has `mkesp.sh`,
  which writes a bare FAT image with no partition table, and `elf2efi.py`), no JSON or
  XML reader. `nvme` (`hal/nvme`) is a polled, one-queue-pair `io::block_device`; `dhcp`
  takes up to four option-121 routes; `http` has a client (`libraries/net/http/README.md:31`).
  The contract suites a new driver passes are in
  `libraries/io/async-io/include/vtr/io/testing/` (`packet_contract.hpp`,
  `block_contract.hpp`).
- `uring` already has `set_zero_copy` (`hal/linux/uring/include/vtr/uring/net.hpp:69-74`;
  `IORING_OP_SEND_ZC` behind `op_supported`, `hal/linux/uring/src/ring.cpp:444-452`) and
  the probe (`ring.cpp:157`). GAP-27 item 9 (`plan/reviews/2026-12-11-gaps/03-io-uring.md:113`)
  names the receive hints: `IORING_RECVSEND_POLL_FIRST` and the socket-not-empty flag.

## 1. Hyper-V

### 1.1 Sources, by authority

1. The TLFS web edition (Open Specification Promise): everything the hypervisor shows a
   guest (CPUID leaves, synthetic MSRs, hypercalls, SynIC, timers). Primary and public.
2. Microsoft Open Specifications: [MS-RNDIS] (the RNDIS messages NetVSC carries) and
   [MS-VHDX]. Public. NDIS OIDs are documented on learn.microsoft.com (public).
3. Microsoft's own open source: OpenVMM (MIT) implements the host side of VMBus, NetVSP
   and StorVSP; the Linux and FreeBSD guest drivers were contributed by Microsoft and say
   so in their headers. These are the closest thing to a specification for VMBus, NVSP
   (the NetVSC protocol), the StorVSC protocol, KVP and vPCI. Read, never copied.
4. QEMU's `hw/hyperv` (a second host implementation of VMBus up to 4.0 and of the
   Dynamic Memory protocol behind `hv-balloon`), and its `docs/system/i386/hyperv.rst`.
5. The Linux VMBus document: the lifecycle and the hardening note (copy each host message
   to private memory before validating it).

| Protocol | Public specification | How the rest is established |
|---|---|---|
| Hypercalls, SynIC, timers, VP index, reference TSC | yes: TLFS | QEMU/KVM runs them; the host list confirms |
| VMBus (messages, GPADLs, ring buffers, offers, versions) | no | Linux `drivers/hv` + `include/linux/hyperv.h`, FreeBSD `sys/dev/hyperv/vmbus`, OpenVMM's server, QEMU's `hw/hyperv/vmbus.c` (to 4.0); QEMU runs it |
| NetVSC's NVSP (buffers, RNDIS transport, subchannels, VF datapath) | no | FreeBSD `netvsc` (`if_hnreg.h`), Linux `drivers/net/hyperv`, OpenVMM's netvsp; simulated host only |
| RNDIS inside NVSP | yes: [MS-RNDIS], NDIS OIDs | NVSP's framing around it as above |
| StorVSC (vstor packets carrying SCSI SRBs) | no (SCSI itself: T10 SPC/SBC) | Linux `storvsc_drv.c`, FreeBSD `storvsc`, OpenVMM's storvsp; simulated host only |
| KVP and the other integration components | no | Linux `drivers/hv/hv_kvp.c`, FreeBSD `hv_kvp.c`; not needed by 13g (section 1.8) |
| vPCI (`hv_pci`, Azure's VF path) | no | Linux `pci-hyperv.c`, FreeBSD `vmbus_pcib.c`; simulated host only |
| Gen 2 boot, VHDX | VHDX yes: [MS-VHDX] 8.0; UEFI yes | Hyper-V's firmware behaviour is the host list's |

### 1.2 What the TLFS fixes (x64)

- **Discovery** ("Feature and Interface Discovery"): CPUID.1:ECX[31]; leaf 0x40000000 EAX
  is the maximum leaf (at least 0x40000005), EBX..EDX "Microsoft Hv" (diagnostic only);
  leaf 0x40000001 EAX = 0x31237648 "Hv#1", the value to decide on. 0x40000002 build and
  version; 0x40000003 EAX:EBX the partition privilege mask, EDX feature bits (bit 8 timer
  frequencies, bit 19 direct synthetic timers, bit 4 XMM fast input); 0x40000004
  recommendations (bit 5 relaxed timing, EBX spinlock retries); 0x40000005 limits.
- **Privilege mask** (`HV_PARTITION_PRIVILEGE_MASK`): bit 1 reference counter, 2 SynIC
  registers, 3 synthetic timers, 5 hypercall MSRs, 6 VP index, 9 reference TSC, 11
  frequency MSRs; high half bit 4 PostMessages, bit 5 SignalEvents (that is, bits 36 and
  37 of the mask, EBX bits 4 and 5). Linux also uses bit 15 for TSC invariance control
  (`HV_ACCESS_TSC_INVARIANT`, `include/hyperv/hvgdk_mini.h:289`; MSR 0x40000118 at `:184`),
  which the TLFS page lists as reserved: a lead.
- **Hypercalls** ("Hypercall Interface"): write a non-zero guest OS identity to
  `HV_X64_MSR_GUEST_OS_ID` (0x40000000) first, or the enable bit of
  `HV_X64_MSR_HYPERCALL` (0x40000001: bits 63:12 GPFN, bit 1 locked, bit 0 enable) stays
  zero. The page is an overlay, readable and executable, writes #GP; the guest calls its
  start with a valid stack. Input value in RCX (call code 15:0, fast 16, variable header
  26:17, rep count 43:32, rep start 59:48), input GPA in RDX, output GPA in R8, result in
  RAX (status 15:0, reps completed 43:32). Input and output 8-byte aligned, not crossing
  a page; rep calls may return early with a partial count and are re-issued. Open-source
  identity encoding: bit 63 = 1, OS type 62:56 (allocated by Microsoft: Linux 1, FreeBSD
  2, Xen 3, Illumos 4), version 47:16, build 15:0. vtr has no allocated OS type: the
  decision record picks a value (0 is the obvious one) or files the request the page
  describes.
- **Reference time** ("Timers"): `HV_X64_MSR_TIME_REF_COUNT` 0x40000020 (100 ns, partition
  wide, read-only, writes #GP); the reference TSC page through `HV_X64_MSR_REFERENCE_TSC`
  0x40000021 (bits 63:12 GPA page, bit 0 enable), layout `TscSequence` (u32),
  `TscScale` (u64), `TscOffset` (i64); time = ((tsc * scale) >> 64) + offset, a 128-bit
  product; sequence 0 means "use the MSR instead", and a sequence change during the read
  means retry. Not wall-clock time (stops across save and restore).
- **Synthetic timers**: four per VP, `STIMERn_CONFIG`/`COUNT` at 0x400000B0 + 2n / + 2n+1;
  config bits: 0 enable, 1 periodic, 2 lazy, 3 auto-enable, 11:4 APIC vector (direct
  mode), 12 direct mode, 19:16 SINT (zero disables a non-direct timer). Count in 100 ns
  of the reference counter: absolute for one-shot, the period for periodic; writing 0
  disables; a one-shot in the past expires at once; never early, possibly late; disable
  before changing any property. Expiry is a message to the SINT (non-direct) or an
  interrupt at the vector (direct).
- **SynIC** MSRs (from `include/hyperv/hvgdk_mini.h:83-89`, to be confirmed in the TLFS
  SynIC page): `SCONTROL` 0x40000080, `SIEFP` 0x40000082 (event flags page), `SIMP`
  0x40000083 (message page), `EOM` 0x40000084, `SINT0..15` 0x40000090..9F; 16 SINTs
  (`:599`). `HvCallPostMessage` 0x005c, `HvCallSignalEvent` 0x005d (`:464-465`).
- **VP index** `HV_X64_MSR_VP_INDEX` 0x40000002 (`hvgdk_mini.h:68`); frequency MSRs
  `HV_X64_MSR_TSC_FREQUENCY` 0x40000022 and `APIC_FREQUENCY` 0x40000023 (`:73-74`).
- **Arm64** differs in mechanism only: discovery by SMCCC `0xC600FF0` returning a GUID,
  hypercalls by `HVC #0` with function id 0x46000001, registers through
  `HvCallGet/SetVpRegisters`, synthetic timers optional (the generic timer is preferred).
  So the hypercall entry and register access are the arch seam; the rest of a hal/hyperv
  is shared. Azure Cobalt 100 identifies as MIDR 0x410FD490 (Neoverse N2), Cobalt 200 as
  0x410FD841 (the TLFS PMU table).

### 1.3 What a model must reproduce

The enlightenments need no model: QEMU/KVM implements them, and each test runs with and
without the property. A unit-level fake is still useful for the arithmetic (the 128-bit
TSC-page product, sequence 0 and change, timer count encoding), on the host, as
`tsc_math_test.cpp` does for pvclock.

### 1.4 What QEMU 11.1.4 provides (confirmed by running it)

- **CPU properties** (`target/i386/cpu.c:10729-10809`): `hv-relaxed`, `hv-vapic`,
  `hv-time`, `hv-crash`, `hv-reset`, `hv-vpindex`, `hv-runtime`, `hv-synic`, `hv-stimer`,
  `hv-frequencies`, `hv-reenlightenment`, `hv-tlbflush` (and `-ext`, `-direct`),
  `hv-evmcs`, `hv-ipi`, `hv-stimer-direct`, `hv-avic` (alias `hv-apicv`),
  `hv-emsr-bitmap`, `hv-xmm-input`, `hv-no-nonarch-coresharing`, `hv-syndbg`,
  `hv-spinlocks`, `hv-passthrough`, `hv-enforce-cpuid`, `hv-vendor-id` and the
  `hv-version-id-*` fields. `-cpu host,help` printed nothing for them under this binary;
  the list is from the source.
- **Dependencies are enforced.** `-cpu host,hv-synic` alone: "Hyper-V synthetic interrupt
  controller (hv-synic) requires Hyper-V VP_INDEX MSR (hv-vpindex)", exit 1. `hv-stimer`
  requires `hv-vpindex`, `hv-synic`, `hv-time`; `hv-stimer-direct` also `hv-stimer`
  (`hyperv.rst:97-181`). So the "without the property" tests drop a leaf property
  (`hv-stimer`, `hv-frequencies`) or the whole set, not a dependency.
- `-accel kvm -cpu host,hv-relaxed,hv-vapic,hv-vpindex,hv-time,hv-synic,hv-stimer,
  hv-stimer-direct,hv-frequencies,hv-runtime,hv-reset,hv-crash -device vmbus-bridge
  -device hv-balloon` starts (killed by the timeout, exit 124). Without `hv-stimer`,
  `hv-vapic`, `hv-runtime`, `vmbus-bridge` warns that "Some Windows versions might not
  boot" and still starts.
- **`vmbus-bridge`** (bus System, one option `irq`, default 7; the docs use `irq=15`):
  adds an ACPI device `_HID "VMBus"` with that IRQ in its `_CRS`
  (`hw/i386/acpi-build.c:443-472`). The guest finds VMBus through ACPI (vtr's `acpi`
  reads tables, not AML: a lead to check whether `acpi` can find a DSDT device, or
  whether the composition just assumes VMBus under `hv-*`). Messages arrive on SINT 2
  (`VMBUS_SINT`, `include/hw/hyperv/vmbus-proto.h:24`); message connection id 1;
  channel event connections from 16 (`hw/hyperv/vmbus.c:198`). Versions WS2008 (0.13),
  Win7 (1.1), Win8 (2.4), Win8.1 (3.0), Win10 (4.0); below Win8 it uses the interrupt
  page (`vmbus.c:1677-1680`). Its reset on `INITIATE_CONTACT` is meant for a firmware that
  leaves VMBus open: a vtr image started by OVMF meets a clean bus, but the driver must
  tolerate a re-initiate.
- **`hv-balloon`** (bus vmbus; `addr`, `instanceid`, `memdev`, `status-report`): the one
  real channel. Its protocol is Hyper-V Dynamic Memory (`include/hw/hyperv/dynmem-proto.h`,
  GPL; Linux `drivers/hv/hv_balloon.c`). A VMBus test needs to open the channel, set up
  the ring GPADLs and complete the Dynamic Memory version handshake; it need not
  implement ballooning.
- **`hv-syndbg`** (`host_ip`, `host_port` 50000, `use_hcalls`): the Windows kernel
  debugger transport; requires `vmbus-bridge` and most enlightenments. Not useful to vtr
  (its out-of-band channel is 13g's virtio-console item).
- **`hyperv-testdev`** (ISA, port 0x3000, `hw/hyperv/hyperv_testdev.c:54-62,303`): lets the
  guest create SINT routes, message connections and event connections, so that
  `HvCallPostMessage` and `HvCallSignalEvent` loop back into the guest's own message and
  event-flag pages. This tests SynIC and the two hypercalls with no VMBus at all
  (kvm-unit-tests use it). Not in 13g's text; recommended for the enlightenments item.
- QEMU has no NetVSC, StorVSC, KVP, heartbeat, shutdown or vPCI device.

### 1.5 VMBus: what the guest reproduces and what the simulated host checks

From the Linux document and headers (a lead until the worker reads the FreeBSD and
OpenVMM equivalents): initiate contact (version, target VP, monitor pages; SINT and
connection id 4 from 5.0), version response, request offers, offers (class GUID,
instance GUID, child relid, connection id, monitor id), all-offers-delivered; GPADL header
and body (page lists) then created; open channel (ring GPADL, the offset of the in ring,
target VP) and its result; close; rescind (at any time); unload. A ring buffer is a 4 KiB
header page (write index, read index, interrupt mask, pending-send size, feature bits;
`vmbus-proto.h:186-193`) then the data, 8-byte-aligned packets with a descriptor (type,
offset, length, flags, transaction id) and a trailing 64-bit index. Signal the host only
on an empty-to-non-empty transition of the out ring (the host throttles chatty guests).
Hyper-V caps the memory shared through GPADLs (about 1280 MB on Windows Server 2019 and
later).

The hardening rule is a requirement: copy each in-ring packet to private memory, then
validate lengths, offsets, transaction ids and the relid against the guest's own state.
The fuzz target feeds the channel-message parser and the ring reader.

### 1.6 NetVSC with RNDIS

NVSP (FreeBSD `if_hnreg.h`): versions 1, 2 (0x30002), 4 (0x40000), 5, 6, 6.1; NDIS
6.1, 6.20, 6.30; messages INIT 1 / INIT_RESP 2, NDIS_INIT 100, RXBUF_CONN 101-103,
CHIM_CONN 104-106 (the send buffer), RNDIS 107 / RNDIS_ACK 108, NDIS_CONF 125, VF
association 128, SET_DATAPATH 129 (0 synthetic, 1 VF), subchannel request 133, send
indirection table 134. Inside: RNDIS initialize, query and set (permanent MAC, maximum
frame size, packet filter, media connect status), packet messages with per-packet info
(checksum, VLAN, hash), status indications (link). A model reproduces: the handshake, a
receive buffer GPADL the host writes frames into with completions the guest must return
(ordering: a frame's slot is reused only after its completion), the send path through
send-buffer sections or page lists, link up and down, and the VF messages for MANA's
switch (section 3).

### 1.7 StorVSC

A vstor packet carries an operation (begin init, query protocol version, query
properties, end init, execute SRB, ...) and, for I/O, an SRB with a 16-byte CDB, sense
data and a data page list. Protocol versions (a lead, from Linux `storvsc_drv.c`): 2.0
(Win6), 4.2 (Win7), 5.1 (Win8), 6.0 (Win8.1), 6.2 (Win10); the SRB grows at Win8. A model
answers INQUIRY, READ CAPACITY (16), READ and WRITE (10, 16), SYNCHRONIZE CACHE,
REPORT LUNS, and sense for errors (medium error, unit attention after reset), with
out-of-order completions by transaction id.

### 1.8 KVP and the other integration components

Not needed for 13g's exit criteria or for Azure provisioning (which uses the WireServer,
section 3). KVP, heartbeat, shutdown and time sync are VMBus "util" channels with a
framework header (Linux `drivers/hv/hv_util.c`, FreeBSD `sys/dev/hyperv/utilities`). A
VMBus driver must at least not fail when they are offered: it ignores offers it has no
driver for.

### 1.9 The simulated VMBus host

Shape (a proposal for the decision record), as a test fixture beside a new hal/hyperv,
the way `hal/xhci/tests/fixture.hpp` and the Pi register models stand in for hardware:

- A **hypervisor port** concept the driver calls (`post_message`, `signal_event`, the
  SIMP and SIEFP pages, the VMBus interrupt). The real one issues hypercalls; the
  simulated one hands them to the host object synchronously and delivers its replies into
  the same message page slot and event flags, then raises the interrupt the executor
  sees. The driver code is the same in both.
- A **host bus**: version negotiation with a configurable list (4.0 only, like QEMU; 5.3
  and 6.0, like Azure, with connection id 4), offers per class GUID, GPADL table (guest
  physical to host view: identity in ctest), open and close, rescind, unload.
- **Host ring ends** that implement the same layout from the other side, honouring the
  interrupt mask and pending-send size, so that flow control is exercised.
- **VSPs:** NetVSP (NVSP and RNDIS, wired to vtr's simulated link so the packet-device
  contract suite and the twin run over it, with its link faults) and StorVSP (an
  in-memory disk behind the SCSI subset above, so the block contract suite runs).
- **Faults, by seed:** refused versions, delayed and reordered completions, a full ring,
  rescind mid-I/O, a VF offered then withdrawn, malformed packets (the fuzz targets reuse
  the same parsers), host death (no reply: every wait has a bound).
- Scale (an estimate): host bus M, NetVSP M-L, StorVSP M.

### 1.10 Generation 2 boot and VHDX

- A Generation 2 VM is UEFI firmware with no legacy devices (no PCI legacy bridge, no
  i8042; the Accelerated Networking page notes "Generation 2 VMs don't have the legacy PCI
  devices"); the boot disk is on the synthetic SCSI controller, which the firmware drives,
  so the existing UEFI image needs no StorVSC to boot, only to use the disk afterwards.
  It boots `\EFI\BOOT\BOOTX64.EFI` from an ESP; whether Hyper-V's firmware accepts
  `mkesp.sh`'s bare FAT image with no GPT is a host item, so the writer should put a GPT
  with an ESP partition around it (also what AWS and Azure expect of a disk).
- [MS-VHDX] 8.0 (2024-04-23): file identifier, two headers, region table, log, BAT,
  metadata region (file parameters, virtual disk size, logical and physical sector size,
  page 83 data), CRC-32C on headers and region tables; fixed and dynamic. QEMU writes and
  checks it (`qemu-img create -f vhdx -o subformat=fixed|dynamic,block_size,log_size`; a
  fixed VHDX from raw passes `qemu-img check`).
- The test for a vtr VHDX writer: `qemu-img check -f vhdx` (exit 0), `qemu-img compare -f
  raw -F vhdx` against the raw image, `qemu-img info` sizes, then boot QEMU from it with
  `-drive format=vhdx`. A writer of fixed VHDX is small (S, an estimate); dynamic only if
  a host refuses fixed.
- **Fixed VHD** (for Azure): the raw data then a 512-byte footer ("conectix" cookie,
  checked first-hand at the end of `qemu-img`'s output), virtual size a whole number of
  MiB. See finding 6 for how to check it.

### 1.11 To verify on the Hyper-V host (draft, phase 15)

1. CPUID.1:ECX x2APIC and TSC-deadline bits, and 0x80000007 invariant TSC, on a Gen 2 VM
   (finding 2).
2. Leaf 0x40000003: privilege bits 1, 2, 3, 5, 6, 9, 11, 36, 37 and EDX bit 19.
3. The reference TSC page sequence is never 0 on that host, and `TSC_FREQUENCY` agrees
   with the TSC page's scale.
4. The VMBus versions the host accepts (5.x expected) and connection id 4.
5. NetVSC: the NVSP and NDIS versions offered, the receive and send buffer sizes the host
   grants, the RNDIS OIDs answered, the MTU.
6. StorVSC: protocol version, SRB size, maximum transfer, the SCSI commands the boot disk
   answers.
7. The firmware boots a bare FAT image and a GPT image, with Secure Boot off; with it on,
   the image fails as expected (finding 9).
8. The guest OS identity value is accepted.

### 1.12 Risks

- A host that withholds x2APIC or TSC-deadline makes synthetic timers mandatory, and
  `setup_local_apic` must learn a second timer source (finding 2). High impact; check early on
  Azure, where an instance is cheaper to get than the owner's Windows machine.
- The simulated host and the driver are written from the same reading of the same
  references: the host list and QEMU's independent VMBus are the only cross-checks.
  Mitigation: make the QEMU VMBus test cover every message QEMU implements.
- Licensing: all VMBus-family references are GPL or BSD/MIT source; the from-scratch rule
  holds only if the record names what was read and the code is written from notes.
- KVM-only tests: VMBus tests are skipped where `/dev/kvm` is absent; a skip must be
  reported as one, not as a pass.

### 1.13 Order (Hyper-V)

1. Decision record (sources, the shape: hal/hyperv with the arch seam, the hypervisor port
   concept, the simulated host).
2. Enlightenments: discovery and the CPUID fix of finding 1 (S) → hypercall page and guest
   identity (S) → reference TSC page as a `time::clock` (S) → SynIC with `hyperv-testdev`
   (M) → synthetic timers as a timer source (M).
3. VMBus core against QEMU (`hv-balloon` channel) and the simulated host (L), its fuzz
   target.
4. NetVSC (L) and StorVSC (M), in parallel once VMBus is merged.
5. The VHDX writer (S, any time; no dependency) → Gen 2 composition and twin (M).

## 2. AWS

### 2.1 Sources, by authority

1. AWS documentation: the EC2 User Guide (IMDS, boot modes, NVMe), VM Import/Export.
   Public, normative for the service, silent on device registers.
2. ENA: no public device specification. The kernel's ENA document describes the
   architecture; the register and command layouts are in Amazon's own BSD-3-Clause
   headers (`ena_admin_defs.h`, `ena_eth_io_defs.h`, `ena_regs_defs.h`, shipped in DPDK
   and FreeBSD) and the dual-licensed `ena_com` layer. These are Amazon's statement of the
   interface, the best reference after a specification.
3. Linux and FreeBSD ENA drivers (behaviour: resets, timeouts, LLQ negotiation).

### 2.2 ENA: what the model reproduces

From the kernel document (verified) and the BSD headers (opcodes and enums verified on
DPDK's `ena_admin_defs.h`; the register offsets and descriptor layouts are leads until
read in `ena_regs_defs.h` and `ena_eth_io_defs.h`):

- **Management:** a few BAR0 registers used at initialization only (version, capabilities,
  admin queue and completion queue bases and capabilities, the AENQ base, doorbells,
  device control and status for reset); the admin queue (AQ) and its completion queue
  (ACQ) with a phase bit; the asynchronous event queue (AENQ: link change, fatal error,
  notification, keep-alive every second). ACQ and AENQ share one MSI-X vector.
- **Admin commands:** create and destroy SQ (1, 2) and CQ (3, 4), get and set feature
  (8, 9), get statistics (11). Features: device attributes 1, maximum queues 2 (extended
  7), hardware hints 3, LLQ 4, RSS 10/12/18, stateless offload 11, MTU 14, interrupt
  moderation 20, AENQ config 26, link config 27, host attributes 28.
- **Register reads through DMA** (the "readless" mode in `ena_com`, a lead): on some
  devices a register read is a request the device answers by writing to host memory. The
  model offers both modes.
- **I/O:** SQ and CQ pairs in contiguous memory; Tx descriptors with a request id and
  meta descriptors for offloads; Tx completions return the request id; Rx completions
  carry request id, length and first/last flags. One MSI-X vector per queue pair,
  auto-mask: the driver unmasks after polling.
- **LLQ:** Tx only; descriptors and the first 96 bytes of the packet written to device
  memory in BAR2 mapped write-combining; header location inline or a header ring; entry
  size 128, 192 or 256 bytes; one or several descriptors per entry; "large LLQ" 224
  header bytes with a 512-entry ring. Negotiated at init with fallback to host-memory
  queues. The model checks that each entry is written whole before the doorbell and
  that the header fits the negotiated size. Write-combining ordering is a host item: the
  model can only check that the driver issues the barrier decision 0095 prescribes.
- **Reset:** keep-alive loss, admin timeout or a fatal AENQ event leads to a device reset
  and full re-initialization; the model injects each.

### 2.3 Images, VM Import and AMIs

- `import-image` (VM Import) supports OVA, stream-optimized VMDK, VHD/VHDX and raw, but
  only listed operating systems and no ARM64. `import-snapshot` accepts VHD/VHDX, VMDK
  and raw from S3 without an OS list; `register-image` from the snapshot with
  `--boot-mode uefi`, `--ena-support` and `--architecture x86_64|arm64` makes the AMI (the
  register-image flags are a lead from the CLI reference, not read here). Intel and AMD
  types default to legacy BIOS; Graviton types are UEFI only; `uefi-preferred` exists.
  UEFI Secure Boot needs UEFI variables supplied at registration, so it is off for a vtr
  AMI by default (a lead).
- 13g's item: raw with a GPT and an ESP, a whole number of GiB (EBS volumes are sized in
  GiB: a lead). Checked by `qemu-img info -f raw`, the GPT's CRCs, and booting on QEMU
  with OVMF and AAVMF.

### 2.4 IMDSv2

Verified: `PUT http://169.254.169.254/latest/api/token` with
`X-aws-ec2-metadata-token-ttl-seconds` (1 to 21600); the token in
`X-aws-ec2-metadata-token` on each `GET`; 401 without a valid token when tokens are
required; a `PUT` with `X-Forwarded-For` is refused; the response to the `PUT` leaves with
IP hop limit 1 by default; IPv6 endpoint `[fd00:ec2::254]` on Nitro in IPv6 subnets.
Responses are plain text, one item per line (`meta-data/`,
`network/interfaces/macs/<mac>/subnet-id`). Network configuration: the primary address
comes from DHCP; IMDS adds the per-MAC data (`local-ipv4s`, `subnet-ipv4-cidr-block`,
`ipv6s`, device number; the keys beyond `subnet-id` are leads from the categories page).
A model (a simulated metadata server in ctest) reproduces: token issue and expiry,
401, refusal of a `PUT` with `X-Forwarded-For`, throttling (a lead: per-instance limits),
the per-MAC tree for one and two interfaces, malformed and oversized bodies for the fuzz
target.

### 2.5 NVMe on Nitro

EBS volumes and instance store are NVMe controllers on PCIe; `hal/nvme` already passes the
block contract. Leads to check in AWS's "Amazon EBS and NVMe" page: the controller ids
(0x1d0f:0x8061 EBS, 0x1d0f:0xcd01 instance store), the volume id in the serial number and
the device name in Identify Controller's vendor area, and the advice to set very long I/O
timeouts because EBS can pause I/O (Azure's page sets `nvme_core.io_timeout=240` for the
same reason). vtr's admin and I/O polls are counted (`admin_polls`), so the bound must be
a time and long enough.

### 2.6 Graviton and Arm boot (decision 0036's open items)

Graviton boots UEFI with ACPI only (no device tree: a lead), GICv3 with an ITS for MSI-X
(ENA, NVMe). So 13g's GICv3+ITS and ACPI-on-Arm items are prerequisites for any Graviton
instance, and `virt` with `gic-version=3,its=on` and `acpi=on` is the QEMU stand-in.
Entropy: Graviton2 is Neoverse N1 (no FEAT_RNG; a lead), Graviton3 V1 and Graviton4 V2
(FEAT_RNG to be read from `ID_AA64ISAR0_EL1` on the instance). Nitro has no virtio-rng, so
on Graviton2 the only fallback is `EFI_RNG_PROTOCOL` before ExitBootServices, whose
presence in EC2's firmware is unknown: if absent, Graviton2 has no entropy source for
vtr. The console is described by SPCR; if its interface type is the SBSA Generic UART
rather than a full PL011, `hal/arm`'s PL011 must not program `IBRD`, `FBRD` and `LCR_H`
(`hal/arm/include/vtr/arm/pl011.hpp:20-25,124-125` writes them), which the SBSA subset
does not define.

### 2.7 To verify on an instance (draft, phase 14)

1. ENA: device id, the BAR layout, readless mode on or off, the features and LLQ modes
   offered, the hardware hints' timeouts, keep-alive period, the maximum queues and MTU.
2. LLQ: write-combining mapping works with vtr's page attributes; packets arrive intact at
   the largest header size.
3. NVMe: ids, MDTS, queue counts, the longest I/O pause seen.
4. IMDSv2: token TTL behaviour, the throttling threshold, the per-MAC keys, IPv6 endpoint;
   whether 169.254.169.254 answers on-link or only via the gateway.
5. Boot: UEFI on an x86 Nitro type and on Graviton; ACPI tables present (MADT, GTDT, MCFG,
   SPCR, IORT); SPCR's UART type; FEAT_RNG per Graviton generation; `EFI_RNG_PROTOCOL`.

### 2.8 Risks

- No ENA specification: the model restates Amazon's headers, so a misreading appears in
  both; the instance list is the check.
- Graviton2 entropy may have no source at all (section 2.6).
- Instance-type spread: older Xen-based types are out of scope (UEFI and ENA need Nitro).

### 2.9 Order (AWS)

IMDSv2 client and simulated server (S-M; no hardware dependency, the HTTP client exists)
→ raw GPT image writer (S) → ENA admin path and model (M) → ENA I/O path (M) → LLQ (M).
GICv3+ITS and ACPI on Arm come from 13g's first item and gate Graviton only.

## 3. Azure

### 3.1 Sources, by authority

1. Azure documentation (public, normative for the service): IMDS, image preparation,
   no-agent provisioning, accelerated networking.
2. MANA: no public device specification. Microsoft's guest drivers are the reference:
   FreeBSD `sys/dev/mana` (BSD-2-Clause), Linux `drivers/net/ethernet/microsoft/mana`
   (license to be read), DPDK's `mana` driver (needs rdma-core). The MANA overview page
   (not read here).
3. The NetVSC and vPCI references of section 1.

### 3.2 MANA and the NetVSC fallback

- What is public (verified on the Accelerated Networking page): the VF is a second
  interface with the synthetic one's MAC; IP configuration stays on the synthetic one;
  transmit goes through the VF; receive mostly arrives on the VF, but SYN, broadcast and
  multicast arrive on the synthetic interface; during host servicing every VF is removed,
  traffic continues on the synthetic path, typically for about 30 seconds, sometimes
  minutes, several times a year; at boot the datapath switches to and from the VF two or
  three times; a stop and start may move the VM to a host with a different NIC (MANA or
  ConnectX); on MANA hosts the synthetic path keeps "near-line-rate performance".
- MANA's interface (FreeBSD `gdma.h`, verified names only): a GDMA layer with SQ, RQ, CQ
  and EQ queues, a doorbell page per queue type (`cq`: id, tail, arm; `rq`: id, WQE count,
  tail; `sq`; `eq`), a hardware channel (HWC) carrying request and response messages
  (verify driver version, query maximum resources, list and register devices, create
  queue, DMA regions, protection domains, memory regions). The MANA Ethernet layer sits on
  top. The model reproduces the HWC handshake, queue creation, one Tx and one Rx queue,
  CQ and EQ owner bits, and the removal of the device at any point.
- **The path to the VF** is vPCI over VMBus (finding 4): a vPCI channel offer, the PCI bus
  protocol messages, config space and BAR access through the vPCI channel, and MSI
  routing through it. A model of that is a fourth VSP in the simulated host (M-L, an
  estimate).
- **The switch** (13g: "the switch between the two is tested"): the twin runs NetVSC with
  MANA attached, withdraws the VF (rescind of the vPCI channel, the VF association
  message cleared), keeps traffic flowing on NetVSC with no loss beyond what TCP recovers,
  re-offers the VF and switches back with `SET_DATAPATH`. Contract: no frame is sent on a
  withdrawn VF; frames received on either path reach the stack once.

### 3.3 Images

Verified: Azure takes fixed VHD only (not VHDX), Gen 1 or Gen 2, virtual size a whole
number of MiB, at most 1,023 GB on that page; Microsoft's own procedure is `qemu-img
convert -f raw -o subformat=fixed,force_size -O vpc`. Checked as in finding 6. The
security type (Standard versus Trusted Launch with Secure Boot) is chosen at VM creation
(finding 9).

### 3.4 IMDS and the WireServer

- IMDS (verified): `http://169.254.169.254/metadata/...?api-version=...` (the examples use
  2025-04-07), header `Metadata: true` required, `X-Forwarded-For` refused, never through
  a proxy; 5 requests per second per VM, 429 beyond; 400 for a missing header or a leaf
  without `format=text`; 404, 405; 410 "retry after some time for a max of 70 seconds";
  500 retry. Network: `interface[].ipv4.ipAddress[].privateIpAddress`, `publicIpAddress`,
  `ipv4.subnet[].address` and `prefix`, `ipv6...`, `macAddress` as twelve uppercase hex
  digits without separators. The routing table Microsoft shows sends 169.254.169.254 and
  168.63.129.16 through the gateway (host routes), not on-link: vtr's stack must route
  them via the gateway (option 121 may carry them: to verify).
- A leaf can be read with `format=text`, so the client can avoid a general JSON parser by
  walking leaves (more requests: mind the 5 per second); the alternative is a bounded
  JSON reader, fuzzed. A decision for the item's worker.
- **WireServer report-ready** (finding 3): `GET /machine?comp=goalstate` with
  `x-ms-version: 2012-11-30`; read `Incarnation`, `Container/ContainerId`,
  `Container/RoleInstanceList/RoleInstance/InstanceId` from the XML; `POST
  /machine?comp=health` with `Content-Type: text/xml;charset=utf-8`, an `x-ms-agent-name`,
  and the `<Health>` document with `State` `Ready`. Microsoft's sample retries five times
  five seconds apart. Generalized images without an agent need DHCP. The parser is a
  bounded extractor of three elements, fuzzed; the simulated WireServer joins the IMDS
  model.

### 3.5 Cobalt (Arm) hosts

Azure Arm VMs are Hyper-V Arm64 guests on Cobalt 100 (Neoverse N2) and Cobalt 200: the
Arm64 TLFS paths (SMCCC discovery, `HVC #0`, synthetic registers), the generic timer
rather than synthetic timers, and VMBus as on x64. 13g keeps Arm64 Hyper-V a known limit;
the arch seam of section 1.2 keeps it a small addition later.

### 3.6 To verify on an instance (draft, phase 14)

1. Report-ready accepted; what happens when it is late (the reboot deadline is not
   documented).
2. VMBus and NVSP versions; the VF arrival order at boot; the vPCI protocol version; MANA
   versus ConnectX on the chosen size.
3. A servicing event, or `az network nic update --accelerated-network false` on a stopped
   VM, which Microsoft gives as the way to simulate one.
4. IMDS: the api-versions accepted, the 410 behaviour at boot, routes from DHCP.
5. The fixed VHD accepted at the sizes the writer produces; Standard security type boots
   the unsigned image.
6. On a Gen 2 x64 size: the items of section 1.11.

### 3.7 Risks and order (Azure)

Risks: the vPCI layer is undocumented and on MANA's critical path; MANA hosts and ConnectX
hosts both exist, and only MANA is in plan; report-ready is outside 13g's items. Order:
NetVSC (section 1) → IMDS client and the WireServer report-ready with their simulated
servers (S-M) → fixed VHD writer (S) → vPCI over the simulated host (M-L) → MANA model and
driver (L) → the switch tests (M).

## 4. io_uring NIC features

### 4.1 Kernel versions

| Feature | Since | Source |
|---|---|---|
| `IORING_REGISTER_BUFFERS` (`READ_FIXED`, `WRITE_FIXED`) | 5.1 | liburing man page |
| `IORING_REGISTER_BUFFERS2`, `_UPDATE` | 5.13 | liburing man page |
| `IORING_REGISTER_PROBE` | 5.6 | liburing man page |
| `IORING_REGISTER_PBUF_RING` | 5.19 | liburing man page |
| `IORING_RECVSEND_POLL_FIRST`, `IORING_CQE_F_SOCK_NONEMPTY` | 5.19 (a lead) | UAPI (present in 6.8 and 7.0) |
| `IORING_OP_SEND_ZC`, `IORING_RECVSEND_FIXED_BUF` with it | 6.0 | `net.hpp:69` (vtr's comment); UAPI |
| `IORING_OP_SENDMSG_ZC` | 6.1 (a lead) | UAPI |
| `IORING_SEND_ZC_REPORT_USAGE` (copied-or-not in the notification) | 6.2 (a lead) | UAPI |
| `IORING_REGISTER_NAPI` / `UNREGISTER_NAPI` | 6.9 | liburing man page; absent from the 6.8 header |
| NAPI static tracking (`IO_URING_NAPI_STATIC_ADD_ID`) | after 6.9 (a lead: 6.13) | UAPI 7.0 `io_uring.h:912-945` |
| Receive zero-copy (`IORING_REGISTER_ZCRX_IFQ`, `IORING_OP_RECV_ZC`) | 6.15 | liburing man page; needs NIC header split, out of 13g's scope |

`struct io_uring_napi` (7.0): `busy_poll_to` (µs), `prefer_busy_poll`, `opcode`
(register, static add, static delete), `op_param` (tracking strategy or NAPI id); the
register call returns the previous settings in the same struct.

### 4.2 What can be checked here, and what only on a NIC

| Feature | Correctness here (loopback, veth) | Only on a real NIC |
|---|---|---|
| Registered buffers | registration, index bounds, `READ_FIXED`/`WRITE_FIXED` on `block_file`, fixed-buffer sends, unregistration with I/O in flight refused or drained; memlock accounting (here `ulimit -l` is 4092188 KiB) | the saving per I/O |
| Zero-copy sends | the lease is held until the `IORING_CQE_F_NOTIF` completion, not the first; a short send; cancellation; with `REPORT_USAGE`, loopback and veth report the data copied (a lead: the kernel copies zero-copy pages delivered to a local socket), which a test can assert | that the copy disappears, and where it pays |
| Receive hints | `SOCK_NONEMPTY` set when a receive leaves data queued (two sends, a small receive), clear when drained; `POLL_FIRST` on an empty socket waits rather than failing | the latency saved |
| NAPI busy polling | register and unregister, the old settings returned, `EINVAL` on a bad opcode, absent before 6.9 (probe and fall back); static add of a NAPI id read with `SO_INCOMING_NAPI_ID` | the latency and CPU trade, which is all of the value |

Loopback has no NAPI instance of its own, so a NAPI id there is 0; veth uses NAPI when GRO
or XDP is on (a lead: whether a veth-received socket reports a non-zero
`SO_INCOMING_NAPI_ID` is a ten-line probe in the netns lab, `tools/netns/`, before relying
on it). Busy polling on veth can be shown to run, not to help.

### 4.3 Risks and order

Risks: constants missing from the build host's header (finding 8); a kernel without NAPI
on older CI hosts (6.8 here in `/usr/include`, 7.0 running): every feature probes and
falls back, and its tests skip loudly. Order: receive hints (S) → registered buffers (M;
overlaps phase 11b's buffer-ring work, coordinate) → zero-copy completion tests (S, the
code exists) → NAPI registration (S).

## 5. What changes 13g's and 14's items (for the owner; not edited here)

- 13g, enlightenments: add the KVM-leaf fix (finding 1), the frequency MSR, and the case
  where synthetic timers replace TSC-deadline (finding 2); use `hyperv-testdev` for SynIC
  tests.
- 13g, VMBus: QEMU covers 4.0 only and needs KVM; the simulated host must cover 5.x and
  6.0 (finding 5).
- 13g, MANA: add the vPCI-over-VMBus driver and its simulated VSP as a prerequisite
  (finding 4); decide whether ConnectX VFs are out of scope (they fall back to NetVSC).
- 13g, metadata: add the Azure WireServer report-ready client and its XML extractor,
  fuzzed (finding 3); the Azure client may read leaves with `format=text` instead of
  parsing JSON.
- 13g, images: GPT around the ESP; the VHD check is `info -f vpc` plus `compare`, not
  `qemu-img check` (finding 6).
- 13g, `uring`: own constants and run-time probes (finding 8).
- 14, AWS: `import-snapshot` then `register-image --boot-mode uefi` (finding 7); Graviton
  needs 13g's GICv3+ITS and ACPI items and may lack entropy on Graviton2.
- 14 and 15: Secure Boot off or the Standard security type in the procedure (finding 9).

## 6. Recommended order across the two sections

Two lanes, at most two build-heavy workers:
1. **Hyper-V:** record → enlightenments (with finding 1) → VMBus → NetVSC and StorVSC →
   Gen 2 composition and twin. Then vPCI → MANA → the switch.
2. **Clouds and tooling (no Hyper-V dependency):** image writers (GPT raw, fixed VHDX,
   fixed VHD; S each) → IMDSv2 → Azure IMDS and WireServer → `uring` features → ENA
   (admin, I/O, LLQ).
GICv3+ITS and ACPI on Arm (13g's first item) run beside both and gate Graviton.
