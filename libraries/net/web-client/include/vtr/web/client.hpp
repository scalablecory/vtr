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
// Connections: after an answer the connection is kept for the next request to the same server,
// for 90 seconds (`keep_for`) or for as long as the server says that it waits, and closed when
// nobody asked by then. A net::run does not wait for that. One on which the server has hung up or
// said something meanwhile is replaced. A request that is not to be sent twice (a POST, whatever
// has a body) goes over a kept one only within a second of its last request, or within the time
// that the server named: nobody knows of one that the server closes just then whether it still
// took the request.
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
#include <vtr/web/body.hpp>
#include <vtr/web/client_error.hpp>
#include <vtr/web/detail/exchange.hpp>

namespace vtr::web {

// The program's own fields of a request, as an option: written out, or in an array of its own.
class fields {
public:
  fields() noexcept = default;
  fields(std::initializer_list<http::field> list) noexcept : all_(list.begin(), list.size()) {}
  fields(std::span<const http::field> list) noexcept : all_(list) {}
  // Not `options.extra = {{"Accept", "text/plain"}}`: such a list is gone after its line. It is
  // written out in the call; options that stand in a variable, also those that are made with
  // their fields, look into an array that lives as long as they do. `{}` is such a list too: for
  // none, `web::fields()`.
  fields& operator=(std::initializer_list<http::field> list) = delete;
  [[nodiscard]] std::span<const http::field> all() const noexcept { return all_; }

private:
  std::span<const http::field> all_;
};

// The options of one request.
struct request_options {
  // Until the head of the answer is there. For a body that is sent in pieces it is the limit for
  // the way to the server, and again for the answer once the server has all: how long the body
  // takes is nobody's to say.
  time::duration within = time::seconds(30);
  // The longest wait for each next piece of the answer's body, more than usual for a server that
  // answers a little at a time, and for the server to take each piece of what is sent in pieces.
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
  // For how long after a request its connection is kept for another to that server; not at all
  // with 0. A server that says that it waits less is believed.
  time::duration keep_for = time::seconds(90);
};

// A client on a network, which outlives it, as do the resolver and what the options look into.
// It outlives its answers and does not move, and has what it keeps for itself: two clients share
// no connection.
// Several requests may be under way at the same time. Without `WithTls` it knows no https, and
// has none of its code: that is what a network without authorities gives.
//
// Every call reads what it is given until its task has ended, so `co_await` it where it is
// called. All throw web::error:
//   invalid_argument (bad_address, bad_method, bad_field, request_too_large,
//     exactly_without_https) before anything is sent;
//   connection_failure (no_such_name, local_name, names_silent, names_failed, nobody_answers,
//     no_cable, no_address, no_name_server, not_running, refused, cut_off,
//     maybe_done, timed_out);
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
      : client(net, static_cast<Names*>(nullptr), options) {}
  // Names are looked up by `names`, any resolver of vtr::dns.
  client(Network& net, Names& names, client_options options = {}) noexcept
      : client(net, &names, options) {}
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

  // Sends `with` there: a text, or a web::file or another source that gives it in pieces
  // (vtr/web/body.hpp), which only a program that sends one has the code for. Say what it is with a
  // field, as {{"Content-Type", "text/plain"}}. It is never sent a second time by itself. A
  // connection_failure or out_of_space other than maybe_done and timed_out says that no server has
  // got it. After these two and a protocol_failure nobody here knows whether the server did what it
  // says; nor after a failure at another host(), to which it has sent the client on. A server that
  // says no before it has all of a large body is sent no more of it, and that is its answer. One
  // that says yes and then does not take the rest is a maybe_done.
  //
  // Throws, beside the client's: io_failure (body_too_short), and what the source throws.
  task<answer> post(std::string_view address, std::string_view with, request_options options = {}) {
    return request("POST", address, with, options);
  }
  task<std::optional<answer>> post(std::string_view address, std::string_view with,
                                   request_options options, io::cancel_token stop) {
    return request("POST", address, with, options, stop);
  }
  template <class Source>
    requires piece_source<std::remove_reference_t<Source>>
  task<answer> post(std::string_view address, Source&& with, request_options options = {}) {
    return request("POST", address, with, options);
  }
  template <class Source>
    requires piece_source<std::remove_reference_t<Source>>
  task<std::optional<answer>> post(std::string_view address, Source&& with, request_options options,
                                   io::cancel_token stop) {
    return request("POST", address, with, options, stop);
  }

  // With any other method: "PUT", "DELETE", "HEAD". CONNECT and TRACE are not sent.
  task<answer> request(std::string_view method, std::string_view address, std::string_view with,
                       request_options options = {}) {
    return never_stopped(request(method, address, with, options, {}));
  }
  task<std::optional<answer>> request(std::string_view method, std::string_view address,
                                      std::string_view with, request_options options,
                                      io::cancel_token stop) {
    return send(method, address, detail::body(with), nullptr, options, stop);
  }
  template <class Source>
    requires piece_source<std::remove_reference_t<Source>>
  task<answer> request(std::string_view method, std::string_view address, Source&& with,
                       request_options options = {}) {
    return never_stopped(request(method, address, with, options, {}));
  }
  template <class Source>
    requires piece_source<std::remove_reference_t<Source>>
  task<std::optional<answer>> request(std::string_view method, std::string_view address,
                                      Source&& with, request_options options,
                                      io::cancel_token stop) {
    return send(method, address, detail::body(with), &exchange_type::for_pieces, options, stop);
  }

  // The name of the server that the last request was at, after its redirects: the one to name
  // beside what a failure says. Empty when the address had none. Good until the next request.
  [[nodiscard]] std::string_view host() const noexcept { return common_.host.view(); }

private:
  // `how` goes with a body in pieces, as exchange::ask has it.
  task<std::optional<answer>> send(std::string_view method, std::string_view address,
                                   detail::body with, const typename exchange_type::steps* how,
                                   request_options options, io::cancel_token stop) {
    detail::progress so_far;
    try {
      auto* const made = exchange_type::make(common_, options.within, options.silence);
      answer out(made);
      const detail::asked_for what{method, address, with, options.extra.all(), &so_far};
      // What comes in pieces has the limits that the exchange sets: nobody knows how long it is.
      const auto limit = with.in_pieces() ? time::duration::max() : options.within;
      const bool answered =
          co_await io::within(common_.net->loop(), limit, stop,
                              [&](io::cancel_token end) { return made->ask(what, how, end); });
      if (answered)
        co_return std::move(out);
      if (!stop.requested())
        detail::raise_error(error::timed_out);
      co_return std::nullopt;
    } catch (const failure& below) {
      if (so_far.in_the_body)
        throw; // the program's own
      if (so_far.maybe_done)
        detail::raise_if_maybe_done(below);
      detail::raise_as_web_error(below, detail::own_trouble(*common_.net));
    }
  }

  client(Network& net, Names* names, const client_options& with) noexcept
      : common_{.net = &net,
                .names = names,
                .authorities = with.authorities,
                .exactly = with.exactly,
                .clock = with.clock,
                .kept = {net, with.keep_for, with.clock}} {}

  // The answer of a call that was given no token.
  static task<answer> never_stopped(task<std::optional<answer>> work) {
    auto made = co_await std::move(work);
    co_return std::move(*made);
  }

  detail::common<Network, Names, WithTls> common_;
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
