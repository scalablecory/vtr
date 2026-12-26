// The program that these tests serve, clients that write their own bytes, and the frame that
// runs both on a made-up network.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/serve.hpp>

namespace lamp_house {

using namespace vtr;
using namespace vtr::literals;
using net::testing::made_up_network;

struct house {
  exec::executor* loop = nullptr;
  bool lamp = false;
  int thinking = 0; // handlers under way
  int most_thinking = 0;
  bool stopped = false; // a handler's token said so
};
inline std::string_view porch(house& home) { return home.lamp ? "on" : "off"; }
inline web::no_content_t turn_on(house& home) {
  home.lamp = true;
  return web::no_content();
}
inline std::string_view broken(house&) { raise<io_failure>(errc::timed_out); }
// Answers after two seconds, or says that it was told to stop.
inline web::handler_task<std::string_view> think(web::arena&, house& home, io::cancel_token stop) {
  home.most_thinking = std::max(home.most_thinking, ++home.thinking);
  const auto slept = co_await home.loop->sleep_for(2_s, stop);
  --home.thinking;
  home.stopped |= !slept.has_value();
  co_return "thought";
}
// Goes on for a minute, whatever it is told.
inline web::handler_task<std::string_view> stubborn(web::arena&, house& home) {
  (void)co_await home.loop->sleep_for(1_min);
  co_return "at last";
}
inline task<void> news(web::event_writer& out, house& home) {
  (void)co_await out.send({.data = "hello"});
  (void)co_await home.loop->sleep_for(1_h, out.stop());
  home.stopped = out.stop().requested();
}
struct lamp_api : web::routes<web::get<"/porch", porch>, web::put<"/porch/on", turn_on>,
                              web::get<"/broken", broken>, web::get<"/think", think>,
                              web::get<"/stubborn", stubborn>, web::events<"/news", news>> {};

inline const io::ipv6_address here =
    io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

inline std::string get(std::string_view path, std::string_view host = "localhost") {
  return "GET " + std::string(path) + " HTTP/1.1\r\nHost: " + std::string(host) + "\r\n\r\n";
}

// One connection to a server on this machine.
class caller {
public:
  explicit caller(made_up_network& net) noexcept : net_(&net) {}
  // Whether somebody took the connection.
  task<bool> connect(std::uint16_t port = 8080) {
    auto stream = co_await net_->connect({here, port}, {});
    if (stream)
      stream_.emplace(std::move(*stream));
    co_return stream_.has_value();
  }
  task<bool> say(std::string text) {
    auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
    out.set_region(0, static_cast<std::uint32_t>(text.size()));
    const auto sent = co_await stream_->write(std::move(out), {}, io::write_option::flush);
    co_return sent.status.has_value();
  }
  // What comes until the server closes (then `closed`) or is silent for `patience`.
  task<std::string> hear(time::duration patience = 1_s) {
    std::string all;
    try {
      while (true) {
        std::string part(500, '\0');
        const auto got = co_await io::within(net_->loop(), patience, [&](io::cancel_token stop) {
          return stream_->read(lease::borrow(std::as_writable_bytes(std::span(part))), stop);
        });
        closed = !got.status ? got.status.error() != io::error::timed_out : *got.status == 0;
        if (!got.status || *got.status == 0)
          break;
        all.append(part, 0, *got.status);
      }
    } catch (const vtr::connection_failure&) {
      closed = was_reset = true;
    }
    co_return all;
  }
  void hang_up() { stream_.reset(); }

  bool closed = false;
  bool was_reset = false; // closed without an end of what was sent

private:
  made_up_network* net_;
  std::optional<made_up_network::stream_type> stream_;
};

// All that the server sends for `text` on a connection of its own.
inline task<std::string> answer_to(made_up_network& net, std::string text,
                                   std::uint16_t port = 8080) {
  caller one(net);
  const bool taken = co_await one.connect(port);
  if (!taken)
    co_return "(no connection)";
  (void)co_await one.say(std::move(text));
  co_return co_await one.hear();
}

inline task<void> when_both(task<void> one, task<void> other) {
  co_await when_all(std::move(one), std::move(other));
}

inline bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

// A network with a house on it, and what a client there saw.
template <class Network>
struct scene_on {
  Network net;
  house home{.loop = &net.loop()};
  std::vector<std::string> got; // answers
  time::instant stopped, ended; // when the client stopped the server, and when that ended
  io::cancel_source* token = nullptr;

  void stop() {
    stopped = net.loop().now();
    token->request_cancel();
  }
  auto sleep(time::duration time) { return net.loop().sleep_for(time); }
};
using scene = scene_on<made_up_network>;

template <class Api, class Scene, class... Option>
task<void> serve_house(Scene& on, const Option&... option) {
  co_await web::serve<Api>(on.net, on.home, option..., on.token->token());
  on.ended = on.net.loop().now();
}
// Serves the scene's house until `client`, which runs beside the server, stops it, by the scene
// or by a Ctrl-C.
template <class Api = lamp_api, class Scene, class... Option>
void play(Scene& on, task<void> (*client)(std::type_identity_t<Scene>&), const Option&... option) {
  io::cancel_source stop;
  on.token = &stop;
  net::run(on.net, [&](auto&) { return when_both(serve_house<Api>(on, option...), client(on)); });
}

} // namespace lamp_house
