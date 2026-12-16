LOG-3 plan (scratch; removed before the report)

Consoles the drain writes: only the UEFI web host's (platforms/web-host/uefi host_log.hpp):
COM1 16550 on x86_64-uefi, PL011 on aarch64-uefi. The kernel boards' consoles (aux UART,
Cadence, CMSDK, RP2350) carry no log drain; out of scope, stated.

1. Hazard text: log README and the UEFI host README (first commit).
2. HAL: a non-blocking `try_write` per console: 16550 fills up to 16 bytes when LSR.THRE;
   PL011 while !FR.TXFF. Separate TU, so an image that does not call it links none of it.
3. Host: the console becomes a sending sink (paced console): formats the line, writes what
   the FIFO takes, pauses one FIFO drain time (16 bytes at 115,200 baud) while it is full;
   a line that makes no progress for a bound drops its rest and counts.
   No interrupt-driven transmit: x86 has no I/O APIC driver, and a THRE interrupt comes at
   the same rate as the paced timer.
4. QEMU test: serial over a TCP chardev whose reader stops; HTTP requests (each a log line)
   answered with bounded latency while the reader is stopped; reader resumes, the drop
   notice is read. x86_64 and aarch64 (probe PL011 TX backpressure in QEMU 11.1.4 first).
5. Footprint: hello_minimal 0; hello_web estimated under 1 KB; measured with
   footprint.py diff --symbols at the first build.
