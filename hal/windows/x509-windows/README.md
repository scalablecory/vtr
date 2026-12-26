# x509-windows

Status: experimental (0.1.0). Windows only. Not reviewed for production use. Decision 0242.

Names: target `vtr::x509-windows`, include `<vtr/x509/system_anchors.hpp>`, namespace
`vtr::x509`: the Windows part of `x509`.

The certificates of the authorities that this Windows trusts for servers, for `x509`'s
`verify_chain` and `x509-crypto`'s `verify_chain_for`; the counterpart of
`hal/linux/x509-linux`. Kept out of `x509` so that portable library stays free of OS
headers. It checks nothing about a server itself.

- `x509::system_anchors()` reads the user's store of root certificates, which shows the
  machine's and the company's too.
- Left out are certificates in the store of untrusted ones, those that are not for servers
  by their own word or by Windows' mark, and those whose trust Windows has ended.
- What `x509` cannot read is left out and counted; no list at all is a failure, and never
  an empty list.

API: `vtr/x509/system_anchors.hpp` (`system_anchors`); the list and the errors are `x509`'s
(`certificate_list`, `anchors_error`). `x509-linux` has a header of the same path, and a
program for both names `x509-system` in CMake. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the stores are Windows' own; the certificates' reader is `x509`'s, fuzzed there)
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/x509/system_anchors.hpp`: the function.
- `src/stores.hpp`: `anchors_of`, the choice among the certificates of two stores, for the
  tests too.
- `src/system_anchors.cpp`: both, over CryptoAPI (`crypt32`).

## Ownership, cancellation, allocation

The list owns its certificates, on the heap. Stores and certificates of Windows are closed
before the call returns or throws. Nothing is kept between calls, and any thread may call.
It blocks: call it at the start, not in an event loop.

### Errors

`system_anchors` throws, and there is then no list:

- `state_conflict` (`anchors_error::no_list`): nothing is left.
- `io_failure` (`anchors_error::unreadable`): Windows does not open one of the two stores.
  Without the one of untrusted certificates it could not be told what is in it.
- `out_of_space` (`anchors_error::too_large`): over `x509::max_pem_certificates`.
- `std::bad_alloc`.

Certificates that cannot be read are a number, `certificate_list::left_out()`. A
certificate whose purposes Windows does not tell is not trusted.

## Limits and frames

`x509::max_pem_certificates`. No coroutines.

## Known hazards

- **A good server can be unknown here.** Windows brings only some authorities, and loads
  one of the others when its own check first needs it. This does not cause that, so such a
  server is `unknown_issuer` here and fine in a browser.
- **Microsoft's own list of distrusted certificates is not read.** Only the certificates
  in the store of untrusted ones are left out. The list that Windows Update keeps up to
  date is in the registry (`DisallowedCertEncodedCtl`), not in that store. And only
  authorities are compared: a distrusted certificate between the authority and the server
  is not noticed.
- **What the administrator added is in the list,** a company's proxy or a virus scanner for
  example, which can then speak for every server. That is what the system means by it.

## Not supported

- Authorities that Windows trusts only for certificates from before a date
  (`CERT_NOT_BEFORE_FILETIME_PROP_ID`): they count in full.
- An end of trust for some purposes only: it counts for all.
- Withdrawn certificates.

## Verification

- `x509_windows_test` (7 cases), on Windows (decision 0210 item 5), in the `windows-clang`
  preset: over stores in memory, certificates for clients, with Windows' marks, with an end
  of their trust in the past and in the future, untrusted ones, ones that cannot be read,
  and the limit at its value and one over; and this Windows' own list.
- `x509_windows_first`: the guide's program.
- Mutations: `tests/mutations.json`.
- **Not tested**: a store that does not open.

## Benchmarks

`x509_windows_bench`: reading the user's list of authorities takes 2.8 ms, once, when a
program starts (2026-12-25, AMD Ryzen 9 5950X, windows-clang,
`tools/bench/collect.py --runs 5 --preset windows-clang`, under the measurement lock,
1-minute load 0.90 to 0.98 in WSL2, which does not count the programs of Windows itself).
