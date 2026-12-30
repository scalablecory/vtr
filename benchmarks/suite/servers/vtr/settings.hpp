// What the shop is told when it starts, in words: a command line, or what an image has in its
// place.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>

#include "shop.hpp"

namespace shop {

inline constexpr std::string_view usage =
    "shop --listen ADDRESS:PORT --postgres ADDRESS:PORT --memcached ADDRESS:PORT\n"
    "     [--connections COUNT]     to PostgreSQL at most (100)\n"
    "     [--listen-tls ADDRESS:PORT --certificate FILE --key FILE]     PEM files; on one\n"
    "                               processor HTTP/3 too, at the same port of UDP\n"
    "     [--listen-h2c ADDRESS:PORT]     HTTP/2 without TLS";

// Nothing when the words are not of this usage. Each of the `cores` needs a connection. The
// options point into the words' texts.
inline std::optional<options> read(std::span<const std::string_view> words, std::uint32_t cores) {
  options out;
  out.servers.connections = std::max(out.servers.connections, cores);
  for (; words.size() >= 2; words = words.subspan(2)) {
    const std::string_view name = words[0], value = words[1];
    if (name == "--listen") {
      out.listen = value;
    } else if (name == "--listen-tls") {
      out.listen_tls = value;
    } else if (name == "--listen-h2c") {
      out.listen_h2c = value;
    } else if (name == "--certificate") {
      out.certificate = value;
    } else if (name == "--key") {
      out.key = value;
    } else if (name == "--postgres") {
      out.servers.postgres = value;
    } else if (name == "--memcached") {
      out.servers.memcached = value;
    } else if (name == "--connections") {
      out.servers.connections = charconv::to_integer<std::uint32_t>(value).value_or(0);
      if (out.servers.connections == 0)
        return {};
    } else {
      return {};
    }
  }
  const bool secure = !out.certificate.empty() && !out.key.empty();
  if (!words.empty() || out.listen.empty() || out.servers.postgres.empty() ||
      out.servers.memcached.empty() || secure == out.listen_tls.empty())
    return {};
  return out;
}

} // namespace shop
