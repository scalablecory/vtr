// The shop of benchmarks/suite/contract.md on vtr, on every core that it is started with:
//   shop --listen 127.0.0.1:8080 --postgres 127.0.0.1:5432 --memcached 127.0.0.1:11211
#include <cstdint>
#include <print>
#include <string_view>
#include <vector>
#include <vtr/allocators/new_or_crash.hpp>
#include <vtr/net/system_cores.hpp>

#include "enough_connections.hpp"
#include "settings.hpp"

int main(int argc, char** argv) try {
  const auto cores = static_cast<std::uint32_t>(vtr::net::usable_cores());
  const std::vector<std::string_view> words(argv + 1, argv + argc);
  const auto asked = shop::read(words, cores);
  if (!asked) {
    std::println(stderr, "{}", shop::usage);
    return 2;
  }
  if (const auto why = shop::too_few_connections(asked->servers.connections, cores); !why.empty()) {
    std::println(stderr, "shop: {}", why);
    return 2;
  }
  shop::post_office others;
  shop::techempower::cached_worlds rows;
  vtr::net::run_on_every_core([](auto& net, auto&... all) { return shop::serve(net, all...); },
                              vtr::net::one_each<shop::services>(asked->servers), others, rows,
                              *asked);
} catch (const vtr::failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}
