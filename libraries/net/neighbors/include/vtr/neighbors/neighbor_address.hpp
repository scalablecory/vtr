// Where a neighbor is, of either family. A program hands it on as it is:
//
//   const auto grinder = co_await name.find("grinder.local");
//   if (grinder)
//     auto line = co_await net.connect(grinder->at(80));
//
// An IPv6 address that is good on one link alone (fe80::/10, RFC 4291 2.5.6) says nothing without
// that link, so it is kept beside it, and in the text: "fe80::7%2". An io::ipv6_endpoint has no
// room for it: what is made from such an address has lost its link.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/io/address.hpp>

namespace vtr::net {

namespace detail {
// "%" and the link's number, when there is one: 11 characters at most.
constexpr std::size_t format_link(unsigned link, char* out) noexcept {
  if (link == 0)
    return 0;
  char digits[10];
  std::size_t count = 0, size = 0;
  for (; link != 0; link /= 10)
    digits[count++] = static_cast<char>('0' + link % 10);
  out[size++] = '%';
  while (count != 0)
    out[size++] = digits[--count];
  return size;
}
// Without the mapped form, which nobody types.
constexpr std::size_t format_address(const io::ipv6_address& address, char* out) noexcept {
  return address.is_v4_mapped() ? format(address.v4(), out) : format(address, out);
}
// Whether the address is link-local as a machine can have it: the 54 bits after fe80::/10 are
// zero (RFC 4291 2.5.6). Its text is 25 characters at most.
constexpr bool is_plain_link_local(const io::ipv6_address& address) noexcept {
  return address.matches(io::ipv6_address{{0xfe, 0x80}}, 64);
}
} // namespace detail

// An address and the port of a service there.
class service_address {
public:
  constexpr service_address() noexcept = default;
  // `link`: the number of the link where `at` was found. It counts for a link-local address.
  constexpr service_address(const io::ipv6_endpoint& at, unsigned link) noexcept
      : at_(at), link_(detail::is_plain_link_local(at.address()) ? link : 0) {}

  // What `net.connect` and every socket take; a link-local address without its link.
  constexpr operator io::ipv6_endpoint() const noexcept { // NOLINT(google-explicit-constructor)
    return at_;
  }
  [[nodiscard]] constexpr io::ipv6_address address() const noexcept { return at_.address(); }
  [[nodiscard]] constexpr std::uint16_t port() const noexcept { return at_.port(); }
  [[nodiscard]] constexpr bool is_v4() const noexcept { return at_.is_v4(); }
  [[nodiscard]] constexpr io::ipv4_endpoint v4() const noexcept { return at_.v4(); }
  // The number of the link on which a link-local address is good (net::link_info's); 0 for one
  // that is good wherever this machine is.
  [[nodiscard]] constexpr unsigned link() const noexcept { return link_; }
  constexpr bool operator==(const service_address&) const noexcept = default;

private:
  io::ipv6_endpoint at_;
  unsigned link_ = 0;
};

// The address of a machine that was found by its name.
class neighbor_address {
public:
  constexpr neighbor_address() noexcept = default;
  constexpr neighbor_address(const io::ipv6_address& address, unsigned link) noexcept
      : at_({address, 0}, link) {}
  constexpr explicit neighbor_address(io::ipv4_address address) noexcept
      : at_({io::ipv6_address::mapped(address), 0}, 0) {}

  // An IPv4 one mapped.
  [[nodiscard]] constexpr io::ipv6_address address() const noexcept { return at_.address(); }
  [[nodiscard]] constexpr bool is_v4() const noexcept { return at_.is_v4(); }
  [[nodiscard]] constexpr io::ipv4_address v4() const noexcept { return at_.v4().address(); }
  [[nodiscard]] constexpr unsigned link() const noexcept { return at_.link(); } // as there
  // What a connection goes to.
  [[nodiscard]] constexpr service_address at(std::uint16_t port) const noexcept {
    return {{at_.address(), port}, at_.link()};
  }
  constexpr bool operator==(const neighbor_address&) const noexcept = default;
  constexpr bool operator==(io::ipv4_address other) const noexcept {
    return is_v4() && v4() == other;
  }

private:
  service_address at_;
};

// Their texts, for io::text: "192.0.2.9", "2001:db8::9", "fe80::7%2" and return the length.
constexpr std::size_t format(const neighbor_address& address, char* out) noexcept {
  const std::size_t size = detail::format_address(address.address(), out);
  return size + detail::format_link(address.link(), out + size);
}
// "192.0.2.9:631", "[2001:db8::9]:631", "[fe80::7%2]:631".
constexpr std::size_t format(const service_address& at, char* out) noexcept {
  if (at.is_v4())
    return format(at.v4(), out);
  std::size_t size = 0;
  out[size++] = '[';
  size += detail::format_address(at.address(), out + size);
  size += detail::format_link(at.link(), out + size);
  out[size++] = ']';
  out[size++] = ':';
  return size + io::detail::format_port(at.port(), out + size);
}

} // namespace vtr::net
