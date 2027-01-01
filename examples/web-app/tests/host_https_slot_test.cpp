// What a TLS connection of a web host leaves in the memory it was served from
// (vtr/web_host/https.hpp, tls_slot): a handler gives up a read of a body, its connection ends,
// and the system may still write for that read. The slot stays until it has ended, and what goes
// back to the heap holds nothing of the connection. Over a stream that keeps an abandoned read's
// lease until the test gives it back, with a TLS client at its other end.
#include "../test_credentials.hpp"

#include "../credentials_check.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/keeping_stream.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/x509/certificate.hpp>

using namespace vtr;
using io::testing::keeping_stream;
using io::testing::keeping_wire;

namespace {

template <class T>
struct ready {
  T value;
  bool await_ready() const noexcept { return true; }
  void await_suspend(std::coroutine_handle<>) const noexcept {}
  T await_resume() { return std::move(value); }
};

struct one_listener {
  using stream_type = io::legacy_stream<keeping_stream>;
  using endpoint_type = io::ipv4_endpoint;
  keeping_wire* on; // null: nobody comes
  auto accept(io::cancel_token) {
    io::outcome<stream_type> came = std::unexpected(io::error::closed);
    if (keeping_wire* const wire = std::exchange(on, nullptr))
      came = stream_type(keeping_stream(*wire));
    return ready<io::outcome<stream_type>>{std::move(came)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return {}; }
};

// Time stands still: nothing here ends by a limit.
struct no_time {
  time::instant now() const noexcept { return {}; }
  auto sleep_until(time::instant, io::cancel_token = {}) { return ready<io::outcome<void>>{{}}; }
  struct deadline {
    deadline(no_time&, io::cancel_source&, time::instant) noexcept {}
  };
};

struct spawner {
  void spawn(task<void> work) { start_detached(std::move(work)); }
};

struct in_2026 {
  std::uint64_t unix_ms() const noexcept { return 1780272000000ull; }
};

// Reads the part of a body that has come and answers it, and with `gives_up` begins a read of the
// rest and gives it up; else it waits for the rest.
struct reads_a_part {
  bool gives_up;
  bool returned = false;
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body& body, Out& out) {
    (void)co_await body.read();
    (void)co_await out.write(std::string_view("a part of an answer"));
    (void)co_await out.flush();
    if (gives_up) {
      auto rest = body.read();
      rest.handle().resume();
    } else {
      (void)co_await body.read();
    }
    returned = true;
  }
};

// The heap that the slots come from: one block is a slot, by its size.
struct slot_heap {
  std::size_t slot; // its size
  std::byte* place = nullptr;
  bool back = false, clean = false;

  static void* take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
    auto& self = *static_cast<slot_heap*>(ctx);
    void* const block = alloc::default_take(nullptr, bytes, align);
    if (bytes == self.slot) {
      self.place = static_cast<std::byte*>(block);
      std::fill_n(self.place, bytes, std::byte{0}); // what isn't zero later is the connection's
    }
    return block;
  }
  static void give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
    auto& self = *static_cast<slot_heap*>(ctx);
    if (block == self.place) {
      self.back = true;
      self.clean = self.used() <= bookkeeping;
    }
    alloc::default_give(nullptr, block, bytes, align);
  }
  // The slot's owner and its heap: two pointers and a flag.
  static constexpr std::size_t bookkeeping = 2 * sizeof(void*) + 1;
  [[nodiscard]] std::span<const std::byte> all() const noexcept { return {place, slot}; }
  // Its bytes that are not zero.
  [[nodiscard]] std::size_t used() const noexcept {
    return slot - static_cast<std::size_t>(std::ranges::count(all(), std::byte{0}));
  }
};

using provider = tls::default_provider;
using authenticator = tls::x509_authenticator<provider::schemes>;

// The client: shakes hands and sends the head of a request with a part of its body.
struct client {
  random::seeded_source entropy{11};
  crypto::hmac_drbg chance =
      *crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  in_2026 clock;
  x509::certificate root =
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)));
  authenticator trust{{&root, 1}};
  tls::client_config<provider, authenticator> config{.random = chance,
                                                     .clock = tls::clock_ref(clock),
                                                     .authenticator = trust,
                                                     .server_name = "vtr.local"};
  std::vector<std::byte> in = std::vector<std::byte>(tls::max_record),
                         out = std::vector<std::byte>(2 * tls::max_record),
                         plain = std::vector<std::byte>(4096),
                         messages = std::vector<std::byte>(16384);
  tls::client<provider> conn{config, messages};
  tls::stream_state<tls::client<provider>, keeping_stream> state;
  fixed_buffer_pool<1024, 1> buffers;

  explicit client(keeping_wire& on)
      : state(conn, keeping_stream(on), {.in = in, .out = out, .plain = plain}) {}

  static constexpr std::string_view says = "POST / HTTP/1.1\r\nHost: vtr.local\r\n"
                                           "Content-Length: 1000\r\n\r\na part of a body";
  task<void> posts() {
    const bool secure = co_await state.handshake();
    REQUIRE(secure);
    lease some = buffers.try_acquire();
    std::ranges::copy(std::as_bytes(std::span(says)), some.append(says.size()).begin());
    auto way = state.handle();
    (void)co_await io::write_all(way, std::move(some), {}, io::flush);
  }
};

// What one end wrote, on its way to the other.
struct direction {
  keeping_wire* from;
  keeping_wire* to;
  std::string bytes;
  std::size_t taken = 0;
  bool pass() {
    if (!to->comes.empty() || from->went.size() == taken)
      return false;
    bytes = from->went.substr(taken);
    taken = from->went.size();
    to->comes = bytes;
    to->poll();
    return true;
  }
};

struct world {
  using server_type = web_host::https_server<one_listener>;
  random::seeded_source entropy{12};
  in_2026 clock;
  keeping_wire server_end, client_end;
  std::array<std::span<const std::byte>, web_app::compiled_chain_length> chain =
      web_app::compiled_chain();
  web::tls_credentials identity{chain, web_app::compiled_key()};
  server_type server{identity, random::entropy_ref(entropy), tls::clock_ref(clock)};
  slot_heap heap{.slot = server_type::slot_bytes};
  alloc::arena_memory memory{.take = slot_heap::take, .give = slot_heap::give, .ctx = &heap};
  fixed_buffer_pool<16384, 2> requests;
  fixed_buffer_pool<4096, 2> answers;
  http::server_stats stats;
  http::server_config config;
  no_time times;
  spawner tasks;
  io::cancel_source stop;
  reads_a_part handler;
  one_listener secure{&server_end}, plain{nullptr};
  client peer{client_end};
  task<void> serving, posting;

  explicit world(bool gives_up)
      : handler{gives_up},
        serving(server.serve(plain, secure, times, tasks, requests, answers, handler, config, stats,
                             stop.token(), default_frames, memory)),
        posting(peer.posts()) {
    serving.handle().resume();
    REQUIRE(heap.place != nullptr);
    posting.handle().resume();
    direction up{&client_end, &server_end, {}}, down{&server_end, &client_end, {}};
    for (int turn = 0; turn < 100 && (up.pass() || down.pass()); ++turn) {
    }
    REQUIRE(posting.handle().done());
    posting.handle().promise().rethrow_failure();
    CHECK_EQ(server.stats().handshakes, 1u);
  }
  ~world() {
    peer.state.close();
    (void)client_end.poll();
  }
};

} // namespace

TEST_CASE("host HTTPS slot: a handler gives up a read of a body, and the slot stays until the "
          "system's read has ended") {
  world at(true);
  CHECK(at.handler.returned);
  REQUIRE(!at.server_end.kept.empty());
  CHECK_EQ(at.server.slots_in_use(), 0u); // the connection has ended
  CHECK(!at.heap.back);
  // Of the connection nothing is left but the records that it had received.
  const std::span<std::byte> room = at.server_end.kept.spare();
  const auto all = at.heap.all();
  REQUIRE(room.data() >= all.data());
  REQUIRE(room.data() + room.size() <= all.data() + all.size());
  const auto received = static_cast<std::size_t>(room.data() - all.data());
  CHECK(at.heap.used() > slot_heap::bookkeeping); // those are still there
  CHECK(std::ranges::count(all.subspan(received + room.size()), std::byte{0}) >=
        std::ptrdiff_t(all.size() - received - room.size() - slot_heap::bookkeeping));
  std::ranges::fill(room, std::byte{0xee}); // on linux-asan: it is memory still
  at.server_end.kept.reset();
  CHECK(at.heap.back);
  CHECK(at.heap.clean);
}

TEST_CASE("host HTTPS slot: it goes back at once, wiped, when no read has it") {
  world at(false);
  REQUIRE(at.server_end.reading);
  CHECK(!at.heap.back);
  CHECK(at.heap.used() > 1000); // the keys and the records
  CHECK_EQ(at.server.slots_in_use(), 1u);
  at.server_end.reset = true; // the client has gone
  REQUIRE(at.server_end.poll());
  CHECK(at.handler.returned);
  CHECK(at.server_end.kept.empty());
  CHECK_EQ(at.server.slots_in_use(), 0u);
  CHECK(at.heap.back);
  CHECK(at.heap.clean);
}
