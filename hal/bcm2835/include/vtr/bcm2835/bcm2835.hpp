// BCM2835-family peripheral drivers (the BCM2835, BCM2836 and BCM2837 of the Pi 1 to 3
// and Zero 2 W; the BCM2711's legacy blocks), each over a regs bus and tested against a
// register model (tests/models.hpp) and on QEMU's raspi3b:
//   intc.hpp          BCM2835 interrupt controller, BCM2836 per-core local controller
//   system_timer.hpp  1 MHz system timer, a second clock and timer
//   aux_uart.hpp      AUX mini UART
//   mailbox.hpp       VideoCore mailbox and the property buffer (untrusted response)
//   firmware.hpp      property calls: board revision, memory split, clocks, power, MAC
//   rng.hpp           hardware RNG as an entropy source
//   pm.hpp            watchdog, reset and power-off
// Addresses, interrupts and clocks come from the device tree (none is a constant here):
// offsets in these headers are from each block's `reg`.
#pragma once

#include <vtr/bcm2835/aux_uart.hpp>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/intc.hpp>
#include <vtr/bcm2835/mailbox.hpp>
#include <vtr/bcm2835/pm.hpp>
#include <vtr/bcm2835/rng.hpp>
#include <vtr/bcm2835/system_timer.hpp>
