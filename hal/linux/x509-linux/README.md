# x509-linux

Status: experimental (0.1.0). Not reviewed for production use. Decision 0242.

Names: target `vtr::x509-linux`, include `<vtr/x509/system_anchors.hpp>`, namespace
`vtr::x509`: the Linux part of `x509`.

The certificates of the authorities that this Linux system trusts, for `x509`'s
`verify_chain` and `x509-crypto`'s `verify_chain_for`. Kept out of `x509` so that portable
library stays free of OS headers. It checks nothing about a server itself.

- `x509::system_anchors()` reads the first file that exists of five, where the
  distributions keep their list.
- What `x509` cannot read is left out and counted; no list at all is a failure, and never
  an empty list.

API: `vtr/x509/system_anchors.hpp` (`system_anchors`, `system_anchor_files`); the list and
the errors are `x509`'s (`certificate_list`, `anchors_error`). `x509-windows` has a header
of the same path, and a program for both names `x509-system` in CMake.
[USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the file is the system's own; its reader is `x509`'s, fuzzed there by `x509_pem_fuzz`)
Footprint gate: `x509-linux_footprint`

## Files

- `include/vtr/x509/system_anchors.hpp`: the function and the five paths.
- `src/system_anchors.cpp`: opening and reading.

## Ownership, cancellation, allocation

The list owns its certificates, on the heap. The text of the file, up to 4 MiB, is on the
heap during the call. Nothing is kept between calls, and any thread may call. It blocks
for as long as the disk does: call it at the start, not in an event loop.

### Errors

`system_anchors` throws, and there is then no list:

- `state_conflict` (`anchors_error::no_list`): none of the files exists, or the one that
  does has no certificate that can be read. The next file is not tried then.
- `io_failure` (`anchors_error::unreadable`): the first that exists cannot be opened or
  read, also for want of permission. The next one is not tried.
- `out_of_space` (`anchors_error::too_large`): over the limits of `x509::read_pem`.
- `std::bad_alloc`.

Certificates that cannot be read are a number, `certificate_list::left_out()`.

## Limits and frames

`x509::max_pem_text` (the file) and `x509::max_pem_certificates`. No coroutines.

## Known hazards

- **An authority that is only partly trusted counts in full.** Mozilla trusts some only
  for certificates from before a date. The PEM file has no place for that, so OpenSSL does
  not know it from there either.
- **What the administrator added is in the list,** a company's proxy for example, which
  can then speak for every server. That is what the system means by it.

## Not supported

- `SSL_CERT_FILE` and `SSL_CERT_DIR`: whoever sets a variable would choose whom the
  program trusts. A program that wants another file passes its path.
- A folder with one file for each certificate.
- Withdrawn certificates.

## Verification

- `x509_linux_test` (7 cases): which file is taken; a missing one, a damaged one, a folder
  and one without permission; both limits, at the value and one over; certificates that
  are left out; and this machine's own list (skipped where there is none).
- `x509_linux_first`: the guide's program, on this machine's list.
- Mutations: `tests/mutations.json`.
- **Not tested**: a read that is interrupted by a signal, and the lists of distributions
  other than the one that the tests run on.

## Benchmarks

`x509_linux_bench`: reading Ubuntu 24.04's list of authorities takes 1.1 ms, once, when a
program starts (2026-12-25, AMD Ryzen 9 5950X under WSL2, linux-clang,
`tools/bench/collect.py --runs 5`, under the measurement lock, 1-minute load 0.82 to 1.23;
the file was in the system's cache).
