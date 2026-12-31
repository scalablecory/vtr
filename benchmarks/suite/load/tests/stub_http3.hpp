// The server of stub_http2.hpp for HTTP/3: on a made-up network and virtual time, over vtr's own
// QUIC. What it says is put together here byte by byte, so that a test can let it say what no
// server should.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/http3/frame.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/qpack/decoder.hpp>
#include <vtr/qpack/encoder.hpp>
#include <vtr/quic/adapter.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/testing/secure_peer.hpp>

#include "../secure.hpp"
#include "stub_http2.hpp"

namespace load::testing {

inline std::string bytes_text(std::span<const std::byte> bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
// A frame as RFC 9114 7.1 has it.
inline std::string h3_frame(std::uint64_t type, std::string_view payload) {
  std::array<std::byte, vtr::http3::max_frame_header_size> head;
  const std::size_t size = vtr::http3::write_frame_header(head.data(), type, payload.size());
  return bytes_text(std::span(head).first(size)) + std::string(payload);
}
using h3_fields = std::vector<std::pair<std::string, std::string>>;
// The payload of a HEADERS frame.
inline std::string h3_section(const h3_fields& fields) {
  vtr::qpack::encoder head;
  head.begin_section(0);
  std::string out;
  for (const auto& [name, value] : fields) {
    std::vector<std::byte> line(vtr::qpack::encoder::max_line_size(name, value));
    std::vector<std::byte> none(line.size());
    out += bytes_text(
        std::span(line).first(head.encode(line.data(), none.data(), name, value).section));
  }
  std::array<std::byte, vtr::qpack::encoder::max_prefix_size> prefix;
  return bytes_text(std::span(prefix).first(head.end_section(prefix.data()))) + out;
}
inline std::string h3_answer(const std::string& status, const std::string& content) {
  return h3_frame(vtr::http3::frame_type::headers, h3_section({{":status", status}})) +
         (content.empty() ? "" : h3_frame(vtr::http3::frame_type::data, content));
}

// One answer.
struct http3_reply : stream_answer {
  std::string raw;         // in place of its status and content: all that comes on its stream
  bool empty = false;      // nothing comes there but the end
  bool stays_open = false; // all comes but the end
  std::uint64_t reset_code = vtr::http3::code(vtr::http3::error_code::internal_error);
};

// What the server does.
struct http3_behaviour {
  std::function<http3_reply(std::uint64_t)> answer = [](std::uint64_t) { return http3_reply{}; };
  std::function<http3_reply(const asked_for&)> reply{}; // as behaviour::reply
  std::uint64_t streams = 100; // that it takes at once on a connection, by its first word
  // As http2_behaviour's. With another code than NO_ERROR it says no GOAWAY, and ends it at once.
  std::uint64_t goes_after = 0;
  std::uint64_t goes_with = vtr::http3::code(vtr::http3::error_code::no_error);
  std::uint64_t drops_at = 0; // the request of this number on a connection ends it, with NO_ERROR
  // What it says on its control stream, behind the stream's type, and on others that it opens,
  // from their types on.
  std::string control = h3_frame(vtr::http3::frame_type::settings, "");
  std::vector<std::string> others{};
  vtr::time::duration idle = vtr::time::seconds(30); // it ends a connection on which nothing comes
  std::uint64_t loses_each = 0;  // of its datagrams, every so manieth is lost; 0: none
  std::uint64_t misses_each = 0; // the same of those that come to it
  const vtr::tls::testing::identity* who = nullptr; // as behaviour::who, and needed
  std::size_t places = 6;                           // connections at a time
  // It answers a request without reading it to its end, so that no other stream is granted for it;
  // it reads it after `lets_go`, or never with none.
  bool keeps_streams = false;
  vtr::time::duration lets_go{};
  // When somebody else sends a byte to the side that it has sent to last; none: never.
  vtr::time::duration stranger_after{};
  // When another one with the same key takes its place (http3_runs.hpp), which knows nothing of the
  // connections that there were; none: never.
  vtr::time::duration forgets_after{};
  // From the first one who comes on it refuses everybody for so long, as a busy MsQuic does.
  vtr::time::duration refuses_for{};
};

// What the server counted.
struct http3_served {
  std::uint64_t connections = 0;
  std::uint64_t requests = 0;
  std::size_t most_open = 0;                   // streams of one connection
  std::uint64_t goodbyes = 0;                  // connections that the other side ended
  std::uint64_t last_code = 0;                 // of the last of them
  std::string scheme, authority, path, fields; // of the last request; "name: value\n" for each
};

// The server's socket, which can lose what it sends and what comes.
template <class Socket>
struct lossy {
  using endpoint_type = vtr::io::ipv6_endpoint;
  // What comes, but that a lost one has another last byte, so that QUIC throws it away.
  template <class Below>
  struct receive {
    Below below;
    lossy* of;
    bool await_ready() { return below.await_ready(); }
    auto await_suspend(std::coroutine_handle<> who) { return below.await_suspend(who); }
    auto await_resume() {
      auto got = below.await_resume();
      const std::span<std::byte> bytes = got.buffer.bytes();
      if (got.status && !bytes.empty() && of->misses_each != 0 && ++of->came % of->misses_each == 0)
        bytes.back() ^= std::byte{1};
      return got;
    }
  };
  Socket below;
  std::uint64_t loses_each, misses_each; // as http3_behaviour's
  std::uint64_t sent = 0, came = 0;
  vtr::io::ipv6_endpoint last_to{};
  auto receive_from(vtr::lease room, vtr::io::cancel_token stop) {
    using below_type = decltype(below.receive_from(std::move(room), stop));
    return receive<below_type>{below.receive_from(std::move(room), stop), this};
  }
  auto send_to(vtr::lease data, vtr::io::ipv6_endpoint to, vtr::io::cancel_token stop) {
    last_to = to;
    if (loses_each != 0 && ++sent % loses_each == 0)
      to = {to.address(), 9}; // nobody is there
    return below.send_to(std::move(data), to, stop);
  }
  [[nodiscard]] vtr::io::ipv6_endpoint local_endpoint() const noexcept {
    return below.local_endpoint();
  }
};

// The server on one UDP port of ::1.
template <class Net = vtr::net::testing::made_up_network>
class http3_server {
  using signer = vtr::tls::testing::signer;
  using session = vtr::quic::tls_server_session<vtr::tls::default_provider, signer>;
  using storage = vtr::quic::connection_storage<112, 4096>;
  using socket = lossy<typename Net::socket_type>;

  // One of the connections, from its handshake on.
  struct guest {
    std::uint64_t life = 0; // which connection it is, of all in this place
    std::uint64_t here = 0; // requests
    std::size_t open = 0;
    bool greeted = false;
    bool leaves = false;
    std::optional<std::uint64_t> control{};
    std::map<std::uint64_t, std::string> heard{};
    std::map<std::uint64_t, std::pair<std::string, bool>> says{}; // and whether it ends then
  };

public:
  http3_server(Net& net, std::uint16_t port, const http3_behaviour& how, http3_served& seen)
      : net_(&net), how_(&how), seen_(&seen),
        socket_{net.bind(vtr::io::ipv6_endpoint(vtr::io::ipv6_address::loopback(), port)),
                how.loses_each, how.misses_each},
        chance_(*vtr::crypto::hmac_drbg::instantiate(
            {.entropy = vtr::random::entropy_ref(net.entropy())})),
        credentials_{.random = chance_,
                     .clock = vtr::tls::clock_ref(time_),
                     .certificates = how.who->chain,
                     .key = how.who->key,
                     .alpn = how.who->alpn},
        driver_(socket_, net.loop(), datagrams_, counts_) {
    sessions_.resize(how.places);
    for (std::size_t i = 0; i < how.places; ++i) {
      memory_.push_back(std::make_unique<storage>());
      connections_.push_back(std::make_unique<vtr::quic::connection>(memory_[i]->memory()));
      slots_.push_back(connections_[i].get());
    }
  }
  http3_server(const http3_server&) = delete;
  http3_server& operator=(const http3_server&) = delete;

  [[nodiscard]] std::uint16_t port() const noexcept { return socket_.local_endpoint().port(); }

  // Until the scope ends.
  vtr::task<void> serve(vtr::exec::open_scope& scope) {
    scope_ = &scope;
    vtr::quic::endpoint door({.connection = {.entropy = vtr::random::entropy_ref(net_->entropy()),
                                             .static_key = reset_key_,
                                             .cpu = load::cpu_for_ciphers(),
                                             .idle_timeout = how_->idle,
                                             .max_streams_bidi = how_->streams},
                              .tls = {this, &http3_server::greet}},
                             slots_, closed_);
    if (how_->stranger_after != vtr::time::duration{})
      scope.start(stranger());
    co_await driver_.serve(door, *this, scope.token());
  }

  // For the driver: whatever there is to do on a connection.
  void operator()(vtr::quic::connection& one) {
    guest& its = guests_[&one];
    vtr::quic::event what;
    while (one.poll_event(what)) {
      using kind = vtr::quic::event_kind;
      if (what.kind == kind::connected) {
        its = guest{.life = its.life + 1};
        ++seen_->connections;
      }
      if (what.kind == kind::readable)
        hear(one, its, what.stream);
      if (what.kind == kind::closed && !one.close_reason().local) {
        ++seen_->goodbyes;
        seen_->last_code = one.close_reason().code;
      }
    }
    if (one.state() != vtr::quic::conn_state::established)
      return;
    if (!std::exchange(its.greeted, true)) {
      its.control = open(one, its, std::string(1, '\0') + how_->control);
      for (const std::string& each : how_->others)
        (void)open(one, its, each);
    }
    for (auto& [stream, left] : its.says) {
      const auto took = one.write(stream, std::as_bytes(std::span(left.first)),
                                  left.second ? vtr::io::write_option::flush_and_shutdown_write
                                              : vtr::io::write_option::flush);
      left.first.erase(0, took ? *took : left.first.size());
    }
    std::erase_if(its.says, [](const auto& each) { return each.second.first.empty(); });
    if (its.leaves && its.open == 0 && its.says.empty() &&
        one.streams_acknowledged(vtr::quic::stream_kind::bidi))
      one.close(how_->goes_with);
  }

private:
  static vtr::quic::tls_session* greet(void* self, std::size_t slot) noexcept {
    auto* const me = static_cast<http3_server*>(self);
    const vtr::time::instant now = me->net_->loop().now();
    if (!me->first_came_)
      me->first_came_ = now;
    if (now < *me->first_came_ + me->how_->refuses_for)
      return nullptr;
    me->sessions_[slot] = std::make_unique<session>(me->credentials_);
    return me->sessions_[slot].get();
  }
  static std::optional<std::uint64_t> open(vtr::quic::connection& one, guest& its,
                                           const std::string& says) {
    const auto stream = one.open_stream(vtr::quic::stream_kind::uni);
    if (!stream)
      return std::nullopt;
    its.says[*stream] = {says, false};
    return *stream;
  }

  vtr::task<void> stranger() {
    auto other = net_->bind(vtr::io::ipv6_endpoint(vtr::io::ipv6_address::loopback(), 7777));
    const auto slept = co_await net_->loop().sleep_for(how_->stranger_after, scope_->token());
    if (!slept)
      co_return;
    std::array<std::byte, 1> one{};
    vtr::lease out = vtr::lease::borrow(one);
    out.commit(1);
    (void)co_await other.send_to(std::move(out), socket_.last_to, {});
  }
  vtr::task<void> let_go(vtr::quic::connection& one, std::uint64_t life, std::uint64_t stream) {
    const auto slept = co_await net_->loop().sleep_for(how_->lets_go, scope_->token());
    if (!slept || guests_[&one].life != life)
      co_return;
    std::array<std::byte, 2048> room;
    bool ended = false;
    (void)one.read(stream, room, ended);
    driver_.wake(one);
  }

  void hear(vtr::quic::connection& one, guest& its, std::uint64_t stream) {
    if (how_->keeps_streams && !vtr::quic::is_uni(stream)) {
      ++its.open;
      scope_->start(answers(one, its.life, stream, how_->answer(seen_->requests++)));
      if (how_->lets_go != vtr::time::duration{})
        scope_->start(let_go(one, its.life, stream));
      return;
    }
    std::array<std::byte, 2048> room;
    for (bool ended = false; !ended;) {
      const auto got = one.read(stream, room, ended);
      if (!got || (*got == 0 && !ended))
        return;
      its.heard[stream] += bytes_text(std::span(room).first(*got));
    }
    const std::string all = std::exchange(its.heard[stream], {});
    its.heard.erase(stream);
    if (its.leaves) // it has said that it does no more
      return;
    if (++its.here == how_->drops_at)
      return one.close(vtr::http3::code(vtr::http3::error_code::no_error));
    const asked_for words = note(all);
    seen_->most_open = std::max(seen_->most_open, ++its.open);
    if (its.here == how_->goes_after) {
      if (how_->goes_with != vtr::http3::code(vtr::http3::error_code::no_error))
        return one.close(how_->goes_with);
      std::array<std::byte, 32> bye;
      const std::size_t size =
          vtr::http3::write_integer_frame(bye.data(), vtr::http3::frame_type::goaway, stream + 4);
      its.says[*its.control].first += bytes_text(std::span(bye).first(size));
      its.leaves = true;
    }
    http3_reply what = how_->reply ? how_->reply(words) : how_->answer(seen_->requests);
    ++seen_->requests;
    scope_->start(answers(one, its.life, stream, std::move(what)));
  }
  asked_for note(std::string_view request) {
    asked_for out;
    vtr::http3::frame_reader frames;
    std::span<const std::byte> left = std::as_bytes(std::span(request));
    left = left.subspan(frames.next(left).used);
    const std::span<const std::byte> head = frames.next(left).bytes;
    if (left = left.subspan(head.size()); !left.empty()) {
      left = left.subspan(frames.next(left).used);
      out.body = bytes_text(frames.next(left).bytes);
    }
    std::vector<char> text(16'384);
    std::vector<vtr::qpack::field_line> lines(100);
    const auto got = vtr::qpack::decoder().decode(head, {text, lines, 16'384, {}});
    seen_->fields.clear();
    for (std::size_t i = 0; got && i < got->count; ++i) {
      const auto& [name, value] = lines[i];
      if (name == ":scheme")
        seen_->scheme = value;
      else if (name == ":authority")
        seen_->authority = value;
      else if (name == ":path")
        seen_->path = out.path = value;
      else if (name == ":method")
        out.method = value;
      else
        seen_->fields += std::string(name) + ": " + std::string(value) + "\n";
      out.note(std::string(name), value);
    }
    return out;
  }
  vtr::task<void> answers(vtr::quic::connection& one, std::uint64_t life, std::uint64_t stream,
                          http3_reply what) {
    const auto slept = co_await net_->loop().sleep_for(what.takes - road * 2, scope_->token());
    guest& its = guests_[&one];
    if (!slept || its.life != life)
      co_return;
    --its.open;
    if (what.reset)
      (void)one.reset_stream(stream, what.reset_code);
    else
      its.says[stream] = {what.raw.empty() && !what.empty ? h3_answer(what.status, what.content)
                                                          : what.raw,
                          !what.stays_open};
    driver_.wake(one);
  }

  Net* net_;
  const http3_behaviour* how_;
  http3_served* seen_;
  socket socket_;
  std::optional<vtr::time::instant> first_came_;
  vtr::tls::testing::no_time time_;
  vtr::crypto::hmac_drbg chance_;
  session::config credentials_;
  std::array<std::byte, 32> reset_key_{};
  std::vector<std::unique_ptr<storage>> memory_;
  std::vector<std::unique_ptr<vtr::quic::connection>> connections_;
  std::vector<vtr::quic::connection*> slots_;
  // So that one that has ended gives its place back at once.
  std::vector<vtr::quic::closed_connection> closed_{100};
  std::vector<std::unique_ptr<session>> sessions_;
  std::map<vtr::quic::connection*, guest> guests_;
  vtr::paged_buffer_pool<> datagrams_{2048};
  vtr::quic::driver_stats counts_;
  vtr::quic::driver<socket, vtr::exec::executor> driver_;
  vtr::exec::open_scope* scope_ = nullptr; // in serve()
};

} // namespace load::testing
