// The connection's peer, for a handler that asks for it: a handler callable as
// `h(rq, rs, peer)` (`peer_handler`) is called so by the HTTP/1.1 server and by http2's,
// `peer` the address of the connection's remote end (`const io::ipv6_address&`; an IPv4
// peer as its IPv4-mapped address, RFC 4291 2.5.5.2), when the connection's stream has
// `peer_endpoint()` (the native stack's and io_uring's TCP streams, a TLS stream over
// one). Otherwise, and for every other handler, it is called as `h(rq, rs)`: a handler
// that does not ask pays nothing, not even the stream's lookup. A handler that asks keeps
// its two-argument form too (`http::handler`), for a stream with no peer.
#pragma once

#include <vtr/io/address.hpp>

namespace vtr::http {

class request;

// A handler that takes the peer's address after the request and the response.
template <class H, class Response>
concept peer_handler = requires(H& h, const request& rq, Response& rs,
                                const io::ipv6_address& peer) { h(rq, rs, peer); };

// A stream that knows its remote end: peer_endpoint() gives an io::ipv4_endpoint or an
// io::ipv6_endpoint.
template <class S>
concept peer_stream = requires(const S& s) { io::ipv6_endpoint(s.peer_endpoint()); };

namespace detail {

// The peer's address as a handler gets it (the header comment).
template <peer_stream Stream>
[[nodiscard]] io::ipv6_address peer_address(const Stream& stream) noexcept {
  return io::ipv6_endpoint(stream.peer_endpoint()).address();
}

// Calls `h` with the peer when it asks for it and `stream` knows it, else as h(rq, rs);
// returns what the call returns (an awaitable for an awaited handler). Always inlined: left
// to the inliner, Clang's frame for `respond_awaited` grew by 80 bytes, past its budget in
// `tests/frames.json`.
template <class H, class Response, class Stream>
[[gnu::always_inline]] inline decltype(auto) call_handler(H& h, const request& rq, Response& rs,
                                                          const Stream& stream) {
  if constexpr (peer_handler<H, Response> && peer_stream<Stream>)
    return h(rq, rs, peer_address(stream));
  else
    return h(rq, rs);
}

} // namespace detail
} // namespace vtr::http
