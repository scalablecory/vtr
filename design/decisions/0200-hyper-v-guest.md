# 0200: The Hyper-V guest: one component, x86-64 first, and where each protocol comes from

- Status: auto-accepted (the enlightenments and VMBus implemented before the owner could
  accept it, 2026-12-22; VMBus's devices are still to be built)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/hyperv/`, `hal/x86_64/`, `platforms/x86_64-uefi/`

## Context

Phase 13g brings vtr up on Hyper-V: the hypervisor's own interface (the "enlightenments":
hypercalls, reference time, SynIC, synthetic timers), then VMBus, the network and storage
devices on it, a Generation 2 image and a composition. Most of it can be built here. QEMU
with KVM implements the enlightenments and a VMBus with one device; the network and
storage hosts are simulated. The real host comes last, on the owner's Windows machine.

Three things need settling first: where the code lives and what it may cost an image that
never runs on Hyper-V; what a guest does when the CPU features the x86-64 boot requires
are missing there; and what each protocol is written from, since only some are specified.
The groundwork is [the research note](../../research/vm-and-cloud-13g.md), section 1.

## Alternatives

- **Enlightenments inside `hal/x86_64`, chosen at run time.** One image would run
  everywhere. Every x86-64 image would then carry the hypercall page, SynIC and a second
  timer source, which strict pay-for-use forbids.
- **A component per layer from the start** (hal/hyperv/synic, .../vmbus, .../netvsc).
  More gates and CMake for parts that only ever ship together. Headers already keep an
  unselected part out of an image.
- **Refusing to boot without the x2APIC and the TSC-deadline timer, as today.** The
  specification promises a Hyper-V guest neither. An image that panics before its first
  line of application code on the platform it was built for is not usable.
- **The local APIC's own count-down timer as the fallback.** It works on any hypervisor,
  but its frequency must be measured or read from a Hyper-V register, and a composition
  for Hyper-V needs the synthetic timers' absolute 100 ns deadlines anyway.
- **Protocols from the Linux drivers alone.** They are GPL, and a single reading of a
  single source has nothing to check it against.

## Decision

- **1. One component, `hal/hyperv`.** It holds the enlightenments now and VMBus, NetVSC
  and StorVSC later, each in headers and objects of its own, so an image links only what
  it names. It depends on `hal/x86_64` and on portable libraries, never the other way
  round: `hal/x86_64` does not know Hyper-V's timers or SynIC.
- **2. x86-64 first.** Arm64 Hyper-V is a known limit until there is a host to run on. It
  differs in three places: discovery (an SMCCC call in place of CPUID), the hypercall
  instruction, and register access (hypercalls in place of MSRs). So everything above
  those takes its register access as a template parameter (`partition_access`), which is
  also how host tests drive it with a scripted hypervisor.
- **3. Compatibility is decided by the interface signature,** CPUID leaf 0x40000001's
  "Hv#1", never by the vendor string, as the specification asks. What is used is decided
  by the partition's privilege mask (leaf 0x40000003). Each part refuses to start without
  its privilege and names what is missing: a register the partition may not access raises
  #GP, which says nothing useful.
- **4. A hypervisor's leaves are searched for, not assumed at 0x40000000.** Hypervisors
  that present several interfaces place each at a multiple of 0x100 from there. This is
  a defect fix in `hal/x86_64` for every image, so its bytes are paid by every image; so
  is reading the TSC frequency from Hyper-V's register when KVM's clock is absent.
- **5. The synthetic timers are the timer source of a Hyper-V image,** always, not only
  when the CPU's timer is missing: one path to test, and one time base. Deadlines and the
  clock are both the partition's reference time. A timer asserts its interrupt directly
  where the hypervisor offers that mode, and otherwise posts a SynIC message. An expiry
  earlier than the next deadline stays armed, as writing the count leaves the guest: count
  and deadline are times of one clock, so one that jumps when a partition is restored moves
  neither against the other.
- **6. An image that has them boots without the x2APIC and the TSC-deadline timer.**
  `hal/x86_64` asks a weak function, `vtr_local_apic_fallback`, what to do when either is
  missing; its default panics as before. `hal/hyperv` defines it beside its `idle_source`,
  checks that the synthetic timers exist, and lets the boot go on, through the
  memory-mapped local APIC if there is no x2APIC. An image that does not select Hyper-V
  gets no code, object or recurring work from this.
- **7. The guest OS identity** is the specification's open-source form with OS type 0 and
  vtr's version. Microsoft allocates the types and vtr has none; the hypervisor requires
  only a value other than zero. Asking for an allocation is the owner's to decide.
- **8. What the host writes is untrusted.** A message is copied out of the shared page
  before any field is checked, and its length is bounded by the slot, not by its header.
  Every parser of host input gets a fuzz target with its first commit.
- **9. The simulated host** (for VMBus and its devices) is a test fixture behind the same
  seam as item 2: the driver posts messages and signals events through a `hypercall_port`
  that is either the hypervisor or a host object in the test. QEMU's VMBus is the
  independent check, for every message it implements.
- **10. No source is copied.** Other projects' code is read for facts (numbers, layouts,
  orders of operations), written down as notes, and the code is written from the notes and
  the specification. The table below names what is read for what. A later batch that reads
  more adds it there.

### Which protocols are specified

| Protocol | Public specification | How the rest is established |
|---|---|---|
| Discovery, hypercalls, reference time, SynIC, synthetic timers | Yes: the TLFS | Run on QEMU/KVM, an independent implementation |
| VMBus: messages, GPADLs, ring buffers, versions | No | The Linux kernel's VMBus document and QEMU's host side to protocol 4.0, which also runs it; Linux, FreeBSD and OpenVMM for 5.x and later |
| NetVSC: the NVSP messages around RNDIS | No | FreeBSD's and Linux's guest drivers and OpenVMM's host side; simulated host only |
| RNDIS, inside NVSP | Yes: [MS-RNDIS], and the NDIS OIDs on learn.microsoft.com | How NVSP frames it: as the row above |
| StorVSC: the packets around SCSI requests | No (SCSI itself is T10's SPC and SBC) | Linux's and FreeBSD's guest drivers and OpenVMM's host side; simulated host only |
| Generation 2 boot, VHDX | Yes: UEFI, [MS-VHDX] | What Hyper-V's firmware accepts: the real host |

"No" means that neither Microsoft's Open Specifications index nor the TLFS covers it, as
the research note found; a search on 2026-12-22 found only the Linux document.

### Sources read

For the enlightenments, in full or in the sections named, on 2026-12-22:

- Microsoft, Hypervisor Top-Level Functional Specification (TLFS), the web edition's
  source (github.com/MicrosoftDocs/Virtualization-Documentation, `main`): "Feature and
  Interface Discovery", "Hypercall Interface", "Timers", "Inter-Partition Communication",
  "Virtual Interrupt Controller", `HV_PARTITION_PRIVILEGE_MASK`, `HV_MESSAGE`,
  `HV_MESSAGE_TYPE`, `HV_TIMER_MESSAGE_PAYLOAD`, `HV_STATUS`, `HvCallPostMessage`,
  `HvCallSignalEvent`. The code is written from these.
- QEMU 11.1.4 (GPL-2.0-or-later), for how the test environment behaves, not for code:
  docs/system/i386/hyperv.rst, hw/hyperv/hyperv.c, hw/hyperv/hyperv_testdev.c,
  target/i386/kvm/hyperv.c and the CPUID part of target/i386/kvm/kvm.c.
- The memory-mapped local APIC's register offsets are Intel's architecture (SDM volume 3,
  "Advanced Programmable Interrupt Controller"). The manual was not read again for this:
  the offsets were checked against QEMU's model, hw/intc/apic.c.

For VMBus, on 2026-12-22, for facts, from which notes were written and from those the
code:

- QEMU 11.1.4: hw/hyperv/vmbus.c, include/hw/hyperv/vmbus-proto.h, hw/hyperv/hv-balloon.c,
  include/hw/hyperv/dynmem-proto.h, and the VMBus device in hw/i386/acpi-build.c.
- Linux (GPL-2.0), commit c912c0c963de: Documentation/virt/hyperv/vmbus.rst; connection.c,
  channel.c, channel_mgmt.c and ring_buffer.c of drivers/hv; definitions looked up in
  include/linux/hyperv.h.
- FreeBSD (BSD-2-Clause), commit 08cc00767422: sys/dev/hyperv/vmbus/vmbus_reg.h, and parts
  of vmbus_chan.c there.
- OpenVMM (MIT), commit 6432d34cdb15: protocol.rs of vmbus_core, lib.rs of vmbus_ring and
  channels.rs of vmbus_server.
- For what a host does after a rescind, at the same revisions: of Linux, parts of
  drivers/pci/controller/pci-hyperv.c and drivers/net/hyperv/netvsc.c, and the messages of
  commits ccb61f8a99e6, 6f3d791f3006, 7fa32e5ec28b, 5e030d5ce9d9, 17978524a636 and
  34c6801e3310; of FreeBSD, vmbus_xact.c; of OpenVMM, parts of channel.rs of vmbus_channel
  and of vmbus_server's lib.rs.

For NetVSC, on 2026-12-22, at the same revisions. RNDIS is written from its specification;
the rest was read for facts, from which notes were written and from those the code:

- Microsoft, [MS-RNDIS], version 20140501, in full. The NDIS object identifiers and the
  layout of the offload parameters were looked up in the sources below.
- Linux, of drivers/net/hyperv: hyperv_net.h, netvsc.c, rndis_filter.c and netvsc_drv.c;
  include/linux/rndis.h; and the messages of commits 41a6328b2c55, 4f98616b855c,
  19a227903e65, 3946688edbc5 and 9448ccd85336.
- FreeBSD, of sys/dev/hyperv/netvsc: hn_nvs.c, hn_nvs.h, hn_rndis.c, hn_rndis.h,
  if_hnreg.h, if_hnvar.h, ndis.h and parts of if_hn.c; sys/net/rndis.h.
- OpenVMM, of its netvsp: lib.rs, protocol.rs, rndisprot.rs, buffers.rs and rx_bufs.rs.
- mu_msvm, Hyper-V's UEFI firmware (Microsoft, BSD-2-Clause-Patent), commit db3b05ba4095,
  of MsvmPkg/NetvscDxe: parts of NetvscDxe.c, nvspprotocol.h and rndis.h.

For StorVSC, on 2026-12-22, at the same revisions, for facts, from which notes were
written and from those the code. The SCSI commands and sense codes are T10's (SPC, SBC),
whose documents are not public: they are taken from the drivers below.

- mu_msvm, of MsvmPkg/StorvscDxe: VstorageProtocol.h, StorchannelDxe.c, and parts of
  ExtScsiPassThru.c and StorvscDxe.h. It was read first.
- Linux: drivers/scsi/storvsc_drv.c.
- FreeBSD, of sys/dev/hyperv/storvsc: hv_storvsc_drv_freebsd.c and hv_vstorage.h.
- OpenVMM: lib.rs and the protocol of its storvsp, its guide's page on storvsp's channels,
  and lib.rs of its scsidisk.

For the disk image, on 2026-12-22: [MS-VHDX] 8.0 (2024-04-23), and no other
implementation. Decision 0204 has the pages read on Secure Boot.

## Consequences

- A Hyper-V image is its own composition. One image for KVM and Hyper-V both is possible,
  but nothing selects it at run time.
- The x86-64 HAL gains a weak seam at its APIC setup and its interrupt entry. An image
  cannot both define an interrupt hook and take the memory-mapped APIC: both replace the
  entry's route, and the link fails.
- The enlightenments' tests need `/dev/kvm`: QEMU's TCG has none of them.
- The simulated VMBus host and the driver come from one reading of the same sources. Only
  QEMU, for part of VMBus, and the real host can contradict it.
- KVM accepts hypercalls that Hyper-V refuses, so a test on QEMU does not show that one is
  well formed. The models refuse what Hyper-V was seen to refuse.
- Revisit item 5 if a real host's synthetic timers prove worse than its TSC-deadline
  timer, and item 1 if a part is wanted without the rest.

## Evidence

- `target/i386/kvm/kvm.c` of QEMU 11.1.4: with any `hv-*` property on, KVM's leaves start
  at 0x40000100, where `hal/x86_64` did not look.
- The pinned QEMU started on this PC (2026-12-22, KVM nested under Windows' hypervisor, an
  AMD Zen 3 host) with every property the tests need, and with `x2apic` and
  `tsc-deadline` removed.
- The booted tests (`platforms/x86_64-uefi/hyperv.cmake`) pass there in both timer modes,
  with either CPU feature or both hidden, and on four cores.
- The seam's cost to an image without Hyper-V, `hello_web` on kvm-x86_64 against main:
  115 bytes of symbols, of which 103 are the leaf search and the frequency register (item
  4), and none the timers, SynIC or memory-mapped APIC.
- A real host (Windows build 26300, a Ryzen 9 5950X, a Generation 2 VM with one core,
  2026-12-22) runs the hypercall page, the reference TSC page, the SynIC and the timers.
  A probe posted messages from 14 places in two pages: status 4 unless the input was aligned
  to 8 and all its 256 bytes were in one page, whatever the payload's size.
- The same host with four cores (2026-12-23, `hyperv_smp_demo`): all four start, with
  virtual processor indexes 0 to 3, and each has its own SynIC and timer: 20 of 20 sleeps,
  and 20 of 20 interrupts from its neighbour.
