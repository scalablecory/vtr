# Phase 12b: Operability and hardening

Split from phase 12 (the owner, 2026-12-13). It is part of M5. Its image-update and
configuration items use phase 12's `fat` and raw flash.

- [ ] Production operability: crash dumps, watchdogs, graceful drain, image update and
      rollback, configuration and secret provisioning. The mechanisms behind these
      outcomes (GAP-18, GAP-19):
  - [ ] Diagnostics out:
    - a pcapng writer fed by the stack's frame path;
    - remote logging (RFC 5424 syslog over UDP and over TLS), a sink of 12d's `log`;
    - an Azure Application Insights exporter and an OpenTelemetry (OTLP/HTTP) one, both
      `log` sinks, and both needing `json` and the HTTPS client (the owner, 2026-12-14:
      the sink concept must allow them);
    - metrics in OpenMetrics text over the HTTP server;
    - a GDB remote serial protocol stub, for the boards in phase 15, where QEMU's
      gdbstub is gone. It is tested on QEMU over a serial port.
  - [ ] `telemetry` histograms and tracing (architecture sections 5 and 12; GAP-7).
        Latency distributions can't be built from counters alone, and the soak and
        overload items below want them.
  - [ ] Images in:
    - a signed image format with verification (decision record first);
    - an update pulled over HTTP(S) into an A/B slot, with rollback;
    - TFTP (RFC 1350), UEFI HTTP boot and PXE tooling for network boot.
  - [ ] Configuration and certificates in:
    - a persistent configuration store on `fat` and on raw flash;
    - an ACME client (RFC 8555; needs `json`, JWS and the HTTPS client), so a device
      can provision its own certificate.
- [ ] Slow-sender and connection-exhaustion defence (scheduled by the owner, 2026-12-07;
      decision 0022 left it unscheduled): per-peer connection caps, head and body
      timeouts that tighten as slots fill, eviction of the slowest connection under
      pressure, counters for each. The simulated twin's `m1_sim_exhaustion` case becomes
      the acceptance test: service continues for other peers while slow ones hold on.
- [ ] Post-quantum hybrid key exchange (GAP-6; moved from phase 10 on 2026-12-13, since
      it does not gate M4: a server without it negotiates X25519). First check the IANA
      registry for X25519MLKEM768's code point and the draft's status. If it is
      confirmed, add ML-KEM-768 (FIPS 203, with the constant-time check) to `crypto` and
      the hybrid group to `tls`.
- [ ] Soak, overload-recovery and leak tests across the integrated platform, including
      the 24-hour soak of the M1 composition deferred from M1b (owner, 2026-12-07);
      `tools/soak/summary.py` reads the result.

Decisions to close: deployment and operations.
