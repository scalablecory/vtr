// What web::serve (vtr/web/serve.hpp) can be told, each a type of its own: it stands in the
// call, in any order, behind the state objects. What is not named is not linked.
//
//   web::serve<api>(net, home, web::port{80}, web::from_everywhere{},
//                   web::limits{.requests = 1000}, stop);
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vtr/arena/arena.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web {

// The port. 0 takes a free one, which the line that serve prints names.
struct port {
  using serve_option = void;
  std::uint16_t number = 8080;
};

// Other machines may connect too, over IPv4 and IPv6. Without it, only programs on this one.
struct from_everywhere {
  using serve_option = void;
};

inline constexpr unsigned no_limit = ~0u;

// How much work is let in. Nothing bounds the connections and the requests unless it is said
// here: then a server that is asked for more than this machine has memory for refuses, or ends.
// The two are the levels of one limit, soft and hard, for a connection has one request at a
// time: with {.connections = 1200, .requests = 1000} number 1001 is told to come back, and at
// 1200 nobody is let in.
struct limits {
  using serve_option = void;
  // At the same time. A connection over the limit is answered with 503 and closed.
  unsigned connections = no_limit;
  // At the same time. A request over the limit is answered with 503, and its connection stays.
  unsigned requests = no_limit;
  // A request's first line and its fields, each field counting 32 bytes more. A longer one is
  // answered with 431.
  std::uint32_t header_bytes = 8192;
  // A body that a handler is given whole. A longer one is answered with 413.
  std::uint64_t body_bytes = 64 * 1024;
  // What is read of a connection ahead of the program; TCP holds the sender back when it is
  // full. Each connection has a buffer of this size, or of `header_bytes` if that is more.
  std::uint32_t receive_bytes = 16384;

  static constexpr std::uint32_t most_bytes = 1u << 30;
  // Refuses a limit of zero, but for bodies, a size over `most_bytes`, and a body that is
  // larger than half of what this machine's pointers reach.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return connections > 0 && requests > 0 && header_bytes > 0 && receive_bytes > 0 &&
           header_bytes <= most_bytes && receive_bytes <= most_bytes &&
           body_bytes <= ~std::size_t{0} / 2;
  }
};

// How long is waited for whom.
struct times {
  using serve_option = void;
  time::duration silence = time::seconds(30); // for the first byte of the next request
  time::duration head = time::seconds(10);    // from there to the end of its fields
  time::duration body = time::seconds(30);    // from there to the end of its body
  time::duration sending = time::seconds(30); // for a client to take an answer, or a part of one
  // From the stop until requests that are still without their answer are cut off.
  time::duration last_answers = time::seconds(5);

  // Refuses a time that is not positive; `last_answers` may be zero.
  [[nodiscard]] constexpr bool valid() const noexcept {
    constexpr time::duration zero{};
    return silence > zero && head > zero && body > zero && sending > zero && last_answers >= zero;
  }
};

namespace detail {
// A text that an option can keep a view of: not one that owns its bytes and is made in the call,
// as `folder + "/house.key"`, which would be gone before the server starts.
template <class Text>
concept lasting_text =
    std::convertible_to<Text, std::string_view> &&
    (std::is_lvalue_reference_v<Text> || std::is_trivially_copyable_v<std::remove_cvref_t<Text>>);
} // namespace detail

// Names under which people reach a server that is for this machine alone, beside `localhost`:
// web::called{"house.example"}. Host names and addresses, without `http://` and without a port.
// The texts outlive the server.
template <std::size_t N>
struct called {
  using serve_option = void;
  std::array<std::string_view, N> names;

  template <detail::lasting_text... Text>
    requires(sizeof...(Text) == N)
  constexpr called(Text&&... name) noexcept : names{std::string_view(name)...} {}
};
template <detail::lasting_text... Text>
called(Text&&...) -> called<sizeof...(Text)>;

// Where every request's arena takes its memory, in place of the server's own: for a handler
// that keeps an arena (http::request::take_arena) after the server has ended. It outlives them.
struct arenas_from {
  using serve_option = void;
  alloc::arena_memory& memory;
};

// Who is told what the server has to say, a line at a time, in place of the console:
// web::tells{[&](std::string_view line) noexcept { log.add(line); }}. The lines are for
// people: where it serves, which handler failed and with what, and what it waits for at its end.
template <std::invocable<std::string_view> Listener>
struct tells {
  using serve_option = void;
  static_assert(std::is_nothrow_invocable_v<Listener&, std::string_view>,
                "web::tells: the function is noexcept, for it also hears of what was thrown");
  Listener hears;
};
template <class Listener>
tells(Listener) -> tells<Listener>;

// Whether a type stands in web::serve's call as an option.
template <class T>
concept serve_option = requires { typename std::remove_cvref_t<T>::serve_option; };

} // namespace vtr::web
