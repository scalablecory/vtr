# 0103: HTTPS for a route table: an argument to `web::run`, served by the host

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-14
- Phase: 12d
- Governs: `platforms/web-host/`, `examples/web-app/`, `examples/hello-web/`,
  `tests/hello-minimal/`

## Context
A web application is one file that calls `web::run<Api>(state...)` and builds on every
web host (Linux, UEFI, the twin; `platforms/web-host/README.md`). Until now HTTPS was
hand-written per composition: `examples/web-app/https.hpp` (the two accept loops, the
connection budget shared by ports 80 and 443, the TLS slots, the handshake deadline),
`uefi.cpp`'s DRBG, key and clock, and `linux_tls.hpp`'s file loading, with a copy of the
legacy-stream shim in `examples/https`. A route-table application could not ask for HTTPS
at all. The plan item left open how it asks: a config field, or a second route table.

Forces:
- One table served on both schemes, not two copies (the plan's constraint): a handler
  does not care which port a request came in on.
- Pay-for-use: an application without HTTPS links no TLS, X.509, DRBG or cryptographic
  code (the footprint gates `m1_forbid_tls` and `hello_web`'s).
- Secrets: the private key and the certificates have no default; the DRBG and every
  seed come from the platform's entropy, which the host owns.
- The application file names no host type (no UEFI NIC, no io_uring listener).

## Alternatives
- **A second route table** (`web::run<HttpApi, HttpsApi>`). It allows different routes
  per scheme, which no application here wants, and doubles the router's code for the
  usual case of one table on both; the constraint rules it out unless both are one type,
  which is then the argument below in a worse shape.
- **A field of a config struct every application passes** (`web::run<Api>(config{...},
  state...)` with `std::optional<credentials> https`). A runtime choice: every
  application would link the TLS server for the branch it never takes, which breaks
  pay-for-use, and a `std::optional` field is not free (CLAUDE.md).
- **A template flag** (`web::run<Api, web::with_https>`), with the credentials from the
  host (a compiled-in header named by the build on UEFI, files on Linux). It keeps the
  key out of the application file, but makes every host invent its own credentials
  source and the application cannot say which certificate it serves.
- **An argument of its own type** (chosen): `web::run<Api>(web::https{credentials},
  state...)`. The type selects the overload at compile time, so an application that does
  not pass one never instantiates the TLS server; the credentials are a field with no
  default; the host supplies the rest.

## Decision
- **1. The request**: an application asks for HTTPS by passing a `web::https` to `run`:
  `web::run<Api>(web::https{.credentials = ...}, state...)`. The type and the host's part
  for it are declared by `<vtr/web/https.hpp>`, which an application includes only when it
  asks; without it no TLS header is reached. Amended by 0104 (items 1 to 3): `web::https`
  is one host option among others, passed anywhere among the state, and each host has one
  `run`, not an HTTPS overload.
- **2. Credentials**: `web::tls_credentials` holds the certificate chain (DER, leaf
  first, then its intermediates) and the leaf's P-256 private key (a 32-byte big-endian
  scalar). It has no default constructor, and `web::https` no default for it, so a
  request without credentials does not compile. Both must outlive the server (an image's
  constants, or a host's loaded files). The host builds the signer from the scalar, wipes
  its copy, and refuses a key that is not the leaf's.
- **3. One table, both schemes**: the host serves the one router on its HTTP port and on
  `web::https::port` (443 by default; the Linux host's `--https-port`), under one
  connection budget: each port is guaranteed a reserve, so a flood on one does not starve
  the other.
- **4. The host owns the TLS server**: the accept loops, the budget, the TLS slots (fixed,
  no heap), the handshake deadline and the counters are
  `web_host::https_server` (`platforms/web-host/common`), which every host and any
  composition that serves more than a route table (examples/web-app) use. The DRBG comes
  from the host's entropy source (RDSEED/RDRAND or RNDR on UEFI, getrandom(2) on Linux,
  the environment's seed in the twin); the TLS clock is the host's (tickets are off, so
  nothing a client sees depends on it).
- **5. File credentials are the Linux host's**: reading a chain and a key from files, and
  refusing bad ones before anything is opened, is `<vtr/web_host/linux_tls.hpp>`; an
  application process on Linux that loads its credentials from files uses it.

## Consequences
- An HTTP-only application carries no TLS code: `hello_web`'s footprint gate forbids it,
  as `m1_forbid_tls` does for web-app's plaintext images.
- web-app keeps only its credentials (the headers, `credentials_check.hpp`,
  `credentials.cmake`); its TLS images use the host's server.
- Revisit if an application needs different routes per scheme (a predicate on the scheme
  would be cheaper than a second table), or HTTP/2 on a route table (ALPN "h2" is served
  by `examples/https` only: `web_host::https_server` answers HTTP/1.1 and offers no ALPN).
- A route-table application on Linux takes its credentials from its own file (as on
  UEFI); the Linux host does not yet read `--tls-chain` and `--tls-key` for it.

## Evidence
- 2026-12-14: `hello_web_https_twin` serves hello-web's table on HTTP and HTTPS from one
  router; the web-app's TLS tests (`m1_uefi_https*`, `m1_sim_https*`,
  `m1_linux_sockets_https`) pass unchanged on the host's server. Sizes are in the plan
  item (12d, "TLS").
