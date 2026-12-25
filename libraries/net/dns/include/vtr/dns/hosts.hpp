// The names that no name server is asked for: those of a hosts file's text, in the format of
// hosts(5), and the special ones: localhost (RFC 6761 6.3), .local (RFC 6762 22.1), .invalid
// (RFC 6761 6.4) and .onion (RFC 7686 2). For a resolver made of dns::resolver, as
// net::resolver and system_resolver are; dns::resolver itself asks for every name.
//
// Each line of a hosts file is an address and the names that have it. `#` begins a comment. A
// line whose first word is no address is skipped, as is an IPv6 address with a `%zone`, which
// dns::result has no room for. The text is untrusted: it is read once for each lookup, never
// past its end, and nothing here throws.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns {

namespace detail {

// The text's next word, taken off its front: up to a blank or a comment; empty at the end.
constexpr std::string_view take_word(std::string_view& line) noexcept {
  constexpr std::string_view blanks = " \t\r\f\v";
  line.remove_prefix(std::min(line.find_first_not_of(blanks), line.size()));
  const std::string_view word = line.substr(0, line.find_first_of(" \t\r\f\v#"));
  line.remove_prefix(word.size());
  return word;
}

constexpr char lower(char c) noexcept {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
constexpr bool same_letters(std::string_view a, std::string_view b) noexcept {
  return std::ranges::equal(a, b, {}, lower, lower);
}
// Without the dot that ends a full name.
constexpr std::string_view without_root(std::string_view name) noexcept {
  return name.ends_with('.') ? name.substr(0, name.size() - 1) : name;
}
// Whether `name` is `domain` or a name under it.
constexpr bool is_under(std::string_view name, std::string_view domain) noexcept {
  name = without_root(name);
  if (name.size() < domain.size() ||
      !same_letters(name.substr(name.size() - domain.size()), domain))
    return false;
  return name.size() == domain.size() || name[name.size() - domain.size() - 1] == '.';
}

// Adds the address that `word` is, if it is one of the family, once, while there is room.
inline void add_address(std::string_view word, family kind, result& out) noexcept {
  std::array<std::byte, 16> bytes{};
  if (kind == family::ipv4) {
    const auto parsed = io::parse_ipv4(word);
    if (!parsed)
      return;
    store_be32(bytes.data(), parsed->value);
  } else {
    const auto parsed = io::parse_ipv6(word);
    if (!parsed)
      return;
    std::memcpy(bytes.data(), parsed->bytes.data(), bytes.size());
  }
  const auto used = out.addresses.begin() + out.count;
  if (out.count < max_addresses && std::find(out.addresses.begin(), used, bytes) == used)
    out.addresses[out.count++] = bytes;
}

} // namespace detail

// What `text`, a hosts file's, says of `name`: `ok` and its addresses of the family, those of
// several lines together in their order, max_addresses at most; no_data when it is there with
// the other family's alone; no_such_name when it is not there. Capitals and a dot at the end
// make no difference. `expires` is not set: how long the text holds is the caller's to say.
inline result find_in_hosts(std::string_view text, std::string_view name, family kind) noexcept {
  result out;
  out.type = record_type(kind);
  out.code = status::no_such_name;
  name = detail::without_root(name);
  if (name.empty())
    return out;
  while (!text.empty()) {
    const std::size_t end = std::min(text.find('\n'), text.size());
    std::string_view line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    const std::string_view address = detail::take_word(line);
    if (address.empty())
      continue;
    for (auto word = detail::take_word(line); !word.empty(); word = detail::take_word(line)) {
      if (!detail::same_letters(detail::without_root(word), name))
        continue;
      if (io::parse_ipv4(address) || io::parse_ipv6(address))
        out.code = status::no_data;
      detail::add_address(address, kind, out);
      break;
    }
  }
  if (out.count != 0)
    out.code = status::ok;
  return out;
}

// How long an answer that no server gave is good for: it is there for the asking.
inline constexpr time::duration given_here_for = time::seconds(60);

namespace detail {

// known_here, with what the hosts file says of the name from `find`.
std::optional<result> known_with(std::string_view name, family kind, time::instant now,
                                 const auto& find) noexcept {
  dns::name parsed;
  const host_text copy(name);
  if (!copy.c_str() || !parsed.assign(copy.c_str()) || io::parse_ipv4(name) || io::parse_ipv6(name))
    return std::nullopt;
  result out;
  out.type = record_type(kind);
  if (is_under(name, "localhost")) {
    add_address(kind == family::ipv4 ? "127.0.0.1" : "::1", kind, out);
    out.code = status::ok;
  } else if (out = find(); out.code == status::no_such_name) {
    if (is_under(name, "local"))
      out.code = status::local_name;
    else if (!is_under(name, "invalid") && !is_under(name, "onion"))
      return std::nullopt;
  }
  out.expires = now + given_here_for;
  out.from_cache = true;
  return out;
}

} // namespace detail

// The answer to `name` that is known without a server, if there is one: `localhost` and what
// is under it are this machine, whatever the hosts file says; then the hosts file's text
// (empty: none); then `.local` is refused with local_name, and `.invalid` and `.onion` do not
// exist. Null: ask a server, which also is how an address as text and what is no name are
// answered, by dns::resolver. For a text that is asked often, or is long: hosts_table.hpp.
inline std::optional<result> known_here(std::string_view name, family kind, std::string_view hosts,
                                        time::instant now) noexcept {
  return detail::known_with(name, kind, now, [&] { return find_in_hosts(hosts, name, kind); });
}

} // namespace vtr::dns
