# x509-windows

Status: experimental (0.1.0). Windows only. Not reviewed for production use. Decision 0242.

Names: target `vtr::x509-windows`, include `<vtr/x509/system_anchors.hpp>`, namespace
`vtr::x509`: the Windows part of `x509`.

Whom this Windows trusts for servers, and whom it distrusts, for `x509`'s `verify_chain`,
`x509-crypto`'s `verify_chain_for` and `tls-connect`; the counterpart of
`hal/linux/x509-linux`. Kept out of `x509` so that portable library stays free of OS
headers. It checks nothing about a server itself.

- `x509::system_anchors()` reads the user's store of root certificates, which shows the
  machine's and the company's too.
- Left out are those that Windows distrusts, those that are not for servers by their own
  word or by Windows' mark, and those whose trust Windows has ended.
- The list also says whether a certificate that a server sends is one that Windows
  distrusts: from the store of untrusted ones, from Microsoft's list in the registry, and
  from lists that an administrator put into the store.
- Asked for a chain whose authority is not in the list, Windows can find one more that it
  trusts, without a network. `tls::connect` asks; the list itself does not grow.
- What `x509` cannot read is left out and counted; no list at all is a failure, and never
  an empty list.

API: `vtr/x509/system_anchors.hpp` (`system_anchors`); the list and the errors are
`x509`'s (`certificate_list`, `system_trust`, `anchors_error`). `x509-linux` has a header
of the same path, and a program for both names `x509-system` in CMake.
[USAGE.md](USAGE.md) shows it in use.

Untrusted input: the list of distrusted certificates in the registry, read by `x509`'s `distrust_list` and fuzzed there by `x509_distrust_fuzz`; a server's certificates go to Windows' own parser when it is asked about them
Footprint gate: none (a Windows program has no symbol table to check; decision 0210 item 8)

## Files

- `include/vtr/x509/system_anchors.hpp`: the function.
- `src/stores.hpp`: `anchors_of`, the choice among the certificates of a store;
  `distrusted`, a store and the lists; `windows_trust`, what the list keeps of both; for
  the tests too.
- `src/system_anchors.cpp`: all of it, over CryptoAPI (`crypt32`) and the registry.

## Ownership, cancellation, allocation

The list owns its certificates, on the heap, and what Windows distrusted when it was read:
the lists, and a handle on the store. Everything else of Windows is closed before the call
returns or throws. Any thread may call, and may ask one list. `system_anchors` blocks:
call it at the start, not in an event loop.

An authority that Windows finds when it is asked is returned and not kept, so nothing
locks. A program that holds an old list asks again at the next connection.

### Errors

`system_anchors` throws, and there is then no list:

- `state_conflict` (`anchors_error::no_list`): nothing is left.
- `io_failure`: `anchors_error::unreadable` when Windows does not open the store of roots.
  `distrusted_unreadable` when it does not open the one of untrusted certificates, or a
  list of distrusted ones is damaged. `distrusted_unknown` when such a list names
  certificates in a way that is not known here. To go on without it would be to trust
  somebody whom Windows does not.
- `out_of_space` (`anchors_error::too_large`): over `x509::max_pem_certificates`.
- `std::bad_alloc`.

Certificates that cannot be read are a number, `certificate_list::left_out()`. A
certificate whose purposes Windows does not tell is not trusted, and one that Windows
cannot read is distrusted. An authority that is not found, for want of memory too, is no
failure: the server stays unknown.

## Limits and frames

`x509::max_pem_certificates`, and 4 MiB for a list in the registry. No coroutines.

## Known hazards

- **A good server can be unknown here.** Windows brings only some authorities, and loads
  another when its own check first needs it. `tls::connect` has it look, on this machine
  alone. An authority that Windows knows only by asking Microsoft stays unknown, and
  `verify_chain_for` does not ask at all.
- **Asking lets Windows add to its own list.** The authority that it finds is afterwards
  among those of the machine, as after any program that asks.
- **What the administrator added is in the list,** a company's proxy or a virus scanner for
  example, which can then speak for every server. That is what the system means by it.

## Not supported

- Authorities that Windows trusts only for certificates from before a date
  (`CERT_NOT_BEFORE_FILETIME_PROP_ID`): they count in full.
- An end of trust for some purposes only: it counts for all.
- Withdrawn certificates.
- A newer list of distrusted certificates than this Windows has: nothing is fetched.
  Where an administrator has switched its updates off, there may be none.

## Verification

All on Windows (decision 0210 item 5), in the `windows-clang` preset.

- `x509_windows_test` (13 cases): over stores in memory and lists of our own making, what
  is left out and what is distrusted, by key and by signature, with hashes that OpenSSL
  and Python computed; damaged and unknown lists; the registry; and this Windows' own
  list.
- `x509_windows_asking_test` (6 cases): each answer that Windows may give, by a stand-in,
  and its real function over an engine of the test's own.
- `x509_windows_first`: the guide's program.
- No test asks the machine's own engine, which could change its list:
  `tests/x509_windows_own_engine.cpp`, linked into every program on this library, ends one
  that does.
- Mutations: `tests/mutations.json`.
- **Not tested**: a store that does not open, and want of memory while Windows is asked.

## Benchmarks

`x509_windows_bench`: reading the user's list of authorities takes 2.8 ms, once, when a
program starts (2026-12-25, AMD Ryzen 9 5950X, windows-clang,
`tools/bench/collect.py --runs 5 --preset windows-clang`, under the measurement lock,
1-minute load 0.90 to 0.98 in WSL2, which does not count the programs of Windows itself).
