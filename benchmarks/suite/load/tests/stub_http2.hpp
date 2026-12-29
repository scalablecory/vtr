// The server of stub_server.hpp for HTTP/2: on a made-up network and virtual time, it answers each
// stream after a set time, however many are open, and does to them what the test wants.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/http2/connection.hpp>
#include <vtr/http2/frame.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/testing/secure_peer.hpp>

#include "stub_server.hpp"

namespace load::testing {

// One answer. Requests are counted from 0 over all connections.
struct stream_answer {
  vtr::time::duration takes = vtr::time::milliseconds(1); // as behaviour::takes
  std::string status = "200";
  std::string content = "hello";
  bool reset = false;   // in place of an answer
  bool refuses = false; // by HTTP/2, that reset says that it has not begun with the request
};

// What the server does.
struct http2_behaviour {
  std::function<stream_answer(std::uint64_t)> answer = [](std::uint64_t) {
    return stream_answer{};
  };
  // As behaviour::reply.
  std::function<stream_answer(const asked_for&)> reply{};
  std::uint32_t window = 65'535; // bytes of a body that it takes before it has said more
  // It takes no more of any body than that, and answers without the rest.
  bool stops_at_window = false;
  std::uint32_t streams = 100; // that it takes at once on a connection, as its settings say
  // It says after so many requests on a connection that it does no later one, and ends it when
  // these are answered; 0: never.
  std::uint64_t goes_after = 0;
  // With another code than NO_ERROR it does not answer those either, and ends it at once.
  vtr::http2::error_code goes_with = vtr::http2::error_code::no_error;
  // After so many requests on a connection its settings say that it takes `fewer` at once; 0:
  // never.
  std::uint64_t fewer_after = 0;
  std::uint32_t fewer = 0;
  std::uint64_t drops_at = 0; // the request of this number on a connection ends it without a word
  std::size_t pings = 0;      // of the server, in one piece before each answer
  const vtr::tls::testing::identity* who = nullptr; // as behaviour::who
};

// What the server counted.
struct http2_served {
  std::uint64_t connections = 0;
  std::uint64_t requests = 0;
  std::uint64_t bodies = 0;                    // requests that had one
  std::size_t most_open = 0;                   // streams of one connection
  std::string scheme, authority, path, fields; // of the last request; "name: value\n" for each
  std::string spoken;                          // by ALPN
};

// One connection of the server over `Stream`.
template <class Stream>
class http2_guest {
public:
  http2_guest(vtr::net::testing::made_up_network& net, Stream& way, const http2_behaviour& how,
              http2_served& seen)
      : loop_(&net.loop()), way_(&way), how_(&how), seen_(&seen), streams_(how.streams),
        resets_(how.streams + vtr::http2::resets_owed_bound),
        settings_{.initial_window_size = how.window}, connection_(settings_,
                                                                  {.streams = streams_,
                                                                   .encoder_table = {},
                                                                   .encoder_slots = {},
                                                                   .block = block_,
                                                                   .decoded = decoded_,
                                                                   .fields = fields_,
                                                                   .resets = resets_},
                                                                  counts_),
        news_(net.loop()) {}

  // Until one of the two hangs up, or `stop`.
  vtr::task<void> serve(vtr::io::cancel_token stop) {
    co_await vtr::exec::with_scope(stop, [this](vtr::exec::open_scope& scope) {
      scope.start(writes(scope));
      return reads(scope);
    });
  }

private:
  vtr::task<void> reads(vtr::exec::open_scope& scope) {
    std::vector<std::byte> room(20'000);
    std::vector<std::byte> heard;
    try {
      while (true) {
        auto got = co_await way_->read(vtr::lease::borrow(room), scope.token());
        if (!got.status || *got.status == 0)
          break;
        heard.insert(heard.end(), room.begin(),
                     room.begin() + static_cast<std::ptrdiff_t>(*got.status));
        std::size_t used = 0;
        while (true) {
          const auto next = connection_.receive(std::span(heard).subspan(used));
          used += next.consumed;
          if (next.ev.kind == vtr::http2::event_kind::none && !next.control_due)
            break;
          if (next.ev.kind == vtr::http2::event_kind::headers && !asked(next.ev, scope)) {
            scope.cancel();
            co_return;
          }
          if (next.ev.kind == vtr::http2::event_kind::data)
            hears_body(next.ev, scope);
        }
        heard.erase(heard.begin(), heard.begin() + static_cast<std::ptrdiff_t>(used));
        news_.set();
      }
    } catch (const vtr::failure&) { // the guest has gone
      (void)0;
    }
    scope.cancel();
  }
  // False when it ends the connection.
  bool asked(const vtr::http2::event& what, vtr::exec::open_scope& scope) {
    if (how_->goes_after != 0 && here_ == how_->goes_after)
      return true; // it has said that it does no more
    if (++here_ == how_->drops_at)
      return false;
    seen_->scheme = what.scheme;
    seen_->authority = what.authority;
    seen_->path = what.path;
    seen_->fields.clear();
    for (const auto& field : what.fields)
      seen_->fields += std::string(field.name) + ": " + std::string(field.value) + "\n";
    ++open_;
    seen_->most_open = std::max(seen_->most_open, open_);
    if (here_ == how_->fewer_after) {
      std::array<std::byte, 15> settings{};
      vtr::http2::write_frame_header(settings.data(), {6, vtr::http2::frame_type::settings, 0, 0});
      settings[10] = std::byte{3}; // SETTINGS_MAX_CONCURRENT_STREAMS
      vtr::http2::write_u32(&settings[11], how_->fewer);
      add(settings);
      news_.set();
    }
    if (here_ == how_->goes_after) {
      std::array<std::byte, 17> bye;
      add(std::span(bye).first(vtr::http2::write_goaway(bye.data(), what.stream, how_->goes_with)));
      news_.set();
    }
    asked_for words{.method = std::string(what.method), .path = std::string(what.path)};
    for (const auto& field : what.fields)
      words.note(std::string(field.name), field.value);
    if (what.end_stream) {
      reply(what.stream, words, scope);
    } else {
      bodies_[what.stream] = std::move(words);
      ++seen_->bodies;
    }
    return true;
  }
  void hears_body(const vtr::http2::event& what, vtr::exec::open_scope& scope) {
    const auto its = bodies_.find(what.stream);
    if (its == bodies_.end())
      return;
    its->second.body.append(reinterpret_cast<const char*>(what.data.data()), what.data.size());
    connection_.consume_connection(what.data.size());
    if (!what.end_stream && !how_->stops_at_window) {
      connection_.consume_stream(what.stream, what.data.size());
      return;
    }
    reply(what.stream, its->second, scope);
    bodies_.erase(its);
  }
  void reply(std::uint32_t stream, const asked_for& words, vtr::exec::open_scope& scope) {
    stream_answer what = how_->reply ? how_->reply(words) : how_->answer(seen_->requests);
    ++seen_->requests;
    scope.start(answers(stream, std::move(what), scope.token()));
  }
  vtr::task<void> answers(std::uint32_t stream, stream_answer what, vtr::io::cancel_token stop) {
    const auto slept = co_await loop_->sleep_for(what.takes - road, stop);
    if (!slept)
      co_return;
    for (std::size_t i = 0; i < how_->pings; ++i) {
      std::array<std::byte, 17> ping;
      constexpr std::byte opaque[8] = {};
      add(std::span(ping).first(vtr::http2::write_ping(ping.data(), opaque, false)));
    }
    --open_;
    if (what.reset) {
      connection_.reset(stream, what.refuses ? vtr::http2::error_code::refused_stream
                                             : vtr::http2::error_code::internal_error);
    } else {
      const std::array<vtr::http::field, 1> status{{{":status", what.status}}};
      std::vector<std::byte> room(what.content.size() + 1000);
      const auto head = connection_.write_headers(
          stream, {.pseudo = status, .prepared = {}, .fields = {}}, what.content.empty(), room);
      if (head)
        add(std::span(room).first(*head));
      if (head && !what.content.empty())
        add(std::span(room).first(
            connection_.write_data(stream, std::as_bytes(std::span(what.content)), true, room)
                .written));
    }
    news_.set();
  }
  void add(std::span<const std::byte> frame) {
    ready_.insert(ready_.end(), frame.begin(), frame.end());
  }

  vtr::task<void> writes(vtr::exec::open_scope& scope) {
    try {
      while (true) {
        std::vector<std::byte> now(1000);
        now.resize(connection_.write_control(now)); // the settings come first
        now.insert(now.end(), ready_.begin(), ready_.end());
        ready_.clear();
        if (now.empty()) {
          if (connection_.failed()) // the guest does not speak HTTP/2, and has been told
            break;
          if (how_->goes_after != 0 && here_ == how_->goes_after &&
              (open_ == 0 || how_->goes_with != vtr::http2::error_code::no_error))
            break;
          news_.reset();
          const auto more = co_await news_.wait(scope.token());
          if (!more)
            co_return;
          continue;
        }
        vtr::lease out = vtr::lease::borrow(now);
        out.commit(now.size());
        while (out.size() != 0) {
          auto put = co_await way_->write(std::move(out), scope.token());
          if (!put.status)
            co_return;
          out = std::move(put.buffer);
          out.trim_front(*put.status);
        }
      }
    } catch (const vtr::failure&) { // the guest has gone
      (void)0;
    }
    scope.cancel();
  }

  vtr::exec::executor* loop_;
  Stream* way_;
  const http2_behaviour* how_;
  http2_served* seen_;
  std::vector<vtr::http2::stream_slot> streams_;
  std::vector<vtr::http2::reset_record> resets_;
  std::vector<std::byte> block_ = std::vector<std::byte>(16'384);
  std::vector<char> decoded_ = std::vector<char>(16'384);
  std::vector<vtr::http::field> fields_ = std::vector<vtr::http::field>(100);
  vtr::http2::stats counts_;
  vtr::http2::config settings_;
  vtr::http2::connection connection_;
  std::map<std::uint32_t, asked_for> bodies_; // of the streams whose bodies are not whole
  vtr::sync::event news_;                     // there may be something to write
  std::vector<std::byte> ready_;              // frames that go out next
  std::uint64_t here_ = 0;                    // requests on this connection
  std::size_t open_ = 0;
};

inline vtr::task<void> serve_http2_one(vtr::net::testing::made_up_network& net, guest_stream guest,
                                       const http2_behaviour& how, http2_served& seen,
                                       vtr::io::cancel_token stop) {
  if (how.who == nullptr) {
    http2_guest one(net, guest, how, seen);
    co_await one.serve(stop);
    co_return;
  }
  vtr::tls::testing::secure_peer<guest_stream> peer(net, std::move(guest), *how.who);
  const bool safe = co_await peer.greet(stop);
  if (safe) {
    seen.spoken = peer.alpn();
    http2_guest one(net, peer.stream(), how, seen);
    co_await one.serve(stop);
  }
  co_await peer.quiet();
}

// Serves on `port` of this machine until the scope ends.
inline vtr::task<void> serve_http2(vtr::net::testing::made_up_network& net, std::uint16_t port,
                                   const http2_behaviour& how, http2_served& seen,
                                   vtr::exec::open_scope& scope) {
  auto door = net.listen(vtr::io::ipv6_endpoint(vtr::io::ipv6_address::loopback(), port));
  while (true) {
    auto guest = co_await door.accept(scope.token());
    if (!guest)
      co_return;
    ++seen.connections;
    scope.start(serve_http2_one(net, std::move(*guest), how, seen, scope.token()));
  }
}

} // namespace load::testing
