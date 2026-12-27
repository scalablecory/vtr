// What a server with a password (vtr/web/password.hpp) makes of a request, and what it answers to
// who has not signed in. It does no I/O: what a stranger sends is judged here, and nowhere else.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/http/parser.hpp>
#include <vtr/io/address.hpp>
#include <vtr/web/detail/own_password.hpp>
#include <vtr/web/detail/serving.hpp>

namespace vtr::web::detail {

// What a request says of the password.
enum class given : std::uint8_t {
  nothing, // an old cookie too, which a browser sends by itself
  wrong,
  right,
};

// An answer to who has not signed in. What it points to is the program's, the request head's and
// the sign_in's.
struct sign_in_answer {
  std::uint16_t status;
  std::string_view type;
  std::string_view location; // where a right password leads, with the cookie; else empty
  std::string_view cookie;
  std::array<std::string_view, 6> body; // one after the other
};

// The password, and the cookie of who knows it. It does not move: answers point into it.
class sign_in {
public:
  // Of a form only so many bytes are looked at; a longer one is not ours.
  static constexpr std::size_t most_form = 512;

  sign_in() = default;
  sign_in(const sign_in&) = delete;
  sign_in& operator=(const sign_in&) = delete;
  ~sign_in();

  // Whose cookie is not made yet lets nobody in with one.
  own_password password;
  // Makes the cookie of the password, for a server at this port.
  void make_cookie(std::uint16_t port, bool over_https) noexcept;

  // By its cookie, or by an Authorization field of the scheme Basic (RFC 7617), which programs
  // send. One that is right suffices.
  [[nodiscard]] given in_head(const http::request_head& head) const noexcept;
  // Whether the request sends a form, whose body in_form reads.
  [[nodiscard]] static bool sends_form(const http::request_head& head) noexcept;
  // By a field `password` in the body of a form.
  [[nodiscard]] given in_form(std::string_view body) const noexcept;

  // The answer to a request that has not signed in: `from_form` is what in_form says, `from_head`
  // what in_head does.
  [[nodiscard]] sign_in_answer answer(const http::request_head& head, given from_head,
                                      given from_form) const noexcept;

private:
  [[nodiscard]] bool has_cookie(std::string_view field) const noexcept;
  [[nodiscard]] given in_authorization(std::string_view field) const noexcept;

  // "__Host-vtr-8080=0123...; Path=/; ...", of which the first two parts are the name and the
  // value.
  std::array<char, 192> cookie_{};
  std::size_t name_size_ = 0, value_size_ = 0, cookie_size_ = 0;
};

// Whether a browser that is led to `target` stays on this server: a path, and not the start of
// another address.
bool is_own_path(std::string_view target) noexcept;

// "the password is k7qm-x3fd-9tzp. It stays in lamp.password", or without a second sentence.
line password_line(const own_password& password, std::string_view path) noexcept;
// "the password is in lamp.password"
line password_place_line(std::string_view path) noexcept;
// "a wrong password came from 192.168.1.23 (and 40 more before)", without the address where the
// network does not know it.
line wrong_password_line(const std::optional<io::ipv6_address>& from, unsigned untold) noexcept;

} // namespace vtr::web::detail
