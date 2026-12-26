// Asks a web server, by its address (decision 0261, B):
//
//   web::client web(net);
//   auto page = co_await web.get("https://trains.example/next", {.within = 10_s});
//   if (page.ok())
//     std::println("{}", co_await page.text());
//   else
//     std::println("no trains: {}", page.reason()); // 404 Not Found
//
// It looks the name up, connects, over https checks who answers (vtr/tls/connect.hpp), asks,
// and follows redirects. `within` is the limit for all of that, until the head of the answer is
// there. What the server says is an answer (vtr/web/answer.hpp), a 404 too; that there is none
// is thrown, as web::error (vtr/web/client_error.hpp), and `host()` says whom it was at.
//
// Redirects: ten at most, and never from https to http. Once one led to another origin, only
// those of the program's fields go along that say what it can read and what the body is: no
// Authorization, no Cookie, no field that this library does not know. A body goes along
// wherever the server sends it with a 307 or 308, to another origin too: a secret in it goes
// there as well.
//
// Connections: a plain one is kept after an answer with a body, for the next GET or HEAD to the
// same server: four at most, and none that is older than 30 seconds is used. Each request closes
// those that are, so that they stay for as long as the program asks for nothing. One on which
// the server has hung up or said something meanwhile is replaced. A secure one is closed after
// its answer.
//
// With a token of the program's own the call gives a std::optional, which is empty when it was
// stopped:
//
//   if (auto page = co_await web.get(url, {}, stop))
//
// The next step down: vtr/http/client.hpp for HTTP over a stream of your own.
#pragma once

#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/answer.hpp>
#include <vtr/web/client_error.hpp>
#include <vtr/web/detail/exchange.hpp>

namespace vtr::web {

// The program's own fields of a request, as an option: written out, or in an array of its own.
class fields {
public:
  fields() noexcept = default;
  fields(std::initializer_list<http::field> list) noexcept : all_(list.begin(), list.size()) {}
  fields(std::span<const http::field> list) noexcept : all_(list) {}
  [[nodiscard]] std::span<const http::field> all() const noexcept { return all_; }

private:
  std::span<const http::field> all_;
};

// The options of one request.
struct request_options {
  time::duration within = time::seconds(30); // until the head of the answer is there
  // The longest wait for each next piece of the body. More than usual is for a server that
  // answers a little at a time.
  time::duration silence = time::seconds(30);
  // Fields that go with it, as {{"Accept", "text/plain"}}. Refused as the client's own: Host,
  // Connection, Content-Length and Transfer-Encoding, and what goes with these (TE, Trailer,
  // Upgrade, Expect, Keep-Alive, Proxy-Connection).
  fields extra = {};
};

// The options of a client. What they look into outlives it.
struct client_options {
  tls::trust authorities = {}; // whom to believe over https; else whom this system trusts
  // The certificate of the one server that this client is for, which made it itself: it and no
  // other is accepted, whatever the authorities say and wherever a redirect leads. Its bytes, or
  // its SHA-256 fingerprint as text ("AB:CD:..."), which is read when this is made. An http
  // address is refused then: whoever answers there shows no certificate.
  tls::exact_certificate exactly = {};
  tls::time_source clock = {}; // the time that certificates are checked by; else the network's
};

// A client on a network, which outlives it, as do the resolver and what the options look into.
// It outlives its answers, holds up to four idle connections and no buffer, and does not move.
// Several requests may be under way at the same time. Without `WithTls` it knows no https, and
// has none of its code: that is what a network without authorities gives.
//
// Every call reads what it is given until its task has ended, so `co_await` it where it is
// called. All throw web::error:
//   invalid_argument (bad_address, bad_method, bad_field, request_too_large,
//     exactly_without_https) before anything is sent;
//   connection_failure (no_such_name, local_name, names_silent, names_failed, nobody_answers,
//     no_cable, no_address, no_name_server, not_running, refused, cut_off, timed_out);
//   authentication_failure for a certificate;
//   protocol_failure (not_tls, no_common_tls, broken_tls, not_http, head_too_long,
//     too_many_redirects, insecure_redirect, bad_redirect);
//   state_conflict (no_authorities, no_clock, clock_not_set), io_failure (no_random_numbers) and
//     out_of_space (no_memory) for what this machine lacks;
// out_of_space (errc::no_space) when there is not even memory to start the call; and what the
// resolver and the network's list of authorities throw.
template <net::network Network, class Names, bool WithTls = true>
class client {
  using exchange_type = detail::exchange<Network, Names, WithTls>;

public:
  using lives_on_network = void; // net::needs_network
  // Names are looked up as this system does.
  explicit client(Network& net, client_options options = {}) noexcept
      : common_{&net, nullptr, options.authorities, options.exactly, options.clock} {}
  // Names are looked up by `names`, any resolver of vtr::dns.
  client(Network& net, Names& names, client_options options = {}) noexcept
      : common_{&net, &names, options.authorities, options.exactly, options.clock} {}
  client(const client&) = delete;
  client& operator=(const client&) = delete;

  // The page at `address`, which is as people write it: "http://lab.example/data?day=3".
  task<answer> get(std::string_view address, request_options options = {}) {
    return request("GET", address, {}, options);
  }
  task<std::optional<answer>> get(std::string_view address, request_options options,
                                  io::cancel_token stop) {
    return request("GET", address, {}, options, stop);
  }

  // Sends `body` there. Say what it is with a field, as {{"Content-Type", "text/plain"}}. It is
  // never sent twice over a connection that failed, so a failure leaves open whether it arrived.
  task<answer> post(std::string_view address, std::string_view body, request_options options = {}) {
    return request("POST", address, body, options);
  }
  task<std::optional<answer>> post(std::string_view address, std::string_view body,
                                   request_options options, io::cancel_token stop) {
    return request("POST", address, body, options, stop);
  }

  // With any other method: "PUT", "DELETE", "HEAD". CONNECT and TRACE are not sent.
  task<answer> request(std::string_view method, std::string_view address, std::string_view body,
                       request_options options = {}) {
    return never_stopped(request(method, address, body, options, {}));
  }
  task<std::optional<answer>> request(std::string_view method, std::string_view address,
                                      std::string_view body, request_options options,
                                      io::cancel_token stop) {
    try {
      auto* const made = exchange_type::make(common_, options.within, options.silence);
      answer out(made);
      const detail::asked_for what{method, address, body, options.extra.all()};
      const bool answered =
          co_await io::within(common_.net->loop(), options.within, stop,
                              [&](io::cancel_token end) { return made->ask(what, end); });
      if (answered)
        co_return std::move(out);
      if (!stop.requested())
        detail::raise_error(error::timed_out);
      co_return std::nullopt;
    } catch (const failure& below) {
      detail::raise_as_web_error(below, detail::own_trouble(*common_.net));
    }
  }

  // The name of the server that the last request was at, after its redirects: the one to name
  // beside what a failure says. Empty when the address had none. Good until the next request.
  [[nodiscard]] std::string_view host() const noexcept { return common_.host.view(); }

private:
  // The answer of a call that was given no token.
  static task<answer> never_stopped(task<std::optional<answer>> work) {
    auto made = co_await std::move(work);
    co_return std::move(*made);
  }

  detail::common<Network, Names> common_;
};

template <class Network>
client(Network&)
    -> client<Network, typename Network::resolver_type, tls::knows_authorities<Network>>;
template <class Network>
client(Network&, client_options) -> client<Network, typename Network::resolver_type>;
template <class Network, class Names>
  requires(!std::same_as<std::remove_const_t<Names>, client_options>)
client(Network&, Names&) -> client<Network, Names, tls::knows_authorities<Network>>;
template <class Network, class Names>
client(Network&, Names&, client_options) -> client<Network, Names>;

} // namespace vtr::web
