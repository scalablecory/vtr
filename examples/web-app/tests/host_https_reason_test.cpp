// Drive the actual host accept/handshake/cleanup path with immediate transport outcomes.
// Its stderr is also checked through the M1 failure-output carrier by the Python oracle.
// The same path with a connection task's frame refused (decision 0124) is checked last.
#include "../test_credentials.hpp"

// Adapt the provider above only after it has declared the fixture credentials.
#include "../credentials_check.hpp"
#include "../host_https_reports.hpp"
#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web_host/https.hpp>

using namespace vtr;

namespace {
#ifdef VTR_HOST_HTTPS_THROWING_REPORT
struct selected_reports : web_app::host_https_reports {
  void handshake_error(errc, bool, bool, unsigned char, bool) {}
};
#else
using selected_reports = web_app::host_https_reports;
#endif

template <class T>
struct immediate {
  T value;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  T await_resume() {
    if constexpr (requires {
                    value.status;
                    value.buffer;
                  }) {
      if (!value.status && !io::is_outcome(value.status.error())) {
        const auto error = value.status.error();
        value.buffer.reset();
        io::raise_failure(error); // the converted transport's real throwing boundary
      }
    }
    return std::move(value);
  }
};

enum class failure_mode {
  eof,
  transport,
  deadline,
  stopping,
  stopping_transport,
  peer_alert,
  local_alert
};

struct transport {
  failure_mode mode;
  io::cancel_source* stop;
  bool* closed;
  bool supplied = false;
  std::string* sent = nullptr; // what write was given, when set
  auto read(lease buffer, io::cancel_token token) {
    if ((mode == failure_mode::peer_alert || mode == failure_mode::local_alert) &&
        !std::exchange(supplied, true)) {
      // Known public TLS outcomes: a fatal peer decode_error, or a HelloRequest
      // rejected locally as unexpected_message while waiting for ClientHello.
      constexpr std::byte peer[] = {std::byte{21}, std::byte{3}, std::byte{3}, std::byte{0},
                                    std::byte{2},  std::byte{2}, std::byte{50}};
      constexpr std::byte local[] = {std::byte{22}, std::byte{3}, std::byte{3},
                                     std::byte{0},  std::byte{4}, std::byte{0},
                                     std::byte{0},  std::byte{0}, std::byte{0}};
      const auto bytes = mode == failure_mode::peer_alert ? std::span<const std::byte>(peer)
                                                          : std::span<const std::byte>(local);
      auto target = buffer.append(static_cast<std::uint32_t>(bytes.size()));
      std::copy(bytes.begin(), bytes.end(), target.begin());
      return immediate<io::completion<std::size_t>>{{bytes.size(), std::move(buffer)}};
    }
    if (mode == failure_mode::stopping || mode == failure_mode::stopping_transport)
      stop->request_cancel();
    io::outcome<std::size_t> result = std::size_t{0};
    if (mode == failure_mode::transport || mode == failure_mode::stopping_transport)
      result = std::unexpected(io::error::io_failure);
    if (mode == failure_mode::deadline || mode == failure_mode::stopping) {
      CHECK(token.requested());
      result = std::unexpected(io::error::canceled);
    }
    return immediate<io::completion<std::size_t>>{{result, std::move(buffer)}};
  }
  auto write(lease buffer, io::cancel_token = {}, io::write_mode = io::write) {
    const auto size = buffer.size();
    if (sent)
      sent->append(reinterpret_cast<const char*>(buffer.bytes().data()), size);
    return immediate<io::completion<std::size_t>>{{size, std::move(buffer)}};
  }
  void shutdown_write() noexcept {}
  void close() noexcept {
    if (!std::exchange(*closed, true))
      std::fprintf(stderr, "fixture transport closed\n");
  }
};

struct listener {
  using stream_type = io::legacy_stream<transport>;
  using endpoint_type = io::ipv4_endpoint;
  transport stream;
  bool available;
  auto accept(io::cancel_token) {
    io::outcome<stream_type> result = std::unexpected(io::error::closed);
    if (std::exchange(available, false))
      result = stream_type(std::move(stream));
    return immediate<io::outcome<stream_type>>{std::move(result)};
  }
  endpoint_type local_endpoint() const noexcept { return {}; }
};

struct timers {
  bool expire;
  time::instant now() const noexcept { return {}; }
  auto sleep_until(time::instant, io::cancel_token = {}) {
    return immediate<io::outcome<void>>{{}};
  }
  struct deadline {
    deadline(timers& owner, io::cancel_source& source, time::instant) noexcept {
      if (owner.expire)
        source.request_cancel();
    }
  };
};

struct spawner {
  void spawn(task<void> work) { start_detached(std::move(work)); }
};

struct handler {
  void operator()(const http::request&, http::response&) noexcept {}
};

struct fixed_clock {
  std::uint64_t unix_ms() const noexcept { return 1780272000000ull; }
};

void exercise(const char* label, failure_mode mode, unsigned attempts = 1) {
  std::fprintf(stderr, "fixture %s begin\n", label);
  const auto chain = web_app::compiled_chain();
  random::seeded_source entropy{12};
  fixed_clock clock;
  web_host::https_server<listener, alloc::default_pool, selected_reports> server(
      web::tls_credentials(chain, web_app::compiled_key()), random::entropy_ref(entropy),
      tls::clock_ref(clock));
  fixed_buffer_pool<16384, 2> cp;
  fixed_buffer_pool<4096, 2> rp;
  alloc::arena_memory memory;
  http::server_stats stats;
  const http::server_config config;
  timers timeouts{mode == failure_mode::deadline};
  spawner tasks;
  handler routes;
  for (unsigned i = 0; i != attempts; ++i) {
    io::cancel_source stop;
    bool closed = false;
    listener secure{{mode, &stop, &closed}, true};
    listener plain{{mode, &stop, &closed}, false};
    auto work = server.serve(plain, secure, timeouts, tasks, cp, rp, routes, config, stats,
                             stop.token(), default_frames, memory);
    work.handle().resume();
    REQUIRE(work.handle().done());
    work.handle().promise().rethrow_failure();
    CHECK(closed);
    CHECK_EQ(server.slots_in_use(), 0u);
    CHECK_EQ(server.budget().active[1], 0u);
  }
  CHECK_EQ(server.stats().handshake_failures, attempts);
  CHECK_EQ(server.stats().handshakes, 0u);
  std::fprintf(stderr, "fixture %s end\n", label);
}

// One connection on the plain or the TLS listener, its task's frame refused (decision
// 0124): what the client was sent, after checking that nothing stays held.
std::string refused(bool secure_side) {
  const auto chain = web_app::compiled_chain();
  random::seeded_source entropy{12};
  fixed_clock clock;
  vtr::testing::counting_frames frames;
  web_host::https_server<listener, vtr::testing::counting_frames, selected_reports> server(
      web::tls_credentials(chain, web_app::compiled_key()), random::entropy_ref(entropy),
      tls::clock_ref(clock));
  fixed_buffer_pool<16384, 2> cp;
  fixed_buffer_pool<4096, 2> rp;
  alloc::arena_memory memory;
  http::server_stats stats;
  const http::server_config config;
  timers timeouts{false};
  spawner tasks;
  handler routes;
  io::cancel_source stop;
  bool closed = false;
  std::string sent;
  listener secure{{failure_mode::eof, &stop, &closed}, secure_side};
  listener plain{{failure_mode::eof, &stop, &closed}, !secure_side};
  secure.stream.sent = plain.stream.sent = &sent;
  frames.refusals = 1;
  auto work = server.serve(plain, secure, timeouts, tasks, cp, rp, routes, config, stats,
                           stop.token(), frames, memory);
  work.handle().resume();
  REQUIRE(work.handle().done());
  work.handle().promise().rethrow_failure();
  CHECK(closed);
  CHECK_EQ(frames.refused, 1u);
  CHECK_EQ(frames.in_use(), 0u);
  CHECK_EQ(stats.frame_refusals, 1u);
  CHECK_EQ(stats.active, 0u);
  CHECK_EQ(server.slots_in_use(), 0u);
  CHECK_EQ(server.budget().active[0], 0u);
  CHECK_EQ(server.budget().active[1], 0u);
  CHECK_EQ(rp.available(), 2u);
  return sent;
}
} // namespace

TEST_CASE("host HTTPS: a plain connection whose task's frame is refused gets the busy 503 and "
          "is closed, holding nothing") {
  CHECK(refused(false).starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
}
TEST_CASE("host HTTPS: a TLS connection whose task's frame is refused is closed at once, its "
          "slot and budget given back") {
  CHECK(refused(true).empty());
}

TEST_CASE("host HTTPS reasons: transport EOF before the first flight") {
  exercise("eof", failure_mode::eof);
}
TEST_CASE("host HTTPS reasons: a transport failure before the first flight") {
  exercise("io", failure_mode::transport);
}
TEST_CASE("host HTTPS reasons: local deadline cancellation returns false") {
  exercise("deadline", failure_mode::deadline);
}
TEST_CASE("host HTTPS reasons: shutdown cancellation is distinguished") {
  exercise("stopping", failure_mode::stopping);
}
TEST_CASE("host HTTPS reasons: a transport error racing shutdown keeps both facts") {
  exercise("stopping-io", failure_mode::stopping_transport);
}
TEST_CASE("host HTTPS reasons: a known peer alert retains its origin") {
  exercise("peer-alert", failure_mode::peer_alert);
}
TEST_CASE("host HTTPS reasons: a known local alert retains its origin") {
  exercise("local-alert", failure_mode::local_alert);
}
TEST_CASE("host HTTPS reasons: retained reports are bounded") {
  exercise("bound", failure_mode::eof, 10);
}
