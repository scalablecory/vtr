// What a server with a password (vtr/web/password.hpp) makes of a request, and what it answers to
// who has not signed in. It does no I/O: what a stranger sends is judged here, and nowhere else.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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

// An answer to who has not signed in, or sends the page's form. What it points to is the
// program's, the request's and the sign_in's.
struct sign_in_answer {
  std::uint16_t status;
  std::string_view type;
  std::string_view location; // where who has signed in is led; else empty
  std::string_view cookie;   // for whose password was right; else empty
  // The content, one part after the other; the one at `quoted` comes from the request, and is
  // written so that it is text in a page.
  std::array<std::string_view, 8> body;
  static constexpr std::size_t quoted = 6;

  // The next piece of the content, which is taken out of `body`; empty at its end.
  std::string_view next() noexcept;
};

// The longest address of this server that the page leads back to. http's stream writes a head of
// response::header_room at the most, in which the cookie takes its part (guarded.hpp counts it).
inline constexpr std::size_t most_own_path = 150;

// The parts of the cookie beside the port and the value.
inline constexpr std::string_view cookie_prefix = "vtr-";
inline constexpr std::string_view secret_cookie_prefix = "__Host-vtr-";
inline constexpr std::string_view cookie_rules =
    "; Path=/; Max-Age=34560000; HttpOnly; SameSite=Lax";
inline constexpr std::string_view secret_cookie_rule = "; Secure";
inline constexpr std::size_t most_cookie = secret_cookie_prefix.size() +
                                           std::string_view("65535=").size() + 64 +
                                           cookie_rules.size() + secret_cookie_rule.size();

// The password, and the cookie of who knows it. It does not move: answers point into it.
class sign_in {
public:
  // Where the page sends its form, wherever it was shown. A POST to exactly this is the server's
  // own, and never the program's; no program has such a query by accident. Written in another way
  // it is an address like any other, which the program sees from who has signed in.
  static constexpr std::string_view form_target = "/?vtr-password-form-8d2f41c6";
  // The page's form, whose longest address may have each character escaped, is never longer.
  static constexpr std::size_t most_form = 1024;

  sign_in() = default;
  sign_in(const sign_in&) = delete;
  sign_in& operator=(const sign_in&) = delete;
  ~sign_in();

  // Whose cookie is not made yet lets nobody in with one.
  own_password password;
  bool is_in_file = false; // so that the page can say where it is
  // Makes the cookie of the password, for a server at this port.
  void make_cookie(std::uint16_t port, bool over_https) noexcept;

  // By its cookie, or by an Authorization field of the scheme Basic (RFC 7617), which programs
  // send. One that is right suffices.
  [[nodiscard]] given in_head(const http::request_head& head) const noexcept;
  // Whether the request is the page's form, by its head alone.
  [[nodiscard]] static bool is_form(const http::request_head& head) noexcept {
    return head.method == "POST" && head.target == form_target;
  }
  // By the field `password` in the form's body.
  [[nodiscard]] given in_form(std::string_view body) const noexcept;

  // The address of this server that somebody wants to open: the request's own, where it is one to
  // open, or that in the field `to` of the page's form, into `room`; else "/".
  [[nodiscard]] static std::string_view wanted_by(const http::request_head& head) noexcept;
  [[nodiscard]] static std::string_view wanted_in(std::string_view body,
                                                  std::span<char, most_own_path> room) noexcept;

  // The answer to a stranger, or to the page's form: `from_head` is what in_head says, `from_form`
  // what in_form does, `wanted` what wanted_by or wanted_in does. Who is right by either is led to
  // `wanted`.
  [[nodiscard]] sign_in_answer answer(const http::request_head& head, given from_head,
                                      given from_form, std::string_view wanted) const noexcept;

private:
  [[nodiscard]] bool has_cookie(std::string_view field) const noexcept;
  [[nodiscard]] given in_authorization(std::string_view field) const noexcept;

  // "__Host-vtr-8080=0123...; Path=/; ...", of which the first two parts are the name and the
  // value.
  std::array<char, most_cookie> cookie_{};
  std::size_t name_size_ = 0, value_size_ = 0, cookie_size_ = 0;
};

// Whether a browser that is led to `target` stays on this server: a path of at most most_own_path
// characters, and not the start of another address.
bool is_own_path(std::string_view target) noexcept;

// "the password is k7qm-x3fd-9tzp. It stays in lamp.password", or without a second sentence.
line password_line(const own_password& password, std::string_view path) noexcept;
// "the password is in lamp.password"
line password_place_line(std::string_view path) noexcept;
// "a wrong password came from 192.168.1.23 (and 40 more before)", without the address where the
// network does not know it.
line wrong_password_line(const std::optional<io::ipv6_address>& from, unsigned untold) noexcept;

} // namespace vtr::web::detail
