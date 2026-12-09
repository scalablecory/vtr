// Completion values returned by operations that own a buffer (decision 0011). The buffer
// comes back with every completion, including errors and cancellation, so the caller can
// reuse or release it.
#pragma once

#include <cstddef>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/error.hpp>

namespace vtr::io {

template <class T>
struct completion {
  result<T> status;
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

} // namespace vtr::io
