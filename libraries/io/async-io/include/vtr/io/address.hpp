// Link and IPv4 addresses shared by every datagram, stream and packet implementation, and
// the endpoint concept generic code uses.
#pragma once

#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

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

// IPv6 address in network byte order (RFC 4291). An IPv4 address of a dual-stack socket is
// held IPv4-mapped (::ffff:a.b.c.d, RFC 4291 2.5.5.2), so one endpoint type serves both.
// One interface: a link-local address needs no zone.
struct ipv6_address {
  std::array<std::uint8_t, 16> bytes{};

  constexpr auto operator<=>(const ipv6_address&) const = default;
  static constexpr ipv6_address any() noexcept { return {}; }
  static constexpr ipv6_address loopback() noexcept {
    ipv6_address a;
    a.bytes[15] = 1;
    return a;
  }
  // From eight 16-bit groups, as written ("2001:db8::1" is {0x2001, 0xdb8, 0, 0, 0, 0, 0, 1}).
  static constexpr ipv6_address from_groups(std::uint16_t g0, std::uint16_t g1, std::uint16_t g2,
                                            std::uint16_t g3, std::uint16_t g4, std::uint16_t g5,
                                            std::uint16_t g6, std::uint16_t g7) noexcept {
    const std::uint16_t g[8] = {g0, g1, g2, g3, g4, g5, g6, g7};
    ipv6_address a;
    for (int i = 0; i < 8; ++i) {
      a.bytes[2 * i] = static_cast<std::uint8_t>(g[i] >> 8);
      a.bytes[2 * i + 1] = static_cast<std::uint8_t>(g[i]);
    }
    return a;
  }
  static constexpr ipv6_address mapped(ipv4_address v4) noexcept {
    ipv6_address a;
    a.bytes[10] = a.bytes[11] = 0xff;
    for (int i = 0; i < 4; ++i)
      a.bytes[12 + i] = v4.octet(i);
    return a;
  }
  // ff02::1 and ff02::2 (RFC 4291 2.7.1).
  static constexpr ipv6_address all_nodes() noexcept {
    return from_groups(0xff02, 0, 0, 0, 0, 0, 0, 1);
  }
  static constexpr ipv6_address all_routers() noexcept {
    return from_groups(0xff02, 0, 0, 0, 0, 0, 0, 2);
  }
  // The solicited-node group of `a`: ff02::1:ffXX:XXXX with its low 24 bits (RFC 4291 2.7.1).
  static constexpr ipv6_address solicited_node(const ipv6_address& a) noexcept {
    ipv6_address g = from_groups(0xff02, 0, 0, 0, 0, 1, 0xff00, 0);
    g.bytes[13] = a.bytes[13];
    g.bytes[14] = a.bytes[14];
    g.bytes[15] = a.bytes[15];
    return g;
  }
  [[nodiscard]] constexpr std::uint16_t group(int i) const noexcept {
    return static_cast<std::uint16_t>(bytes[2 * i] << 8 | bytes[2 * i + 1]);
  }
  [[nodiscard]] constexpr bool is_any() const noexcept { return *this == any(); }
  [[nodiscard]] constexpr bool is_loopback() const noexcept { return *this == loopback(); }
  [[nodiscard]] constexpr bool is_multicast() const noexcept { return bytes[0] == 0xff; }
  [[nodiscard]] constexpr bool is_link_local() const noexcept { // fe80::/10
    return bytes[0] == 0xfe && (bytes[1] & 0xc0) == 0x80;
  }
  // A multicast address's scope (RFC 4291 2.7: 1 interface, 2 link, 5 site, 0xe global).
  [[nodiscard]] constexpr unsigned multicast_scope() const noexcept { return bytes[1] & 0x0f; }
  [[nodiscard]] constexpr bool is_v4_mapped() const noexcept {
    for (int i = 0; i < 10; ++i)
      if (bytes[i] != 0)
        return false;
    return bytes[10] == 0xff && bytes[11] == 0xff;
  }
  // The IPv4 address of a mapped one (any other gives its low 32 bits).
  [[nodiscard]] constexpr ipv4_address v4() const noexcept {
    return ipv4_address::from_octets(bytes[12], bytes[13], bytes[14], bytes[15]);
  }
  // True if the first `prefix` bits equal `other`'s.
  [[nodiscard]] constexpr bool matches(const ipv6_address& other, unsigned prefix) const noexcept {
    for (unsigned i = 0; i < 16 && prefix > 0; ++i, prefix = prefix > 8 ? prefix - 8 : 0) {
      const std::uint8_t m = prefix >= 8 ? 0xff : static_cast<std::uint8_t>(0xff00u >> prefix);
      if ((bytes[i] & m) != (other.bytes[i] & m))
        return false;
    }
    return true;
  }
};

// An IPv6 address and port: an io::endpoint (decision 0026); with mapped addresses, a
// dual-stack backend's endpoint.
class ipv6_endpoint {
public:
  using address_type = ipv6_address;
  static constexpr std::size_t text_max = 53; // "[" 45 (mapped form) "]:65535"

  constexpr ipv6_endpoint() noexcept = default;
  constexpr ipv6_endpoint(const ipv6_address& a, std::uint16_t p) noexcept
      : address_(a), port_(p) {}
  constexpr explicit ipv6_endpoint(ipv4_endpoint e) noexcept
      : address_(ipv6_address::mapped(e.address())), port_(e.port()) {}

  [[nodiscard]] constexpr ipv6_address address() const noexcept { return address_; }
  [[nodiscard]] constexpr std::uint16_t port() const noexcept { return port_; }
  [[nodiscard]] constexpr bool is_v4() const noexcept { return address_.is_v4_mapped(); }
  [[nodiscard]] constexpr ipv4_endpoint v4() const noexcept { return {address_.v4(), port_}; }
  constexpr auto operator<=>(const ipv6_endpoint&) const = default;

private:
  ipv6_address address_;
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
  // RFC 2464 7: 33:33 and the group's low 32 bits.
  static constexpr mac_address for_ipv6_multicast(const ipv6_address& g) noexcept {
    return {{0x33, 0x33, g.bytes[12], g.bytes[13], g.bytes[14], g.bytes[15]}};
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

// Writes "02:00:5e:00:53:0a" (17 characters, lower-case) and returns the length.
constexpr std::size_t format(const mac_address& mac, char* out) noexcept {
  std::size_t n = 0;
  for (const std::uint8_t b : mac.bytes) {
    if (n != 0)
      out[n++] = ':';
    out[n++] = "0123456789abcdef"[b >> 4];
    out[n++] = "0123456789abcdef"[b & 0xf];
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

namespace detail {
constexpr std::size_t format_port(std::uint16_t port, char* out) noexcept {
  char digits[5];
  std::size_t d = 0, n = 0;
  unsigned p = port;
  do {
    digits[d++] = static_cast<char>('0' + p % 10);
    p /= 10;
  } while (p);
  while (d)
    out[n++] = digits[--d];
  return n;
}
} // namespace detail

// Writes the RFC 5952 text (at most 45 characters): lower-case hexadecimal without leading
// zeros; the longest run of two or more zero groups, the first of equals, as "::"; a mapped
// IPv4 address as ::ffff:a.b.c.d.
constexpr std::size_t format(const ipv6_address& a, char* out) noexcept {
  std::size_t n = 0;
  if (a.is_v4_mapped()) {
    constexpr char prefix[] = "::ffff:";
    for (std::size_t i = 0; i + 1 < sizeof prefix; ++i)
      out[n++] = prefix[i];
    return n + format(a.v4(), out + n);
  }
  int best = -1, best_len = 0;
  for (int i = 0; i < 8;) {
    if (a.group(i) != 0) {
      ++i;
      continue;
    }
    int j = i;
    while (j < 8 && a.group(j) == 0)
      ++j;
    if (j - i > best_len && j - i >= 2) {
      best = i;
      best_len = j - i;
    }
    i = j;
  }
  for (int i = 0; i < 8; ++i) {
    if (i == best) {
      out[n++] = ':';
      out[n++] = ':';
      i += best_len - 1;
      continue;
    }
    if (i > 0 && i != best + best_len)
      out[n++] = ':';
    const unsigned g = a.group(i);
    bool started = false;
    for (int s = 12; s >= 0; s -= 4) {
      const unsigned d = (g >> s) & 0xf;
      if (d == 0 && !started && s > 0)
        continue;
      started = true;
      out[n++] = static_cast<char>(d < 10 ? '0' + d : 'a' + d - 10);
    }
  }
  return n;
}

// Writes "[address]:port" (at most ipv6_endpoint::text_max characters).
constexpr std::size_t format(const ipv6_endpoint& e, char* out) noexcept {
  std::size_t n = 0;
  out[n++] = '[';
  n += format(e.address(), out + n);
  out[n++] = ']';
  out[n++] = ':';
  return n + detail::format_port(e.port(), out + n);
}

// The text of an address, an endpoint or a MAC address (format's) as an object that holds it:
// `std::printf("%s\n", io::text(address).c_str())`. Nothing is allocated; c_str() and the
// view are good as long as the object, in such a call to its end.
class text {
public:
  template <class T>
    requires requires(const T& t, char* out) { format(t, out); }
  constexpr explicit text(const T& address) noexcept
      : size_(static_cast<std::uint8_t>(format(address, chars_))) {}
  [[nodiscard]] constexpr const char* c_str() const noexcept { return chars_; }
  constexpr operator std::string_view() const noexcept { // NOLINT(google-explicit-constructor)
    return {chars_, size_};
  }

private:
  char chars_[ipv6_endpoint::text_max + 1] = {}; // the longest there is, and its end
  std::uint8_t size_;
};

// Dotted-quad text: four decimal octets, no leading zeros (so no octal reading), nothing
// else.
constexpr std::optional<ipv4_address> parse_ipv4(std::string_view s) noexcept {
  std::uint32_t v = 0;
  std::size_t i = 0;
  for (int part = 0; part < 4; ++part) {
    if (part > 0) {
      if (i >= s.size() || s[i] != '.')
        return std::nullopt;
      ++i;
    }
    const std::size_t start = i;
    unsigned octet = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9' && i - start < 3)
      octet = octet * 10 + static_cast<unsigned>(s[i++] - '0');
    if (i == start || octet > 255 || (s[start] == '0' && i - start > 1))
      return std::nullopt;
    v = v << 8 | octet;
  }
  if (i != s.size())
    return std::nullopt;
  return ipv4_address{v};
}

// RFC 4291 2.2 text: eight groups of up to four hexadecimal digits, one "::" for a run of
// zero groups, and optionally a dotted quad as the last 32 bits. No zone, no brackets.
constexpr std::optional<ipv6_address> parse_ipv6(std::string_view s) noexcept {
  std::uint16_t g[8] = {};
  int count = 0, gap = -1; // groups written; where "::" stands
  std::size_t i = 0;
  if (s.size() >= 2 && s[0] == ':' && s[1] == ':') {
    gap = 0;
    i = 2;
  } else if (!s.empty() && s[0] == ':') {
    return std::nullopt;
  }
  while (i < s.size()) {
    if (count == 8)
      return std::nullopt;
    // A dotted quad: the rest of the text, for the last two groups.
    std::size_t stop = i;
    while (stop < s.size() && s[stop] != ':')
      ++stop;
    if (s.substr(i, stop - i).find('.') != std::string_view::npos) {
      if (stop != s.size() || count > 6)
        return std::nullopt;
      const auto v4 = parse_ipv4(s.substr(i));
      if (!v4)
        return std::nullopt;
      g[count++] = static_cast<std::uint16_t>(v4->value >> 16);
      g[count++] = static_cast<std::uint16_t>(v4->value);
      i = s.size();
      break;
    }
    if (stop == i || stop - i > 4)
      return std::nullopt;
    unsigned v = 0;
    for (std::size_t k = i; k < stop; ++k) {
      const char c = s[k];
      const int d = c >= '0' && c <= '9'   ? c - '0'
                    : c >= 'a' && c <= 'f' ? c - 'a' + 10
                    : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                           : -1;
      if (d < 0)
        return std::nullopt;
      v = v << 4 | static_cast<unsigned>(d);
    }
    g[count++] = static_cast<std::uint16_t>(v);
    i = stop;
    if (i == s.size())
      break;
    ++i; // past ':'
    if (i < s.size() && s[i] == ':') {
      if (gap >= 0)
        return std::nullopt; // a second "::"
      gap = count;
      ++i;
    } else if (i == s.size()) {
      return std::nullopt; // a trailing single ':'
    }
  }
  if (gap < 0 ? count != 8 : count > 7)
    return std::nullopt;
  std::uint16_t out[8] = {};
  if (gap < 0) {
    for (int k = 0; k < 8; ++k)
      out[k] = g[k];
  } else {
    for (int k = 0; k < gap; ++k)
      out[k] = g[k];
    for (int k = gap; k < count; ++k)
      out[8 - (count - k)] = g[k];
  }
  return ipv6_address::from_groups(out[0], out[1], out[2], out[3], out[4], out[5], out[6], out[7]);
}

// A transport endpoint of some address family (decision 0026). Backends name theirs as
// `endpoint_type`, and generic code takes it from there.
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
static_assert(endpoint<ipv6_endpoint>);
static_assert(sizeof(ipv6_endpoint) == 18);

} // namespace vtr::io
