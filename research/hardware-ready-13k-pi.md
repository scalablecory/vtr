# Phase 13k's Raspberry Pi 4B and 5 items: sources, register subsets, QEMU and risks

A brief per Raspberry Pi item of [phase 13k](../plan/phase-13k-hardware-ready.md) (items 1,
8 to 18 and 23), in the shape of [drivers-13f.md](drivers-13f.md), so that each worker
starts with its sources ranked, the register or protocol subset, what its model must
reproduce, what QEMU gives it, and a draft of its "To verify on hardware" list. Each
section is a starting point, not a decision: the worker reads the cited sections itself
before relying on a fact, and its decision record settles what this note leaves open.
Where drivers-13f.md already established a fact (the VideoCore mailbox and its model, the
RP1 endpoint layer, RP1's address map, MSI-X and DMA domain, the raw OTP's register
names), this note cites it and adds only what 13k needs.

- **Observed:** 2026-12-13, at main `71ceaaeb`. QEMU 11.1.4 source
  (`~/.local/src/qemu-11.1.4`) and binary (`~/.local/opt/qemu-11.1.4`). Linux references:
  raspberrypi/linux `rpi-6.12.y` at `02212865b4a1` and torvalds/linux master at
  `0c2bc7e77f8a`. Trusted Firmware-A master at `87cc23006627`. raspberrypi/documentation
  `develop` at `743d086def0d`; raspberrypi/firmware master at `12de368723b8`;
  raspberrypi/rpi-eeprom master at `47a606a66c49`; raspberrypi/tools master at
  `439b6198a9b3`; RPi-Distro/firmware-nonfree `trixie` at `323b1ec66b69`;
  RPi-Distro/bluez-firmware `pios/trixie` at `924fde7d1f06`; librerpi/lk-overlay master
  at `50c95c1c6e34`.
- **Sources:** per item, ranked, at the head of each section, with sections, tables,
  pages and `file:line` at the revisions above. The primary documents: *BCM2711 ARM
  Peripherals* release 4 (18 Jan 2022, build `cfcff44`, 166 pages,
  datasheets.raspberrypi.com/bcm2711/bcm2711-peripherals.pdf; tag **[2711]**); *RP1
  Peripherals* build `b9b6f74` (tag **[RP1]**, as in drivers-13f.md); Raspberry Pi's
  `config.txt` and bootloader documentation (raspberrypi/documentation, CC BY-SA 4.0; tag
  **[DOC]**); the Arm TRMs and errata notices (see item 10: not fetched, the pages are
  JavaScript-rendered). Linux, FreeBSD, NetBSD, Circle, U-Boot and TF-A are research
  references only: read, never copied. Each source's licence is given where it is cited.
- **Reproduced:** partly. QEMU behaviour is read from its source, and four facts were
  run on this machine (2026-12-13, an idle moment; nothing built): the exception level
  `raspi4b` enters at under each loading option (item 9), `info qtree` and `info mtree`
  of `raspi4b` (the blocks it has, items 11 to 14), `-device help`. The probe was a raw
  file of `b .` instructions in the session's scratch space, not kept. Everything marked
  "a lead" is not checked first-hand. Sizes (S, M, L) are estimates from the scope, not
  measured.

Not read, and to be read by the worker first: the Arm TRMs and SDENs (item 10); the
Cadence GEM_GXL user guide (not public; the Zynq UltraScale+ TRM UG1085 documents the same
GEM with its 1588 unit, and `hal/cadence` already cites it); the DesignWare USB3 databook
(not public); Broadcom's GENET, BCM54213PE and STB PCIe documentation (none public).

## Recommended order

At most two build-heavy workers at once. The dependencies:

- Item 1 (the method's decision record) first and alone: every model below records its
  provenance and its "To verify on hardware" list the way that record says, and
  `check_release.py` gains its check from the first README that has the section.
- Item 8 (the firmware record) next: items 9, 12, 16 and 19 cite it.
- Then two lanes, each in order:
  1. **Pi 4B:** item 9 (entry at every EL, `config.txt`, on `raspi4b`) → item 10 (A72
     half) → item 11 (BCM2711 blocks; its sub-items are independent and small) → item 12
     (STB root complex, then the VL805 call) → item 13 (GENET and the PHY) → item 14 (the
     composition).
  2. **Pi 5:** item 10 (A76 half, on `virt`) → item 15 (BCM2712: its blocks first, then
     the root complex shared with item 12, so it starts after item 12's root complex
     lands) → item 16 (RP1 GEM with PTP, the DWC3 pair, PIO; after 13f's RP1 endpoint
     layer) → item 17 (power through the firmware) → item 18 (the composition).
- Item 23 (raw OTP probe): any time, small, no dependency.

The root complex (items 12 and 15) is the shared critical path: write it once, generic
over the BCM2711 and BCM2712 register offsets (Linux keeps one driver with an offset table,
`drivers/pci/controller/pcie-brcmstb.c:2185-2215`), so item 15 adds a configuration, not a
driver.

Most at risk, because the model and the driver would encode the same reading of an
undocumented block with no QEMU peer:

1. **The STB PCIe root complex** (items 12, 15): no public register description at all;
   Linux is the only reference; a configuration access while the link is down is a CPU
   abort, not an all-ones read (item 12).
2. **GENET v5 and the BCM54213PE** (item 13): no public description of either; the RGMII
   delay settings are inverted between the MAC's and the PHY's drivers in Linux, and a
   wrong pair fails only at gigabit on the wire.
3. **RP1 PIO through the firmware** (item 16): a private message protocol whose only
   description is a Linux header; its operation numbers are an offset the firmware hands
   out at run time.

## Changes this research suggests to 13k's items (for the lead; the plan is not edited here)

- **Item 9:** `raspi4b` reaches all three levels on QEMU 11.1.4, but not by one option:
  EL2 is the default for an Image (`-kernel`), EL1 needs
  `-global cortex-a72-arm-cpu.has_el2=off`, and EL3 needs the image loaded with
  `-device loader,file=IMG,addr=0x80000,cpu-num=0` (or an ELF `-kernel`), which passes no
  tree pointer in x0. `-bios` does not work: the core starts at address 0 at EL3 and runs
  zeros. On the board, an EL3 entry means vtr is the `armstub`, which receives the tree
  through the stub's fixed words, not x0 (item 9). The item's "every exception level the
  firmware may hand over" is EL2 on both boards by default; EL3 only when the composition
  is its own armstub (Pi 4; Pi 5 unknown, a lead); EL1 never from Raspberry Pi firmware.
  The aarch64-kernel README's "Boards entered at EL3 (they park)" is what item 9 removes.
- **Item 10:** QEMU's `cortex-a72` reports a 4-way L1 data cache (128 sets) where the
  BCM2711 tree and the TRM give 2-way (256 sets); QEMU's `cortex-a76` reports two cache
  levels where the BCM2712 has three (a 2 MiB L3 in the DSU); QEMU's A72 advertises AES,
  SHA1 and SHA2, which the BCM2711 does not have. A test on QEMU cannot catch a geometry
  or a feature assumption: the item's tests check that the code reads CLIDR and CCSIDR and
  the feature registers, with a model of the BCM2711's values.
- **Item 11:** `raspi4b` has neither RNG (no RNG200 and not even the BCM2835 RNG) nor
  thermal sensor, models channels 11 to 14 as legacy channels rather than DMA4 and wires
  none of 11 to 15 to the GIC, and has a GIC-400 without the security extensions. QEMU also
  deletes the `brcm,bcm2711-pcie`, `-rng200`, `-thermal` and `-genet-v5` nodes from any
  tree it is given, ours included (`hw/arm/raspi4b.c:66-84`). So RNG200, thermal and DMA4
  are model-only; GPIO pulls, EMMC2 (with caveats) and the GIC wiring run on QEMU.
- **Item 13:** `libraries/net/phy`'s README rules out vendor registers ("not a vendor
  PHY library"); the BCM54213PE's shadow and expansion registers need a home (a new
  vendor component beside GENET, or a scope change to `phy` by decision). The item should
  name which.
- **Item 15:** the BCM2712 has three STB root complexes with three different MSI
  arrangements (its own MSI controller, and two "MIP" blocks of 8 and 64 vectors), and two
  chip steppings (C1 and D0) whose trees differ (pin control, the debug UART's interrupt).
- **Item 16:** RP1's xHCI pair is DesignWare `dwc_usb3` v3.30b in host mode ([RP1] ch. 5),
  and QEMU's `xlnx-zcu102`, which the tree already runs, has a DWC3 model with its xHCI
  (`hw/usb/hcd-dwc3.c`, at 0xfe200000 and 0xfe300000): the DWC3 global set-up and xHCI over
  MMIO get a QEMU peer. The default `pciex4_reset=1` resets the RP1 link before the OS
  starts ([DOC] `config_txt/boot.adoc`, "pciex4_reset"); 13f's firmware precondition
  depends on it.
- **Item 17:** the public firmware interface to the PMIC is narrow: the RTC (eight
  registers through two tags), the throttling word, temperatures and voltages; power-off
  is PSCI SYSTEM_OFF. No tag reads the PMIC's ADCs (a lead: `vcgencmd pmic_read_adc`
  goes through the general-command channel, not a property tag).
- **Item 23:** the only reference with a register sequence is an open VPU-side firmware
  under GPL-2.0, whose code also programs fuses; the probe must be unable to issue anything
  but a read (item 23).

## Item 1: the method's decision record (inputs only)

Item 1 is a record, not a driver; what this research adds to it:

- **Source ranking** used throughout this note, worth fixing in the record: (1) public
  manuals and datasheets ([2711], [RP1], Arm TRMs and SDENs, UG1085 for the GEM); (2)
  device-tree bindings and the vendor's trees (Linux `Documentation/devicetree/bindings`,
  GPL-2.0-only OR BSD-2-Clause; the Raspberry Pi trees, GPL-2.0 OR MIT); (3) vendor notes
  ([DOC], CC BY-SA 4.0; the bootloader release notes); (4) other systems' drivers (Linux
  GPL-2.0, TF-A BSD-3-Clause, U-Boot GPL-2.0+, FreeBSD and NetBSD BSD-2-Clause, Circle
  GPL-3.0), and QEMU's models (GPL-2.0-or-later) where it has one. Rank 4 is read for
  behaviour; nothing is copied, whatever the licence.
- **Provenance per register**, in the model's header comment: the source and location of
  each field it models (`file:line` at a pinned revision, or a manual's table), so phase
  15 can tell a manual's fact from a driver's habit.
- **When sources disagree**, the model encodes neither reading where it can (13f's
  recommendation for RP1's MSIX_CFG aliases) and the README lists the disagreement under
  "To verify on hardware". Disagreements found here: the BCM2711 thermal valid bits
  (item 11), the A72 L1 associativity between QEMU and the TRM (item 10), the DMA4 SRCI
  width ([2711] says "[40:32]" for an 8-bit field, item 11).

## Item 8: device firmware (what is kept, where from, under what licence)

**Sources.** [DOC] `computers/config_txt/boot.adoc` (kernel, armstub, `os_check`,
`pciex4_reset`), `computers/raspberry-pi/boot-eeprom.adoc` (the update files, `vl805.bin`
"Raspberry Pi 4B revision 1.3 and earlier only"), `computers/raspberry-pi/eeprom-bootloader.adoc`
("VL805" property: the bootloader loads VL805 firmware "embedded in the bootloader
EEPROM"); the repositories' licence files (below); Linux
`drivers/reset/reset-raspberrypi.c:35-58` (the VideoCore loads VL805 firmware on request).

| Blob | Board | Comes from | Licence | How it reaches the board |
|---|---|---|---|---|
| `start4.elf`, `fixup4.dat` (VideoCore firmware, Pi 4) | 4B | raspberrypi/firmware `boot/` | `boot/LICENCE.broadcom`: binary redistribution without modification, use only "for the purposes of developing for, running or using a Raspberry Pi device" | FAT boot partition |
| Pi 4 bootloader (`pieeprom-*.bin`), `recovery.bin` | 4B | raspberrypi/rpi-eeprom `firmware-2711/` | `LICENSE`: "Files: firmware-2711/* ... License: custom" (the tools are BSD-3) | in the board's SPI EEPROM already; never shipped by vtr |
| Pi 5 bootloader (`pieeprom-*.bin`), which contains the VideoCore firmware and the TF-A bl31 (a lead) | 5 | raspberrypi/rpi-eeprom `firmware-2712/` | as above (custom) | in the EEPROM; there is no `start*.elf` for the Pi 5 (raspberrypi/firmware `boot/` has none) |
| VL805 xHCI firmware | 4B | rev 1.3 and earlier: its own SPI EEPROM (`vl805-000138c0.bin` in `firmware-2711/default/`); rev 1.4 and later: inside the bootloader EEPROM, loaded by the VideoCore over PCIe | custom (rpi-eeprom) | never on the boot partition; the OS asks the firmware to reload it (item 12) |
| RP1's Cortex-M3 firmware | 5 | not distributed separately anywhere found; a lead: inside the Pi 5 bootloader image | (as the bootloader) | loaded by the bootloader before the OS; the OS talks to it through RP1's mailbox (item 16) |
| Wi-Fi firmware, CLM blob, NVRAM: `brcmfmac43455-sdio.raspberrypi,4-model-b.{bin,clm_blob,txt}`, `...,5-model-b.*` | 4B, 5 | RPi-Distro/firmware-nonfree `debian/added-firmware/brcm/` | `debian/copyright`: "Files: debian/added-firmware/*/*43455* ... License: binary-redist-Cypress" | the composition's storage (item 19) |
| Bluetooth patch `BCM4345C0.hcd` | 4B, 5 | RPi-Distro/bluez-firmware `debian/firmware/broadcom/` | `debian/copyright`: CYPRESS WIRELESS CONNECTIVITY DEVICES DRIVER END USER LICENSE AGREEMENT | the composition's storage (item 20) |
| TF-A bl31 for the Pi 5 | 5 | in the bootloader (a lead); the open source is ARM-software/arm-trusted-firmware `plat/rpi/rpi5/` | BSD-3-Clause | in the EEPROM; vtr never builds it |

The Wi-Fi and Bluetooth rows are detailed in
[hardware-ready-13k-wireless.md](hardware-ready-13k-wireless.md) section 1.4 (written in
parallel with this note): the board-named files are symlinks to `cypress/cyfmac43455-sdio.bin`,
the NVRAM text files are GPL-2 while the images and CLM blobs are under Cypress's
licence, and the Pi 3B takes a Synaptics image. That document governs those rows.

**What the record must settle.**

- **The repository holds none of them** (`design/architecture.md` 10.5 allows device
  firmware; the from-scratch rule forbids third-party code in the runtime, not firmware
  for another processor). A composition names each blob it needs by upstream repository,
  commit and SHA-256 in a manifest, and a fetch tool places them in the build tree (never
  in the source tree); the image build fails with the manifest's line when a blob is
  missing or its hash differs. The licence text travels with the image.
- **Two kinds:** blobs vtr puts on the boot medium (VideoCore firmware for the Pi 4,
  Wi-Fi and Bluetooth), and blobs vtr never ships because they live in the board's EEPROM
  (both bootloaders, VL805 on rev 1.4+, RP1's firmware, bl31). For the second kind the
  record states the minimum bootloader version the composition assumes, and the bring-up
  image (item 2) prints the version it finds (firmware tag `0x00000001`, already in
  `hal/bcm2835`'s firmware calls).
- **Tests:** a twin needs no blob (the firmware is modelled); a QEMU run needs none
  (QEMU's `raspi4b` boots the image directly). Only phase 15 needs real blobs.

**To verify on hardware.** The bootloader version each board ships; that a Pi 4B rev 1.4
has no VL805 EEPROM and needs the reload call; where RP1's firmware lives and whether it
survives `pciex4_reset=1`; that the Pi 5 bootloader embeds bl31 (and which TF-A).

**Risk.** Licence terms forbid modification and restrict use to Raspberry Pi devices:
the manifest must never patch a blob (for example to rename it). **Size:** S (a record
and a fetch tool's design; the tool itself can come with the first composition).

## Item 9: entry from the firmware (`config.txt`, every exception level, the Pi 5's PSCI)

**Sources.** [DOC] `config_txt/boot.adoc` (`kernel`, `arm_64bit`, `armstub`,
`enable_uart`, `enable_rp1_uart`, `pciex4_reset`, `os_check`, `uart_2ndstage`) and
`legacy_config_txt/boot.adoc` (`kernel_address`: 64-bit kernels at 0x200000 by default;
`enable_gic`, Pi 4 only, default 1; `arm_peri_high`, set automatically from a suitable
tree; `kernel_old`); raspberrypi/tools `armstubs/armstub8.S` (BSD-3-Clause; the Pi 4's
default stub: lines 95-200); TF-A `plat/rpi/rpi5/` and `plat/rpi/common/rpi3_pm.c:290-298`
(BSD-3-Clause; the PSCI operations); the Pi 5 tree `bcm2712.dtsi:54-130` (cpus, `psci`
node at 166-169, `atf@0` reservation at 175-178); QEMU `hw/arm/boot.c:695-720,1214-1250`,
`hw/arm/raspi.c:190-243`.

**What the firmware hands over.**

- **Pi 4 (default stub, EL3 → EL2).** The stub at physical 0 sets CNTFRQ_EL0 to 54 MHz,
  CNTVOFF_EL2 to 0, CPTR_EL3, SCR_EL3 (RW, HCE, SMD, NS), ACTLR_EL3 (lower levels may
  write the implementation registers), CPUECTLR_EL1.SMPEN, L2CTLR latency, the GIC-400
  (interrupts into group 1 so the non-secure side owns them), SCTLR_EL2 = 0x30c50830, then
  drops to EL2h with DAIF masked; the boot core jumps to the image with x0 = the tree;
  the others wait in `wfe` on the spin table at 0xd8, 0xe0, 0xe8, 0xf0
  (`armstub8.S:95-200`). The tree's `enable-method = "spin-table"` with
  `cpu-release-addr = 0xd8` (`bcm2711.dtsi:466-484`) is what vtr's `smp.cpp` already
  follows.
- **Pi 4 with `armstub=` naming vtr's own image (EL3).** Then vtr is the stub: it is
  loaded at 0, entered at EL3, and finds the tree and the kernel entry in the words the
  firmware patches: the stub magic 0x5afe570b at 0xf0, version at 0xf4, and
  `dtb_ptr32`, `kernel_entry32` after it (`armstub8.S:180-200` read `dtb_ptr32` and
  `kernel_entry32`; their offsets, 0xf8 and 0xfc, are a lead from the layout). vtr must
  then do every step of the list above itself; SMPEN in particular must be set before the
  caches and MMU are enabled on an A72 (TRM, CPUECTLR; to read).
- **Pi 5 (bl31, EL3 → EL2).** The bootloader runs TF-A's bl31 at 0 (the tree reserves
  0-0x80000, `bcm2712.dtsi:175-178`) and enters the image at EL2 (a lead from Linux's
  behaviour; the bootloader documentation does not say). Secondary cores start by
  PSCI CPU_ON through SMC (`psci { method = "smc"; }`). CPU_OFF, SYSTEM_OFF, SYSTEM_RESET
  and standby are implemented by TF-A's Raspberry Pi platform (`rpi3_pm.c:290-298`).
  The cores' MPIDRs are 0x000, 0x100, 0x200, 0x300 (Aff1 is the core,
  `bcm2712.dtsi:57,81,105,129`): any code taking `mpidr & 3` as the core index is wrong
  on the Pi 5 (vtr's `hal/aarch64/src/smp.cpp` takes the tree's `reg`, which is right).
  Whether `armstub=` is honoured on the Pi 5 is not documented (a lead: no).
- **EL1** is never handed over by Raspberry Pi firmware; it matters for other boards and
  for running under a hypervisor.

**`config.txt` the build generates (draft).** Pi 4: `arm_64bit=1`, `kernel=<image>`,
`enable_uart=1` (or `uart_2ndstage=1` while bringing up), `enable_gic=1` (explicit),
optionally `armstub=<image>` for the EL3 variant. Pi 5: `kernel=<image>`, `os_check=0`
(else the firmware looks for a compatible tree before booting), `enable_rp1_uart=1` only
for the RP1 UART variant (it also keeps RP1 out of reset), and `pciex4_reset` as item 16
decides. The tree is the firmware's own (`bcm2711-rpi-4-b.dtb`, `bcm2712-rpi-5-b.dtb` or
`bcm2712d0-rpi-5-b.dtb` for the D0 stepping), which is why vtr reads everything from it.
The image's load address is not fixed by vtr: the image relocates itself
(`platforms/aarch64-kernel/README.md`, `src/entry.cpp`).

**QEMU 11.1.4, measured.** `-M raspi4b` with:

| Loading | Entry level | x0 | PC |
|---|---|---|---|
| `-kernel IMG` (an Image or raw file; `is_linux` is set for any non-ELF, `hw/arm/boot.c:951-956`) | EL2h | the tree | 0x80000, through QEMU's boot stub |
| `-kernel IMG -global cortex-a72-arm-cpu.has_el2=off` | EL1h | the tree | as above |
| `-kernel IMG -global cortex-a72-arm-cpu.has_el3=off` | EL2h | the tree | as above |
| `-device loader,file=IMG,addr=0x80000,cpu-num=0` | EL3h | 0 | 0x80000 |
| `-bios IMG` | EL3h, at the reset vector 0 | 0 | runs memory at 0, not the image (`hw/arm/boot.c:1214-1216`: firmware boot ignores `entry`) |

So an EL3 test on QEMU loads the image with `-device loader` and the tree with a second
`-device loader,file=TREE,addr=A` at an address the test passes another way (the
armstub's words: load a 256-byte stub page at 0 holding the magic and `dtb_ptr32`, which
is the Pi 4's real interface and so tests it). QEMU's GIC-400 on `raspi4b` has no
security extensions (`hw/arm/bcm2838.c:107-125` sets revision, CPUs, IRQs and the
virtualization extensions only), so the group set-up an EL3 entry must do is untestable
there: a register model of the distributor's IGROUPR does it.

The Pi 5's PSCI start: QEMU has no Pi 5 machine. `-M virt,virtualization=on -cpu
cortex-a76` enters at EL2 with PSCI by SMC to QEMU's built-in PSCI, from a tree that
says `psci` with `method = "smc"`; that is the path. QEMU's `virt` gives MPIDRs 0 to 3
(`hw/arm/virt.c:2454-2474`, eight cores per Aff0 cluster on GICv2), not 0x100 apart, so
the Pi 5's MPIDR layout is tested by a unit test of `cores()` on the Pi 5's tree and by a
QEMU case where the tree names 0x100 and CPU_ON is refused (INVALID_PARAMETERS), which
must be reported, not waited on.

**Tests.** Enter at EL3, EL2 and EL1 on `raspi4b` (the table), each reaching the
validation image's last line; the EL3 case reads the tree from the stub words; the Pi 5
PSCI start on `virt` with `cortex-a76`; refusals: no stub magic, a zero `dtb_ptr32`, a
PSCI CPU_ON error (the core is reported absent, the others start).

**To verify on hardware.** The Pi 4 EL3 path end to end (`armstub=`), with SMPEN, CNTFRQ
and the GIC groups set by vtr; the stub word offsets; the Pi 5's entry level and whether
`armstub=` works there; the Pi 5's MPIDRs; `kernel_address` honoured for an Image with a
header.

**Risks.** The EL3 variant takes on what the stub did, and a missed step (SMPEN, ACTLR_EL3,
CNTFRQ, the GIC groups) shows on hardware only. **Size:** M.

## Item 10: Cortex-A72 and A76: cache geometry and the errata without an OS

**Sources.** Arm Cortex-A72 TRM (DDI 0488, r0p3) and Cortex-A76 TRM (100798, r4p1), Arm
SDEN for each: **not fetched** (developer.arm.com renders with JavaScript; the worker
downloads the PDFs by hand). In their place: Linux `bcm2711.dtsi:466-543` and
`bcm2712.dtsi:45-162` (cache nodes whose comments cite the TRM sections: A72 TRM 100095
"About the L2 memory system", A76 TRM 100798/0401 "About the L1/L2 memory system", DSU
100453/0401 "L3 cache"); Linux `Documentation/arch/arm64/silicon-errata.rst:118-141` and
`arch/arm64/Kconfig` (GPL-2.0); TF-A `lib/cpus/aarch64/cortex_a72.S:71-101` and
`cortex_a76.S:309-494` (BSD-3-Clause: each erratum with the revisions it affects); QEMU
`target/arm/tcg/cpu64.c:276-392`.

**Geometry.**

| | BCM2711 (A72 r0p3, from the tree) | QEMU `cortex-a72` | BCM2712 (A76, from the tree) | QEMU `cortex-a76` |
|---|---|---|---|---|
| MIDR | r0p3 (a lead) | 0x410fd083 (r0p3) | r4p1 (a lead) | 0x414fd0b1 (r4p1) |
| L1 D | 32 KiB, 2-way, 256 sets, 64 B | 32 KiB, **4-way**, 128 sets | 64 KiB, 4-way, 256 sets | 64 KiB, 4-way |
| L1 I | 48 KiB, 3-way, 256 sets | 48 KiB, 3-way | 64 KiB, 4-way | 64 KiB, 4-way |
| L2 | 1 MiB shared, 16-way, 1024 sets | 1 MiB, 16-way | 512 KiB per core, 8-way, 1024 sets | 512 KiB, 8-way |
| L3 | none | none | 2 MiB shared (DSU), 16-way, 2048 sets | **not reported** (CLIDR 0x82000023: two levels) |
| CTR_EL0 | (TRM) | 0x8444c004 | (TRM) | 0x8444c004 |

What follows for the code: the line size comes from CTR_EL0 (DminLine) and the levels and
ways from CLIDR_EL1 and CCSIDR_EL1 at run time; a set/way loop (only for the boot-time
invalidate `hal/aarch64` does) walks every level CLIDR reports up to LoC; DMA
maintenance is by virtual address to the point of coherency (DC CIVAC), never by set/way.
A test on QEMU cannot see a hard-coded geometry; the item's test is a unit test of the
loop bounds against the BCM2711 and BCM2712 values from the trees and QEMU's own.

**Errata that matter without an OS** (TF-A's revision bounds; the SDEN confirms each):

- **A72 r0p3, 859971** (`cortex_a72.S:75-80`, affects r0p0 to r0p3): TF-A sets
  CPUACTLR_EL1's instruction-prefetch-disable bit at reset. The BCM2711 is r0p3, so it
  applies; the default armstub does not set it (`armstub8.S` writes no CPUACTLR). Only an
  EL3 entry (item 9) can apply it, and only if the SDEN calls it necessary for this use.
- **A72 1319367** (speculative AT during a guest switch) and **1742098** (AArch32 AES):
  not relevant (no guests, no AArch32; the BCM2711 has no Crypto Extension in any case).
- **A72 CVE-2017-5715** (≤ r1p0) and **CVE-2022-23960** (Spectre-BHB): mitigations matter
  only where less-trusted code runs at a lower level; vtr has none. Record, do not apply.
- **A76 r4p1:** of Linux's A76 list, 1165522 (r0p0 to r2p0), 1286807 (r0p0 to r3p0),
  1463225 and 1188873/1418040 (r0p0 to r3p1) do not affect r4p1. Still relevant:
  **2743102** (≤ r4p1, `cortex_a76.S:466-472`: a DSB before the ISB of the power-down
  sequence: only if vtr ever powers a core down itself, which it does not; PSCI does);
  **CVE-2025-10263 / erratum 4193800** (broadcast TLB invalidation may not complete some
  accesses; `cortex_a76.S:493-494`; Linux `ARM64_ERRATUM_4118414`): matters as soon as
  the multicore profile changes a live mapping on one core while another runs; the
  workaround's sequence is in the SDEN; **3324349** (an `MSR SSBS` is not
  self-synchronizing): only if vtr toggles SSBS. TF-A's reset-time A76 workarounds that
  are "chosen" (1946160, 2356586, 3888013) are bl31's on the Pi 5, since vtr never runs
  at EL3 there.
- **The DSU (BCM2712's L3):** TF-A applies DSU errata 798953 and 936184 at reset
  (`cortex_a76.S:313-322`): bl31's.

**Armv8.2 behind feature detection.** QEMU's A76 sets ID_AA64ISAR0 0x0000100010211120
(LSE atomics, CRC32, SHA, AES, RDM, DotProd), ID_AA64MMFR1/2 and ID_AA64PFR0 with FP16
(`cpu64.c:357-362`). Phase 8's detection already reads these; what the item adds is
using LSE atomics, DC CVAP and PAN where present. QEMU's `cortex-a72` reports AES, SHA1,
SHA2 and CRC32 (ID_AA64ISAR0 0x00011120, `cpu64.c:315`); the BCM2711 has CRC32 but no
AES or SHA (a lead: the Pi 4's Linux `/proc/cpuinfo` lists `crc32` and no `aes`). So
QEMU `raspi4b` exercises a crypto path the board does not have: `crypto_features.hpp`'s
fallback must be tested by forcing the feature off in a unit test, not by the board.

**To verify on hardware.** MIDR, CLIDR, CCSIDR per level, CTR_EL0 on both boards; the
BCM2711's lack of AES and SHA; SMPEN set before the caches on an EL3 entry; that L2CTLR
and CPUECTLR are writable at EL2 (ACTLR_EL3 as the stub leaves it).

**Risks.** None large; the trap is trusting QEMU's ID registers. **Size:** S-M.

## Item 11: BCM2711 (GIC-400 wiring, DMA4, EMMC2, clocks and resets, RNG200, thermal, pulls)

**Sources.** [2711]: 1.2.4 legacy master addresses (p6), 4.2 and 4.2.1 DMA registers and
Table 36 (pp. 31-33), the DMA4 register pages (pp. 37, 47-54), 4.6 DMA4 engines (p64),
5.2 Table 90 GPIO pulls (pp. 66-67), 6.2.4 VideoCore interrupts (pp. 86-87), 6.2.5
ETH_PCIe interrupts (p88), 6.3 and Figure 7 GIC-400 routing (p89). The manual does
**not** describe EMMC2, the RNG200, the thermal sensor (AVS monitor), CPRMAN or the reset
blocks. Then the trees: `bcm2711.dtsi` (GPL-2.0 OR MIT) lines 69-128 (AVS monitor,
legacy DMA, PM, RNG200), 420-432 (EMMC2 and its bus's `dma-ranges`), 546-603 (PCIe,
GENET). Then Linux drivers: `drivers/char/hw_random/iproc-rng200.c:21-48,57-128`
(GPL-2.0-only), `drivers/thermal/broadcom/bcm2711_thermal.c:25-52` (GPL-2.0+),
`drivers/mmc/host/sdhci-iproc.c:175-297` (GPL-2.0-only). QEMU 11.1.4
`hw/arm/bcm2838.c`, `hw/arm/bcm2838_peripherals.c`, `hw/gpio/bcm2838_gpio.c:51-59,217-315`,
`hw/dma/bcm2835_dma.c`, `include/hw/arm/bcm2838_peripherals.h:17-32`.

**What QEMU `raspi4b` has** (`info qtree` and `info mtree`, run here): PL011, mini UART,
the BCM2835 interrupt controller and BCM2836 control block, system timer, mailbox and
property channel, CPRMAN, power management, OTP stub, `bcm2838-gpio` (with the pull
registers), SDHOST, two `generic-sdhci` (the Arasan EMMC at 0xfe300000 and EMMC2 at
0xfe340000), SPI0, three BSC, DWC2, `bcm2835-dma` (channels 0 to 14 at 0xfe007000, 15 at
0xfee05000), the GIC-400 at 0xff841000. Unimplemented: ASB, CLKISP, SDRAMC, V3D, AVE0,
DBUS, SPIS, SMI, I²S, SP804, TXP. Absent: RNG of any kind, thermal, PCIe, GENET (and
their nodes deleted from the tree, `hw/arm/raspi4b.c:66-84`).

### GIC-400 interrupt wiring

[2711] Figure 7 (p89): PPIs 26 (hypervisor timer), 27 (virtual timer), 28 (legacy FIQ),
29 (secure physical timer), 30 (non-secure physical timer), 31 (legacy IRQ); SPI IDs
32-47 the ARM mailboxes, 48-51 the cores' PMU, 52 AXIERR, 53 the local timer, 64-79 ARMC
peripherals, **96-159 the 64 VideoCore peripheral interrupts** (INTID = 96 + VC number),
**160-216 the 57 ETH_PCIe interrupts** (INTID = 160 + number). Table 102 (VC numbers):
DMA 0-6 → 16-22, DMA 7+8 → 23, 9+10 → 24, DMA 11-14 (DMA4) → 25-28, AUX 29, DMA 15 → 31,
GPIO 0-3 → 49-52, I²C (all) 53, SPI (all) 54, PCM 55, SDHOST 56, PL011s (all) 57, ETH_PCIe
(OR) 58, RNG 61, EMMC and EMMC2 (shared) 62. Table 103: AVS 9, PCIe INTA-D 15-18, PCIe
MSI 20, GENET A and B 29-30, the SoC's own xHCI 48. The tree writes SPI numbers (INTID −
32): GENET 157/158, PCIe 143-146 and 147/148, EMMC2 126 (`bcm2711.dtsi:429,560-571,592`).
QEMU wires UART0, AUX, I²C, mailbox, SDHOST, EMMC/EMMC2, MPHI, DWC2 and DMA 0-10 to the
GIC (`hw/arm/bcm2838.c:179-231`), the same numbers; **not** DMA 11-15. `enable_gic=0`
would route through the legacy controller instead ([DOC] legacy boot options); vtr
requires the default.

What exists: `hal/arm`'s GICv2 and the aarch64-kernel's `bind_irq` already take the
tree's three-cell specifiers on `raspi4b` (`platforms/aarch64-kernel/README.md`). The
sub-item is a table test: each line QEMU wires raised and seen at its INTID, and a model
check for the shared lines (DMA 7+8, 9+10, EMMC+EMMC2: a handler polls both sources).

### DMA4 (channels 11 to 14)

- **Register map** (per channel at 0x100 stride from 0x7e007000; channel 11 at 0xb00):
  0x00 CS, 0x04 CB, 0x0c DEBUG, then the loaded control block read-only at 0x10 TI, 0x14
  SRC, 0x18 SRCI, 0x1c DEST, 0x20 DESTI, 0x24 LEN, 0x28 NEXT_CB, 0x2c DEBUG2
  ([2711] pp. 37-38).
- **CS:** 31 HALT (W1SC), 30 ABORT (W1SC), 29 DISDEBUG, 28 WAIT_FOR_OUTSTANDING_WRITES,
  25 OUTSTANDING_TRANSACTIONS, 24 DMA_BUSY, 23:20 PANIC_QOS, 19:16 QOS, 10 ERROR, 7
  WAITING_FOR_OUTSTANDING_WRITES, 6 DREQ_STOPS_DMA, 5 WR_PAUSED, 4 RD_PAUSED, 3 DREQ, 2
  INT (W1C), 1 END (W1C), 0 ACTIVE ([2711] p47).
- **CB:** the control block address bits [36:5] (so a block is 32-byte aligned and below
  128 GiB). **DEBUG:** 31:28 VERSION (reset 1), 23 RESET (W1SC), 10 ABORT_ON_ERROR (reset
  1), 9 HALT_ON_ERROR, 8 INT_ON_ERROR, 3 READ_CB_ERROR, 2 READ_ERROR, 1 FIFO_ERROR, 0
  WRITE_ERROR (read-clear).
- **Control block** (Table 36, eight words): TI (31:24 D_WAITS, 23:16 S_WAITS, 15 D_DREQ,
  14 S_DREQ, 13:9 PERMAP, 3 WAIT_RD_RESP, 2 WAIT_RESP, 1 TDMODE, 0 INTEN); SRC (low 32
  bits); SRCI (31:16 STRIDE, 15 IGNORE, 14:13 SIZE, 12 INC, 11:8 BURST_LENGTH, 7:0 the
  address's high bits); DEST; DESTI (as SRCI); LEN; NEXT_CB; a reserved word.
  [2711] labels SRCI 7:0 "High Bits of the Source Address [40:32]", nine bits in an
  8-bit field: read it as bits 39:32 and list it.
- **Addressing:** DMA4 "directly access[es] the full 35-bit address bus ... and so
  bypass[es] the paging registers" (4.6, p64); the legacy channels see RAM only through
  the 1 GiB window at 0xc0000000 (1.2.4, p6) and peripherals at legacy 0x7exx_xxxx. So
  the DMA4 channel's domain is the identity on CPU physical addresses (35 bits), the legacy
  one is `hal/bcm2835`'s translating domain. "DMA channel 11 is additionally able to
  access the PCIe interface" (4.6).
- **QEMU** models channels 11 to 14 with the legacy layout (`BCM2835_DMA_NCHANS 16`, one
  register decoder for all) and does not wire their interrupts to the GIC: a DMA4 driver
  cannot run on `raspi4b`. Model only: extend 13f's `hal/bcm2835/tests/dma_model.hpp`
  with a DMA4 channel (the CS, CB, DEBUG semantics above; 40-bit addresses; errors from
  injected bus faults; HALT and ABORT draining outstanding writes).
- **To verify on hardware:** the SRCI high-bit width; the CB address shift (an address
  above 4 GiB); which DREQ PERMAP values DMA4 accepts; whether HALT with outstanding writes
  completes with WAIT_FOR_OUTSTANDING_WRITES clear; that channels 11-14 are DMA4 on every
  BCM2711 stepping and which ones the firmware uses (Linux's mask `0x07f5` for the legacy
  channels, `bcm2711.dtsi:104`, reserves 1, 3 and 11+ by omission).

### EMMC2

- **Block:** an SD host controller at 0x7e340000 (`brcm,bcm2711-emmc2`), interrupt shared
  with the Arasan EMMC, `broken-cd` on the Pi 4B (`bcm2711-rpi-4-b.dts:199-204`).
- **Quirks from Linux** (`sdhci-iproc.c:175-297`): 32-bit register accesses only (its
  `readw/writew/readb/writeb` assemble 16 and 8-bit accesses from 32-bit ones, with a
  shadow for the Transfer Mode written together with Command); minimum clock 200 kHz;
  `SDHCI_QUIRK_MULTIBLOCK_READ_ACMD12`; 3.3 V DDR. `hal/sdhci` already has a 32-bit-only
  mode for the BCM2835's Arasan (13b); reuse it.
- **DMA reach:** the tree gives EMMC2's bus `dma-ranges` = bus 0xc0000000 → CPU 0, 1 GiB
  (`bcm2711.dtsi:424`). A lead (Linux commit history, not checked): on the C0 stepping the
  firmware rewrites this range so EMMC2 can reach more memory. ADMA2 descriptors and
  buffers must come from the domain the tree describes.
- **Voltage switching:** the 1.8 V I/O rail is `regulator-gpio` on the firmware's GPIO
  expander pin 4 and card power on pin 6 (`bcm2711-rpi-4-b.dts:34-56`), driven through
  firmware tags SET_GPIO_CONFIG 0x00038043 and SET_GPIO_STATE 0x00038041 with GPIO number
  128 + pin (`drivers/gpio/gpio-raspberrypi-exp.c:18-20,62-122`, GPL-2.0+). UHS on the
  Pi 4 is therefore a firmware call plus 13f's speed-mode work; the mailbox model gains the
  two GPIO tags.
- **QEMU:** a `generic-sdhci`, spec version 3, capabilities 0x052134b4 (no DMA, high
  speed), `pending-insert-quirk` (`hw/arm/bcm2838_peripherals.c:21-22,82-91`). It accepts
  16- and 8-bit accesses, so it cannot catch a narrow access: `sim_sdhci`'s narrow-access
  violation catches it. The card is QEMU's `sd-card` (auto-created).
- **To verify on hardware:** the 32-bit-only rule on EMMC2 (Linux applies it; is it
  needed?); the DMA window on B0 and C0 boards; the expander pins; the base clock.

### Clocks and resets

- **Clocks:** CPRMAN `brcm,bcm2711-cprman` (the BCM2835 design, as `hal/bcm2835`'s
  `cprman.hpp` drives); QEMU models it (`bcm2835-cprman`). The firmware owns the PLLs
  and the core clock; vtr changes only what 13b's CPRMAN code already changes, and asks
  the firmware for EMMC2's and the UART's rates (clock tags, already in `firmware.hpp`).
- **Resets:** the BCM2711 has no public reset controller. What exists: the PM block's
  power domains and ASB bridges (`brcm,bcm2711-pm`, `bcm2711.dtsi:107-123`; QEMU models
  `bcm2835-powermgt`), the firmware's power tags, the PCIe bridge's own reset (item 12)
  and the firmware's USB reset (item 12). The sub-item is the firmware path plus the PM
  watchdog already in `hal/bcm2835`'s `pm.hpp`; nothing to model from guesses.

### RNG200

- **Registers** (`iproc-rng200.c:21-48`; no manual): 0x00 RNG_CTRL (12:0 RBGEN, bit 0
  enable; 13+ DIV_CTRL), 0x04 RNG_SOFT_RESET (bit 0), 0x08 RBG_SOFT_RESET (bit 0), 0x0c
  TOTAL_BIT_COUNT, 0x10 TOTAL_BIT_COUNT_THRESHOLD, 0x18 INT_STATUS (31
  MASTER_FAIL_LOCKOUT, 17 STARTUP_TRANSITIONS_MET, 5 NIST_FAIL, 0 TOTAL_BITS_COUNT), 0x1c
  INT_ENABLE, 0x20 FIFO_DATA, 0x24 FIFO_COUNT (7:0 count, 15:8 threshold). Block at
  bus address 0x7e104000 (BCM2711) and 0x7d208000 in the BCM2712's `soc` bus (CPU
  0x10_7d20_8000), same compatible.
- **Behaviour Linux relies on:** a read loop checks INT_STATUS for MASTER_FAIL_LOCKOUT or
  NIST_FAIL, and on either restarts (disable, clear status, pulse both soft resets,
  re-enable) at most once per read; reads FIFO_COUNT words; bounded by one second idle.
- **Model:** a FIFO of words from a seeded generator, a warm-up time before the first
  word, injectable NIST failure and lockout (lockout survives a restart: the driver must
  report a failed source, never spin), FIFO_COUNT honest. It replaces the BCM2835 RNG in
  `board.cpp`'s entropy order on the Pi 4 (after FEAT_RNG, which the A72 lacks; before the
  firmware's seed) and feeds decision 0066's SipHash expansion.
- **QEMU:** none on `raspi4b`. **To verify on hardware:** the warm-up time; whether
  RBGEN needs a divider; the reset values; whether the firmware has already started it;
  the failure bits' meaning (Linux treats them as fatal after one restart).

### Thermal sensor

- **Register** (`bcm2711_thermal.c:25-52`): the AVS monitor's RO_TEMP_STATUS at offset
  0x200 of the `brcm,bcm2711-avs-monitor` block (0x7d5d2000 on the BCM2711,
  `bcm2711.dtsi:69-76`; 0x7d542000 on the BCM2712, `bcm2712-ds.dtsi:269-279`): 9:0 the
  reading; bits 16 and 10 "valid". The temperature in millidegrees is slope × reading +
  offset with the thermal zone's coefficients: −487 and 410040 on the BCM2711
  (`bcm2711.dtsi:636`), −550 and 450000 on the BCM2712 (`bcm2712-ds.dtsi:52`).
- **Disagreement to record:** Linux accepts a reading when either valid bit is set
  (`!(val & (BIT(16) | BIT(10)))` rejects only when both are clear). Model both bits
  independently and accept only when both are set, or list it.
- **QEMU:** none. The firmware's temperature tag (in `firmware.hpp`, modelled) remains the
  path on QEMU; the register is a model-only second source.
- **To verify on hardware:** the valid bits; the coefficients against the firmware's tag.

### GPIO pull registers

- **Registers** ([2711] 5.2, Table 90, pp. 66-67): GPIO_PUP_PDN_CNTRL_REG0 to REG3 at
  0xe4, 0xe8, 0xec, 0xf0, two bits per pin (00 none, 01 up, 10 down, 11 reserved), reading
  returns the current state; the BCM2835's GPPUD and GPPUDCLK sequence is gone. Reset
  values were corrected in release 4 of the manual.
- **QEMU** `bcm2838_gpio` models the four registers with reset values 0xaaa95555,
  0xa0aaaaaa, 0x50aaa95a, 0x00055555 (`hw/gpio/bcm2838_gpio.c:51-59`): a QEMU run checks
  the read-back. `hal/bcm2835`'s README lists these registers under "Not supported"; the
  sub-item adds the BCM2711 variant to `gpio.hpp` (chosen from the tree's compatible
  `brcm,bcm2711-gpio`), and refuses the reserved value 11.
- **To verify on hardware:** that a pull takes effect without a delay (there is no clock
  sequence any more); the reset values against [2711] release 4.

**Size:** M overall (DMA4 M; RNG200 S; thermal S; pulls S; EMMC2 S on top of 13f's SD
work; the GIC table S).

## Item 12: the Broadcom STB PCIe root complex, its MSI controller and the VL805 call

**Sources.** No public register description exists. The binding
`Documentation/devicetree/bindings/pci/brcm,stb-pcie.yaml` (GPL-2.0-only OR BSD-2-Clause;
not fetched here) and the trees (`bcm2711.dtsi:546-586`, `bcm2712.dtsi:451-585`). Linux
`drivers/pci/controller/pcie-brcmstb.c` (GPL-2.0+): offsets 39-299, the per-SoC tables
2185-2289, MSI 817-870, link and configuration access 890-948, PERST and bridge reset
950-1050, set-up 1367-1480, link start 1750-1810. Linux `drivers/reset/reset-raspberrypi.c:28-58`,
`drivers/usb/host/xhci-pci.c:257-280,464-472,633-642`, `drivers/usb/host/pci-quirks.c:1276-1286`
(GPL-2.0), `include/soc/bcm2835/raspberrypi-firmware.h:97` (the tag). U-Boot's
`drivers/pci/pcie_brcmstb.c` (GPL-2.0+) and FreeBSD's `sys/arm/broadcom/bcm2835/bcm2838_pci.c`
(BSD-2-Clause) are second references, not read here.

**Register subset** (offsets from the block; BCM2711 table first, BCM2712 where it
differs):

| Offset | Name | Use |
|---|---|---|
| 0x0000-0x0fff | the root port's own configuration space | read and written directly ("Accesses to the RC go right to the RC registers", `pcie-brcmstb.c:915-916`) |
| 0x00ac | the PCIe capability | link control and status |
| 0x0188 | VENDOR_SPECIFIC_REG1 | endianness |
| 0x043c | PRIV1_ID_VAL3 | the class code the port reports (set to a bridge) |
| 0x04dc | PRIV1_LINK_CAPABILITY | the ASPM support it advertises (`aspm-no-l0s` on the Pi 5's RP1 port) |
| 0x1100-0x1108 | DL_MDIO_ADDR, WR_DATA, RD_DATA | the SerDes MDIO (SSC on the BCM2711; the BCM2712's 54 MHz refclk set-up) |
| 0x4008 | MISC_CTRL | SCB access enable, CFG_READ_UR_MODE, max burst (BCM2711: 128 bytes), RCB modes, SCB sizes |
| 0x400c/0x4010 + 8n | CPU_2_PCIE_MEM_WINn_LO/HI | outbound window n's PCIe address |
| 0x4070 + 4n, 0x4080/0x4084 + 8n | WINn_BASE_LIMIT, BASE_HI, LIMIT_HI | outbound window n's CPU range (four windows) |
| 0x402c (BAR1), 0x40d4 (BAR4), the others by Linux's window macros | RC_BARn CONFIG_LO/HI, UBUS_BARn_CONFIG_REMAP (0x40ac, 0x410c) | inbound windows (three on the BCM2711, ten on the BCM2712); the worker derives each window's offset from `set_inbound_win_registers` |
| 0x4044, 0x4048, 0x404c | MSI_BAR_CONFIG_LO/HI, MSI_DATA_CONFIG | the MSI target address (bit 0 of LO is the enable) and match data (0xffe06540 for 32 vectors, 0xfff86540 for 8) |
| 0x4064 | MISC_PCIE_CTRL | PERST# on the BCM2712 (bit moved, active low) |
| 0x4068 | MISC_PCIE_STATUS | port mode (RC or EP), PHY link up, DL active |
| 0x406c | MISC_REVISION | hardware revision (0x0303 and up: the 32-vector MSI block) |
| 0x4204 (0x4304 on the BCM2712) | HARD_DEBUG | SerDes IDDQ (power-down) and CLKREQ handling |
| 0x4300 (0x4400) | INTR2_CPU | the legacy 8-vector MSI block (vectors in bits 31:24) |
| 0x4500 | MSI_INTR2 | the 32-vector MSI block: STATUS 0x0, CLR 0x8, MASK_SET 0x10, MASK_CLR 0x14 |
| 0x8000 | EXT_CFG_DATA | a 4 KiB window onto the configuration space EXT_CFG_INDEX selects |
| 0x9000 | EXT_CFG_INDEX | bus, device, function of the next downstream access |
| 0x9210 | RGR1_SW_INIT_1 | bridge reset (bit 1) and, on the BCM2711, PERST# (bit 0) |

**Sequence** (Linux's order; each wait bounded): assert the bridge reset and (BCM2711)
PERST#; wait 100-200 µs; release the bridge reset; clear SerDes IDDQ; wait; program
MISC_CTRL; inbound windows from `dma-ranges` (on the BCM2711, at most 3 GiB: "The wrapper
around the PCIe block has a bug preventing it from accessing beyond the first 3GB",
`bcm2711.dtsi:580-584`); check the port is a root complex; the MSI target address
(below 4 GiB when the inbound window allows, `pcie-brcmstb.c:1455-1470`); outbound
windows from `ranges` (one 64 MiB window at CPU 0x6_0000_0000 → PCIe 0xf8000000 on the
Pi 4, `bcm2711.dtsi:575-576`); release PERST#; wait 100 ms; poll link-up (PHYLINKUP and
DL_ACTIVE) every 5 ms for at most 100 ms.

**Configuration access, and the hazard.** The root port is at bus 0 device 0 and nothing
else is on bus 0 (an access to bus 0 device ≠ 0 returns nothing). A downstream access
writes bus/device/function to EXT_CFG_INDEX and reads EXT_CFG_DATA + offset. Linux:
"An access to our HW w/o link-up will cause a CPU Abort" (`pcie-brcmstb.c:919-921`, again at 940), so
it checks link-up before every downstream access. For vtr: the STB `config_access` (the
concept in `libraries/platform/pci/include/vtr/pci/pci.hpp:21-22`) checks link-up first
and reports "device gone" when down; the window between the check and the access remains,
so the platform needs an SError policy for this one window (an asynchronous abort
attributed to the root complex marks the link down, not a panic) or the composition
accepts that a surprise link drop is fatal. CFG_READ_UR_MODE makes an unsupported request
read as all ones (not an abort) while the link is up.

**MSI controller.** One GIC line (SPI 148 on the BCM2711) for all MSIs. Revision ≥
0x0303: 32 vectors in MSI_INTR2 (status, clear, mask set and clear); below: 8 vectors in
INTR2_CPU bits 31:24. An endpoint's MSI address is MSI_BAR_CONFIG's target, its data
0x6540 | vector (the match in DATA_CONFIG's upper half). The driver allocates vectors,
writes the endpoint's MSI capability through `pci`, and dispatches by STATUS, clearing
before calling the handler. Which revision the BCM2711 has is not in any source read: the
driver reads MISC_REVISION and handles both.

**The VL805 call.** Pi 4B's USB is a VIA VL805 (vendor 0x1106, device 0x3483) at bus 1
device 0. After a PCIe reset its firmware is gone; on boards without the VL805 EEPROM
(rev 1.4 and later, item 8) the VideoCore reloads it when asked: property tag
NOTIFY_XHCI_RESET 0x00030058 with one word, the device address `bus << 20 | slot << 15
| func << 12` = 0x00100000, then wait 200 µs to 1 ms (`reset-raspberrypi.c:28-58`).
Linux does it from the xHCI driver's probe, after enumeration assigned the BARs and before
the first xHCI register access (`xhci-pci.c:639-642`), and skips the xHCI legacy handoff on
this device (`pci-quirks.c:1276-1286`). VL805 quirks Linux applies (`xhci-pci.c:464-472`):
LPM support, TRB overfetch, 40-bit DMA, broken endpoint-context DCS, avoid DQ on link
TRB, SS bulk-out bug, and the hub TT quirk below firmware 0x0138c0 (config dword 0x50
holds the version). Which of these 13f's `hal/xhci` needs is its decision (0091) to
extend; TRB overfetch alone forces a guard after each ring segment.

**Model.** No QEMU peer: QEMU 11.1.4 has no STB root complex (`hw/pci-host/` has
DesignWare, Xilinx, GPEX and others; `raspi4b` deletes the node). A new model: the
register subset above over `pci::testing::sim_config` (13f's) as the downstream bus; link
training after PERST# release taking a set time (or never: the "no card" case); a
downstream access with the link down faulting (the model records an abort, which the
test asserts never happens); MSI writes from a simulated endpoint matched against
MSI_BAR_CONFIG and DATA_CONFIG, setting STATUS and raising the line; both MSI layouts.
The mailbox model (`hal/bcm2835/tests/firmware_model.hpp`) gains NOTIFY_XHCI_RESET:
answered with the response bit, and a hook that makes the simulated xHCI behind the
model's bridge come alive only after it. QEMU's property channel answers any unknown tag,
this one included, with the response bit set and no data
(`hw/misc/bcm2835_property.c:50,418-430`): harmless on `raspi4b`.

**Tests.** Accept: bring-up with a link, enumeration of a simulated VL805 through the
index/data window, BARs in the outbound window, MSI round trip on both layouts, the
firmware call before the first xHCI access. Refuse: an endpoint-mode port; a link that
never trains (bounded, reported); an inbound window over 3 GiB on the BCM2711; MSI
vectors exhausted. Never: a downstream access with the link down. Fuzz: the configuration
reads and MISC_PCIE_STATUS values (all ones included). Then 13f's xHCI driver on top
against the model.

**To verify on hardware.** Every offset and bit above (none has a public source); the
BCM2711's MISC_REVISION; link training time; the SError on a link-down access and whether
CFG_READ_UR_MODE covers it; the 3 GiB limit; that NOTIFY_XHCI_RESET is needed and
harmless on rev 1.3 boards with an EEPROM; the VL805's firmware version; SSC settings.

**Risks.** The highest of the Pi items: a model built from one driver, an abort on a
racy access, and the xHCI behind it adds VL805 quirks. **Size:** L (root complex M-L,
VL805 call S, xHCI integration M).

## Item 13: GENET v5 and the BCM54213PE PHY

**Sources.** No public description of either. Binding
`Documentation/devicetree/bindings/net/brcm,bcmgenet.yaml` (not fetched). Linux
`drivers/net/ethernet/broadcom/genet/bcmgenet.h` (GPL-2.0-only) lines 25-460,
`bcmgenet.c` (GPL-2.0-only) lines 59-66, 3750-3768 (v5 parameters), 3798-3814 (version
check), `bcmmii.c` lines 60-115 (link), 240-290 (port mode and delays), 300-345 (the delay
inversion); `drivers/net/phy/broadcom.c` (GPL-2.0+) 73-131, 1495-1510,
`include/linux/brcmphy.h` (GPL-2.0) 26-27. U-Boot `drivers/net/bcmgenet.c` (GPL-2.0+; a
small polled driver, a good shape reference, not read here). The tree:
`bcm2711.dtsi:588-603`, `bcm2711-rpi-4-b.dts:206-230`.

**GENET subset.**

- **Blocks** (offsets in the 64 KiB window at 0x7d580000): SYS 0x0000 (REV_CTRL 0x00:
  major in 27:24, where 6 means v5; PORT_CTRL 0x04; RBUF/TBUF flush 0x08/0x0c), GR_BRIDGE
  0x0040, EXT 0x0080 (EXT_PWR_MGMT 0x00, RGMII_OOB_CTRL 0x0c: RGMII_MODE_EN, ID_MODE_DIS
  bit 16, OOB_DISABLE, RGMII_LINK; GPHY_CTRL 0x1c), INTRL2_0 0x0200 and INTRL2_1 0x0240
  (STAT, SET, CLEAR, MASK_STATUS, MASK_SET, MASK_CLEAR at 0x00-0x14), RBUF 0x0300
  (RBUF_CTRL: 64-byte status block enable, 2-byte align), TBUF 0x0600, UMAC 0x0800
  (CMD, MAC address, MIB at 0x400, MDIO_CMD at 0x614: 29 START_BUSY, 28 READ_FAIL, 27:26
  op, 25:21 PHY, 20:16 register, 15:0 data), RDMA 0x2000, TDMA 0x4000, HFB 0x8000.
- **DMA:** 17 rings (16 priority + the default ring 16) each direction; v5 uses 256
  descriptors of three words (length/status, address low, address high: 40-bit) shared by
  the rings; per-ring registers at 0x40 stride (producer and consumer indices, 16 bits,
  wrap at 0x10000 not at the ring size; read pointer, write pointer, start, end, buffer
  size and ring size); DMA_CTRL (enable, per-ring enable), DMA_STATUS (descriptor RAM
  init busy), SCB burst size. Descriptor status: OWN 0x8000, EOP 0x4000, SOP 0x2000,
  length in 27:16; receive errors OV, CRC, RXER, NO, LG; transmit APPEND_CRC.
- **Interrupts:** INTRL2_0 for the default rings (RXDMA_MBDONE bit 13, TXDMA_MBDONE bit
  16, link up/down 4-5, MDIO done/error 23-24); INTRL2_1 for the priority rings. Two GIC
  lines (SPI 157 and 158).
- **Driver shape (pay-for-use):** the default ring only, one receive and one transmit
  ring, as `hal/cadence`'s GEM does; the priority rings parked; MDIO polled or by its
  interrupt; as an `io::packet_device` and `io::event_source`.

**PHY subset.** BCM54213PE, ID 0x600d84a2 matched exactly (mask 0xffffffff;
`brcmphy.h:27`), at MDIO address 1 on the Pi 4B, no interrupt line
(`bcm2711-rpi-4-b.dts:212-216`). Its configuration in Linux is the BCM54210E's
(`broadcom.c:114-131`): the RGMII clock delays through the AUXCTL shadow register's MISC
selector (RXC-RXD skew enable) and the shadow 0x03 clock-alignment register (GTXCLK
delay), then the standard clause 22 negotiation `libraries/net/phy` already does. LEDs
through the tree's `leds` node (optional).

**The delay trap.** The tree says `phy-mode = "rgmii-rxid"`. GENET's driver passes the PHY
the mode as written for `rgmii-rxid` and sets ID_MODE_DIS clear, so the MAC keeps its own
transmit delay while the PHY adds the receive delay (`bcmmii.c:240-290`); for `rgmii` and
`rgmii-txid` it deliberately inverts the mode it passes the PHY ("two mistakes canceling
themselves", `bcmmii.c:300-345`). The model must make a wrong pair visible: the simulated
link carries frames only when exactly one side delays each direction.

**Where the code goes.** `libraries/net/phy`'s README excludes vendor registers. Either a
new vendor component (for example a new hal/broadcom holding GENET, the BCM54213PE's
vendor registers and later the BCM2712 blocks) or a decision widening `phy` to vendor
extensions. The record for item 13 decides; this note recommends the hal component, since
the PHY's registers are only ever needed beside GENET or RP1's GEM on these boards.

**QEMU:** nothing (no GENET model; the node is deleted on `raspi4b`). **Model:** the GENET
register subset, a descriptor engine over a DMA domain (40-bit addresses, OWN handed back,
the 16-bit index wrap), interrupts on INTRL2, MDIO to a BCM54213PE model (ID, shadow and
AUXCTL registers, clause 22 negotiation, the delay check above), fault knobs (a stuck
OWN, a descriptor RAM init that never ends, an MDIO READ_FAIL, a receive overrun). The
packet-device contract suite runs over it; `genet_fuzz` drives the receive descriptors
and status block.

**To verify on hardware.** Every GENET offset; v5's descriptor count and index wrap;
the 64-byte receive status block and the 2-byte alignment; the delay pair at 1000 Mb/s;
the PHY's shadow register numbers; that the firmware leaves the MAC address in the tree
(`local-mac-address`).

**Risks.** High (second of the Pi items): two undocumented parts, and the failure mode
(a gigabit link with no frames) is invisible until hardware. **Size:** L.

## Item 14: the `rpi-4b` composition (inputs only)

The composition is `add-board`'s procedure; what it inherits from the items above: GIC-400
lines from the tree (item 11), GENET with its PHY (item 13), xHCI behind the STB root
complex and the VL805 call (item 12), RNG200 as the entropy source (item 11), the
firmware's `config.txt` (item 9). QEMU `raspi4b` runs it "as far as QEMU models the
board": console, timer, interrupts, GPIO, EMMC2 and the firmware property channel; no
network and no USB (no PCIe, no GENET), so its network test runs only in the twin. A
`raspi4b` run with a vtr tree must expect QEMU to have deleted the PCIe, RNG200, thermal
and GENET nodes, and the image must start without them (each driver absent, reported
once, not waited on). **Size:** M.

## Item 15: BCM2712 (interrupts, clocks, resets, RNG, thermal, SD host; the root complex)

**Sources.** No public BCM2712 manual. The trees (GPL-2.0 OR MIT): `bcm2712.dtsi` lines
45-162 (cpus and caches), 166-169 (PSCI), 190-219 (bus ranges, PCIe rescal, `sdio1`,
`brcmstb-reset`), 271-281 (GIC-400 at 0x107fff9000), 283-290 and 355-365 (L2 interrupt
controllers), 440-585 (`dma-ranges`, three PCIe root complexes, two MIPs);
`bcm2712-ds.dtsi` lines 120-135 (PM, RNG200), 136-262 (pin control and L2 controllers),
269-279 (AVS monitor and thermal), 283-312 (Broadcom IOMMUs), 314-350 (BCM2712 DMA),
394-409 (`sdio2`); `bcm2712-rpi-5-b.dts` (board), `bcm2712-d-rpi-5-b.dts` and
`bcm2712d0-rpi-5-b.dts` (the D0 stepping). Linux drivers (GPL-2.0 unless noted):
`drivers/irqchip/irq-bcm2712-mip.c:16-27,185-195` (GPL-2.0-only),
`drivers/reset/reset-brcmstb.c:22-74`, `drivers/reset/reset-brcmstb-rescal.c:11-45`,
`drivers/mmc/host/sdhci-brcmstb.c:31-51,155-296,445-499` (GPL-2.0-only),
`drivers/clk/bcm/clk-raspberrypi.c` (the firmware clocks), `pcie-brcmstb.c` (as item 12).

**Interrupts.** One GIC-400 (distributor 0x107fff9000, CPU interface 0x107fffa000), SPI
numbers from the tree. Behind it, Broadcom L2 controllers (`brcm,l2-intc`,
`brcm,bcm7271-l2-intc`, `brcm,bcm2711-l2-intc`) for GIO, AON GIO and others: a small
driver (status, set, clear, mask set and clear at fixed offsets; Linux
`drivers/irqchip/irq-brcmstb-l2.c`, GPL-2.0, downloaded but not detailed here). The AON
L2 controller is deliberately not an interrupt controller in the tree: "it will clash
with the firmware monitoring the PMIC interrupt via the VPU" (`bcm2712.dtsi:265-268`):
vtr leaves it alone too.

**MSI.** Three root complexes, three arrangements:

| Port (tree) | Use on the Pi 5 | MSI | Inbound |
|---|---|---|---|
| pcie0 @ 0x1000100000 | not used (disabled) | its own MSI block (`msi-parent = <&pcie0>`) | 64 GiB at PCIe 0x10_0000_0000 |
| pcie1 @ 0x1000110000 | the external FFC connector (NVMe), `pciex1` | MIP1 at 0x1000131000: 8 vectors, GIC SPI 247-254, edge | 64 GiB, plus the MIP's 4 KiB at PCIe 0xff_ffff_f000 |
| pcie2 @ 0x1000120000 | RP1, x4 | MIP0 at 0x1000130000: 64 vectors, GIC SPI 128-191, edge | 4 MiB at 0, 64 GiB at 0x10_0000_0000, the MIP's page |

The MIP (`irq-bcm2712-mip.c:16-27`): RAISE 0x00, CLEAR 0x10, CFGL/H_HOST 0x20/0x30
(edge), MASKL/H_HOST 0x40/0x50, MASKL/H_VPU 0x60/0x70, STATUSL/H_HOST 0x80/0x90,
STATUSL/H_VPU 0xa0/0xb0; Linux unmasks every host vector, masks every VPU one and sets
all to edge at probe (185-195). An endpoint's MSI is a write to the MIP's page at PCIe
0xff_ffff_f000; each vector is its own GIC SPI, so no dispatch register is read. On the
model the MSI is a callback, as 13f's RP1 endpoint layer has it.

**Clocks.** All through the firmware (`raspberrypi,firmware-clocks`): there is no CPRMAN
the ARM may drive. The SD host's clock is `clk_emmc2` from the firmware. The clock tags
are already in `hal/bcm2835`'s `firmware.hpp`; the model answers them for the BCM2712's
clock IDs (the IDs: `include/dt-bindings/clock/raspberrypi,firmware-clocks` or
`clk-raspberrypi.c`, to read).

**Resets.** `brcm,brcmstb-reset` at 0x1001504318 (SW_INIT banks of 0x18 bytes: SET 0x00,
CLEAR 0x04, STATUS 0x08; reset id n is bank n/32, bit n%32; Linux waits 100-200 µs after
a clear, `reset-brcmstb.c:22-74`): the PCIe bridges are ids 42, 43, 44 (bank 1, bits 10-12;
`bcm2712.dtsi:469,506,545`). The PCIe rescal block at 0x1000119500 (START 0x0 bit 0, CTRL
0x4, STATUS 0x8 bit 0; a start, then poll STATUS, `reset-brcmstb-rescal.c:11-45`), shared
by the three ports ("tied to PCIe controller #1 ... turning off PCIe controller #1 prevents
access to the RESCAL", `pcie-brcmstb.c:414-416`).

**RNG and thermal.** The same RNG200 (0x107d208000) and AVS monitor (0x107d542000) as item
11, with the BCM2712's thermal coefficients: item 11's drivers with a second
configuration, no new model.

**SD host.** `brcm,bcm2712-sdhci` (`sdio1` at 0x1000fff000 for the card, `sdio2` disabled
on the Pi 5): a standard SD host register set ("host", 0x260) plus a "cfg" block (0x200):
SDIO_CFG_CTRL 0x0 (31 SDCD_N_TEST_EN, 30 SDCD_N_TEST_LEV: force card presence),
SD_PIN_SEL 0x44 (SD or eMMC pin timing), CQ_CAPABILITY 0x4c (the command queue's timer
frequency), MAX_50MHZ_MODE 0x1ac (bit 31 strap override, bit 0 enable: cleared to allow
tuning speeds). Command queueing (CQE at host + 0x200) on the Pi 5's card. UHS-I SDR104 and
DDR50 in the tree, with the 1.8 V rail on `sd_io_1v8_reg` and card detect on AON GPIO 5
(`bcm2712-rpi-5-b.dts:313-326`; on D0, "SD_IOVDD_SEL" and "SD_CDET_N" are AON GPIOs 3 and
5). The GPIO and pin-control drivers needed for those lines (`brcm,brcmstb-gpio`,
`brcm,bcm2712-pinctrl`) are not in the item's list; it needs at least read and write of
AON GPIO 3 to 5.

**The root complex.** Item 12's driver with the BCM2712 table: HARD_DEBUG at 0x4304,
INTR2_CPU at 0x4400, PERST# in MISC_PCIE_CTRL (active low), ten inbound windows, the
"post setup" SerDes writes for a 54 MHz reference clock (seven MDIO writes and a QoS map,
`pcie-brcmstb.c:1029-1080`), rescal before the bridge, no SSC, bridge kept powered.
Behind pcie2: 13f's RP1 endpoint layer; behind pcie1: phase 12's `nvme` over `pci`.

**Steppings.** C1 and D0 (Pi 5 2 GB and later) differ in pin control (compatibles
`brcm,bcm2712d0-pinctrl` at 0x107d504100 size 0x20, AON at 0x107d510700) and the debug
UART's interrupt (SPI 120 on D0); the firmware picks `bcm2712d0-rpi-5-b.dtb`. Every driver
takes its addresses and interrupts from the tree, so the steppings are two trees in the
twin, not two drivers.

**QEMU:** no BCM2712 machine. The A76 core and the GIC-400 run on `virt`; everything else
is model-only. The 13f note on the IOMMU stands: the BCM2712's IOMMUs are Broadcom blocks,
and RP1's masters bypass them (pcie2 has no `iommus`); `bcm2712-ds.dtsi:307`'s
`dma-iova-offset` "HACK for RP1 masters over PCIe" is the downstream trick for the same
offset 13f's DMA domain models.

**To verify on hardware.** Every BCM2712 offset; the MIP's edge behaviour and the
vector-to-SPI map; the reset ids; rescal's completion time; the SD cfg registers; the
thermal coefficients; which stepping each test board is.

**Risks.** Medium: all Linux-derived, but most blocks are small, and the root complex is
shared with item 12. **Size:** L in total (MIP S, L2 controllers S, resets S, SD cfg S,
root complex configuration M, GPIO and pin control for the SD lines M).

## Item 16: RP1 (the GEM with PTP, the xHCI pair, PIO through the firmware)

**Sources.** [RP1] ch. 5 (USB, p62: Table 85), ch. 7 (Ethernet, from p81: Tables 132 on,
ETH_CFG), 2.2 Table 1 (PIO at 0x40178000 with no chapter); everything 13f's RP1 section
lists for the address map, MSI-X and the DMA domain (drivers-13f.md, "RP1 (Pi 5) against
register models"). Xilinx UG1085 (Zynq UltraScale+ TRM, public) for the GEM's registers
including the 1588 unit, as `hal/cadence` uses. Linux (GPL-2.0): `rp1.dtsi:16-22`
(mailbox), 999-1016 (GEM), 1056-1066 (PIO), 1118-1150 (USB), 1237-1242 (firmware shared
memory), 1330-1334 (firmware node); `drivers/net/ethernet/cadence/macb_main.c:5192-5201`,
`macb.h:93-160,543-610,690-700,847-860`, `macb_ptp.c`; `drivers/firmware/rp1-fw.c:19-140`;
`drivers/mailbox/rp1-mailbox.c:27-110`; `drivers/misc/rp1-pio.c:39-64,1294-1345`;
`drivers/misc/rp1-fw-pio.h:8-50`; `include/linux/rp1-firmware.h`; `drivers/usb/dwc3/core.c`
and `core.h` (not fetched; the DWC3 global registers). QEMU `hw/net/cadence_gem.c`,
`hw/usb/hcd-dwc3.c` (MIT-style licence, Xilinx), `hw/arm/xlnx-zynqmp.c:144-150,441,898-917`.

### The GEM with PTP timestamps (with item 6)

- **What RP1 adds to the GEM `hal/cadence` drives:** GEM_GXL 1p09, 64-bit DMA, 128-bit
  data, RGMII, jumbo frames to 16383 bytes, "IEEE 1588 time stamp unit" ([RP1] ch. 7), and
  an ETH_CFG block at 0x40104000 (Table 133): CONTROL (4 MEM_PD, 3 BUSERR_EN, 2:1
  TSU_INC_CTRL, 0 TSU_MS), STATUS (5/4 illegal AXI bursts, 3 RGMII duplex, 2:1 speed, 0
  link), TSU_TIMER_CNT0-2 (a 94-bit snapshot of the TSU timer: [31:0], [63:32], [93:64]),
  CLKGEN (9 TXCLKDELEN: a delay on RGMII TX clock; 7 ENABLE; 6 KILL; speed override),
  CLK2FC, and INTR/INTE/INTF/INTS (12 TSU timer comparison, 11-2 the PTP event-frame
  detections on receive and transmit, 1 wake-on-LAN, 0 the GEM's own interrupt).
- **The GEM's 1588 registers** (`macb.h:155-160`; UG1085 for the meaning): TISUBN 0x1bc,
  TSH 0x1c0 (seconds 47:32), TSL 0x1d0, TN 0x1d4 (nanoseconds), TA 0x1d8 (adjust), TI
  0x1dc (increment); the event registers at 0x1e0-0x1fc; DCFG5 0x290 (TSU present).
  Linux's RP1 configuration has `MACB_CAPS_GEM_HAS_PTP` (`macb_main.c:5192-5201`), which
  switches the descriptors to the extended form with the timestamp in two more words per
  descriptor (`macb.h:847-860`, `struct macb_dma_desc_ptp`) and a valid bit
  (GEM_DMA_RXVALID, `macb.h:693`).
- **The Pi 5's delays:** `phy-mode = "rgmii-id"` (`rp1.dtsi:1010`): the PHY delays both
  directions, so CLKGEN.TXCLKDELEN stays clear; the PHY is a BCM54213PE at address 1, reset
  on RP1 GPIO 32 for 5 ms (`bcm2712-rpi-5-b.dts:169-181`): item 13's PHY code serves both
  boards.
- **QEMU:** `cadence_gem.c` declares the 1588 registers (`:274-281`) and interrupt bits
  but never runs the timer or writes a timestamp: the ZynqMP GEM on `xlnx-zcu102` runs
  `hal/cadence` but not PTP. The TSU is model-only on both boards.
- **Model:** extend `hal/cadence`'s GEM model with the TSU (a seconds:nanoseconds counter
  advanced by TI and TISUBN in virtual time, TA adjustments, extended descriptors carrying
  the counter at SFD), and an RP1 ETH_CFG model (the snapshot registers, CLKGEN, INTR with
  PTP event bits).

### The xHCI pair (DesignWare USB3 in host mode)

- **Facts** ([RP1] ch. 5): `dwc_usb3` v3.30b, two controllers (usbhost0 at 0x40200000 and
  usbhost1 at 0x40300000, AXI3, 1 MiB each; their APB "cfg" blocks at 0x40160000 and
  0x40164000, atomic, undocumented), xHCI 1.2, each with one USB 2 and one USB 3 port, 64
  slots, four interrupt vectors per controller (RP1 sources 30-34 and 35-39, edge), no
  debug capability, no device mode, no VBUS sensing.
- **Tree** (`rp1.dtsi:1118-1150`): `snps,dwc3`, `dr_mode = "host"`, quirks
  `snps,dis_rxdet_inp3_quirk`, `snps,enhanced-nak-fs-quirk`, the three
  `snps,parkmode-disable-*-quirk`, `snps,axi-pipe-limit = 8`, `snps,tx-max-burst = 8`,
  `snps,tx-thr-num-pkt = 2`, `usb3-lpm-capable`. Each quirk is a bit in a DWC3 global
  register (GUSB3PIPECTL, GUCTL, GUCTL1, GTXTHRCFG, GSBUSCFG) that Linux's
  `drivers/usb/dwc3/core.c` sets; the worker reads that file for the bit positions.
- **What the driver is:** a DWC3 global set-up (core soft reset, GCTL.PRTCAPDIR = host,
  the quirk bits, the PHY configuration) at offset 0xc100 of the block, then 13f's
  `hal/xhci` on the xHCI registers at offset 0 of the same block, over MMIO rather than a
  PCI function. `hal/xhci` is generic over the bus, so this is a second instantiation.
- **QEMU:** `xlnx-zcu102` has two DWC3 controllers with a sysbus xHCI at 0xfe200000 and
  0xfe300000, interrupts from GIC SPI 65 and 70, four interrupters, two slots
  (`hw/arm/xlnx-zynqmp.c:144-150,898-917`; `hw/usb/hcd-dwc3.c` models GCTL with
  PRTCAPDIR and core soft reset, `:90-99`). The tree's `zcu102.dts` has no USB node yet;
  adding one gives the DWC3 host path a QEMU run with a `usb-kbd` or `usb-storage` attached,
  as `xhci_demo.cpp` does on `virt`. The RP1-specific parts (the cfg block, the interrupt
  through RP1's MSI-X) stay model-only.

### PIO as a service of RP1's firmware

- **The host's view** (`rp1.dtsi:1056-1066`, `rp1-pio.c:39-55`): a 0x20-byte block at
  0x40178000 holding only the state machines' FIFOs (TX0-3 at 0x00-0x0c, RX0-3 at
  0x10-0x1c), eight entries deep; four state machines, 32 instructions; DMA through RP1's
  DMA controller, one handshake per FIFO (`RP1_DMA_PIO_CH0_TX` ...). Everything else (the
  program memory, state-machine configuration, clock dividers, pins) is configured by
  messages to RP1's M3 firmware.
- **The message protocol** (`rp1-fw.c:19-101`, `rp1-mailbox.c:27-110`): a 256-byte buffer
  in RP1's shared SRAM at 0x4040ff00 (`rp1.dtsi:1239-1242`). The host writes the
  arguments at word 1, then word 0 = `op << 16 | length`, then rings the doorbell: a set
  of PROC_EVENTS bit 0 in SYSCFG (0x40008000 + 0x08, through the SET alias +0x2000). The
  firmware answers by raising HOST_EVENTS bit 0, which reaches the host as the SYSCFG
  interrupt (RP1 source 58); the host clears it through HOST_EVENTS's CLR alias (+0x3000),
  enabling it in HOST_EVENT_IRQ_EN (0x10). Word 0 then holds the result: bit 31 set means
  a negative error code; otherwise the response length, the response at word 1. Linux
  waits at most one second and serialises transactions with a lock.
- **Operations:** op 0x0000 is success, 0x0001 GET_FIRMWARE_VERSION (a 160-bit version),
  0x0002 GET_FEATURE (a FOURCC → the feature's first op number and op count; op base 0
  means unsupported). PIO's FOURCC is "PIO " (`rp1-fw-pio.h:8`), and its ops are offsets
  from the base: CAN_ADD_PROGRAM, ADD_PROGRAM, REMOVE_PROGRAM, CLEAR_INSTR_MEM, SM_CLAIM,
  SM_UNCLAIM, SM_IS_CLAIMED, SM_INIT, SM_SET_CONFIG, SM_EXEC, SM_CLEAR_FIFOS,
  SM_SET_CLKDIV, SM_SET_PINS, SM_SET_PINDIRS, SM_SET_ENABLED, SM_RESTART,
  SM_CLKDIV_RESTART, SM_ENABLE_SYNC, SM_PUT, SM_GET, SM_SET_DMACTRL, the GPIO ops (INIT,
  SET_FUNCTION, SET_PULLS, SET_OUTOVER, SET_INOVER, SET_OEOVER, SET_INPUT_ENABLED,
  SET_DRIVE_STRENGTH), READ_HW, WRITE_HW, SM_FIFO_STATE, SM_DRAIN_TX (`rp1-fw-pio.h:9-48`,
  with each op's argument layout in its comment). The default DMACTRL is 0x80000100
  (`rp1-pio.c:55`).
- **Model:** a simulated firmware behind the shared-memory buffer and the doorbell:
  GET_FEATURE answering "PIO " with a base the test chooses (never a fixed number: the
  driver must add the base), each PIO op validated (argument length, claimed state
  machine, program fits), errors as negative codes, a late answer and no answer (the
  driver's bound), a second doorbell while one is pending (refused by the driver). The
  FIFOs behind the 0x20-byte block take and give words with the DREQ handshake 13f's RP1
  DMA model consumes. The firmware protocol is "what the device sends", so its answers are
  fuzzed (`rp1_firmware_fuzz`).
- **No QEMU peer.** The RP2350's PIO (`hal/rp2350`) is the same design; its semantics
  inform the model, but the host here never touches PIO registers.

**The firmware precondition.** 13f found Linux refuses RP1 unless its firmware has resized
BAR1. [DOC] adds: by default the bootloader resets the RP1 PCIe controller before starting
the OS (`pciex4_reset=1`), and `enable_rp1_uart=1` "doesn't reset RP1" ([DOC]
`config_txt/boot.adoc`, `enable_rp1_uart` and `pciex4_reset`). The board's AON GPIO 2 is
named "RP1_RUN" (`bcm2712-d-rpi-5-b.dts`). Whether RP1's firmware keeps running across
`pciex4_reset=1`, and what a bare-metal image must do to find it running, is the first
"To verify on hardware" entry for this item; item 9's `config.txt` should set
`pciex4_reset=0` until that is known, inheriting the bootloader's configuration.

**To verify on hardware.** The firmware precondition above; GET_FEATURE("PIO ")'s base
and count on the shipped firmware; the doorbell bit and SYSCFG offsets; the TSU's
increment register values for RP1's TSU clock; the DWC3 quirk bits' effect; that the
USB vectors are edges.

**Risks.** PIO (third of the Pi items: a private protocol, op numbers from run time);
the GEM's PTP (model and driver share UG1085's reading, no QEMU peer); USB lowest (a QEMU
peer exists). **Size:** L (GEM PTP M, DWC3 M, PIO M-L), after 13f's endpoint layer and
RP1 DMA.

## Item 17: the Pi 5's PMIC and RTC through the firmware

**Sources.** [DOC] `computers/raspberry-pi/rtc.adoc` (the battery connector J5, wake
alarms, `POWER_OFF_ON_HALT=1` and `WAKE_ON_GPIO=0` in the bootloader configuration for the
low-power alarm state); Linux `drivers/rtc/rtc-rpi.c` (GPL-2.0 OR BSD-3-Clause) lines
25-160; `bcm2712-rpi.dtsi:40-47` (`raspberrypi,rpi-rtc`, `trickle-charge-microvolt`);
`include/soc/bcm2835/raspberrypi-firmware.h` (GPL-2.0) lines 60-130 (the tags);
`drivers/hwmon/raspberrypi-hwmon.c` (the throttling word); TF-A `rpi3_pm.c:290-298`
(SYSTEM_OFF, SYSTEM_RESET).

**The interface.**

- **RTC:** tags GET_RTC_REG 0x00030087 and SET_RTC_REG 0x00038087, each with two words
  `[register, value]`; registers 0 TIME (seconds since the epoch), 1 ALARM, 2
  ALARM_PENDING, 3 ALARM_ENABLE, 4 BBAT_CHG_VOLTS (the trickle-charge voltage in µV, 0 =
  off), 5 BBAT_CHG_VOLTS_MIN, 6 BBAT_CHG_VOLTS_MAX, 7 BBAT_VOLTS (`rtc-rpi.c:25-35`).
  These become a `time` source (an RTC read at boot, set on request) and an alarm.
- **Power state the firmware reports:** GET_THROTTLED 0x00030046 (already
  `firmware::throttled`), GET_TEMPERATURE, GET_VOLTAGE (the voltage ids), the clock tags.
- **Power-off and reset:** PSCI SYSTEM_OFF and SYSTEM_RESET through bl31 (item 9), not the
  mailbox; NOTIFY_REBOOT 0x00030048 and SET_REBOOT_FLAGS 0x00038064 before a reset, as
  Linux does. The power button is a GPIO key on GIO 20 (`bcm2712-rpi-5-b.dts:402-416`).
- **Out of scope, as the item says:** direct DA9091 access (its I²C pins are AON SGPIO 4-5,
  and the firmware owns its interrupt on AON GPIO 12).

**Model.** `firmware_model.hpp` gains the two RTC tags (a clock in virtual time, an alarm
that sets PENDING, a trickle-charge setting bounded by MIN and MAX, a battery voltage),
with the faults the model already has (no answer, wrong id, short answer). QEMU's property
channel answers these tags with the response bit and no data: the driver must read that
as "not answered" (a length check), which the twin's model also exercises.

**To verify on hardware.** The RTC's epoch and resolution; that SET_RTC_REG of TIME takes
effect at once; alarm wake from SYSTEM_OFF with the bootloader settings; the voltage ids
the Pi 5 firmware supports.

**Risks.** Low: a small, Linux-attested protocol. **Size:** S.

## Item 18: the `rpi-5` composition (inputs only)

`add-board`'s procedure, with the twin and footprint gate. It inherits: PSCI start and the
EL2 entry (item 9), the A76's features (item 10), the BCM2712's GIC, MIP0, resets, rescal
and root complex (item 15), RP1's endpoint layer (13f), GPIO and UART (13f), the GEM with
its PHY (items 13, 16), the DWC3 pair (item 16), the RTC (item 17). No QEMU machine: the
twin is the only whole-board run; the A76 core path runs on `virt`. **Size:** M-L.

## Item 23: the BCM2837's raw OTP registers (a read-only probe)

**What drivers-13f.md established** (its "Raw OTP registers"): the names and offsets at
0x7e20f000 (BOOTMODE 0x00 to INIT_STATUS 0x24) from elinux.org's register page, QEMU's
stub (`include/hw/nvram/bcm2835_otp.h:21-30`, every register unimplemented), the row
layout the firmware tags expose, and decision 0092 keeping raw OTP out. 13k item 23 asks
for the probe anyway, behind a configuration flag, never on the detection path.

**What any other reference says.** One more reference has a register sequence:
librerpi/lk-overlay `platform/bcm28xx/otp/otp.c` (GPL-2.0; an open firmware for the
**VideoCore** side, not the ARM). Its read, as behaviour: CONFIG = 3, a microsecond, clear
CTRL_HI, CTRL_LO, ADDR and DATA, CONFIG = 2 (open); ADDR = row; CTRL_LO = command << 1;
wait for STATUS bit 0 (bit 1 on the BCM2711) up to 1000 µs; CTRL_LO = command << 1 | 1
(start); wait again; read DATA; close with CTRL_HI, CTRL_LO and CONFIG = 0. The read
command is 0; the same file programs fuses with commands 0x1/0x2 (enable and disable
programming; 0x2/0x3 on the BCM2711) and 0xa (program a word), after a bit-select
sequence (0xf, 0x4, 0x8, 0xd).

**What the probe must be.**

- **Read-only by construction:** the only value it may write to CTRL_LO is `0 << 1` and
  `0 << 1 | 1`; it never writes BITSEL or a nonzero CTRL_HI. A static assertion over the
  probe's write list, and a register model that fails the test on any other write.
- **Never concurrent with the VideoCore:** the firmware owns the block and may be using it;
  the probe runs only when the configuration flag asks, once, early, and reports
  inconsistency (two reads of the same row differing) as "unreliable", not as data.
- **Compared, not trusted:** its value is in comparing a raw row with the firmware's
  answer for the same row (GET_CUSTOMER_OTP for rows 36-43, the board revision row);
  agreement is the result phase 15 records.
- **Bounded:** every wait has the 1000 µs bound and a failure suspends, as CLAUDE.md
  requires.

**To verify on hardware.** Whether the ARM can access the block at all (it may be
VideoCore-only and fault); the STATUS bit numbers on the BCM2837; the open and close
sequence; whether the firmware holds the block open; agreement with the firmware's rows.

**Risks.** A wrong guess could program a fuse, which is irreversible: the read-only rule
above is the whole safety case. **Size:** S.
