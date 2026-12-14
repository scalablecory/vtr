// Probe for research/web-minimal-api.md: a compile-time route table over vtr::http's
// buffered handler. Each route is a type: its pattern ("GET /todos/{id}") is parsed at
// compile time, its handler is a function pointer given as a template argument, and the
// handler's parameter types say how each argument is bound (the application state by
// reference, path captures in order, query<"name", T> from the query string, the request
// itself). Dispatch is a fold over the routes: no table in memory, no allocation, no type
// erasure. A path that matches with another method gets 405 with Allow, built from the
// routes at compile time; a capture that does not convert gets 400.
//
// It stands in for parts that do not exist (the json writer, the result types) with the
// smallest thing that shows the shape. Build and run:
//   tools/probe.py research/web-minimal-api/route_table_probe.cpp --cxx clang
// The run prints each request's status and body and the binary's dispatch code size is
// read with nm (the document gives the command and the numbers).
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/arena.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/http/server.hpp>

namespace web {

// A string usable as a template argument.
template <std::size_t N>
struct fixed_string {
  char text[N]{};
  constexpr fixed_string(const char (&s)[N]) noexcept {
    for (std::size_t i = 0; i < N; ++i)
      text[i] = s[i];
  }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {text, N - 1}; }
};

// One segment of a pattern: a literal, or a capture named in braces.
struct segment {
  std::string_view text;
  bool capture = false;
};

// A pattern "METHOD /a/{b}/c" parsed at compile time; a malformed one fails to compile.
template <fixed_string P>
struct pattern {
  static constexpr std::string_view whole = P.view();
  static constexpr std::size_t space = whole.find(' ');
  static_assert(space != std::string_view::npos, "a pattern is \"METHOD /path\"");
  static constexpr std::string_view method = whole.substr(0, space);
  static constexpr std::string_view path = whole.substr(space + 1);
  static_assert(path.starts_with('/'), "a path starts with /");

  static constexpr std::size_t count = [] {
    std::size_t n = 0;
    for (std::size_t i = 1; i <= path.size(); ++i)
      if (i == path.size() || path[i] == '/')
        ++n;
    return path == "/" ? 0 : n;
  }();
  static constexpr std::array<segment, count> segments = [] {
    std::array<segment, count> out{};
    std::size_t from = 1, k = 0;
    for (std::size_t i = 1; i <= path.size() && k < count; ++i) {
      if (i != path.size() && path[i] != '/')
        continue;
      std::string_view s = path.substr(from, i - from);
      if (s.size() >= 2 && s.front() == '{' && s.back() == '}')
        out[k++] = {s.substr(1, s.size() - 2), true};
      else
        out[k++] = {s, false};
      from = i + 1;
    }
    return out;
  }();
  static constexpr std::size_t captures = [] {
    std::size_t n = 0;
    for (const segment& s : segments)
      n += s.capture;
    return n;
  }();
};

// A query parameter bound by name: query<"limit", std::uint32_t> limit; absent or not
// converting, `value` holds `fallback`.
template <fixed_string Name, class T, T Fallback = T{}>
struct query {
  T value = Fallback;
};

// Handler results. A handler returns a value written as the body (text, or a type with
// write_json standing in for the json library), or a status alone.
struct status {
  std::uint16_t code;
};
template <class T>
struct reply {
  std::uint16_t code = 200;
  T value{};
  constexpr reply(T v) noexcept : value(v) {}
  constexpr reply(status s) noexcept : code(s.code) {}
};

namespace detail {

template <class T>
struct is_query : std::false_type {};
template <fixed_string N, class T, T F>
struct is_query<query<N, T, F>> : std::true_type {};

template <class F>
struct signature;
template <class R, class... A>
struct signature<R (*)(A...)> {
  using result = R;
  using args = std::tuple<A...>;
};

// A parameter bound from a path capture: an integer or a string_view.
template <class A>
constexpr bool from_path = std::is_integral_v<std::remove_cvref_t<A>> ||
                           std::is_same_v<std::remove_cvref_t<A>, std::string_view>;

// Percent-decodes `text` (RFC 3986 2.1). Text with no escape is returned as it is (it
// lives in the request); text with one is decoded into the request's arena, so the view
// lives as long as the arena, which the caller chose. False: a bad escape or a full arena
// (this probe answers 400 for both; the design gives a full arena 500).
template <class Arena>
bool decode(std::string_view text, Arena& arena, std::string_view& out) noexcept {
  if (text.find('%') == std::string_view::npos) {
    out = text;
    return true;
  }
  char* to = static_cast<char*>(arena.allocate(text.size(), 1));
  if (!to)
    return false;
  std::size_t n = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '%') {
      to[n++] = text[i];
      continue;
    }
    unsigned v = 0;
    if (text.size() - i < 3)
      return false;
    auto [end, ec] = std::from_chars(text.data() + i + 1, text.data() + i + 3, v, 16);
    if (ec != std::errc{} || end != text.data() + i + 3)
      return false;
    to[n++] = static_cast<char>(v);
    i += 2;
  }
  out = {to, n};
  return true;
}

struct by_reference {};
template <class A>
using stored_t = std::conditional_t<std::is_lvalue_reference_v<A>, by_reference,
                                    std::remove_cvref_t<A>>;

template <class A, class Arena>
bool convert(std::string_view text, Arena& arena, A& out) noexcept {
  if constexpr (std::is_same_v<A, std::string_view>) {
    return decode(text, arena, out);
  } else {
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && end == text.data() + text.size();
  }
}

// The value of `name` in a query string ("a=1&b=2"), without percent-decoding.
inline std::string_view query_value(std::string_view q, std::string_view name) noexcept {
  while (!q.empty()) {
    const std::size_t amp = q.find('&');
    std::string_view pair = q.substr(0, amp);
    const std::size_t eq = pair.find('=');
    if (pair.substr(0, eq) == name)
      return eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1);
    q = amp == std::string_view::npos ? std::string_view{} : q.substr(amp + 1);
  }
  return {};
}

inline void write_status(vtr::http::response& rs, std::uint16_t code) noexcept {
  rs.status = code;
  rs.write(code == 404 ? "not found\n" : code == 400 ? "bad request\n" : "error\n");
}

template <class T>
void write_body(vtr::http::response& rs, const T& value) noexcept {
  if constexpr (std::is_convertible_v<T, std::string_view>) {
    rs.write(std::string_view(value));
  } else {
    rs.content_type = "application/json";
    value.write_json(rs);
  }
}

template <class R>
void write_result(vtr::http::response& rs, const R& r) noexcept {
  if constexpr (std::is_same_v<R, status>) {
    write_status(rs, r.code);
  } else if constexpr (requires { r.code; r.value; }) {
    if (r.code != 200)
      write_status(rs, r.code);
    else
      write_body(rs, r.value);
  } else {
    write_body(rs, r);
  }
}

} // namespace detail

// A route: a pattern and a plain function. (A coroutine handler would need the server's
// streaming or a buffered-coroutine handler kind; the document discusses it.)
template <fixed_string P, auto Handler>
struct route {
  using pat = pattern<P>;
  using sig = detail::signature<decltype(Handler)>;

  // Matches the path against the pattern, filling the captures in order.
  static bool match(std::string_view path,
                    std::array<std::string_view, pat::captures>& out) noexcept {
    std::size_t at = 1, k = 0;
    if (pat::count == 0)
      return path == "/";
    for (std::size_t i = 0; i < pat::count; ++i) {
      if (at > path.size())
        return false;
      std::size_t end = path.find('/', at);
      if (end == std::string_view::npos)
        end = path.size();
      const std::string_view seg = path.substr(at, end - at);
      if (pat::segments[i].capture) {
        if (seg.empty())
          return false;
        out[k++] = seg;
      } else if (seg != pat::segments[i].text) {
        return false;
      }
      at = end + 1;
    }
    return at == path.size() + 1;
  }

  // Binds each parameter and calls the handler. False when a capture does not convert.
  template <class State, class Arena>
  static bool call(State& state, Arena& arena, const vtr::http::request& rq,
                   vtr::http::response& rs,
                   const std::array<std::string_view, pat::captures>& caps) noexcept {
    return []<std::size_t... I>(std::index_sequence<I...>, State& st, Arena& ar,
                                const vtr::http::request& r, vtr::http::response& out,
                                const std::array<std::string_view, pat::captures>& c) {
      using args = typename sig::args;
      // The index of each path-bound parameter among the path-bound ones.
      constexpr std::array<std::size_t, sizeof...(I)> path_index = [] {
        std::array<std::size_t, sizeof...(I)> idx{};
        std::size_t n = 0;
        ((idx[I] = detail::from_path<std::tuple_element_t<I, args>> ? n++ : 0), ...);
        return idx;
      }();
      constexpr std::size_t bound =
          (std::size_t{0} + ... + detail::from_path<std::tuple_element_t<I, args>>);
      static_assert(bound == pat::captures,
                    "each {capture} binds one integer or string_view parameter, in order");
      // Storage for the converted values only; parameters passed by reference (the state,
      // the arena, the request) take an empty placeholder.
      std::tuple<detail::stored_t<std::tuple_element_t<I, args>>...> values{};
      bool ok = true;
      const std::string_view target = r.target();
      const std::size_t qmark = target.find('?');
      const std::string_view q =
          qmark == std::string_view::npos ? std::string_view{} : target.substr(qmark + 1);
      (
          [&] {
            using A = std::remove_cvref_t<std::tuple_element_t<I, args>>;
            if constexpr (detail::from_path<A>) {
              ok = ok && detail::convert(c[path_index[I]], ar, std::get<I>(values));
            } else if constexpr (detail::is_query<A>::value) {
              (void)detail::convert(detail::query_value(q, [] {
                                      return []<fixed_string N, class T, T F>(query<N, T, F>*) {
                                        return N.view();
                                      }(static_cast<A*>(nullptr));
                                    }()),
                                    ar, std::get<I>(values).value);
            }
          }(),
          ...);
      if (!ok)
        return false;
      auto arg = [&]<std::size_t J>() -> decltype(auto) {
        using A = std::tuple_element_t<J, args>;
        if constexpr (std::is_same_v<std::remove_cvref_t<A>, State>)
          return (st);
        else if constexpr (std::is_same_v<std::remove_cvref_t<A>, Arena>)
          return (ar);
        else if constexpr (std::is_same_v<std::remove_cvref_t<A>, vtr::http::request>)
          return (r);
        else
          return (std::get<J>(values));
      };
      detail::write_result(out, Handler(arg.template operator()<I>()...));
      return true;
    }(std::make_index_sequence<std::tuple_size_v<typename sig::args>>{}, state, arena, rq, rs,
      caps);
  }
};

// The router: an http::handler over the application state and the routes. Holds a
// pointer to the state and nothing else.
template <class State, class... Routes>
struct router {
  State* state;

  // The buffered handler form. The per-request arena is the server's (phase 13h's
  // caller-specified arenas: the composition's arena source, one arena per request); the
  // server does not have it yet, so this stand-in makes one over 512 bytes of stack in
  // this plain function, rewound when it returns.
  void operator()(const vtr::http::request& rq, vtr::http::response& rs) noexcept {
    alignas(16) std::byte room[512];
    vtr::alloc::span_arena arena(room);
    dispatch(arena, rq, rs);
  }

  template <class Arena>
  void dispatch(Arena& arena, const vtr::http::request& rq, vtr::http::response& rs) noexcept {
    const std::string_view path = rq.path();
    const std::string_view method = rq.method();
    bool handled = false, path_matched = false;
    char allow[64];
    std::size_t allow_len = 0;
    (
        [&] {
          if (handled)
            return;
          std::array<std::string_view, Routes::pat::captures> caps{};
          if (!Routes::match(path, caps))
            return;
          if (Routes::pat::method != method &&
              !(method == "HEAD" && Routes::pat::method == "GET")) {
            path_matched = true;
            const std::string_view m = Routes::pat::method;
            if (allow_len + m.size() + 2 <= sizeof allow) {
              if (allow_len) {
                std::memcpy(allow + allow_len, ", ", 2);
                allow_len += 2;
              }
              std::memcpy(allow + allow_len, m.data(), m.size());
              allow_len += m.size();
            }
            return;
          }
          handled = true;
          if (!Routes::call(*state, arena, rq, rs, caps))
            detail::write_status(rs, 400);
        }(),
        ...);
    if (handled)
      return;
    if (path_matched) {
      // The Allow value lives in this frame: copy it into the body's buffer first would be
      // the real design; the probe writes it as the body and names it in the field.
      rs.status = 405;
      rs.write({allow, allow_len});
      return;
    }
    detail::write_status(rs, 404);
  }
};

} // namespace web

// ---- What a user writes (the minimal style) ----

struct todo {
  std::uint32_t id;
  std::string_view title;
  bool done;
  // Stand-in for the json library's writer (12d `json` does not exist yet).
  void write_json(vtr::http::response& rs) const noexcept {
    rs.write("{\"id\":");
    rs.write_number(id);
    rs.write(",\"title\":\"");
    rs.write(title);
    rs.write(done ? "\",\"done\":true}" : "\",\"done\":false}");
  }
};

struct todos {
  todo items[3] = {{1, "boot", true}, {2, "serve", true}, {3, "ship", false}};
};

std::string_view hello() { return "Hello from vtr!\n"; }

web::reply<todo> get_todo(todos& db, std::uint32_t id) {
  for (const todo& t : db.items)
    if (t.id == id)
      return t;
  return web::status{404};
}

std::string_view list_todos(todos&, web::query<"limit", std::uint32_t, 10> limit) {
  return limit.value < 3 ? "some\n" : "all\n";
}

// A handler that allocates: the greeting is built in the request's arena (it lives until
// the response is written), and `name` was percent-decoded into the same arena.
std::string_view greet(vtr::alloc::span_arena& arena, std::string_view name) {
  constexpr std::string_view head = "Hello, ";
  char* out = static_cast<char*>(arena.allocate(head.size() + name.size() + 2, 1));
  if (!out)
    return "Hello!\n";
  std::memcpy(out, head.data(), head.size());
  std::memcpy(out + head.size(), name.data(), name.size());
  std::memcpy(out + head.size() + name.size(), "!\n", 2);
  return {out, head.size() + name.size() + 2};
}

using app = web::router<todos, web::route<"GET /", hello>, web::route<"GET /todos", list_todos>,
                        web::route<"GET /todos/{id}", get_todo>,
                        web::route<"GET /hello/{name}", greet>,
                        // A captureless lambda as the template argument (C++20): it can
                        // capture nothing, by construction. The unary + makes it a
                        // function pointer, which the probe's signature<> reads.
                        web::route<"GET /ping", +[] { return std::string_view("pong\n"); }>>;
static_assert(vtr::http::handler<app>);

// ---- Drive it without a server ----

namespace {
void run(app& a, std::string_view method, std::string_view target) {
  vtr::http::request_head head;
  head.method = method;
  head.target = target;
  const vtr::http::request rq(head, {});
  alignas(16) std::byte storage[2048];
  vtr::lease buf = vtr::lease::borrow(storage);
  buf.clear(vtr::http::response::header_room);
  vtr::http::response rs(buf);
  a(rq, rs);
  const auto body = buf.bytes();
  std::printf("%-6s %-22s -> %u %.*s", method.data(), target.data(),
              static_cast<unsigned>(rs.status), static_cast<int>(body.size()),
              reinterpret_cast<const char*>(body.data()));
  if (body.empty() || body.back() != std::byte{'\n'})
    std::printf("\n");
}
} // namespace

int main() {
  todos db;
  app a{&db};
  run(a, "GET", "/");
  run(a, "GET", "/todos/2");
  run(a, "GET", "/todos/9");
  run(a, "GET", "/todos/x");
  run(a, "GET", "/todos?limit=2");
  run(a, "GET", "/hello/caf%C3%A9");
  run(a, "GET", "/hello/bad%2");
  run(a, "GET", "/ping");
  run(a, "POST", "/todos/2");
  run(a, "GET", "/nothing");
  return 0;
}
