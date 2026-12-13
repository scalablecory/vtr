# tls-stream tests

The evidence behind the Verification summary in `../README.md`. The mutations run so far
are listed in prose under "Mutations not in mutations.json" below: their specs were
written to the build directory of the session that ran them and are not in the tree.

## tls_stream_test

The byte_stream contract suite (`vtr/io/testing/stream_contract.hpp`, every case) between
a TLS client and server over simulated streams, ideal and over a transport that splits
writes into 700-byte chunks and accepts 30% of writes partly; then:

- flush reaching the transport, a flush write completing only once a busy transport has
  taken it;
- close_notify with the last record and the FIN in one transport write, a shutdown write
  larger than `out` sent whole before the FIN;
- coalescing while the transport is busy (a gated transport);
- a truncation;
- a failed handshake on both sides with its alert (also over partial writes, and with the
  transport busy when the alert is written);
- a record read through a small lease, the states before the handshake and after close,
  and a KeyUpdate request answered by the reading side.

## https, https_sim, https_interop

`examples/https`: the HTTP server and client over it on io_uring and on the native stack
in the simulator (with loss, duplication and reordering), curl against the server and the
client against `openssl s_server`.

## Mutations not in mutations.json

14 run with `tools/mutate.py`, 13 killed by `tls_stream_test`: the flush option, the FIN
with the last record, close_notify, the last-write rule, a flush write waiting for the
transport, one pump (coalescing), truncation as connection_reset, the alert finished
after a failure, the peer's alert told from ours, the KeyUpdate answer sent from a read.
They need rewriting as `mutations.json` entries before they can be rerun.

## Equivalent mutants

The rule that a handshake flight waits for `out` to empty: a peer answers a flight only
after receiving all of it, so `out` is already empty.
