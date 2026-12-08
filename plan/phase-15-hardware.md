# Phase 15: Physical hardware

The last phase: final bring-up on real machines. Nothing before it depends on hardware,
and everything it brings up has already run on QEMU, in the simulator or on a cloud host.
Its items are independent and done as hardware becomes available. Each one also verifies
the hardware assumptions earlier phases recorded.

- [ ] RP2350: the phase 8 constrained profile on the real chip, plus GPIO.
- [ ] x86-64 bare metal with the first physical NIC drivers.
- [ ] Raspberry Pi 4B and 5: board boot, clocks, interrupts, GENET and RP1 Ethernet.
- [ ] Raspberry Pi 3B: `usb` host and LAN9514 Ethernet.
- [ ] Raspberry Pi Zero 2 W: Wi-Fi or USB Ethernet.
- [ ] ESP32 family bring-up.
- [ ] SD and raw flash drivers.
- [ ] Real-hardware DMA, cache-coherency, interrupt and reset tests.
- [ ] NUMA tuning on a large server.
- [ ] The phase 6c platform checks on a real x86-64 machine: own stack and guard page,
      IST stacks, page permissions, every memory region of a real firmware map.
- [ ] Precision time on real boards (phase 13): PPS capture from a GNSS receiver over
      GPIO or NIC timestamping, real oscillators (crystal, TCXO, OCXO) measured and
      disciplined, NMEA and UBX from a real receiver.

Decision to close: first physical NICs.
