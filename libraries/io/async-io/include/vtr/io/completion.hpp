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

struct datagram_info {
  std::size_t size = 0;
  ipv4_endpoint source{};
  ipv4_address destination{}; // any() if the backend cannot report it
  bool truncated = false;     // the datagram was larger than the buffer's spare space
};

} // namespace vtr::io
