# Changelog: tls-connect

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `tls::connect`, a secure connection to a server by its name, and
  `tls::over`, the same over a connection that is open already (decision 0261).
- Fixed: a connection whose task was destroyed while it read gave its pages back at once,
  though the system might still write into them. They go back when that read has ended.
  Usage guide unchanged: no call changed.
- New: what the system distrusts is refused, a server's own certificate included
  (`connect_error::distrusted`), and the system is asked for an authority when its list
  has none that helps: none of that name, an expired one, one with another key, or one
  that is trusted only for older certificates. Both on Windows, over `x509-windows`.
  `trust` takes a list with what its system knows.
- New: `connect_options::exactly` trusts one certificate in place of any authority: a
  device's own, named by its bytes or by its SHA-256 fingerprint. Its dates and its key are
  checked, the name is not. `connect_error::bad_fingerprint` is for a text that is none.
  `connect_error::other_certificate` says that a server has another one.
- The ciphers use what the network says that the processor has (`net.crypto_features()`);
  there is no option for it. On a network that does not say it AES runs in portable code.
  1 MiB by https cost `web::client` 549 million instructions, and costs 5.1 million.
- Out of time on a network that knows its machine's trouble (`net::trouble_of`), `connect`
  and `over` throw that: `net::connect_error::no_cable`, `no_address` or `not_running`.
  Usage guide unchanged: its programs run on a system's network, which tells of no trouble.
- New: `secure_stream::certificate_ends()`, for whoever keeps a connection for later use.
  Usage guide unchanged: a program that uses its connection at once has no need of it.
- New: `tls::over<Provider>` offers the server only the ciphers and key exchanges that a
  program names. `secure_stream` has the provider as a second parameter, with all of them
  when none is named.
  Usage guide unchanged: only a measurement or a test has a reason to offer fewer.
- Fix: it builds for a board again, without `<vector>`.
- Known hazard (README): Windows is asked on the loop's thread.
- For tests: a server's end with the certificate and the manners that a test wants.
- Known hazard (README): The network outlives a stream by a second.
