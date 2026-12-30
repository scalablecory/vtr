// web-server for every freestanding target, as network_probe.cpp has the clients: a template
// over a network, on one that is broken. Built, never run.
#include "broken_board.hpp"

#include <optional>
#include <string_view>

#include <vtr/net/run.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/page.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/serve.hpp>

namespace network_freestanding {

struct lamp {
  bool on = false;
};
std::string_view porch(const lamp& at) { return at.on ? "on" : "off"; }
web::page picture(const lamp& at, http::response& answer) {
  struct shown {
    std::string_view name;
    int number;
    bool on;
  };
  web::page out(answer);
  out.add<"<input type=\"checkbox\" checked=\"{on}\"><a href=\"/{name}?n={number}\">{name}</a>">(
      shown{"porch", 1, at.on});
  return out;
}
struct lamp_api : web::routes<web::get<"/porch", porch>, web::get<"/", picture>> {};

// What a machine without an operating system has beside: nobody else on it, a console, and an
// address of its own.
struct machine : board {
  static constexpr bool has_loopback = false;
  void tell(std::string_view) noexcept {}
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept { return {}; }
};

// A place in flash, as kept::value makes them.
struct flash {
  std::optional<web::kept_identity> there;
  task<std::optional<web::kept_identity>> load() { co_return there; }
  task<void> save(web::kept_identity value) {
    there = value;
    co_return;
  }
};
struct password_in_flash {
  std::optional<web::kept_password> there;
  task<std::optional<web::kept_password>> load() { co_return there; }
  task<void> save(web::kept_password value) {
    there = value;
    co_return;
  }
};

struct plain_words {
  std::string_view answer_refusal(const web::refused&) const noexcept { return "no"; }
};

task<void> serve(machine& alone, board& other, lamp& home, io::cancel_token stop) {
  co_await web::serve<lamp_api>(alone, home, web::port{80}, stop);
  co_await web::serve<lamp_api>(other, home, web::limits{.requests = 10}, web::times{}, stop);
  flash key;
  co_await web::serve<lamp_api>(alone, home, web::port{443},
                                web::https{.credentials = web::kept_in(key)}, stop);
  co_await web::serve<lamp_api>(alone, home, web::port{443}, web::https{}, stop);
  password_in_flash word;
  co_await web::serve<lamp_api>(alone, home, web::port{443}, web::https{},
                                web::password{.kept = web::kept_in(word)}, stop);
  co_await web::serve<lamp_api>(alone, home, web::port{80}, web::password_over_http{}, stop);
  co_await web::serve<lamp_api>(alone, home, web::at{"192.0.2.7:443"},
                                web::https{.credentials = web::from_pem("chain", "key")}, stop);
  const plain_words refusals;
  co_await web::serve<lamp_api>(other, home, refusals, web::at{"0.0.0.0:80"}, stop);
}

} // namespace network_freestanding

void serve_probe(network_freestanding::machine& alone, network_freestanding::lamp& home);
void serve_probe(network_freestanding::machine& alone, network_freestanding::lamp& home) {
  vtr::net::run(alone, [&](network_freestanding::machine& on) {
    return network_freestanding::serve(on, on, home, {});
  });
}
