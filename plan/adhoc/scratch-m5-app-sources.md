# Scratch: web application, hosts and images wait for HTTP buffers

Base 20264058. Removed before the report. Steps 1 (budget, roots, trials, recovery) and 3
(the native read) are done; the lead answered step 1's questions.

Step 2, as the lead approved it:

1. `web::buffer_waits{}`, opt-in, on the Linux, UEFI and simulated web hosts, for HTTP and
   HTTP/1.1 over TLS. HTTP/2 connections keep their own behaviour; the docs say so.
2. Shipped images do not select it and match the base (sections, sized symbols, frames).
3. A waiting host's `write_timeout` is `body_timeout` plus the `write_timeout` it would
   otherwise have. If an application can set it, never override silently: refuse a
   `write_timeout` not longer than `body_timeout`, by name, or report it at start-up. A
   host-level test that a stalled upload gets its 408, and a mutant for the derivation.
4. `linux_sockets.cpp` only within its existing footprint budgets; otherwise a test variant.
   One web-app twin.
5. A small no-OS program selecting the option, under QEMU: exhaustion, recovery and expiry.
6. Left as sub-items, worded "do not select waiting": TAP, kernel GEM, Raspberry Pi boards,
   the web app's UEFI images. Also page-heap publication (say what is not woken), and the
   `finish` funnel's saving, marked an estimate (do not do it now).
7. A test pins: no lease outstanding, pages back, the waiter stays to its deadline and is
   closed. The option's documentation says it.
8. Decision 0123, `auto-accepted` once implemented: opt-in, costs, timeout rule, recovery
   limit, why off by default.
