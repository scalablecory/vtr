# Phase 12b: Operability, hardening and security

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

What it takes to run a vtr service for years: to look into it, to update it, to configure
it, and to keep it safe. The image-update and configuration items use `fat` and 13f's raw
flash.

**Reached when** every item below is done, or closed by the lead with its reason; and what
deployment and operations leave to decide has its decision records.

## Items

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
  - [ ] Aspire support (the owner, 2026-12-14): a vtr application runs as a resource of an
      Aspire AppHost, and its logs, traces and metrics show in the Aspire dashboard.
  - [ ] First, a short research note (`research/`) checked against Aspire's current
        documentation. It records:
        - what Aspire gives a non-.NET resource: the endpoint and port variables, the
          service-discovery variables, `OTEL_EXPORTER_OTLP_ENDPOINT`,
          `OTEL_SERVICE_NAME` and `OTEL_RESOURCE_ATTRIBUTES`, health checks;
        - which OTLP transports and encodings the dashboard accepts (gRPC, HTTP with
          protobuf, HTTP with JSON);
        - how a QEMU image can be a resource, as an executable that launches QEMU with
          its forwarded ports.

        Then a decision record (a proposal until the owner accepts it) settles the
        transport. The OTLP exporter in "Diagnostics out" above is the shared part.
  - [ ] The Linux host reads Aspire's variables:
        - its listening port and its upstreams' addresses (service discovery), as
          `web::run`'s options;
        - the OTLP endpoint and service name, which turn on the OTLP sinks for 12d's
          `log` and for `telemetry`'s metrics and traces.

        With none of them set, nothing changes and nothing is linked (pay-for-use).
  - [ ] The image does the same through its configuration (12b's configuration store,
        or the command line QEMU passes to it), exporting over the native stack.
  - Health endpoints in `web` moved to phase 12d's `web` item (2026-12-14).
  - [ ] An example AppHost in `examples/` that runs hello-web's Linux process and its
        image side by side. It is a dev tool, not runtime code: the .NET SDK is in place
        here, and adopting it needs a decision record (CLAUDE.md, "From scratch").
  - [ ] A ctest test (label `aspire`, skipped where the SDK or the dashboard is missing)
        that starts the standalone dashboard container, runs hello-web against it, and
        reads back through the dashboard's API the log records, a request's trace and a
        metric.
  - [ ] Images in:
    - a signed image format with verification (decision record first);
    - an update pulled over HTTP(S) into an A/B slot, with rollback;
    - TFTP (RFC 1350), UEFI HTTP boot and PXE tooling for network boot.
  - [ ] Configuration and certificates in:
    - a persistent configuration store on `fat` and on raw flash;
    - an ACME client (RFC 8555; needs `json`, JWS and the HTTPS client), so a device
      can provision its own certificate.
  - [ ] Certificates from Let's Encrypt in the web framework (the owner, 2026-12-17). A
    decision record first. Parts:
    - an `acme` library (RFC 8555): account key and registration, orders,
      authorizations, the HTTP-01 challenge (RFC 8555 8.3) answered by the host's own
      server on port 80, finalization with a CSR (x509's writer), and download; JWS
      signing (RFC 7515) with the account key; the nonce, retry and rate-limit rules
      (`Retry-After`, `badNonce`); tested against a local ACME server (Pebble, Let's
      Encrypt's test server) and its fuzzed parsers per the untrusted-input rule;
    - `web::run` takes ACME in place of the self-signed certificate (an option beside
      `web::https`, naming the domain and directory URL; staging by default): the host
      serves the challenge, starts HTTPS with the issued certificate, and renews before
      expiry (RFC 8555's `renewalInfo`, ARI, when offered; otherwise at two thirds of
      its life);
    - certificate events: a subscription other parts take (the TLS server's
      configuration, an HTTP/3 listener, the dashboard), each told when a certificate
      is issued, renewed or fails, so a new certificate takes effect without a
      restart and live connections finish on the old one;
    - persistence: the account key, the certificate and its chain cached in the
      configuration store above, so a reboot loads them and fetches only when renewal
      is due or the cache is missing or invalid; the private keys stored as the store's
      secrets rule says;
    - the no-OS hosts need a wall clock before validating (NTP, part (b)) and entropy
      for the keys; a test of the whole flow on the twin and on QEMU against Pebble.
- [ ] `telemetry` histograms and tracing (architecture sections 5 and 12; GAP-7).
        Latency distributions can't be built from counters alone, and the soak and
        overload items below want them.
- [ ] Slow-sender and connection-exhaustion defence (scheduled by the owner, 2026-12-07;
      decision 0022 left it unscheduled): per-peer connection caps, head and body
      timeouts that tighten as slots fill, eviction of the slowest connection under
      pressure, counters for each. The simulated twin's `m1_sim_exhaustion` case becomes
      the acceptance test: service continues for other peers while slow ones hold on.
- [ ] Soak, overload-recovery and leak tests across the integrated platform, including
      the 24-hour soak of the M1 composition deferred from M1b (owner, 2026-12-07);
      `tools/soak/summary.py` reads the result.

### Security

TLS and crypto work has no other open phase once phase 10 closed (the owner,
2026-12-14; `plan/reviews/2026-12-14-plan-reorganization.md`, change 5). The items after
the first moved word for word at phase 10's close
(`plan/reviews/2026-12-14-phase-closures.md`).

- [ ] Post-quantum hybrid key exchange (GAP-6; moved from phase 10 on 2026-12-13, since
      it does not gate M4: a server without it negotiates X25519). First check the IANA
      registry for X25519MLKEM768's code point and the draft's status. If it is
      confirmed, add ML-KEM-768 (FIPS 203, with the constant-time check) to `crypto` and
      the hybrid group to `tls`.

- From phase 10, the crypto review's `crypto_ct_test_O2`, `_Os` and `_limb32` item:
  - [ ] the AArch64, Cortex-M33 and RV32 builds checked, once valgrind or an
        equivalent runs on them;
- From phase 10, P10T-5: tests that fail when a secret is not wiped.
  - [ ] A test of the server's `c_ap_` wipe (none yet: the same secret stays in its
        read key until a KeyUpdate).
- [ ] Interoperability testing, fuzzing and an independent security review before any
      production claim.
- From phase 10, the M4 review's "`linux_tls.hpp` wipes the key scalar":
  - [ ] A test that observes these wipes (none can today: they are `crypto::wipe`'s
        volatile stores).

### Carried over from phase 12

Moved word for word at phase 12's close (the owner, 2026-12-14).

- From phase 12, `exfat`:
  - [ ] Linked into a bootable image and run on QEMU (storage-demo uses fat; a
        freestanding instantiation compiles and needs only memcpy, memset, memcmp,
        memmove, strlen).
