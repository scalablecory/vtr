// Prepared header sets (decision 0028): header fields validated and serialized once into a
// byte image, which each message head then copies (or sends as it is). A set prepared at
// compile time is a static byte array, its size computed from the fields:
//
//   constexpr auto common = http::prepare([] {
//     return std::array{http::field{"Server", "vtr"}, http::field{"Cache-Control", "no-store"}};
//   });
//   constexpr auto ok = http::prepare_response<200>([] {
//     return std::array{http::field{"Cache-Control", "no-store"}};
//   });   // "HTTP/1.1 200 OK\r\nCache-Control: no-store\r\n"
//
// The fields come from a lambda (a constant the size can be computed from; a function
// parameter is not one). An invalid field, or one the connection writes itself, fails to
// compile. prepare_into() and prepare_response_into() do the same at run time, into the
// caller's storage, for values known only at start-up. A head named by a type (head_type)
// has its image in prepared_head<H>, and a handler lists the heads it answers with
// (head_list), so a server of another version can send its own image of the same head.
//
// Validation is add_field's (RFC 9110 5.1 token names; no CR, LF or NUL in values), and a
// set may not hold the fields the connection owns: Content-Length, Transfer-Encoding and
// Connection always; Date and Host in a response. A response image for a status without
// content (1xx, 204, 304) may not hold Content-Type.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/http/parser.hpp>

namespace vtr::http {

// Fields a set holds that the connection would otherwise write itself.
enum prepared_has : std::uint8_t { has_server = 1, has_content_type = 2, has_host = 4 };

// What a set is for: the fields the connection owns differ.
enum class prepared_for : std::uint8_t { response, request };

enum class prepare_error : std::uint8_t {
  invalid_field, // a name that is not a token, or CR, LF or NUL in a value
  owned_field,   // a field the connection writes itself
  bad_status,    // a status outside 100-999
  too_many,      // more than 255 fields
  no_room,       // the output storage is too small
};

// A prepared set as the connection uses it: its image (each line ending CR LF, a prepared
// response's status line first) and what it holds. Borrowed: the image must outlive every
// head written from it.
struct prepared_view {
  std::string_view image;
  std::uint16_t status = 0; // a prepared response's status; 0 for a field set
  std::uint8_t count = 0;   // fields in the set
  std::uint8_t flags = 0;   // prepared_has bits
  prepared_for use = prepared_for::response;
  [[nodiscard]] constexpr bool has(prepared_has f) const noexcept { return (flags & f) != 0; }
  [[nodiscard]] constexpr bool empty() const noexcept { return image.empty(); }
};

namespace detail {

constexpr bool prepared_name_ok(std::string_view n) noexcept {
  if (n.empty())
    return false;
  for (char c : n)
    if (!is_tchar(c))
      return false;
  return true;
}

constexpr bool prepared_value_ok(std::string_view v) noexcept {
  for (char c : v)
    if (c == '\r' || c == '\n' || c == '\0')
      return false;
  return true;
}

constexpr bool without_content(std::uint16_t status) noexcept {
  return status < 200 || status == 204 || status == 304;
}

constexpr bool owned_by_connection(std::string_view name, prepared_for use,
                                   std::uint16_t status) noexcept {
  if (iequal(name, "Content-Length") || iequal(name, "Transfer-Encoding") ||
      iequal(name, "Connection"))
    return true;
  if (use == prepared_for::response && (iequal(name, "Date") || iequal(name, "Host")))
    return true;
  return status != 0 && without_content(status) && iequal(name, "Content-Type");
}

constexpr std::uint8_t prepared_flag(std::string_view name) noexcept {
  if (iequal(name, "Server"))
    return has_server;
  if (iequal(name, "Content-Type"))
    return has_content_type;
  if (iequal(name, "Host"))
    return has_host;
  return 0;
}

// "HTTP/1.1 200 OK\r\n"
constexpr std::size_t status_line_size(std::uint16_t status) noexcept {
  return 9 + 3 + 1 + reason_phrase(status).size() + 2;
}

struct prepared_meta {
  std::size_t size = 0;
  std::uint8_t count = 0, flags = 0;
};

// Validates `fields` and, with `out` non-null, writes the image there (the caller has
// measured it first: `out` holds at least the size a null `out` returned).
constexpr std::expected<prepared_meta, prepare_error> build_prepared(std::span<const field> fields,
                                                                     std::uint16_t status,
                                                                     prepared_for use,
                                                                     char* out) noexcept {
  if (status != 0 && (status < 100 || status > 999))
    return std::unexpected(prepare_error::bad_status);
  if (fields.size() > 255)
    return std::unexpected(prepare_error::too_many);
  prepared_meta m;
  auto put = [&](std::string_view s) {
    if (out)
      for (std::size_t i = 0; i < s.size(); ++i)
        out[m.size + i] = s[i];
    m.size += s.size();
  };
  if (status != 0) {
    // status-code is exactly 3DIGIT (RFC 9112 4): written in place.
    const char digits[3] = {static_cast<char>('0' + status / 100),
                            static_cast<char>('0' + status / 10 % 10),
                            static_cast<char>('0' + status % 10)};
    put("HTTP/1.1 ");
    put(std::string_view(digits, 3));
    put(" ");
    put(reason_phrase(status));
    put("\r\n");
  }
  for (const field& f : fields) {
    if (!prepared_name_ok(f.name) || !prepared_value_ok(f.value))
      return std::unexpected(prepare_error::invalid_field);
    if (owned_by_connection(f.name, use, status))
      return std::unexpected(prepare_error::owned_field);
    m.flags = static_cast<std::uint8_t>(m.flags | prepared_flag(f.name));
    put(f.name);
    put(": ");
    put(f.value);
    put("\r\n");
  }
  m.count = static_cast<std::uint8_t>(fields.size());
  return m;
}

} // namespace detail

// A set prepared at compile time: exactly its bytes, and what it holds.
template <std::size_t N>
struct prepared_fields {
  std::array<char, N> bytes{};
  std::uint16_t status = 0;
  std::uint8_t count = 0, flags = 0;
  prepared_for use = prepared_for::response;
  [[nodiscard]] constexpr prepared_view view() const noexcept {
    return {std::string_view(bytes.data(), N), status, count, flags, use};
  }
  constexpr operator prepared_view() const noexcept { return view(); } // NOLINT: by design
};

namespace detail {
template <prepared_for Use, std::uint16_t Status, class F>
consteval auto prepare_at_compile_time() {
  constexpr auto fields = F{}();
  constexpr auto meta = build_prepared(std::span<const field>(fields), Status, Use, nullptr);
  static_assert(meta.has_value(), "a prepared set holds an invalid field, or one the "
                                  "connection writes itself (see vtr/http/prepared.hpp)");
  prepared_fields<meta->size> p{};
  (void)build_prepared(std::span<const field>(fields), Status, Use, p.bytes.data());
  p.status = Status;
  p.count = meta->count;
  p.flags = meta->flags;
  p.use = Use;
  return p;
}
} // namespace detail

// Fields for any response (no status line). `F` is a captureless lambda returning a
// std::array of http::field.
template <class F>
consteval auto prepare(F) {
  return detail::prepare_at_compile_time<prepared_for::response, 0, F>();
}
// Fields for requests (Host allowed; the framing fields and Connection are not).
template <class F>
consteval auto prepare_request_fields(F) {
  return detail::prepare_at_compile_time<prepared_for::request, 0, F>();
}
// A whole response head but for the fields the connection adds: the status line, then
// the fields. Its status replaces the response's when it is used.
template <std::uint16_t Status, class F>
consteval auto prepare_response(F) {
  static_assert(Status >= 100 && Status <= 999, "a status is three digits");
  return detail::prepare_at_compile_time<prepared_for::response, Status, F>();
}

// The run-time forms: validate `fields` and write the image into `out`, which must
// outlive the view (and every head written from it).
constexpr std::expected<prepared_view, prepare_error>
prepare_into(std::span<const field> fields, std::span<char> out,
             prepared_for use = prepared_for::response) noexcept {
  const auto m = detail::build_prepared(fields, 0, use, nullptr);
  if (!m)
    return std::unexpected(m.error());
  if (m->size > out.size())
    return std::unexpected(prepare_error::no_room);
  (void)detail::build_prepared(fields, 0, use, out.data());
  return prepared_view{std::string_view(out.data(), m->size), 0, m->count, m->flags, use};
}
constexpr std::expected<prepared_view, prepare_error>
prepare_response_into(std::uint16_t status, std::span<const field> fields,
                      std::span<char> out) noexcept {
  if (status < 100 || status > 999)
    return std::unexpected(prepare_error::bad_status);
  const auto m = detail::build_prepared(fields, status, prepared_for::response, nullptr);
  if (!m)
    return std::unexpected(m.error());
  if (m->size > out.size())
    return std::unexpected(prepare_error::no_room);
  (void)detail::build_prepared(fields, status, prepared_for::response, out.data());
  return prepared_view{std::string_view(out.data(), m->size), status, m->count, m->flags,
                       prepared_for::response};
}

// The Content-Type a response has when its handler sets none (response_fields). A function,
// not a variable: a copy of a constant variable would make the program hold the variable.
constexpr std::string_view default_content_type() noexcept { return "text/plain; charset=utf-8"; }

// A response head known at compile time, as a type: `H::status` (100 to 999) and
// `H::fields()`, a static constexpr function returning a std::array of field. Naming the
// head by a type gives it one image per program (prepared_head) that a second encoding
// (http2's HPACK image of the same head) can be found from.
template <class H>
concept head_type = requires {
  { H::status } -> std::convertible_to<std::uint16_t>;
  H::fields();
};

namespace detail {
template <class H>
struct fields_of {
  constexpr auto operator()() const noexcept { return H::fields(); }
};
} // namespace detail

// Head `H`'s image (a prepared response: its status line, then its fields), one object per
// program, so its address names the head: what response_fields::use takes.
template <head_type H>
inline constexpr auto prepared_head =
    detail::prepare_at_compile_time<prepared_for::response, H::status, detail::fields_of<H>>();

// The heads a handler answers with, as its member type `prepared_heads` (a head_list), for a
// server that keeps another image per head (http2's HPACK image) and finds it from the
// prepared_head a response uses. heads_of_t is a handler's list, empty when it declares none.
template <class... H>
struct head_list {};
// A handler's head_list: none for a handler without `prepared_heads`.
template <class Handler>
struct heads_of {
  using type = head_list<>;
};
// A handler's head_list: its `prepared_heads`.
template <class Handler>
  requires requires { typename Handler::prepared_heads; }
struct heads_of<Handler> {
  using type = typename Handler::prepared_heads;
};
template <class Handler>
using heads_of_t = typename heads_of<Handler>::type;

// Whether `set` can be a server's always_fields (http::server_config, http2::server_config):
// empty, or a response field set with no status line and neither Server nor Content-Type,
// which belong to each response.
constexpr bool always_fields_ok(const prepared_view& set) noexcept {
  return set.empty() || (set.use == prepared_for::response && set.status == 0 &&
                         (set.flags & (has_server | has_content_type)) == 0);
}

} // namespace vtr::http
