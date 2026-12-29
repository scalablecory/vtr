# What DNS over TLS misses in `tls` and `tls-connect`

Index: ids `TFD-`. Subject: `tls` and `tls-connect` under DNS over TLS.

Found while `dns::over_tls` was built (decision 0284). Nothing was changed: `tls` is the
Linux lead's. Both are MUST of RFC 8310 9, the TLS profile of DNS over TLS, and without
them that profile is met in part (`research/protocols/compliance/rfc7858.md`, 19 and 28).

- **TFD-1: `tls-connect` cannot resume a session.** `tls`'s client can (a ticket, a PSK
  with a new key exchange), and `tls::connect` and `tls::over` neither give a ticket out
  nor take one. A name server closes an idle connection after some seconds, so a program
  that asks for a name once a minute has a whole handshake each time: a certificate chain
  to check, about 1.8 ms of CPU for both ends (`tls_connect_bench`). Wanted: an object
  that the caller keeps for each server and gives to `tls::over` as an option, which takes
  the tickets that come and is empty at first. It holds a secret, so it wipes itself, and
  a ticket is used once (RFC 8446 C.4).
- **TFD-2: `tls` has no raw public keys** (RFC 7250), nor pins of a server's key (RFC 7858
  4.2). Who meets it: somebody with a name server of their own, whose certificate is made
  anew each year; `exactly` knows the certificate, so it has to be given anew too. A pin
  of the key in a certificate would do for them without RFC 7250, and is the smaller
  change: the SHA-256 of `subjectPublicKeyInfo`, in `tls::exact_certificate`'s place.
