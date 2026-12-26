// The server's end of a secure connection, for a test of a program that uses tls::connect: with
// the certificate and the bad manners that the test wants.
//
//   auto below = co_await door.accept();          // the connection of a listener
//   tls::testing::secure_peer peer(net, std::move(*below), {.chain = chain, .key = key});
//   if (co_await peer.greet()) {                  // the handshake; false when it came to nothing
//     co_await peer.say("hello\n");
//     co_await peer.finish();
//   }
//   co_await peer.quiet();                        // before it goes
//
// Its memory comes from the heap, and its random numbers from the network.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/stream.hpp>

namespace vtr::tls::testing {

using signer = crypto::ecdsa_p256_sha256::signer;

// Who the server says it is. All of it outlives the peer.
struct identity {
  certificate_chain chain; // in DER, its own first
  const signer& key;       // for the first one
  std::span<const std::string_view> alpn = {};
};

// A clock at which nothing happens: a server without tickets reads none.
struct no_time {
  std::uint64_t unix_ms() const noexcept { return 0; }
};

// The server's end of one connection over `Stream`: its buffers, keys and state. It never moves,
// and is quiet() before it goes.
template <io::converted_stream Stream>
class secure_peer {
  using server_type = tls::server<default_provider, signer>;

public:
  template <class Network>
  secure_peer(Network& net, Stream below, const identity& who)
      : chance_(*crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(net.entropy())})),
        server_({.random = chance_,
                 .clock = clock_ref(time_),
                 .certificates = who.chain,
                 .key = who.key,
                 .alpn = who.alpn},
                std::span(room_).first(16384)),
        state_(server_, std::move(below),
               {.in = std::span(room_).subspan(16384, max_record),
                .out = std::span(room_).subspan(16384 + max_record, 2 * max_record),
                .plain = std::span(room_).subspan(16384 + 3 * max_record)}) {}

  // The handshake. False when the client went, or refused.
  task<bool> greet(io::cancel_token stop = {}) {
    try {
      const bool secure = co_await state_.handshake(stop);
      co_return secure;
    } catch (const vtr::failure&) {
      refused_ = state_.peer_failed();
    }
    co_return false;
  }
  // Whether the client ended the handshake with an alert.
  [[nodiscard]] bool refused() const noexcept { return refused_; }
  [[nodiscard]] std::string_view alpn() const noexcept { return server_.alpn(); }

  // Throws: as tls::stream.
  task<void> say(std::string_view text) {
    std::string copy(text);
    auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(copy)));
    out.set_region(0, static_cast<std::uint32_t>(copy.size()));
    (void)co_await io::write_all(stream_, std::move(out), {}, io::write_option::flush);
  }
  // The next bytes of the client, at most 4096; empty after its goodbye. Throws: as tls::stream.
  task<std::string> hear(io::cancel_token stop = {}) {
    std::string heard(4096, '\0');
    const auto got =
        co_await state_.read(vtr::lease::borrow(std::as_writable_bytes(std::span(heard))), stop);
    heard.resize(got.status ? *got.status : 0);
    co_return heard;
  }
  // A goodbye, and the client's. Throws: as tls::stream.
  task<void> finish() {
    state_.shutdown_write();
    while (true) {
      const std::string more = co_await hear();
      if (more.empty())
        break;
    }
  }
  // Hangs up without a goodbye.
  void hang_up() noexcept { state_.close(); }
  // Hangs up, and waits until the system has let go of what is being sent.
  task<void> quiet() {
    state_.close();
    co_await state_.quiesce();
  }

  // The stream itself, for a protocol above: a handle, which hangs up when it goes.
  [[nodiscard]] auto& stream() noexcept { return stream_; }

private:
  no_time time_;
  crypto::hmac_drbg chance_;
  std::vector<std::byte> room_{16384 + 3 * max_record + 4096};
  server_type server_;
  stream_state<server_type, Stream> state_;
  tls::stream<server_type, Stream> stream_{state_};
  bool refused_ = false;
};
template <class Network, class Stream>
secure_peer(Network&, Stream, const identity&) -> secure_peer<Stream>;

} // namespace vtr::tls::testing
