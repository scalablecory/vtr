// The hello-web twins' client read: a stream read to its end, over plain TCP (IPv4 or IPv6)
// or TLS. Shared by twin.hpp, tls_client.hpp and the twin_*.cpp files whose clients read a
// whole response (Connection: close).
#pragma once

#include <string>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace hello_twin {

// Reads `s` to its end (or its first error), appending to `text`, through one buffer of
// `pool`. `s`, `pool` and `text` must outlive the task.
template <class Stream>
vtr::task<void> read_all(Stream& s, vtr::buffer_pool& pool, std::string* text) {
  vtr::lease in = pool.try_acquire();
  for (;;) {
    auto c = co_await s.read(std::move(in), {});
    in = std::move(c.buffer);
    if (!c.status || *c.status == 0)
      co_return;
    text->append(reinterpret_cast<const char*>(in.bytes().data()), in.size());
    in.clear(); // read() appends to what the lease holds
  }
}

} // namespace hello_twin
