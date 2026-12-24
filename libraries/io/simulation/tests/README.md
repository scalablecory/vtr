# simulation tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/io/simulation/tests/mutations.json`),
each killed.

- `contracts_test.cpp` (`simulation_contracts_test`): the stream (ideal and with chunked
  deliveries and partial writes), datagram (IPv4 and mapped IPv6 endpoints), packet,
  clock, memory-provider and entropy contracts, every fixture converted (the thrown kinds
  and the leases back in the pool); `stream::abort()` read by the peer before and after
  the reset arrived; a port unreachable (`refuse_unbound`) a value on the next receive,
  once; `faulty_provider` against the paging contract, its huge pages granted and refused,
  and its refused decommit; `faulty_allocator`'s refusals after a count, beyond its page
  limit and by a seeded probability, its recovery, and a `paged_buffer_pool` over it
  refused a slab and growing after.
- `lifetime_test.cpp` (`simulation_lifetime_test`): completion inline and during
  suspension, abandonment, late completions, pool exhaustion as no-buffer; the same seed
  gives the same trace and another seed differs, and a stream's trace does not depend on
  what ran earlier in the process.
- `simulation_exchange_test.cpp` (`simulation_exchange_test`, 20 cases): async-io's
  `stream` contract suite and its panic cases on `exchange_stream`, also with writes cut
  at random under a queue of 3; the suite on `stream` through `byte_stream_as_stream`, and
  the byte-stream suite on `exchange_stream` through `stream_as_byte_stream`; the queue
  bound stopping a writer, an empty source holding deliveries, replay from a seed, and
  `io::reader` finding a head's end across buffers cut at random;
  `exchange_config::valid`.
- `simulation_stop_sweep_test.cpp` (`simulation_stop_sweep_test`, 7 cases): the sweeps
  find each fault of a toy run, at its moment.
