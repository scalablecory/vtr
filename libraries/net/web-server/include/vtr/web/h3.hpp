// HTTP/3 for web::serve, beside the versions over TCP:
//
//   web::serve<shop_api>(net, shop, web::https{}, web::h2{}, web::h3{});
//
// Nothing changes in the table of routes or in the handlers. HTTP/3 runs over QUIC, on the UDP port
// with the number of the TCP one, which a firewall has to let through too. A client learns of it
// from the answers over TCP (Alt-Svc) and comes there with its next connection; one that finds no
// way through stays with TCP. A lost packet holds up one answer there, where over TCP it holds up
// all that are on their way.
//
// It has the certificate of web::https, without which it does not compile. Browsers want one that
// an authority signed: with the server's own they stay with HTTP/2, also when somebody has told
// them to go on. Without a browser:
//
//   curl --http3-only --insecure https://127.0.0.1:8443/porch
//
// With net::run_on_every_core each core has a socket at that port, and its part of the clients. On
// several cores without an operating system the port is below 49152: from there on one core would
// have them all, and the start is refused (cores_error::h3_port_too_high). Each connection takes
// some 110 KiB when its client comes. One for which there is no memory is refused, and its client
// goes to TCP; at its end the server says so.
//
// web::limits and web::times are for all versions together; web::limits::requests_per_connection
// is at most 100 here.
//
// The bytes go in datagrams of 1,200 at most. A client that is sent more than some 19 KB gets
// larger ones, 1,444, and so fewer, when one of that size has reached it. Only where the network's
// socket can be told never to cut a datagram into fragments (io::whole_datagram_socket).
// web::h3_in_small_datagrams{}, in place of web::h3{}, does without, and its code is not there.
#pragma once

#include <vtr/web/detail/over_quic.hpp> // IWYU pragma: export
#include <vtr/web/serve.hpp>

namespace vtr::web {

// The option.
struct h3 {
  using serve_option = void;
  // The end of the option that secures the connections, with HTTP/3 beside it.
  template <class Secured>
  using speaks_too = detail::speaks_quic<Secured, true>;
};
// The same with datagrams of 1,200 bytes at most, always.
struct h3_in_small_datagrams {
  using serve_option = void;
  template <class Secured>
  using speaks_too = detail::speaks_quic<Secured, false>;
};

} // namespace vtr::web
