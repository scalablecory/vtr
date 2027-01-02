// HTTP/2 for web::serve, beside HTTP/1.1 at the same port:
//
//   web::serve<shop_api>(net, shop, web::https{}, web::h2{});
//
// Nothing changes in the table of routes or in the handlers. A client says in the TLS handshake
// which versions it knows, and a browser that knows HTTP/2 gets it. It then sends all its
// requests over one connection, many at once, where it opened six connections before.
//
// Without web::https, a client gets HTTP/2 when it begins with it, as a proxy or a tool can that
// was told to (`curl --http2-prior-knowledge`). Browsers speak HTTP/2 over https alone, and get
// HTTP/1.1 there.
//
// What is different for the program: one connection can have many requests under way, so
// web::limits::requests is what bounds the handlers that run, and web::limits::connections no
// longer does.
//
// Memory: for each connection that speaks HTTP/2 a few KiB more than for one of HTTP/1.1, whose
// receive buffer it keeps when it is quiet too (web::times::quiet), as it does what TLS holds. For
// each request on it a page, a buffer of 4 KiB and some 900 bytes until it is answered.
#pragma once

#include <vtr/web/detail/many_requests.hpp> // IWYU pragma: export
#include <vtr/web/serve.hpp>

namespace vtr::web {

// The option.
struct h2 {
  using serve_option = void;
  // The end of the option that secures the connections, with HTTP/2 beside HTTP/1.1.
  template <class Secured>
  using speaks_too = detail::speaks_many<Secured>;
};

} // namespace vtr::web
