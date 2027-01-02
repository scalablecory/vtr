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
#include <optional>
#include <string_view>
#include <type_traits>
#include <vtr/arena/arena.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/detail/own_text.hpp>
#include <vtr/web/serve_error.hpp>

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

namespace detail {
// What web::at takes; nothing for every other text.
constexpr std::optional<io::ipv6_endpoint> endpoint_of(std::string_view text) noexcept {
  const std::size_t colon = text.rfind(':');
  if (colon == std::string_view::npos)
    return {};
  const std::string_view digits = text.substr(colon + 1);
  if (digits.empty() || digits.size() > 5)
    return {};
  std::uint32_t number = 0;
  for (const char c : digits) {
    if (c < '0' || c > '9')
      return {};
    number = number * 10 + static_cast<std::uint32_t>(c - '0');
  }
  if (number > 0xffff)
    return {};
  const auto port = static_cast<std::uint16_t>(number);
  std::string_view host = text.substr(0, colon);
  if (host.starts_with('[') && host.ends_with(']')) {
    const auto six = io::parse_ipv6(host.substr(1, host.size() - 2));
    return six ? std::optional(io::ipv6_endpoint(*six, port)) : std::nullopt;
  }
  const auto four = io::parse_ipv4(host);
  if (!four)
    return {};
  // One listener for both families, as from_everywhere has.
  return io::ipv6_endpoint(
      four->is_any() ? io::ipv6_address::any() : io::ipv6_address::mapped(*four), port);
}
// A text in a program's source that web::at cannot take does not compile, and the compiler names
// this function, which is no constexpr one. It has a body for Clang 20, which in a generic lambda
// leaves a consteval constructor's call to the running program.
[[noreturn]] inline void web_at_takes_an_address_and_a_port_as_10_0_0_7_8443() {
  raise<invalid_argument>(serve_error::bad_address);
}
} // namespace detail

// One address of this machine and the port there, in place of web::port and web::from_everywhere:
// web::at{"10.0.0.7:8443"}, web::at{"[fd00::7]:8443"}. It is for a machine in several networks that
// serves one of them, and for a program that is told where to serve: web::at{text}, for a text
// that is known only when it runs. A text in the source that is no address and port does not
// compile. Port 0 takes a free one.
//
// Whoever reaches the address is let in. So 127.0.0.1 and [::1] are for this machine alone, as a
// server without this option is, and 0.0.0.0 and [::] are web::from_everywhere: every address of
// the machine, IPv4 and IPv6 both. An address that the machine has not (yet) is a failure:
// serve_error::no_such_address. A machine without an operating system takes one of its own and is
// reached at all of them.
struct at {
  using serve_option = void;
  io::ipv6_endpoint where;

  template <std::size_t N>
  consteval at(const char (&text)[N]) {
    const auto read = detail::endpoint_of({text, N - 1});
    if (!read)
      detail::web_at_takes_an_address_and_a_port_as_10_0_0_7_8443();
    where = *read;
  }
  // Throws: invalid_argument (serve_error::bad_address).
  constexpr explicit at(std::string_view text) {
    const auto read = detail::endpoint_of(text);
    if (!read)
      raise<invalid_argument>(serve_error::bad_address);
    where = *read;
  }
  // Whether other machines can reach it.
  [[nodiscard]] constexpr bool for_everybody() const noexcept {
    const io::ipv6_address host = where.address();
    return !(host.is_loopback() || (host.is_v4_mapped() && host.v4().is_loopback()));
  }
};

inline constexpr unsigned no_limit = ~0u;

// How much work is let in. Nothing bounds the connections and the requests unless it is said
// here: then a server that is asked for more than this machine has memory for refuses, or ends.
// Over HTTP/1.1 a connection has one request at a time, so the two are the levels of one limit,
// soft and hard: with {.connections = 1200, .requests = 1000} number 1001 is told to come back,
// and at 1200 nobody is let in. With web::h2 and web::h3 one connection
// has many, and `requests_per_connection` says how many.
struct limits {
  using serve_option = void;
  // At the same time. A connection over the limit is answered with 503 and closed.
  unsigned connections = no_limit;
  // At the same time. A request over the limit is answered with 503, and its connection stays.
  unsigned requests = no_limit;
  // At the same time on one connection, for web::h2 and web::h3: over HTTP/1.1 there is one. The
  // client is told the number, and holds more back. With `no_limit` there are as many as it asks
  // for, and each request takes its memory when it comes.
  unsigned requests_per_connection = no_limit;
  // One after the other on one connection over HTTP/1.1: the answer to the last one says that the
  // server closes it, and the client opens another. For who has a reason to, such as clients that
  // shall move to another server in time. web::h2 and web::h3 don't look at it.
  unsigned requests_until_close = no_limit;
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
    return connections > 0 && requests > 0 && requests_per_connection > 0 &&
           requests_until_close > 0 && header_bytes > 0 && receive_bytes > 0 &&
           header_bytes <= most_bytes && receive_bytes <= most_bytes &&
           body_bytes <= ~std::size_t{0} / 2;
  }
};

// How long is waited for whom.
struct times {
  using serve_option = void;
  time::duration silence = time::seconds(30); // for the first byte of the next request
  // From there to the end of its fields. With web::h2 it holds for each frame but a body's, and
  // its end is the connection's: a line that stops for so long in the middle of one loses every
  // request on it. The time in which the server writes, and does not read, is not counted then.
  time::duration head = time::seconds(10);
  time::duration body = time::seconds(30); // from there to the end of its body
  // For a client to take an answer. It begins again with each piece that the client takes, so it
  // ends one that takes nothing, and not one that is slow.
  time::duration sending = time::seconds(30);
  // From the stop until requests that are still without their answer are cut off.
  time::duration last_answers = time::seconds(5);
  // After so much silence a connection gives its buffers back and waits without them: 16 KiB, and
  // 54 KiB more with web::https. It takes them again when something comes, of which the client sees
  // nothing. Zero, or more than `silence`, is never. (Not for HTTP/2 and HTTP/3, whose connections
  // keep theirs.)
  time::duration quiet = time::seconds(1);

  // Refuses a time that is not positive; `last_answers` and `quiet` may be zero.
  [[nodiscard]] constexpr bool valid() const noexcept {
    constexpr time::duration zero{};
    return silence > zero && head > zero && body > zero && sending > zero && last_answers >= zero &&
           quiet >= zero;
  }
};

// Names under which people reach the server, beside `localhost`: web::called{"house.example"}.
// Host names and addresses, without `http://` and without a port; an IPv6 address with or without
// its brackets. A server that is for this machine alone answers to them too, and pages of websites
// with these names, at any port, may change things here (vtr/web/serve.hpp, "Who reaches it").
// With web::https a name has no underscore: no certificate can have one.
// It copies the texts, each into a block of the default pool, which the server keeps to its end.
// Throws: out_of_space.
template <std::size_t N>
struct called {
  using serve_option = void;
  std::array<detail::own_text, N> names;

  template <std::convertible_to<std::string_view>... Text>
    requires(sizeof...(Text) == N)
  called(const Text&... name) : names{detail::own_text(name)...} {}
};
template <std::convertible_to<std::string_view>... Text>
called(const Text&...) -> called<sizeof...(Text)>;

// Where every request's arena takes its memory, in place of the server's own: for a handler
// that keeps an arena (http::request::take_arena) after the server has ended. It outlives them.
struct arenas_from {
  using serve_option = void;
  alloc::arena_memory& memory;
};

// Who is told what the server has to say, a line at a time, in place of the console:
// web::tells{[&](std::string_view line) noexcept { log.add(line); }}. The lines are for
// people: where it serves, which handler failed and with what, and what it waits for at its end.
// In a program on every core one core calls it at a time, also for servers at several ports.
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
