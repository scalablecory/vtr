// One request of a web::client over its network: the way to the server, the redirects, and the
// answer until its end (vtr/web/client.hpp). Included by that header.
//
// http::client writes and reads. It is made anew for each connection, over a pool of this
// request's own, so that an idle connection holds no buffer.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/client.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/uri/redirect.hpp>
#include <vtr/web/detail/kept.hpp>
#include <vtr/web/detail/kept_text.hpp>
#include <vtr/web/detail/open_answer.hpp>
#include <vtr/web/detail/place.hpp>
#include <vtr/web/detail/wire.hpp>
#include <vtr/x509/hostname.hpp>

namespace vtr::web::detail {

// What the network says is wrong with this machine, if it is one that knows (net::trouble_of).
template <class Network>
std::optional<error> own_trouble(const Network& net) noexcept {
  const auto told = net::trouble_of(net);
  if (!told)
    return std::nullopt;
  return *told == net::connect_error::no_cable     ? error::no_cable
         : *told == net::connect_error::no_address ? error::no_address
                                                   : error::not_running;
}

// What the requests of one client have in common.
template <net::network Network, class Names, bool WithTls>
struct common {
  // The answers go first: from here on they would write into memory that is somebody else's.
  ~common() {
    kept.close_all();
    if (answers != 0)
      panic("a web::answer outlives its web::client: use it up where the client is");
  }

  int answers = 0; // those that are open
  Network* net;
  Names* names; // null: the network's own, made for each lookup
  tls::trust authorities;
  tls::exact_certificate exactly;
  tls::time_source clock;
  kept_connections<Network, WithTls> kept;
  kept_text host = {}; // whom the last request was at
};

// What the program asks for. Its views live until the answer's head is there.
struct asked_for {
  std::string_view method, address, body;
  std::span<const http::field> fields;
  // Set as soon as a server may have done what is not to be done twice.
  bool* maybe_done;
};

template <net::network Network, class Names, bool WithTls>
class exchange final : public open_answer {
  using common_type = common<Network, Names, WithTls>;
  using stream_type = typename Network::stream_type;
  using wire_type = wire<stream_type, WithTls>;
  using line_type = typename wire_type::line_type;
  using http_type = http::client<wire_type, stoppable_time>;

  static constexpr std::uint32_t buffer_bytes = 16384;
  // For how long the next request waits for the rest of answers that the program left: longer
  // than that takes a new connection on most ways.
  static constexpr time::duration rest_within = time::milliseconds(100);
  static constexpr int max_redirects = 10;
  static constexpr std::string_view protocols[] = {"http/1.1"};

public:
  exchange(common_type& shared, time::duration limit, time::duration silence) noexcept
      : open_answer(own, shared.net->loop(), limit), shared_(&shared), time_(shared.net->loop()),
        silence_(std::max(silence, time::milliseconds(1))), wire_(shared.net->loop()) {
    ++shared.answers;
    // The buffer and head_memory are the limits, as http does not say when its own is passed:
    // that one is over what a full buffer of the shortest fields counts.
    config_.lim.max_head = buffer_bytes * 64;
    config_.max_request_head = max_request_head;
    // The program's own limit ends each of these steps.
    config_.write_timeout = config_.head_timeout = std::max(within, time::milliseconds(1));
  }

  // In memory of its own, until `go`. Throws: web::error (no_memory).
  static exchange* make(common_type& shared, time::duration limit, time::duration silence) {
    void* const room = alloc::default_pool::allocate<sizeof(exchange), alignof(exchange)>();
    if (room == nullptr)
      raise_error(error::no_memory);
    return ::new (room) exchange(shared, limit, silence);
  }

  // Asks, and asks again where the server says, until there is the head of an answer. False
  // when `stop` came first. Throws: web::error, and what `reach` throws.
  task<bool> ask(asked_for what, io::cancel_token stop) {
    if (!is_method(what.method))
      raise_error(error::bad_method);
    const auto copied = words.copy(what.address);
    if (!copied)
      raise_error(error::no_memory);
    address = *copied;
    shared_->host.clear();
    going_along fields;
    for (int redirects = 0;; ++redirects) {
      const auto image = image_of(what.fields, fields, words);
      const auto found = where(what.method, image);
      if (!found) // an address that a server gave is its fault, and `host` still names it
        raise_error(redirects == 0 || found.error() == error::no_memory ? found.error()
                                                                        : error::bad_redirect);
      there_ = *found;
      shared_->host.clear();
      if (!shared_->host.add(there_.name))
        raise_error(error::no_memory);
      const http::prepared_request request{what.method, there_.target, image};
      const bool answered = co_await ask_there(request, what, stop);
      if (!answered)
        co_return false;
      const std::string_view location = head.find("Location");
      if (!is_redirect(head.status) || location.empty())
        co_return true;
      if (redirects == max_redirects)
        raise_error(error::too_many_redirects);
      const auto next = uri::follow_redirect(address, location, words);
      if (!next)
        raise_error(why_not(next.error()));
      if (becomes_get(head.status, what.method)) {
        what.method = "GET";
        what.body = {};
        fields.body = false;
      }
      fields.same_origin = fields.same_origin && next->same_origin; // it never comes back
      address = next->address;
      if (!finished && is_short())
        co_await skip_body(stop);
      hang_up();
    }
  }

private:
  ~exchange() { // by `end`
    hang_up();
    --shared_->answers;
  }

  // What open_answer calls.
  static next_piece piece_of(open_answer& one, io::cancel_token stop) {
    return static_cast<exchange&>(one).read_piece(stop);
  }
  static void give_up_on(open_answer& one, error code) noexcept {
    if (!one.broken)
      one.broken = code;
    static_cast<exchange&>(one).hang_up();
  }
  static void end(open_answer& one) noexcept {
    auto* const self = static_cast<exchange*>(&one);
    // A program that looked at the status alone left a few bytes: this answer waits with its
    // connection, and the next request that wants that reads them. It is ended a second time then,
    // after give_up_on.
    if (!self->finished && !self->broken && self->wire_.is_open() && self->is_short() &&
        self->may_go_on()) {
      self->put_back(self);
      return;
    }
    self->~exchange();
    alloc::default_pool::deallocate<sizeof(exchange), alignof(exchange)>(self);
  }
  static constexpr acts own{&piece_of, &give_up_on, &end};

  next_piece read_piece(io::cancel_token stop) {
    if (finished)
      co_return std::nullopt;
    if (!broken && !stop.requested()) {
      // http's own limit is for each read of the wire: a server that sends a byte of its
      // framing now and then stays within that one for hours.
      const auto got = co_await io::within(*loop, silence_, stop, [this](io::cancel_token end) {
        time_.stop = end;
        return http_->read();
      });
      time_.stop = {};
      if (got && !got->empty())
        co_return *got;
      if (got) {
        end_well();
        co_return std::nullopt;
      }
      const error found = stop.requested() ? error::cut_off : why(got.error());
      const bool went_silent = found == error::cut_off || found == error::timed_out;
      give_up(went_silent ? own_trouble(*shared_->net).value_or(found) : found);
    }
    if (!stop.requested())
      raise_error(*broken);
    co_return std::nullopt;
  }

  // The parts of `address`, when somebody can be asked there with this method and these fields.
  std::expected<place, error> where(std::string_view method, const http::prepared_view& image) {
    const auto found = place_of(address, words);
    if (!found)
      return found;
    // Over http anybody can answer. A redirect does not come here: from https it never leads there.
    if (!found->secure && shared_->exactly.given())
      return std::unexpected(error::exactly_without_https);
    if constexpr (WithTls)
      if (found->secure && !x509::reference_identity::from_host(found->name))
        return std::unexpected(error::bad_address); // no certificate can be for it
    if (head_bytes(method, *found, image) > max_request_head)
      return std::unexpected(error::request_too_large);
    return found;
  }

  static error why_not(uri::redirect_refusal said) noexcept {
    switch (said) {
    case uri::redirect_refusal::insecure:
      return error::insecure_redirect;
    case uri::redirect_refusal::no_room:
      return error::no_memory;
    default:
      return error::bad_redirect;
    }
  }

  // Whether what is left of the body is little for certain.
  [[nodiscard]] bool is_short() const noexcept {
    return head.body == http::response_framing::length && head.content_length <= buffer_bytes;
  }
  // Whether the server takes another request on this connection, once the body is over. HTTP/1.0
  // has several ways to say so, and none that everybody understands.
  [[nodiscard]] bool may_go_on() const noexcept {
    return head.keep_alive && head.version_minor >= 1;
  }

  // Reads the few words that come with a redirect, or that the program left, so that the
  // connection can stay, or end well. When the server hangs up instead, that is no failure; one
  // that stays silent uses up the call's time.
  task<void> skip_body(io::cancel_token stop) {
    time_.stop = stop;
    bool more = true;
    while (more) {
      const auto got = co_await http_->read();
      more = got && !got->empty();
      if (got && !more)
        end_well();
    }
    time_.stop = {};
  }

  // One request to one server, over a connection that was kept if there is one. False when
  // `stop` came first.
  task<bool> ask_there(const http::prepared_request& request, const asked_for& what,
                       io::cancel_token stop) {
    finished = false;
    // The server may close a kept connection just when it is used again, and nobody knows then
    // whether the request arrived. One that does harm twice is not sent again, so it goes only
    // where the server surely still waits.
    const bool harmless_twice = is_safe(request.method) && what.body.empty();
    bool kept = co_await open_kept(!harmless_twice, stop);
    while (true) {
      if (!wire_.is_open()) {
        const bool open = co_await reach(stop);
        if (!open)
          co_return false;
      }
      *what.maybe_done = *what.maybe_done || !harmless_twice;
      const auto failed = co_await talk(request, what.body, stop);
      // It hung up before it saw the request, or nothing reaches it any more, or it says that it
      // waited long enough for one.
      const bool was_dead =
          kept && (failed ? !wire_.marks.heard : harmless_twice && head.status == 408);
      if (!failed && !was_dead)
        break;
      hang_up();
      // The others to this server have waited as long as this one, on the same way.
      if (was_dead && failed)
        shared_->kept.close_all_to(there_);
      if (stop.requested())
        co_return false;
      if (failed && (!was_dead || !harmless_twice))
        raise_error(*failed);
      kept = false;
    }
    // Its connection is not kept: http drops what came behind such a head and does not say so,
    // and the rest of it would be the next answer (plan 12m, "keep the connection of an answer
    // without a body").
    if (head.body == http::response_framing::none)
      end_well(false);
    co_return true;
  }

  // Opens the wire with a connection that was kept, if there is one on which the server waits.
  // `once_only` as kept_connections::take has it.
  [[gnu::noinline]] task<bool> open_kept(bool once_only, io::cancel_token stop) {
    const time::instant enough = loop->now() + rest_within; // for all of them together
    while (auto one = shared_->kept.take(there_, once_only)) {
      if (one->unread != nullptr) {
        auto& left = static_cast<exchange&>(*one->unread); // only its client's are in the list
        // Read to its end it puts its connection back, which is the latest one then.
        const time::duration more = std::max(enough - loop->now(), time::duration::zero());
        co_await io::within(*loop, more, stop,
                            [&](io::cancel_token end) { return left.skip_body(end); });
        continue;
      }
      born_ = one->born;
      wire_.open(std::move(one->line));
      const bool waits = co_await only_waits();
      if (waits)
        co_return true;
      hang_up();
    }
    co_return false;
  }
  // Whether the server has been silent on a kept connection, and has not hung up: what it said
  // unasked would be taken for the answer to the next request (RFC 9112 9.2). A read that is
  // stopped at the loop's next turn. What arrives after it and before the request is out looks
  // like a quick answer: HTTP/1.1 has nothing that says which request an answer is for, and
  // only a 408 is known for what it is.
  // A secure connection is looked at twice: the first look may end with what TLS says for
  // itself, a ticket, and what is behind that is seen by the second.
  [[gnu::noinline]] task<bool> only_waits() {
    std::byte unasked[1];
    bool silent = true;
    for (int looks = there_.secure ? 2 : 1; silent && looks != 0; --looks) {
      const auto got = co_await io::within(*loop, time::duration{}, [&](io::cancel_token end) {
        return wire_.read(vtr::lease::borrow(unasked), end);
      });
      silent = !got.status && got.status.error() == io::error::timed_out;
    }
    wire_.marks = {};
    co_return silent;
  }

  // Opens the wire with a new connection. When this machine has no memory or socket left for
  // one, those that are kept go, and it is tried once more. False when `stop` came first. Throws:
  // what net::connect and tls::connect do.
  task<bool> reach(io::cancel_token stop) {
    for (bool again = true;; again = false) {
      try {
        const bool open = co_await reach_once(stop);
        born_ = shared_->kept.born_now();
        co_return open;
      } catch (const failure& below) {
        if (!again || error_for(below.code()) != error::no_memory || shared_->kept.empty())
          throw;
      }
      shared_->kept.close_all();
      (void)co_await loop->sleep_for(time::milliseconds(1), stop); // they go meanwhile
    }
  }
  task<bool> reach_once(io::cancel_token stop) {
    if (there_.secure) {
      const bool open = co_await reach_securely(stop);
      co_return open;
    }
    auto made = co_await reach_plainly(stop);
    if (made)
      wire_.open(line_type(std::move(*made)));
    co_return made.has_value();
  }
  task<std::optional<stream_type>> reach_plainly(io::cancel_token stop) {
    Network& net = *shared_->net;
    if (shared_->names != nullptr)
      return net::connect(net, *shared_->names, there_.name, there_.port, stop);
    return reach_by_own_names(net, there_, stop);
  }
  // The network's resolver, some kilobytes, is there only while there is a name to look up.
  static task<std::optional<stream_type>> reach_by_own_names(Network& net, const place& there,
                                                             io::cancel_token stop) {
    auto names = net.resolver();
    co_return co_await net::connect(net, names, there.name, there.port, stop);
  }

  task<bool> reach_securely(io::cancel_token stop) {
    if constexpr (WithTls) {
      auto made = co_await shake_hands(stop);
      if (made)
        wire_.open(line_type(std::move(*made)));
      co_return made.has_value();
    } else {
      raise_error(error::no_authorities);
      co_return false;
    }
  }
  auto shake_hands(io::cancel_token stop)
    requires WithTls
  {
    Network& net = *shared_->net;
    const tls::connect_options how{.within = config_.head_timeout,
                                   .authorities = shared_->authorities,
                                   .exactly = shared_->exactly,
                                   .clock = shared_->clock,
                                   .alpn = protocols};
    if (shared_->names != nullptr)
      return tls::connect(net, *shared_->names, there_.name, there_.port, how, stop);
    return tls::connect(net, there_.name, there_.port, how, stop);
  }

  // Sends the request and reads the head of its answer. Why there is none, or empty.
  task<std::optional<error>> talk(const http::prepared_request& request, std::string_view body,
                                  io::cancel_token stop) {
    time_.stop = stop;
    config_.read_timeout = config_.head_timeout;
    http_.emplace(wire_, time_, buffers_, config_, stats_);
    if (!http_->begin(request, there_.host))
      raise_error(error::request_too_large);
    if (!body.empty() || has_a_body(request.method))
      http_->set_content_length(body.size());
    const bool sent = co_await send(body);
    if (!sent)
      co_return why(wire_.marks.failure.value_or(errc::no_buffer_space));
    wire_.marks.spoke = loop->now(); // all of the answer comes after this
    heads.reset();
    head_room.limit();
    const auto came = co_await http_->receive(heads);
    time_.stop = {};
    if (!came)
      co_return why_no_head(came.error());
    head_room.lift();
    keep_head(**came);
    config_.read_timeout = silence_;
    co_return std::nullopt;
  }

  // http has one code for a head that is none and for an arena that refuses, and another for a
  // head that does not fit the buffer.
  [[nodiscard]] error why_no_head(errc code) const noexcept {
    if (head_room.is_over || code == errc::message_too_long)
      return error::head_too_long;
    return head_room.is_refused ? error::no_memory : why(code);
  }

  // Out of line, or Clang puts its 3 KiB into the frame that waits for the answer.
  [[gnu::noinline]] task<bool> send(std::string_view body) {
    const bool written = co_await http_->write_borrowed(std::as_bytes(std::span(body)));
    if (!written)
      co_return false;
    const bool ended = co_await http_->finish();
    co_return ended;
  }

  // The error for a code of http's, which has one for a broken wire and for a broken answer.
  [[nodiscard]] error why(errc code) const noexcept {
    return wire_.marks.failure == errc::io_failure ? error::cut_off : error_for(code);
  }

  // The answer is whole: its connection waits for another request, or is told goodbye.
  void end_well(bool may_keep = true) noexcept {
    finished = true;
    const bool again = may_keep && http_->reusable() && may_go_on();
    http_.reset();
    if (again)
      put_back(nullptr);
    else
      wire_.close();
  }
  // The connection waits for another request, with `unread`, this answer, or without it.
  void put_back(open_answer* unread) noexcept {
    const std::int64_t ends = wire_.below().certificate_ends();
    shared_->kept.keep(
        there_, head.find("Keep-Alive"),
        {unread == nullptr ? wire_.take() : line_type(), unread, born_, wire_.marks.spoke, ends});
  }
  void hang_up() noexcept {
    http_.reset();
    wire_.close();
  }

  common_type* shared_;
  place there_; // whom it is asking, for what
  stoppable_time time_;
  time::duration silence_; // the longest wait for a piece of the body
  http::client_config config_;
  http::client_stats stats_;
  paged_buffer_pool<> buffers_{buffer_bytes};
  wire_type wire_;
  birth born_; // of the connection in `wire_`
  std::optional<http_type> http_;
};

} // namespace vtr::web::detail
