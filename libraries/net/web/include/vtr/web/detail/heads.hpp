// The heads the router sends prepared (decisions 0028 and 0048): each status a table can
// answer with a text body or none (results.hpp) has its head as a type, text_head<Code>:
// the status line and, for a status with content, Content-Type text/plain. Its HTTP/1.1
// image is http::prepared_head<text_head<Code>>, built at compile time, which the response
// uses (response_fields::use), so the server copies it rather than writing the status
// digits, the reason phrase and the field; the router lists every head it uses
// (router::prepared_heads), so http2's server sends the head's HPACK image instead. Only the
// statuses a table names are instantiated: their codes come from the handlers' result
// types, the predicates' failure statuses and the router's own refusals.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vtr/http/prepared.hpp>
#include <vtr/http/server.hpp>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web::detail {

// The head of a response with status `Code` and a text body (or none): a head_type.
template <std::uint16_t Code>
struct text_head {
  static constexpr std::uint16_t status = Code;
  // 1xx, 204 and 304 have no content, so no Content-Type (http's prepared sets refuse one).
  static constexpr auto fields() noexcept {
    if constexpr (Code < 200 || Code == 204 || Code == 304)
      return std::array<http::field, 0>{};
    else
      return std::array{http::field{"Content-Type", http::default_content_type()}};
  }
};

// A list of statuses, as a type.
template <std::uint16_t... Codes>
struct codes {};

template <class A, class B>
struct join_codes;
template <std::uint16_t... A, std::uint16_t... B>
struct join_codes<codes<A...>, codes<B...>> {
  using type = codes<A..., B...>;
};

// The statuses result type `R` answers with a text head: text 200; a status_of its code;
// unavailable_t 503; a web::result its value's and its declared outcomes'; web::created
// with text 201; a coroutine's its value's. A body type (body_writer) or a run-time
// web::status names none: its head is written at run time.
template <class R>
struct codes_of {
  using type = codes<>;
};
template <class R>
  requires std::is_convertible_v<const R&, std::string_view>
struct codes_of<R> {
  using type = codes<200>;
};
template <std::uint16_t C, fixed_string Word>
struct codes_of<status_of<C, Word>> {
  using type = codes<C>;
};
template <fixed_string Challenge, fixed_string Word>
struct codes_of<unauthorized_t<Challenge, Word>> {
  using type = codes<401>;
};
template <>
struct codes_of<unavailable_t> {
  using type = codes<unavailable_t::code>;
};
template <class T, class... E>
struct codes_of<result<T, E...>> {
  using type = typename join_codes<typename codes_of<T>::type, codes<E::code...>>::type;
};
template <class T>
struct codes_of<created_with<T>> {
  using type =
      std::conditional_t<std::is_convertible_v<const T&, std::string_view>, codes<201>, codes<>>;
};
template <class T>
struct codes_of<handler_task<T>> {
  using type = typename codes_of<T>::type;
};

template <std::uint16_t... C>
consteval std::array<std::uint16_t, sizeof...(C)> code_array(codes<C...>) noexcept {
  return {C...};
}

// A set of statuses built in constant evaluation, each once, in the order first added.
template <std::size_t N>
struct code_set {
  std::uint16_t at[N == 0 ? 1 : N]{};
  std::size_t size = 0;
  constexpr void add(std::uint16_t code) noexcept {
    for (std::size_t i = 0; i < size; ++i)
      if (at[i] == code)
        return;
    at[size++] = code;
  }
};

// The codes of a code_set constant, as a type.
template <auto Set, class Seq = std::make_index_sequence<Set.size>>
struct codes_from;
template <auto Set, std::size_t... I>
struct codes_from<Set, std::index_sequence<I...>> {
  using type = codes<Set.at[I]...>;
};

// Whether a handler's parameters (a std::tuple) bind the response: its handler may set the
// content type or status itself, so the router uses no prepared head for it.
template <class Args>
struct binds_response : std::false_type {};
template <class... A>
struct binds_response<std::tuple<A...>>
    : std::bool_constant<(std::same_as<A, http::response&> || ...)> {};
template <class Args>
inline constexpr bool binds_response_v = binds_response<Args>::value;

// The prepared heads of a list of statuses, as views: one table per router.
template <class List>
struct head_table;
template <std::uint16_t... Codes>
struct head_table<codes<Codes...>> {
  static constexpr http::prepared_view views[] = {http::prepared_head<text_head<Codes>>.view()...};
};

// The statuses of a router that marks refusals (refuse.hpp).
template <class List>
struct refusals_marked {};
template <class List>
struct head_table<refusals_marked<List>> : head_table<List> {};
template <class Heads>
inline constexpr bool marks_refusals = false;
template <class List>
inline constexpr bool marks_refusals<refusals_marked<List>> = true;
// The heads for a route: without a prepared one when its handler binds the response.
template <bool BindsResponse, class Heads>
using heads_beside = std::conditional_t<
    !BindsResponse, Heads,
    std::conditional_t<marks_refusals<Heads>, refusals_marked<codes<>>, codes<>>>;

// Uses the head among `heads` of the response's status (src/respond.cpp); otherwise changes
// nothing, and the server writes the head at run time. For a response whose content type is
// the default: the caller checks.
void use_text_head(http::response& rs, std::span<const http::prepared_view> heads) noexcept;

// Whether result type `R` may be written by a body_writer, which sets its own content type.
template <class R>
struct may_set_type : std::bool_constant<body_writer<R>::enabled> {};
template <class T, class... E>
struct may_set_type<result<T, E...>> : may_set_type<T> {};
template <class T>
struct may_set_type<created_with<T>> : may_set_type<T> {};

// The head_list of `Codes`' text heads.
template <class List>
struct heads_for;
template <std::uint16_t... Codes>
struct heads_for<codes<Codes...>> {
  using type = http::head_list<text_head<Codes>...>;
};

} // namespace vtr::web::detail
