# hello-web screenshots

Taken by `tools/screenshots/screenshots.py` (rerun it to retake them) on 2026-12-18, from hello_web on kvm-x86_64 built at commit 80f7b5f61a46: the display at 1024x600 under QEMU, the error pages in a headless browser 760 pixels wide; under the measurement lock, the 1-minute load 1.43 at the start and 1.17 at the end. Generated: do not edit by hand.

- `event-log.gif` (386893 bytes): The event log on the QEMU display from boot: the status line (address, uptime then UTC, requests, NTP stratum and offset), the lease, mDNS, DNS and NTP, the times stamped ~ from the RTC until the clock moves to NTP's; in live mode, hostname resolution, per-server queries, ensemble acquisition and later refinement; then HTTP/1.1 requests scrolling in interleaved with HTTP/2 ones on one TLS connection (one handshake, then its requests), JSON GETs and POSTs, a 404, a 400, and the two failing routes in red.
- `event-log.png` (10834 bytes): The animation's last frame, for places that do not animate.
- `error-page-fail.png` (61866 bytes): GET /fail with web::error_page{}: the vtr::failure kind, its code and what(), and the stack trace of the raise.
- `error-page-fail-plain.png` (46772 bytes): GET /fail/plain: an exception of the application's own type, its what() with <, & and " escaped, and the trace of its throw.
- `dashboard.png` (148551 bytes): GET / in headless Chromium after the traffic: the dashboard's clock and NTP sources from /ntp, the clock's stability (ADEV, MDEV and TDEV) from /stability, the server panel from /metrics.js and /metrics, and the live log streamed over SSE from /log, each panel filled by the page's own script.

Live capture: real pool.ntp.org peers and time.local through byte-for-byte UDP relays; DHCP and mDNS remain in the isolated lab. Peer addresses, request counts and the final /ntp response are in [ntp-capture.json](ntp-capture.json). No automatic live retries. Retake with `tools/screenshots/screenshots.py --live-ntp` (or `--lan-tap IFACE` on a prepared LAN).
