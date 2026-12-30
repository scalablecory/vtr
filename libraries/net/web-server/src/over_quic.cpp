// web::h3's field for the answers over TCP, its lines for people, and the size of a handshake.
#include <vtr/web/detail/over_quic.hpp>

#include <algorithm>
#include <bit>
#include <vtr/charconv/integer.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::web::detail {

http::prepared_view announce_h3(std::uint16_t port,
                                std::span<char, announcement_size> room) noexcept {
  line value;
  value << "h3=\":" << std::uint64_t{port} << "\"; ma=3600";
  const http::field field[] = {{"Alt-Svc", value.view()}};
  const auto set = http::prepare_into(field, room);
  VTR_ASSERT(set);
  return *set;
}

line no_udp_port_line(serve_error why, std::uint16_t port) noexcept {
  line out;
  out << "HTTP/3 takes UDP port " << std::uint64_t{port} << " beside the one of TCP, and it "
      << (why == serve_error::port_taken ? "is in use: by another program, or this one runs already"
                                         : "is not for this program");
  return out;
}

line h3_port_too_high_line(std::uint16_t port) noexcept {
  line out;
  out << "HTTP/3 at port " << std::uint64_t{port}
      << " would have all its clients on one core: give it a port below 49152";
  return out;
}

line no_memory_line(std::size_t places) noexcept {
  line out;
  out << "HTTP/3 had no memory for more than " << std::uint64_t{places}
      << " connections at once, and refused some";
  return out;
}

std::size_t handshake_buffer(tls::certificate_chain chain) noexcept {
  // Beside the certificates: the lengths before each, the signature, and the other messages.
  std::size_t flight = 1024;
  for (const auto& one : chain)
    flight += one.size() + 8;
  return std::bit_ceil(std::max<std::size_t>(flight, 4096));
}

} // namespace vtr::web::detail
