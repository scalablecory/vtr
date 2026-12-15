// What every web host (linux, uefi, sim: platforms/web-host/README.md) shares behind
// `web::run<Api>(state...)`: the application's state objects kept for the server's life,
// the router over them, the server's settings, and the fetcher bound only when the table
// takes one. A host supplies the I/O (a listener, sockets, timers, a resolver's server)
// and calls these; the application file sees none of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/web/fetch.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web_host/limits.hpp>

namespace vtr::web_host {

// Each request's arena room for its handler: a coroutine handler's frame, which holds the
// fetcher's and the client's coroutines where Clang elides them into it (16 KB measured
// in web_serve_test), plus what a get keeps in the arena (its body up to
// fetch_config::max_body, the Date and Host fields).
inline constexpr std::uint32_t handler_room = 16 * 1024 + web::fetch_config{}.max_body + 512;

// The server's settings on every host: http's defaults, with handler_room.
inline http::server_config server_config() noexcept {
  http::server_config c;
  c.limits.handler_room = handler_room;
  return c;
}

// The application: its state objects, built from `run`'s arguments and kept here, and the
// router over them, with `Fetcher` bound after them when some route of `Api` takes one
// (web::binds_state); otherwise no fetcher is named and `fetcher` may be null. Neither
// copied nor moved: the router refers to the state objects.
template <class Api, class Fetcher, class... State>
class application {
public:
  static constexpr bool fetches = web::binds_state<Api, Fetcher>;
  using router_type =
      std::conditional_t<fetches, web::router<Api, State..., Fetcher>, web::router<Api, State...>>;

  // `fetcher` must outlive the application (null when `fetches` is false).
  template <class... Args>
  explicit application(Fetcher* fetcher, Args&&... args)
      : states_(std::forward<Args>(args)...),
        router_(make(fetcher, std::index_sequence_for<State...>{})) {}
  application(const application&) = delete;
  application& operator=(const application&) = delete;

  [[nodiscard]] router_type& handler() noexcept { return router_; }
  [[nodiscard]] const web::router_stats& stats() const noexcept { return router_.stats(); }
  // The state object of type `T` among the application's, or null: what a host fills in
  // after start (connect_identity, https.hpp).
  template <class T>
  [[nodiscard]] T* state() noexcept {
    if constexpr ((std::is_same_v<T, State> || ...))
      return &std::get<T>(states_);
    else
      return nullptr;
  }

private:
  template <std::size_t... I>
  router_type make(Fetcher* fetcher, std::index_sequence<I...>) noexcept {
    if constexpr (fetches)
      return router_type(std::get<I>(states_)..., *fetcher);
    else {
      (void)fetcher;
      return router_type(std::get<I>(states_)...);
    }
  }

  std::tuple<State...> states_; // the application's, for the server's life
  router_type router_;
};

} // namespace vtr::web_host
