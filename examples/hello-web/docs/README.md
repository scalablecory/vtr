# hello-web screenshots

Taken by `tools/screenshots/screenshots.py` (rerun it to retake them) on 2026-12-24, from hello_web on kvm-x86_64 built at commit a3b2e3a78c6c with uncommitted changes: the display at 1024x600 under QEMU, the error pages in a headless browser 760 pixels wide; under the measurement lock, the 1-minute load 0.07 at the start and 4.53 at the end. Generated: do not edit by hand.

- `event-log.gif` (207774 bytes): The event log on the QEMU display from boot: the status line (address, uptime then UTC, requests, NTP stratum and offset), the lease, mDNS, DNS and NTP, the times stamped ~ from the RTC until the clock moves to NTP's; in live mode, hostname resolution, per-server queries, ensemble acquisition and later refinement; HTTP starts after the first clock adjustment, before refinement. Boot and background convergence play at 4x, driven HTTP at 2x. HTTP/1.1 requests scrolling in interleaved with HTTP/2 ones on one TLS connection (one handshake, then its requests) and HTTP/3 ones over QUIC, JSON GETs and POSTs, a 404, a 400, and the two failing routes in red.
- `event-log.png` (8798 bytes): The animation's last frame, for places that do not animate.
- `error-page-fail.png` (57076 bytes): GET /fail with web::error_page{}: the vtr::failure kind, its code and what(), and the stack trace of the raise.
- `error-page-fail-plain.png` (43034 bytes): GET /fail/plain: an exception of the application's own type, its what() with <, & and " escaped, and the trace of its throw.
- `dashboard.png` (168088 bytes): GET / in headless Chromium after the traffic: the dashboard's clock and NTP sources from /ntp, the clock's stability (ADEV, MDEV and TDEV) from /stability, the server panel from /metrics.js and /metrics, and the live log streamed over SSE from /log, each panel filled by the page's own script.

Capture timing: [capture-timing.json](capture-timing.json) records real boot-to-first-request and response seconds; ensemble readiness is null outside live modes. These are separate from GIF playback times.
