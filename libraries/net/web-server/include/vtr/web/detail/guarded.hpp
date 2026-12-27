// What a server with a password (vtr/web/password.hpp) has beside one without: the handler that
// stands before the program's, and who may pass it.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/http/handler.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/io/address.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/detail/kept_file.hpp>
#include <vtr/web/detail/own_password.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/detail/sign_in.hpp>
#include <vtr/web/detail/wiped.hpp>
#include <vtr/web/kept_in.hpp>

namespace vtr::web::detail {

// What an awaited handler returns that has ended already.
struct at_once {
  [[nodiscard]] static constexpr bool await_ready() noexcept { return true; }
  static constexpr void await_suspend(auto) noexcept {}
  static constexpr void await_resume() noexcept {}
};

// The handler of one connection (`Inner`, a watched_handler) behind the password. A request
// without it is answered by `stream`, on its head alone, so that nobody's body is kept for a
// stranger. `Wrong` is called for each wrong password.
template <class Inner, class Wrong>
class guarded_handler {
  using below = decltype(std::declval<Inner&>()(std::declval<const http::request&>(),
                                                std::declval<http::response&>()));
  using awaited = std::conditional_t<std::is_void_v<below>, at_once, below>;

public:
  guarded_handler(Inner& inner, visit& of, const sign_in& who, Wrong& wrong) noexcept
      : inner_(&inner), of_(&of), who_(&who), wrong_(&wrong) {}

  static constexpr bool pulls_body = Inner::pulls_body;
  using prepared_heads = typename Inner::prepared_heads;

  // Throws: what the program's handler throws.
  awaited operator()(const http::request& rq, http::response& rs) {
    // `streams` has kept strangers from here. This holds them off also where nobody asked it.
    if (!signed_in(rq.head)) {
      rs.status = 403;
      return awaited();
    }
    if constexpr (std::is_void_v<below>) {
      (*inner_)(rq, rs);
      return at_once();
    } else {
      return (*inner_)(rq, rs);
    }
  }
  bool streams(const http::request_head& head) const noexcept {
    if constexpr (http::mixed_handler<Inner>)
      return !signed_in(head) || inner_->streams(head);
    else
      return !signed_in(head);
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    if constexpr (http::mixed_handler<Inner>)
      if (signed_in(head))
        return inner_->stream(head, body, out);
    return turn_away(head, body, out);
  }

  void on_failure(const http::request_head& head, const std::exception* thrown) noexcept {
    inner_->on_failure(head, thrown);
  }
  // The program's page of a failure is for who has signed in: a stranger gets a bare 500.
  void failure_response(const http::request_head& head, const std::exception* thrown,
                        http::response& rs) noexcept
    requires requires(Inner& r) { r.failure_response(head, thrown, rs); }
  {
    if (signed_in(head))
      inner_->failure_response(head, thrown, rs);
  }
  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Inner& r) { r.unix_time(); }
  {
    return inner_->unix_time();
  }
  void response_written() noexcept { inner_->response_written(); }

private:
  [[nodiscard]] bool signed_in(const http::request_head& head) const noexcept {
    return who_->in_head(head) == given::right;
  }

  // Answers who has not signed in, or signs them in by the form that they sent.
  template <class Body, class Out>
  vtr::task<void> turn_away(const http::request_head& head, Body& body, Out& out) {
    sign_in_answer say{};
    if (const refusal* const no = of_->admit(head)) {
      say.status = no->status;
      say.type = "text/plain; charset=utf-8";
      say.body[0] = no->text;
      if (no->status == 503)
        (void)out.add_field("Retry-After", "1");
    } else {
      given in_form = given::nothing;
      if (sign_in::sends_form(head)) {
        wiped<std::array<char, sign_in::most_form>> form;
        std::size_t size = 0;
        while (true) {
          const auto piece = co_await body.read();
          if (!piece)
            co_return; // the server answers a body that ends too early
          if (piece->empty())
            break;
          if (piece->size() <= form.value.size() - std::min(size, form.value.size()))
            std::memcpy(form.value.data() + size, piece->data(), piece->size());
          size += piece->size(); // over most_form it is not ours
        }
        if (size <= form.value.size())
          in_form = who_->in_form({form.value.data(), size});
      }
      const given in_head = who_->in_head(head);
      if (in_head == given::wrong || in_form == given::wrong)
        (*wrong_)();
      say = who_->answer(head, in_head, in_form);
    }
    out.status = say.status;
    out.content_type = say.type;
    (void)out.add_field("Cache-Control", "no-store");
    if (say.type.starts_with("text/html"))
      (void)out.add_field("Content-Security-Policy",
                          "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; "
                          "base-uri 'none'; frame-ancestors 'none'");
    if (!say.location.empty()) {
      (void)out.add_field("Location", say.location);
      (void)out.add_field("Set-Cookie", say.cookie);
    }
    for (const std::string_view part : say.body) {
      const bool sent = co_await out.write(part);
      if (!sent)
        break;
    }
    (void)co_await out.finish(); // now, and not when the rest of the body has come
  }

  Inner* inner_;
  visit* of_;
  const sign_in* who_;
  Wrong* wrong_;
};

// The password as a file keeps it (detail/kept_file.hpp).
struct password_in_file {
  static constexpr std::size_t most_file = own_password::most_file;
  static constexpr std::string_view what = own_password::what;
  own_password* password;
  random::entropy_ref chance;

  bool take(std::span<const std::byte> file) {
    password->take_file(file);
    return true;
  }
  void make() { password->make(chance); }
  std::span<const std::byte> to_file(std::span<std::byte, most_file> room) const noexcept {
    return password->to_file(room);
  }
};

// The server's end of the option: its password, and who tries others.
template <class Kept>
class password_guard {
public:
  template <class Inner, class Wrong>
  using handler = guarded_handler<Inner, Wrong>;

  // The option outlives it: both lie in the frame that serves.
  explicit password_guard(const auto& option) noexcept : kept_(option.kept) {}

  // Finds out the password, or makes it, for a server at this port. `tell` takes a line for the
  // program's user. Throws: password_error; what the place throws.
  template <class Network, class Tell>
  task<void> begin(Network& net, std::uint16_t port, bool over_https, bool for_everybody,
                   Tell tell) {
    std::string_view path;
    bool shown = true;
    const random::entropy_ref chance(net.entropy());
    if constexpr (std::same_as<Kept, kept_in_file>) {
      path = kept_.path.view();
      password_in_file one{&who_.password, chance};
      kept_file<password_in_file, Network, Tell> file(net, path, one, tell);
      shown = co_await file.take_or_make();
    } else if constexpr (!std::same_as<Kept, kept_nowhere>) {
      wiped<std::optional<kept_password>> found;
      found.value = co_await kept_.place->load();
      if (found.value) {
        who_.password.take(*found.value);
      } else {
        who_.password.make(chance);
        co_await kept_.place->save(who_.password.to_keep());
      }
    } else {
      who_.password.make(chance);
    }
    who_.make_cookie(port, over_https);
    if (shown) {
      wiped<line> text;
      text.value = password_line(who_.password, path);
      tell(text.value.view());
    } else {
      tell(password_place_line(path).view());
    }
    if (for_everybody && !over_https)
      tell("it goes over http, where others on the network can read it");
    co_return;
  }

  [[nodiscard]] const sign_in& who() const noexcept { return who_; }

  // A line at most once a minute, so that somebody who tries many fills no log.
  template <class Tell>
  void wrong_password(const std::optional<io::ipv6_address>& from, time::instant now,
                      Tell tell) noexcept {
    if (now < quiet_until_) {
      ++untold_;
      return;
    }
    quiet_until_ = now + time::minutes(1);
    tell(wrong_password_line(from, std::exchange(untold_, 0)).view());
  }

private:
  const Kept& kept_;
  sign_in who_;
  time::instant quiet_until_{};
  unsigned untold_ = 0; // wrong ones since the last line
};

} // namespace vtr::web::detail
