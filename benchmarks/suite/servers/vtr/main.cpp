// The shop of benchmarks/suite/contract.md on vtr, on one core:
//   shop --listen 127.0.0.1:8080 --postgres 127.0.0.1:5432 --memcached 127.0.0.1:11211
#include <charconv>
#include <print>
#include <span>
#include <string_view>
#include <vtr/net/system_cores.hpp>
#include <vtr/net/system_network.hpp>

#include "shop.hpp"

namespace {

constexpr std::string_view usage =
    "shop --listen ADDRESS:PORT --postgres ADDRESS:PORT --memcached ADDRESS:PORT\n"
    "     [--connections COUNT]     to PostgreSQL at most (100)\n"
    "     [--listen-tls ADDRESS:PORT --certificate FILE --key FILE]     PEM files";

bool read(shop::options& out, std::span<char* const> words) {
  for (; words.size() >= 2; words = words.subspan(2)) {
    const std::string_view name = words[0], value = words[1];
    if (name == "--listen") {
      out.listen = value;
    } else if (name == "--listen-tls") {
      out.listen_tls = value;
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
      if (wrong != std::errc{} || end != value.data() + value.size())
        return false;
    } else {
      return false;
    }
  }
  const bool secure = !out.certificate.empty() && !out.key.empty();
  return words.empty() && !out.listen.empty() && !out.servers.postgres.empty() &&
         !out.servers.memcached.empty() && secure == !out.listen_tls.empty();
}

} // namespace

int main(int argc, char** argv) try {
  shop::options asked;
  if (!read(asked, std::span(argv, static_cast<std::size_t>(argc)).subspan(1))) {
    std::println(stderr, "{}", usage);
    return 2;
  }
  // A comparison would give it more processors than it uses, and the others all of theirs.
  if (const std::size_t given = vtr::net::usable_cores(); given != 1) {
    std::println(stderr,
                 "shop: it was given {} processors and uses one so far. Start it with one, as in: "
                 "taskset -c 0 shop ...",
                 given);
    return 2;
  }
  vtr::net::run([&](auto& net) { return shop::serve(net, asked); });
} catch (const vtr::failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
