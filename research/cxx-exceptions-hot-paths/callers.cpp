// The call sites of the three hot paths, as the library calls them today, in both styles:
// built -DVARIANT_RC with the preset's flags (calling the tree's code), or -DVARIANT_EH
// with -fexceptions (calling the *_eh.cpp variants). Each is a noinline function so its
// code is measured by itself. The error is handled where the library handles it today:
//   serve_head  server_head.hpp one_request: a failed head is answered with its status
//   on_block    http2 connection_headers.cpp on_block: a decoding error is a connection
//               error (COMPRESSION_ERROR)
//   tcp_input   netstack stack_protocols.cpp: a bad segment is counted and dropped
#include "callers.hpp"

namespace probe {

#if defined(VARIANT_RC)

int serve_head(vtr::http::head_parser& p, std::span<const char> in,
               const vtr::http::limits& lim, vtr::http::request_head& h) {
  const vtr::http::head_state hs = p.feed(in, lim, h);
  if (hs == vtr::http::head_state::incomplete)
    return 0;
  if (hs == vtr::http::head_state::failed) {
    note_error(p.error().status);
    return p.error().status;
  }
  return 200 + h.field_count;
}

int on_block(vtr::http2::hpack::decoder& d, std::span<const std::byte> block,
             const vtr::http2::hpack::decode_output& out) {
  auto r = d.decode(block, out);
  if (!r) {
    note_error(static_cast<int>(r.error()));
    return -1 - static_cast<int>(r.error());
  }
  return static_cast<int>(r->count);
}

void tcp_input(std::span<const std::byte> payload, vtr::io::ipv4_address src,
               vtr::io::ipv4_address dst, stats& st) {
  auto s = vtr::tcp::parse(payload, src, dst, true);
  if (!s) {
    ++st.bad_tcp;
    return;
  }
  deliver(*s);
}

#else

int serve_head(vtr::http::eh_proto::head_parser& p, std::span<const char> in,
               const vtr::http::limits& lim, vtr::http::request_head& h) {
  try {
    if (!p.feed(in, lim, h))
      return 0;
  } catch (const vtr::http::eh_proto::bad_request& e) {
    note_error(e.status);
    return e.status;
  }
  return 200 + h.field_count;
}

int on_block(vtr::http2::hpack::eh_proto::decoder& d, std::span<const std::byte> block,
             const vtr::http2::hpack::decode_output& out) {
  try {
    return static_cast<int>(d.decode(block, out).count);
  } catch (const vtr::http2::hpack::eh_proto::hpack_failure& f) {
    note_error(static_cast<int>(f.e));
    return -1 - static_cast<int>(f.e);
  }
}

void tcp_input(std::span<const std::byte> payload, vtr::io::ipv4_address src,
               vtr::io::ipv4_address dst, stats& st) {
  vtr::tcp::segment s;
  try {
    s = vtr::tcp::eh_proto::parse(payload, src, dst, true);
  } catch (const vtr::tcp::eh_proto::bad_segment&) {
    ++st.bad_tcp;
    return;
  }
  deliver(s);
}

#endif

} // namespace probe
