// Completion values returned by operations that own a buffer (decision 0011, as decision
// 0096 amends it). The buffer comes back with every completion, values and cancellation
// included, so the caller can reuse or release it.
//
// In an implementation converted to decision 0096, the status holds only the codes that
// are values for its operation (concepts.hpp: `canceled` and `no_buffer_space` always, a
// datagram socket's ICMP codes, ...); every other failure is thrown from the awaiter's
// `await_resume`, after the buffer went back to its pool (the lease is destroyed during
// unwinding). `raise_failures` below is that step, for an awaiter that holds a code.
#pragma once

#include <cstddef>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

template <class T>
struct completion {
  outcome<T> status;
  vtr::lease buffer;
};

// What a received datagram carried, for a socket whose endpoints are `E` (decision 0026).
template <endpoint E = ipv4_endpoint>
struct datagram_info {
  std::size_t size = 0;
  E source{};
  typename E::address_type destination{}; // unspecified (any) if the backend cannot report it
  bool truncated = false;                 // the datagram was larger than the buffer's spare space
};

// How a family of operations throws a code it does not keep: `raise_failure`, or a family's
// own mapping (block.hpp's `raise_block_failure`). It never returns.
using raise_fn = void (*)(error);

// A converted awaiter's last step: `done` itself when its status is a result or a code
// `is_value` keeps; otherwise the buffer is released and the code raised through `raise`.
// Throws: what `raise` throws for a code `is_value` refuses (`raise_failure`'s kinds by
// default).
template <class T>
completion<T> raise_failures(completion<T>&& done, bool (*is_value)(error) noexcept = is_outcome,
                             raise_fn raise = &raise_failure) {
  if (!done.status && !is_value(done.status.error())) {
    const error code = done.status.error();
    done.buffer.reset();
    raise(code);
    vtr::panic("io::raise_failures: the raise function returned");
  }
  return std::move(done);
}
// The same for an operation that owns no buffer (a flush, a sleep, an accept).
template <class T>
outcome<T> raise_failures(outcome<T>&& done, bool (*is_value)(error) noexcept = is_outcome,
                          raise_fn raise = &raise_failure) {
  if (!done && !is_value(done.error())) {
    raise(done.error());
    vtr::panic("io::raise_failures: the raise function returned");
  }
  return std::move(done);
}

} // namespace vtr::io
