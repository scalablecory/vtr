// web-server for every freestanding target, as network_probe.cpp has the clients: a template
// over a network, on one that is broken. Built, never run.
#include "broken_board.hpp"

#include <optional>
#include <string_view>

#include <vtr/net/run.hpp>
#include <vtr/web/serve.hpp>

namespace network_freestanding {

struct lamp {
  bool on = false;
};
std::string_view porch(const lamp& at) { return at.on ? "on" : "off"; }
struct lamp_api : web::routes<web::get<"/porch", porch>> {};

// What a machine without an operating system has beside: nobody else on it, a console, and an
// address of its own.
struct machine : board {
  static constexpr bool has_loopback = false;
  void tell(std::string_view) noexcept {}
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept { return {}; }
};

task<void> serve(machine& alone, board& other, lamp& home, io::cancel_token stop) {
  co_await web::serve<lamp_api>(alone, home, web::port{80}, stop);
  co_await web::serve<lamp_api>(other, home, web::limits{.requests = 10}, web::times{}, stop);
}

} // namespace network_freestanding

void serve_probe(network_freestanding::machine& alone, network_freestanding::lamp& home);
void serve_probe(network_freestanding::machine& alone, network_freestanding::lamp& home) {
  vtr::net::run(alone, [&](network_freestanding::machine& on) {
    return network_freestanding::serve(on, on, home, {});
  });
}
