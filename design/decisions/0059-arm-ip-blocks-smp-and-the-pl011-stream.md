# 0059: Shared Arm IP blocks, every core on the kernel-image boards, and the PL011 stream

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: 13b
- Governs: `hal/aarch64/`, `hal/arm/`, `platforms/aarch64-kernel/`

## Context
Phase 13b asks for the GIC-400 on real-board wiring (the Raspberry Pi 4's and the
ZynqMP's), wired interrupts through `bind_irq`, SGIs, every core started on the
kernel-image boards (decision 0047: no UEFI, no PSCI on the Pis), a coherent-memory test
on all of them, and the PL011 with interrupts and a byte stream. The GICv2 and PL011
drivers lived in `hal/aarch64` with the UEFI `virt` machine as their only user; phase 9's
move trigger (no open items left there) has fired.

## Alternatives
1. **Keep the drivers in `hal/aarch64`.** Every Arm board would depend on the AArch64
   machine layer to reach a UART; a Cortex-R or 32-bit board with a GIC-400 could not.
2. **`hal/arm` (chosen)**: Arm IP blocks (GICv2 and its v2m frame, PL011) as a header-only
   driver component over `regs` buses, namespace `vtr::arm`; `hal/aarch64` keeps the
   machine (vectors, tables, exception levels, the cores) and uses them.
3. **A doorbell per mechanism in the platform**: each board its own inter-core wakeup.
   Two of the four machines have only the GIC, one only the BCM2836 mailboxes; the
   machine layer needs one notion either way.

## Decision
Alternative 2, and:
- **The doorbell is a word per core plus one interrupt.** `interrupt_core(core, line)`
  sets the line's bit in the target's `doorbell` word (atomic OR, release), then raises
  SGI 0 (GIC) or BCM2836 mailbox 0 (`machine_description::wake`). The target's handler
  moves the word into its interrupt sink. One SGI for every line keeps the 16 SGIs free
  and the payload independent of the GIC's eight-CPU target list.
- **Wired lines**: the binding's `<0 n flags>` is SPI `32 + n`; `bind_spi` routes it to
  the binding core and enables it; a level line is masked when it fires and unmasked by
  `rearm_irq` once the driver has serviced the device (so a level source cannot storm
  the core between the interrupt and the task that services it). Up to 32 wired lines.
  Since decision 0237 the driver's next wait on the line unmasks it, and a level line is
  bound by `bind_level_spi`.
- **Starting cores**: the tree's `enable-method`. `psci` (virt by HVC, the ZynqMP by SMC,
  from the `/psci` node's `method`) calls CPU_ON; `spin-table` (QEMU's raspi boards: the
  core spins on `cpu-release-addr`, entered at EL2) writes the entry address there,
  cleans it to the point of coherency and wakes the core with SEV. The entry drops from
  EL2 to EL1 as the boot core's does; a core entered at EL3 parks. A release address
  outside the identity map is reached through a one-page device window.
- **The PL011 stream**: `pl011::port` owns two byte rings and runs from the UART's
  interrupt (the caller's task calls `poll` when its line fires); `stream` is an
  `io::byte_stream`. `shutdown_write` sends a BREAK once the transmitter has drained, and
  a received BREAK is end of file: a serial line has no other in-band end, and a BREAK
  cannot be confused with data. Bytes after it are dropped and counted until the next
  `connect`. Characters with framing or parity errors are dropped and counted, not
  delivered. Without room in the receive ring the receive interrupts are masked, so the
  FIFO and the peer's flow control (when wired) hold the rest instead of an overrun.
  A transmission starts by writing the FIFO, not by unmasking the transmit interrupt,
  which the PL011 raises only on the FIFO crossing its level.

## Consequences
- `hal/arm` is a driver component with its own tests, fuzz target and footprint gate;
  `hal/aarch64` depends on it. This amends decision 0025's kinds: a `machine` component
  may depend on `driver` components (`tools/check-deps/rules.json`), because on Arm the
  interrupt controller and the console the machine layer runs are IP blocks, not CPU
  state. A driver still may not depend on a machine.
- The single-core profile pays for the doorbell word and one enabled SGI; the cross-core
  path (the atomic OR and the SGI) is only reached through `interrupt_core`.
- The PL011's DMA (PL080 or the BCM2711 DMA) is not used: QEMU models neither for the
  PL011, so it is recorded as not supported.
- A received BREAK ending the stream means a peer that sends BREAK for another purpose
  (a SysRq) ends it too; such a peer is out of scope.
