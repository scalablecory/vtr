// How the router runs the filters of a route (filters.hpp): each is called as a handler is
// (invoke.hpp), on the request matched anew, and leaves what it passes in `passed`, whose
// members the later ones and the handler then bind as state objects.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/detail/invoke.hpp>
#include <vtr/web/filters.hpp>
#include <vtr/web/handler_task.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web::detail {

// Whether parameters bind a web::arena&.
template <class Args>
struct binds_arena : std::false_type {};
template <class... A>
struct binds_arena<std::tuple<A...>> : std::bool_constant<(is_arena<A> || ...)> {};

// The arena that filter `Guard` binds, one of its own: whatever it does with it, the
// request's keeps the head, which the next step reads again. Nothing for a filter that takes
// none. Its first block is `room`, here and not in the request's arena, which a handler may
// take and give back while what the filter passed is still needed; more comes from the
// memory that the request's arena draws from.
template <class Guard>
struct filter_arena {
  static constexpr bool used = binds_arena<typename Guard::traits::args>::value;
  static constexpr std::size_t first_bytes = 1024; // a small coroutine's frame and some text
  struct none {};
  struct some {
    alignas(alloc::arena::fast_align) std::byte room[first_bytes];
    std::optional<alloc::arena> own;
  };
  [[no_unique_address]] std::conditional_t<used, some, none> held;

  // `rq` as the filter's parameters bind it.
  [[nodiscard]] http::request over(const http::request& rq) noexcept {
    if constexpr (used) {
      held.own.emplace(std::span<std::byte>(held.room), rq.arena().memory());
      return rq.with_arena(*held.own);
    } else {
      return rq;
    }
  }
};

// What the filters of a route passed, in their order; the last is destroyed first, as it may
// refer to an earlier one, and each before the arena that its text may lie in.
template <class... Guards>
struct passed {
  // For a route without a filter, which asks for none: Clang wants the name all the same.
  template <std::size_t K>
  void found() noexcept = delete;
};
template <class First, class... Rest>
struct passed<First, Rest...> {
  [[no_unique_address]] filter_arena<First> memory;
  std::optional<typename First::value> first;
  passed<Rest...> rest;

  // Filter `K`'s part of this.
  template <std::size_t K>
  [[nodiscard]] auto& part() noexcept {
    if constexpr (K == 0)
      return *this;
    else
      return rest.template part<K - 1>();
  }
  // What filter `K` passed, for those after it, none of which may change it.
  template <std::size_t K>
  [[nodiscard]] const auto& found() noexcept {
    return *part<K>().first;
  }
};

// What is thrown for filter `Fn` when the status that it returned refuses nobody, as the 200
// of another server that it handed on: the request is answered with 500, and its failure's
// text, which a server's log has, names the filter. Whoever writes the filter decides whether
// this can happen, not a client.
template <auto Fn>
struct no_refusal {
  enum class error : std::uint8_t { status_refuses_nobody = 1 };

  static consteval const char* function() { return __PRETTY_FUNCTION__; }
  // "...[with auto Fn = who_asks]" (GCC) or "...[Fn = &who_asks]" (Clang).
  static consteval std::string_view name() {
    std::string_view all = function();
    constexpr std::string_view before = "Fn = ";
    if (const std::size_t at = all.find(before); at != std::string_view::npos)
      all.remove_prefix(at + before.size());
    all.remove_suffix(1);
    if (all.starts_with('&'))
      all.remove_prefix(1);
    return all;
  }
  static constexpr std::string_view says =
      "a web::filter returned a status that is no refusal (4xx or 5xx): ";
  static constexpr auto text = [] {
    std::array<char, says.size() + name().size() + 1> out{};
    std::ranges::copy(name(), std::ranges::copy(says, out.begin()).out);
    return out;
  }();
  static const char* describe(std::uint16_t /*detail*/) noexcept { return text.data(); }
  static constexpr error_domain domain{"web", &describe};
  friend constexpr const error_domain& domain_of(error) noexcept { return domain; }
  friend constexpr errc to_errc(error) noexcept { return errc::invalid_argument; }
};

// One filter's call: ready when a plain filter has run, else awaited as a coroutine handler's
// answer is. It has `passed`, its value in `slot`, or the response is written.
struct filter_call : awaited_response {
  void* slot = nullptr; // the std::optional of the value that this filter passes
  bool passed = false;

  // Throws `invalid_argument` for a status that refuses nobody (no_refusal), which only a
  // result that declares no outcomes can hold.
  template <class Heads, auto Fn, class R>
  void settle(http::response& rs, R r) {
    using value = typename passed_value<R>::type;
    if (!r.has_value()) {
      if constexpr (std::same_as<R, result<value>>)
        if (r.code() < 400 || r.code() > 599) [[unlikely]] {
          failed();
          vtr::raise<vtr::invalid_argument>(no_refusal<Fn>::error::status_refuses_nobody);
        }
      write_result<Heads>(rs, r.refusal());
      return;
    }
    static_cast<std::optional<value>*>(slot)->emplace(*std::move(r));
    passed = true;
  }
};

// finish_route, for a filter.
template <class T, class Heads, auto Fn>
void finish_filter(awaited_response& a) {
  auto& p = std::coroutine_handle<handler_promise<T>>::from_address(a.frame().address()).promise();
  if (p.failure) [[unlikely]] {
    a.failed();
    std::rethrow_exception(std::exchange(p.failure, nullptr));
  }
  VTR_ASSERT(p.has_value);
  static_cast<filter_call&>(a).settle<Heads, Fn>(a.response(), std::move(p.value));
}

// Whether parameters bind the request or the response itself.
template <class Args>
struct binds_message : std::false_type {};
template <class... A>
struct binds_message<std::tuple<A...>>
    : std::bool_constant<((std::derived_from<std::remove_cvref_t<A>, http::request> ||
                           std::derived_from<std::remove_cvref_t<A>, http::response>) ||
                          ...)> {};

// Filter `Guard` of route `Placed`, as invoke() takes a route. Its captures are the first of
// the route's.
template <class Placed, class Guard>
struct placed_filter {
  static constexpr bool is_filter = true;
  static constexpr auto handler = Guard::function;
  using traits = typename Guard::traits;
  static constexpr std::string_view method = Placed::method;
  static constexpr const route_info& info = Placed::info;
  static_assert(!binds_message<typename traits::args>::value,
                "web::filter: it takes neither the request, whose memory it could take away "
                "from the handler, nor the response: it reads a header field with web::field, "
                "and answers with what it returns");
  template <class T, class Heads>
  static constexpr awaited_response::finish_fn finish = &finish_filter<T, Heads, handler>;
};

// What a dispatch does for a request of a table with filters: the first one starts the
// route (`more`, or answers at once where nothing has to be waited for), ...
struct first_step {
  static constexpr bool is_step = true;
  vtr::task<void>& more;
};
// ... the next ones each run the filter `at`, ...
template <class... Guards>
struct filter_step {
  static constexpr bool is_step = true;
  using chain = type_list<Guards...>;
  passed<Guards...>& found;
  std::size_t at;
  filter_call call{};

  template <class Placed, class Heads, class State, class... S>
  bind_status run(const State& m, const http::request& rq, http::response& rs,
                  std::string_view query, S&... states) {
    bind_status st = bound;
    [&]<std::size_t... K>(std::index_sequence<K...>) {
      (void)((K == at ? (st = one<Placed, Heads, K>(m, rq, rs, query, states...), true) : false) ||
             ...);
    }(std::index_sequence_for<Guards...>{});
    return st;
  }
  template <class Placed, class Heads, std::size_t K, class State, class... S>
  bind_status one(const State& m, const http::request& rq, http::response& rs,
                  std::string_view query, S&... states) {
    using guard = std::tuple_element_t<K, std::tuple<Guards...>>;
    auto& mine = found.template part<K>();
    call.slot = &mine.first;
    const http::request seen = mine.memory.over(rq);
    no_reader* const none = nullptr;
    return [&]<std::size_t... B>(std::index_sequence<B...>) {
      return invoke<placed_filter<Placed, guard>, Heads>(call, m, seen, rs, query, none, states...,
                                                         found.template found<B>()...);
    }(std::make_index_sequence<K>{});
  }
};
// ... and the last calls the handler, whose task is built into `out`.
template <class Pending, class... Guards>
struct last_step {
  static constexpr bool is_step = true;
  using chain = type_list<Guards...>;
  passed<Guards...>& found;
  Pending& out;

  template <class Placed, class Heads, class State, class Reader, class... S>
  bind_status run(const State& m, const http::request& rq, http::response& rs,
                  std::string_view query, Reader* reader, S&... states) {
    return [&]<std::size_t... B>(std::index_sequence<B...>) {
      return invoke<Placed, Heads>(out, m, rq, rs, query, reader, states...,
                                   found.template found<B>()...);
    }(std::index_sequence_for<Guards...>{});
  }
  void record_route(std::uint16_t& out_current, std::uint16_t route) noexcept {
    out.record_route(out_current, route);
  }
};

template <class Out>
concept router_step = requires { Out::is_step; };
// Whether a dispatch comes after a filter.
template <class Out>
inline constexpr bool behind_filters = false;
template <class Pending, class First, class... Rest>
inline constexpr bool behind_filters<last_step<Pending, First, Rest...>> = true;

// The statuses that the filters of a table answer with a text head (heads.hpp).
template <class Guards>
struct guard_codes;
template <class... Guards>
struct guard_codes<type_list<Guards...>> {
  static constexpr std::size_t named =
      (std::size_t{0} + ... +
       code_array(typename codes_of<typename Guards::traits::result>::type{}).size());
  template <std::size_t N>
  static constexpr void add_to(code_set<N>& out) noexcept {
    (
        [&] {
          for (const std::uint16_t c :
               code_array(typename codes_of<typename Guards::traits::result>::type{}))
            out.add(c);
        }(),
        ...);
  }
};

} // namespace vtr::web::detail
