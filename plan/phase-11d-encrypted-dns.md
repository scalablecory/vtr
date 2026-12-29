# Phase 11d: Encrypted DNS in hello-web

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

M7 (the owner, 2026-12-17; `plan/milestones.md`, "The milestones after M4"): EDNS(0),
DNS over TLS, DNS over HTTPS and DNS over QUIC, used by hello-web's resolver (NTP server
names among them) and shown on its dashboard. Split from phase 11 on 2026-12-17, when
the phases were aligned with the milestones: the protocol items moved here word for
word; the integration item is new.

It follows M5 and M6. DNS over TLS runs on `tls`'s client stream, DNS over HTTPS on
phase 11's HTTP/2 client, and DNS over QUIC on phase 11's `quic`; all three are M5's.

Exit criteria: hello-web resolves its NTP servers over each encrypted transport on
every host it builds for, its dashboard shows it, and each protocol library meets
`plan/rules.md` ("What implemented means").

## Items

- [ ] hello-web's resolver on encrypted DNS: the hosts resolve the NTP server names, and
      any other name hello-web looks up, over DNS over TLS, HTTPS or QUIC, the transport
      and the upstream servers chosen by configuration. Each transport is an argument to
      `web::run`, so `hello_web`'s footprint gates price it and hello.cpp stays one
      screen. The dashboard (12g's (i)) shows the transport in use, the upstream
      servers, and each query's answer or failure. Tested on the QEMU test and in the
      twin, against a simulated upstream for each transport.
  - [ ] Claude's reading (2026-12-28, `platforms/web-host` read for it): how DNS over TLS
        gets in. A host has no `net::network`, so `dns::over_tls` does not fit it as it
        is. Each host makes a `dns::resolver<Sockets, exec::executor, 4>` over its stack's
        sockets (`linux/include/vtr/web/app.hpp`, `uefi/include/vtr/web_host/`
        `uefi_routes.hpp`), puts `lease_resolver`, `listed_resolver` or
        `reported_resolver` around it, and gives that to its `dns::connector` and its NTP
        part. The kept connections take the place of `Sockets`, so those wrappers and the
        dashboard's reports stay. They need `loop()`, `connect()`, `entropy()`, a clock
        and the authorities, which each host has in another shape: an adapter of some
        twenty lines for each. The servers are then fixed: `lease_resolver` and
        `listed_resolver`, which follow DHCP, are left out in this mode. The host's clock
        is set by NTP, whose servers are names: the first one has to be asked for by
        address, or by name in the clear, and that shown.
- [x] Security: lookups of one name at once share one question, in the finished resolvers
      (decision 0281, item 5), so a forger's chance (RFC 5452 5) is that of one lookup. A
      guide's reader had measured 100 queries for 100 lookups of one name. A
      `dns::resolver` that a program builds itself has none of this (0281, item 7).
- From phase 11 (2026-12-17):
  - [x] EDNS(0) (RFC 6891) in `dns`, beside the TCP fallback, and DNS over TLS (RFC 7858,
        RFC 8310's Strict profile) for every program with a network: `dns::over_tls`
        (`dns-over-tls`, decision 0284; GAP-5). Run at the close (2026-12-28), in place of
        the whole gates: the 24 new mutation entries (all killed), lint with clang-tidy,
        the 8 test programs of both on linux-asan, the release and link-probe steps for
        `dns-over-tls`, and quick tests of `network`, `net-config` and `ntp-keeper`.
    - [ ] Two rewritten mutation entries of `net-config` (102, 106) have never run.
    - [ ] partial: RFC 8310 9's resumption of a session (MUST), for which `tls-connect`
          has to give out a ticket (TFD-1).
    - [ ] partial: RFC 8310 9's raw public keys (MUST), or a pin of the server's key,
          for which `tls` has nothing (TFD-2).
    - [ ] The first numbers of `dns_over_tls_bench`, on a quiet machine, into the README.
    - [ ] `over_tls` on Windows' own network has compiled and linked, and asked no server:
          a trial of `clinic.cpp` was ended by the tests' guard (`iocp_loopback_only.cpp`)
          when the ordinary resolver bound its first socket. A test needs `ASKS_NAMES`,
          and a TLS name server on Windows' loopback, which there is none of:
          `private_server` runs on the made-up network, and `clinic.py` in a Linux network
          namespace.
  - [ ] DNS over HTTPS (RFC 8484) on the HTTP/2 client, and DNS over QUIC (RFC 9250) on
        `quic` (GAP-5).
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37) for EDNS(0) and the
      three encrypted transports, each landing with its protocol. Claude's reading
      (`research/protocols/test-suites.md`, section 6): no suite tests a DNS client over
      any of them; ISC's EDNS compliance tester and dnsperf test servers. The evidence is
      a real upstream for each transport and a behaviour checklist.
  - [ ] Claude's reading: Unbound as the upstream peer for DNS over TLS, HTTPS and QUIC
        (a second, such as dnsdist or AdGuard dnsproxy, where Unbound lacks one), in the
        namespace lab. Until one is installed, DNS over TLS runs against OpenSSL in front
        of dnsmasq (`clinic_runs`), and EDNS against dnsmasq (`dnsmasq_test.py` of
        `dns-linux`).
  - [ ] Claude's reading: a behaviour checklist from surveying the tests of Stubby
        (getdns), systemd-resolved, Unbound's forwarder and dnscrypt-proxy.
- From phase 12c, External test evidence (plan/rules.md, GAP-35 to GAP-37), as catch-up for the libraries declared since M1:
  - [ ] Claude's reading (`research/protocols/test-suites.md`, section 4): TLS-Anvil
        against `tls`'s client, the only maintained suite that tests a TLS client
        (tlsfuzzer and testssl.sh test the server). Here, where DoT and DoH first ship a
        TLS client (moved by dependency, decided by Claude under the owner's 2026-12-22
        delegation). Each test class a ctest test under a minute at the lowest strength
        that runs every template once, in the last-line tier within its budget; each
        failure a finding; no scheduled job outside the tiers.
- From phase 11, The QUIC interop runner (decision 0221):
  - [ ] The vtr client role: quic's client does not do the runner's client cases (a
        request list, downloads), so only the server is tested.
    - [ ] The NSS key log the client role needs: an opt-in tls feature, +0 for programs
          that do not select it, writing SSLKEYLOGFILE lines to a sink the caller
          passes in, tested against RFC 8448's secrets.
