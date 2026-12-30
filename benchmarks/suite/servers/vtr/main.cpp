// The shop of benchmarks/suite/contract.md on vtr, on every core that it is started with:
//   shop --listen 127.0.0.1:8080 --postgres 127.0.0.1:5432 --memcached 127.0.0.1:11211
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <print>
#include <span>
#include <string_view>
#include <vtr/net/system_cores.hpp>

#include "shop.hpp"

namespace {

constexpr std::string_view usage =
    "shop --listen ADDRESS:PORT --postgres ADDRESS:PORT --memcached ADDRESS:PORT\n"
    "     [--connections COUNT]     to PostgreSQL at most (100)\n"
    "     [--listen-tls ADDRESS:PORT --certificate FILE --key FILE]     PEM files; on one\n"
    "                               processor HTTP/3 too, at the same port of UDP\n"
    "     [--listen-h2c ADDRESS:PORT]     HTTP/2 without TLS";

// Nothing when the words are not of this usage. Each of the `cores` needs a connection.
std::optional<shop::options> read(std::span<char* const> words, std::uint32_t cores) {
  shop::options out;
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
      const auto [end, wrong] =
          std::from_chars(value.data(), value.data() + value.size(), out.servers.connections);
      if (wrong != std::errc{} || end != value.data() + value.size() ||
          out.servers.connections == 0)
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

} // namespace

int main(int argc, char** argv) try {
  const auto cores = static_cast<std::uint32_t>(vtr::net::usable_cores());
  const auto asked = read(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), cores);
  if (!asked) {
    std::println(stderr, "{}", usage);
    return 2;
  }
  if (const auto why = shop::too_few_connections(asked->servers.connections, cores); !why.empty()) {
    std::println(stderr, "shop: {}", why);
    return 2;
  }
  shop::post_office others;
  shop::techempower::cached_worlds rows(shop::techempower::rows);
  vtr::net::run_on_every_core([](auto& net, auto&... all) { return shop::serve(net, all...); },
                              vtr::net::one_each<shop::services>(asked->servers), others, rows,
                              *asked);
} catch (const vtr::failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
