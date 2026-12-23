# 0222: curl with ngtcp2 and nghttp3 as an HTTP/3 peer

- Status: auto-accepted (decided by Claude under the owner's 2026-12-22 delegation of M5's
  suites; implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 11
- Governs: `examples/hello-web/`, `tools/interop/fetch-curl-h3.sh`

## Context
Phase 11's interop item for HTTP/3 (decision 0125 item 12) names curl and aioquic as
the real peers of hello-web's HTTP/3 port; aioquic 1.9.3 is wired (`h3_fetch.py`). The
machine's curl 8.5.0 has no HTTP/3, and no distribution package with it is installed;
`plan/rules.md` "External test evidence" asks for a decision record per external peer:
what it is, its licence, how it is pinned and fetched, and that it never links into a
library.

## Alternatives
- **curl over ngtcp2 and nghttp3**, the HTTP/3 backend curl documents as its main one,
  over OpenSSL 3.5 (whose QUIC TLS API ngtcp2's `crypto_ossl` uses since ngtcp2 1.12).
  Every piece builds from its release archive in the user directory.
- curl over OpenSSL's own QUIC stack (3.3 and later, `--with-openssl-quic`): one library
  fewer, but curl marks it experimental, and ngtcp2 is the stack other HTTP/3 servers
  test against.
- curl over quiche: a Rust toolchain for the same peer.
- A distribution curl built with HTTP/3: needs a system install, which the owner's
  direction leaves to the owner; the user directory needs none.

## Decision
- **curl 8.24.0** over **ngtcp2 1.27.0** and **nghttp3 1.20.0**, with **OpenSSL 3.5.10**
  (the 3.5 LTS series), each release's source archive checked against the SHA-256 GitHub
  records for the asset (its digest field), built by `tools/interop/fetch-curl-h3.sh`
  into `~/.local/opt/curl-8.24.0` (its binary finds its libraries there by its run
  path). Licences: curl's (MIT-like), ngtcp2 and nghttp3 MIT, OpenSSL Apache-2.0.
- `hello_web_linux` finds it at `$VTR_CURL_H3`, else there, and with it GETs the checked
  pages over HTTP/3 alone (`--http3-only`) from 127.0.0.1 and ::1, pinning the key, on one
  connection, and follows Alt-Svc from HTTP/2 to HTTP/3 (`--alt-svc`). Without it that
  part is a skip that the test's exit status reports, never a pass.
- A development tool only: nothing of it is linked into a library, an example or an image.

## Consequences
- The peer moves only by editing the script's versions and digests and rerunning
  `hello_web_linux`.
- The build needs network access once and about five minutes of eight cores; nothing
  after.
- Revisit when the distribution's curl has HTTP/3, or when the CI runners need the peer
  (the build is then a cached step).
