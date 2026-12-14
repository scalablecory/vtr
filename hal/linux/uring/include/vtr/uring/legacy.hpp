// io_uring's TCP stream, listener, connect and stream source in the form from before
// decision 0096 (every failure a value: io::legacy_stream, vtr/io/legacy.hpp), for the
// callers not yet converted (until 13j's E9): http, http2, tls-stream, dns and the
// compositions. A converted caller uses net.hpp's names.
#pragma once

#include <vtr/io/legacy.hpp>
#include <vtr/uring/net.hpp>

namespace vtr::uring::legacy {

using tcp_stream = io::legacy_stream<uring::tcp_stream>;
using tcp_listener = io::legacy_listener<uring::tcp_listener>;
using tcp_stream_source = io::legacy_stream_source<uring::tcp_stream_source>;

// tcp_listener::listen returning the failure as its code.
inline io::result<tcp_listener> listen(ring& owner, io::ipv4_endpoint ep, int backlog = 128,
                                       const tcp_options& options = {}) {
  return io::legacy_open([&] { return uring::tcp_listener::listen(owner, ep, backlog, options); });
}

// uring::connect awaiting io::result<tcp_stream>, a refused or failed connect as its code.
inline auto connect(ring& owner, io::ipv4_endpoint to, io::cancel_token token = {},
                    tcp_options options = {}) {
  return io::legacy_connect(uring::connect(owner, to, token, options));
}

} // namespace vtr::uring::legacy
