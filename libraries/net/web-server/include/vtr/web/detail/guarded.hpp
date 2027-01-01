// What a server with a password (vtr/web/password.hpp) has beside one without: the handler that
// stands before the program's, and who may pass it.
#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <coroutine>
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
#include <vtr/http/server_config.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/detail/kept_file.hpp>
#include <vtr/web/detail/many_cores.hpp>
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

// A page behind the password is for this visitor alone, and asks the server anew each time: no
// cache keeps it for others, and the browser shows it to nobody after the password has changed.
// One whose program says something itself with Cache-Control stays as it is.
void keep_private(http::response& rs) noexcept;

// The answer of the program's awaited handler, `Below`, and keep_private when it is there.
template <class Below>
class private_answer {
public:
  private_answer() = default;
  private_answer(Below&& below, http::response& rs) : below_(std::move(below)), rs_(&rs) {}

  [[nodiscard]] bool await_ready() noexcept { return below_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) noexcept {
    return below_.await_suspend(waiter);
  }
  // Throws: what the program's handler throws.
  void await_resume() {
    below_.await_resume();
    if (rs_ != nullptr)
      keep_private(*rs_);
  }

private:
  Below below_{};
  http::response* rs_ = nullptr;
};

// The longest head that leads a browser on: what http writes of itself (its detail/
// server_response.hpp, format_head), and the fields of turn_away. A longer one than
// response::header_room would be a 500, and the browser without its cookie.
inline constexpr std::size_t longest_lead = [] {
  std::size_t all = most_own_path + most_cookie;
  for (const std::string_view part :
       {std::string_view("HTTP/1.1 303 \r\n"), http::reason_phrase(303),
        std::string_view("Content-Type: text/plain; charset=utf-8\r\n"),
        std::string_view("Server: \r\n"), http::server_config{}.server_name,
        std::string_view("Date: Sun, 06 Nov 1994 08:49:37 GMT\r\n"),
        std::string_view("Transfer-Encoding: chunked\r\n"),
        std::string_view("Cache-Control: no-store\r\n"), std::string_view("Location: \r\n"),
        std::string_view("Set-Cookie: \r\n"), std::string_view("Connection: close\r\n\r\n")})
    all += part.size();
  return all;
}();
static_assert(longest_lead <= http::response::header_room);

// While it lives the server's end drops the connection, and does not wait for what is on its way.
class cut_by_end : io::cancel_registration {
public:
  explicit cut_by_end(visit& of) noexcept : of_(&of) {
    if (!of.all->ending.token().register_callback(*this, &ends))
      of.hard.source().request_cancel();
  }
  cut_by_end(const cut_by_end&) = delete;
  cut_by_end& operator=(const cut_by_end&) = delete;
  ~cut_by_end() { unregister(); }

private:
  static void ends(io::cancel_registration* self) noexcept {
    static_cast<cut_by_end*>(self)->of_->hard.source().request_cancel();
  }
  visit* of_;
};
// Where a connection has many requests at once, http2 drops the one alone.
struct cut_by_http2 {
  explicit cut_by_http2(const asking&) noexcept {}
};

// The handler of one connection (`Inner`, a watched_handler) behind the password. A request
// without it is answered by `stream`, on its head alone, so that nobody's body is kept for a
// stranger, and so is the form of the page that asks for it, whoever sends it: the program sees
// neither. They take no place of web::limits::requests. `Wrong` is called for each wrong password.
template <class Inner, class Wrong>
class guarded_handler {
  using below = decltype(std::declval<Inner&>()(std::declval<const http::request&>(),
                                                std::declval<http::response&>()));
  template <class T>
  struct answer_of {
    using type = private_answer<T>;
  };
  template <std::same_as<void> T>
  struct answer_of<T> {
    using type = at_once;
  };
  using awaited = typename answer_of<below>::type;
  using request_type = typename request_of<Wrong>::type;
  using cut_type = std::conditional_t<std::same_as<request_type, visit>, cut_by_end, cut_by_http2>;

public:
  guarded_handler(Inner& inner, request_type& of, const sign_in& who, Wrong& wrong) noexcept
      : inner_(&inner), of_(&of), who_(&who), wrong_(&wrong) {}

  static constexpr bool pulls_body = Inner::pulls_body;
  using prepared_heads = typename Inner::prepared_heads;

  // Throws: what the program's handler throws.
  awaited operator()(const http::request& rq, http::response& rs) {
    // `streams` has kept strangers from here. This holds them off also where nobody asked it.
    if (!is_for_program(rq.head)) {
      rs.status = 403;
      return awaited();
    }
    if constexpr (std::is_void_v<below>) {
      (*inner_)(rq, rs);
      keep_private(rs);
      return at_once();
    } else {
      return awaited((*inner_)(rq, rs), rs);
    }
  }
  bool streams(const http::request_head& head) const noexcept {
    if constexpr (http::mixed_handler<Inner>)
      return !is_for_program(head) || inner_->streams(head);
    else
      return !is_for_program(head);
  }
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out) {
    if constexpr (http::mixed_handler<Inner>)
      if (is_for_program(head))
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
  // As the page of a failure: a stranger, and whoever has sent no head yet, gets the server's text.
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept
    requires(http::refusing_handler<Inner>)
  {
    if (head != nullptr && signed_in(*head))
      inner_->refusal_response(head, why, rs);
  }
  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Inner& r) { r.unix_time(); }
  {
    return inner_->unix_time();
  }
  [[nodiscard]] time::duration quiet_after() const noexcept { return inner_->quiet_after(); }
  void response_written() noexcept { inner_->response_written(); }

private:
  [[nodiscard]] bool signed_in(const http::request_head& head) const noexcept {
    return who_->in_head(head) == given::right;
  }
  [[nodiscard]] bool is_for_program(const http::request_head& head) const noexcept {
    return !sign_in::is_form(head) && signed_in(head);
  }

  // Answers who has not signed in, and who sends the form of the page that asks for the password.
  // Its frame is a block of its own: inlined, it would lie in that of each connection.
  template <class Body, class Out>
  [[gnu::noinline]] vtr::task<void> turn_away(const http::request_head& head, Body& body,
                                              Out& out) {
    std::array<char, std::max(most_own_path, line::most)> room;
    sign_in_answer say{};
    if (const refusal* const no = of_->refuses(head)) {
      say.status = no->status;
      say.type = no->type;
      const std::size_t size = std::min(no->text.size(), room.size());
      std::copy_n(no->text.data(), size, room.data());
      say.body[0] = {room.data(), size};
      if (no->status == 503)
        (void)out.add_field("Retry-After", "1");
    } else {
      given in_form = given::nothing;
      std::string_view wanted = sign_in::wanted_by(head);
      if (sign_in::is_form(head)) {
        wiped<std::array<char, sign_in::most_form>> form;
        std::size_t size = 0;
        bool fits = true; // else it is not the page's: thrown away, and not looked at
        {
          [[maybe_unused]] const cut_type while_it_comes(*of_);
          while (true) {
            const auto piece = co_await body.read();
            if (!piece)
              co_return; // the server answers a body that ends too early
            if (piece->empty())
              break;
            fits = fits && piece->size() <= form.value.size() - size;
            if (fits)
              std::memcpy(form.value.data() + size, piece->data(), piece->size());
            size = fits ? size + piece->size() : 0;
          }
        }
        const std::string_view text(form.value.data(), size);
        in_form = who_->in_form(text);
        wanted = sign_in::wanted_in(text, std::span(room).template first<most_own_path>());
      }
      const given in_head = who_->in_head(head);
      say = who_->answer(head, in_head, in_form, wanted);
      if (say.status != 303 && (in_head == given::wrong || in_form == given::wrong))
        (*wrong_)();
    }
    out.status = say.status;
    out.content_type = say.type;
    (void)out.add_field("Cache-Control", "no-store");
    if (say.type.starts_with("text/html"))
      (void)out.add_field("Content-Security-Policy",
                          "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; "
                          "base-uri 'none'; frame-ancestors 'none'");
    if (!say.location.empty())
      (void)out.add_field("Location", say.location);
    if (!say.cookie.empty())
      (void)out.add_field("Set-Cookie", say.cookie);
    for (std::string_view piece = say.next(); !piece.empty(); piece = say.next()) {
      const bool sent = co_await out.write(piece);
      if (!sent)
        break;
    }
    (void)co_await out.finish(); // now, and not when the rest of the body has come
  }

  Inner* inner_;
  request_type* of_;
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

// The lines about wrong passwords: one at most once a minute, so that somebody who tries many
// fills no log.
class wrong_passwords {
public:
  template <class Tell>
  void one(const std::optional<io::ipv6_address>& from, time::instant now, Tell tell) noexcept {
    if (now < quiet_until_) {
      ++untold_;
      last_untold_ = from;
      return;
    }
    quiet_until_ = now + time::minutes(1);
    tell(wrong_password_line(from, std::exchange(untold_, 0)).view());
  }
  // At the server's end: those that no line has told yet.
  template <class Tell>
  void end(Tell tell) noexcept {
    if (const unsigned all = std::exchange(untold_, 0))
      tell(wrong_password_line(last_untold_, all - 1).view());
  }

private:
  time::instant quiet_until_{};
  unsigned untold_ = 0;                           // wrong ones since the last line
  std::optional<io::ipv6_address> last_untold_{}; // who sent the last of them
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
    who_.is_in_file = std::same_as<Kept, kept_in_file>;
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

  // What the servers of all cores have together (detail/many_cores.hpp).
  struct for_all {
    made_once<kept_password> password;
    sync::guarded<wrong_passwords> wrong;
  };
  // As `begin`, where the first core that comes finds it out or makes it, for all. False when the
  // stop came before.
  template <class Network, class Tell>
  task<bool> begin_on_many(Network& net, for_all& all, std::uint16_t port, bool over_https,
                           bool for_everybody, io::cancel_token stop, Tell tell) {
    bool made_here = false;
    const auto make = [&](kept_password& out) {
      made_here = true;
      return begin_for_all(net, port, over_https, for_everybody, tell, out);
    };
    const bool there = co_await all.password.get(net.loop(), stop, net.core().stop(), make);
    if (!there || made_here)
      co_return there;
    who_.password.take(all.password.secret());
    who_.make_cookie(port, over_https);
    who_.is_in_file = std::same_as<Kept, kept_in_file>;
    co_return true;
  }

  // See wrong_passwords.
  template <class Tell>
  void wrong_password(const std::optional<io::ipv6_address>& from, time::instant now,
                      Tell tell) noexcept {
    wrong_.one(from, now, tell);
  }
  template <class Tell>
  void end(Tell tell) noexcept {
    wrong_.end(tell);
  }

private:
  template <class Network, class Tell>
  task<void> begin_for_all(Network& net, std::uint16_t port, bool over_https, bool for_everybody,
                           Tell tell, kept_password& out) {
    co_await begin(net, port, over_https, for_everybody, tell);
    out = who_.password.to_keep();
  }

  const Kept& kept_;
  sign_in who_;
  wrong_passwords wrong_; // of a program on one core
};

} // namespace vtr::web::detail
