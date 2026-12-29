# security

Cryptography, certificates and TLS 1.3, written from the standards for the project's
HTTPS and QUIC. Each library's README cites the decision records behind it.

| Library | What it is for |
|---|---|
| [`crypto`](crypto/README.md) | The primitives: hashes, MACs, KDFs, AEADs, key exchange, signatures, HMAC-DRBG |
| [`passwords`](passwords/README.md) | The passwords of a server's users, kept and checked between its other work |
| [`secrets`](secrets/README.md) | A program's key or password in a file of its user's own, and a passphrase typed without showing it |
| [`x509`](x509/README.md) | X.509 certificates and certification path validation; names no algorithm |
| [`x509-crypto`](x509-crypto/README.md) | A signature verifier for `x509` on `crypto`, for callers that want one ready-made |
| [`tls`](tls/README.md) | TLS 1.3 client and server, sans-I/O: the caller moves bytes in and out |
| [`tls-stream`](tls-stream/README.md) | TLS over any `io::byte_stream`, as an `io::byte_stream` |
| [`tls-connect`](tls-connect/README.md) | A secure connection to a server by its name, as one object with all its memory |

## How they depend on each other

`a <- b` means b depends on a:

```text
crypto <- x509-crypto, tls, passwords
x509   <- x509-crypto, tls
tls    <- tls-stream <- tls-connect
```

`secrets` needs none of them, and keeps the keys of any. Outside the area, `quic`
(`libraries/net/`) uses `crypto` and `tls`, `web-client` uses `tls-connect`, and the web
app's HTTPS builds use `tls-stream`. `tls-connect` finds the server through `network`
(`libraries/net/`).

Two components do one job here, and the one named for it is not the one TLS uses:

- **Mapping X.509 signature algorithms onto `crypto`.** `tls` has its own, in its static
  provider (`tls/provider.hpp`); `x509-crypto`'s verifier is used by `x509`'s tests and
  by callers outside TLS. A change to how HTTPS checks certificate signatures goes in
  `tls/provider.hpp`.
- **A secret that is wiped.** `crypto::secret<N>` is copyable; `tls::secret<H>` (a
  `tls::secret_bytes`) is move-only. Both are in use.

## Shared conventions

- **Static selection.** A provider (`tls::provider<suites, groups, schemes>`) or an
  algorithm mask names what is compiled in; what is left out is not linked, and the
  footprint gates of the plaintext builds forbid every `crypto` symbol.
- **Secrets are wiped** (`crypto::wipe`) when their storage is released, and come from
  an entropy-seeded DRBG; configuration fields that hold them have no default.
- **External evidence.** The primitives are tested against published vectors, and TLS
  against real peers (OpenSSL, curl, tlsfuzzer, testssl.sh in `examples/https`), not
  only against itself.
