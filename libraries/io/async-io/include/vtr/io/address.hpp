// Link and IPv4 addresses shared by every datagram, stream and packet implementation, and
// the endpoint concept generic code uses.
#pragma once

#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>

namespace vtr::io {

// IPv4 address held in host byte order.
struct ipv4_address {
  std::uint32_t value = 0;

  constexpr auto operator<=>(const ipv4_address&) const = default;
  static constexpr ipv4_address from_octets(std::uint8_t a, std::uint8_t b, std::uint8_t c,
                                            std::uint8_t d) noexcept {
    return {(std::uint32_t{a} << 24) | (std::uint32_t{b} << 16) | (std::uint32_t{c} << 8) | d};
  }
  static constexpr ipv4_address any() noexcept { return {0}; }
  static constexpr ipv4_address broadcast() noexcept { return {0xffffffffu}; }
  [[nodiscard]] constexpr std::uint8_t octet(int i) const noexcept {
    return static_cast<std::uint8_t>(value >> (24 - 8 * i));
  }
  [[nodiscard]] constexpr bool is_any() const noexcept { return value == 0; }
  [[nodiscard]] constexpr bool is_broadcast() const noexcept { return value == 0xffffffffu; }
  [[nodiscard]] constexpr bool is_multicast() const noexcept { return (value >> 28) == 0xe; }
  [[nodiscard]] constexpr bool is_loopback() const noexcept { return (value >> 24) == 127; }
};

// An IPv4 address and port: an io::endpoint (decision 0026). Same layout as the struct of
// two fields it replaced.
class ipv4_endpoint {
public:
  using address_type = ipv4_address;
  static constexpr std::size_t text_max = 21; // "255.255.255.255:65535"

  constexpr ipv4_endpoint() noexcept = default;
  constexpr ipv4_endpoint(ipv4_address a, std::uint16_t p) noexcept : address_(a), port_(p) {}

  [[nodiscard]] constexpr ipv4_address address() const noexcept { return address_; }
  [[nodiscard]] constexpr std::uint16_t port() const noexcept { return port_; }
  constexpr auto operator<=>(const ipv4_endpoint&) const = default;

private:
  ipv4_address address_;
  std::uint16_t port_ = 0;
};

struct mac_address {
  std::array<std::uint8_t, 6> bytes{};
  constexpr auto operator<=>(const mac_address&) const = default;
  static constexpr mac_address broadcast() noexcept {
    return {{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};
  }
  [[nodiscard]] constexpr bool is_broadcast() const noexcept { return *this == broadcast(); }
  [[nodiscard]] constexpr bool is_multicast() const noexcept { return bytes[0] & 1; }
  // RFC 1112 mapping of an IPv4 multicast group to an Ethernet address.
  static constexpr mac_address for_ipv4_multicast(ipv4_address g) noexcept {
    return {
        {0x01, 0x00, 0x5e, static_cast<std::uint8_t>(g.octet(1) & 0x7f), g.octet(2), g.octet(3)}};
  }
};

// Writes dotted-quad text (at most 15 characters) and returns the length.
constexpr std::size_t format(ipv4_address a, char* out) noexcept {
  std::size_t n = 0;
  for (int i = 0; i < 4; ++i) {
    unsigned v = a.octet(i);
    if (v >= 100)
      out[n++] = static_cast<char>('0' + v / 100);
    if (v >= 10)
      out[n++] = static_cast<char>('0' + v / 10 % 10);
    out[n++] = static_cast<char>('0' + v % 10);
    if (i < 3)
      out[n++] = '.';
  }
  return n;
}

// Writes "a.b.c.d:port" (at most ipv4_endpoint::text_max characters) and returns the length.
constexpr std::size_t format(ipv4_endpoint e, char* out) noexcept {
  std::size_t n = format(e.address(), out);
  out[n++] = ':';
  char digits[5];
  std::size_t d = 0;
  unsigned p = e.port();
  do {
    digits[d++] = static_cast<char>('0' + p % 10);
    p /= 10;
  } while (p);
  while (d)
    out[n++] = digits[--d];
  return n;
}

// A transport endpoint of some address family (decision 0026): IPv4 today, IPv6 in phase
// 9. Backends name theirs as `endpoint_type`, and generic code takes it from there.
template <class E>
concept endpoint = std::regular<E> && std::totally_ordered<E> && requires(const E& e, char* out) {
  typename E::address_type;
  { e.address() } -> std::same_as<typename E::address_type>;
  { e.port() } -> std::same_as<std::uint16_t>;
  { E::text_max } -> std::convertible_to<std::size_t>;
  { format(e, out) } -> std::same_as<std::size_t>;
};
static_assert(endpoint<ipv4_endpoint>);
static_assert(sizeof(ipv4_endpoint) == 8);

} // namespace vtr::io
