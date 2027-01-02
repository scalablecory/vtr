// tcp_receive_stream (vtr/rio/receive.hpp) over loopback TCP: the receive contract's cases, and
// what only Registered I/O shows: a receive that Windows doesn't give back, which memory lies
// with it, and a line for memory where the engine has a limit.
#include "fixtures.hpp"

#include <vtr/allocators/pages.hpp>
#include <vtr/io/testing/receive_contract.hpp>
#include <vtr/rio/receive.hpp>
#include <vtr/testing/panics.hpp>

#define NOMINMAX
#include <winsock2.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <random>
#include <vector>

using namespace vtr;
using namespace vtr::rio::testing;
using io::arrival;
using io::ipv4_endpoint;
using io::ipv6_endpoint;
namespace cases = io::testing::receive_cases;

namespace {

// The port's page source, which counts what is out: joined blocks come from it.
struct counted_pages {
  std::size_t out = 0;
  static void* take(void* ctx, std::size_t bytes) noexcept {
    static_cast<counted_pages*>(ctx)->out += bytes;
    return alloc::pages::allocate(bytes);
  }
  static void give(void* ctx, void* memory, std::size_t bytes) noexcept {
    static_cast<counted_pages*>(ctx)->out -= bytes;
    alloc::pages::deallocate(memory, bytes);
  }
};

constexpr std::uint32_t slot_of(std::uint32_t bytes) {
  return (bytes + io::received_pieces::head_size + 63) / 64 * 64;
}

struct options {
  std::uint32_t buffer = 4096;
  rio::receive_options stream{.most_unread = 64 * 1024};
  std::uint32_t buffers = 0, slots = 0; // all that the engine may register; 0: no limit
  int socket_buffers = 32 * 1024;       // Windows': a sender stands soon; 0: as it makes them
};

// The stream with the writes of a byte_stream, which the contract's writers use.
template <class E>
class writes_leases : public rio::basic_tcp_receive_stream<E> {
  using below = rio::basic_tcp_receive_stream<E>;

public:
  class lease_write {
  public:
    lease_write(below& to, lease bytes, io::write_mode mode, io::cancel_token stop)
        : bytes_(std::move(bytes)), write_(to.write(bytes_.bytes(), mode, stop)) {}
    bool await_ready() const noexcept { return write_.await_ready(); }
    void await_suspend(std::coroutine_handle<> who) noexcept { write_.await_suspend(who); }
    io::completion<std::size_t> await_resume() {
      const auto done = write_.await_resume();
      const std::size_t size = bytes_.size();
      if (!done)
        return {std::unexpected(done.error()), std::move(bytes_)};
      return {size, std::move(bytes_)};
    }

  private:
    lease bytes_;
    below::write_awaiter write_;
  };
  writes_leases() = default;
  explicit writes_leases(below from) : below(std::move(from)) {}
  lease_write write(lease bytes, io::cancel_token stop = {}, io::write_mode mode = io::write) {
    return {*this, std::move(bytes), mode, stop};
  }
  void shutdown_write() { VTR_ASSERT(::shutdown(this->socket(), SD_SEND) == 0); }
};

// The contract's fixture: both ends receive and write through one engine.
template <class E>
struct fixture {
  using receiving = rio::basic_tcp_receive_stream<E>;
  using stream_type = io::read_by_lease<writes_leases<E>>;
  static constexpr time::duration settles = time::milliseconds(20);
  static constexpr bool drops_at_a_reset = true;

  struct sleeper {
    time::instant until;
    std::coroutine_handle<> who;
  };

  options set;
  counted_pages pages;
  iocp::port events{{&pages, &counted_pages::take, &counted_pages::give}};
  rio::engine on;
  fixed_buffer_pool<2048, 64> sends;
  std::vector<sleeper> sleepers;
  std::size_t pages_before = 0; // the port's own

  static rio::engine_options limits(const options& with) {
    rio::engine_options made = roomy(with.buffer);
    if (with.slots != 0)
      made.locked_bytes = rio::engine::unread_bytes + std::size_t{with.buffers} * with.buffer +
                          std::size_t{with.slots} * slot_of(with.stream.slot_bytes);
    return made;
  }
  explicit fixture(options with = {}) : set(with), on(events, limits(with)) {}

  template <class Done>
  bool pump(Done done, time::duration limit = time::seconds(8)) {
    const iocp::monotonic_clock clock;
    const auto end = clock.now() + limit;
    while (!done()) {
      const auto now = clock.now();
      if (now > end)
        return false;
      auto next = now + time::milliseconds(10);
      for (std::size_t i = 0; i < sleepers.size();) {
        const sleeper one = sleepers[i];
        if (one.until > now) {
          next = std::min(next, one.until);
          ++i;
          continue;
        }
        sleepers.erase(sleepers.begin() + static_cast<std::ptrdiff_t>(i));
        one.who.resume();
        next = now;
      }
      if (next == now)
        events.poll();
      else
        events.wait(next);
    }
    return true;
  }
  void passes(time::duration how_long) {
    const auto until = iocp::monotonic_clock{}.now() + how_long;
    (void)pump([&] { return iocp::monotonic_clock{}.now() >= until; });
  }
  bool run(task<void> body) {
    struct hook : detached_hook {
      bool done = false;
    } ended;
    ended.on_done = [](detached_hook* h) noexcept { static_cast<hook*>(h)->done = true; };
    start_detached(std::move(body), &ended);
    return pump([&] { return ended.done; });
  }
  struct pause_awaiter {
    fixture& in;
    time::instant until;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> who) { in.sleepers.push_back({until, who}); }
    void await_resume() const noexcept {}
  };
  task<void> pause(time::duration how_long) {
    co_await pause_awaiter{*this, iocp::monotonic_clock{}.now() + how_long};
  }

  void prepare(iocp::native_socket socket) const {
    const int now = 1;
    const auto* const yes = reinterpret_cast<const char*>(&now);
    VTR_ASSERT(::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, yes, sizeof now) == 0);
    const auto* const size = reinterpret_cast<const char*>(&set.socket_buffers);
    for (const int which : {SO_SNDBUF, SO_RCVBUF})
      VTR_ASSERT(set.socket_buffers == 0 ||
                 ::setsockopt(socket, SOL_SOCKET, which, size, sizeof set.socket_buffers) == 0);
  }
  io::outcome<stream_type> adopt(iocp::basic_tcp_stream<E>& from) {
    auto made = receiving::adopt(on, std::move(from), set.stream);
    if (!made)
      return std::unexpected(made.error());
    return stream_type(writes_leases<E>(std::move(*made)));
  }
  task<std::pair<stream_type, stream_type>> connect() {
    auto [a, b] = co_await connected_sockets<E>(events);
    prepare(a.socket());
    prepare(b.socket());
    auto client = adopt(a), server = adopt(b);
    VTR_ASSERT(client.has_value() && server.has_value());
    pages_before = pages.out;
    co_return std::pair{std::move(*client), std::move(*server)};
  }

  lease buffer() { return sends.try_acquire(); }
  std::size_t most_unread() const noexcept { return set.stream.most_unread; }
  std::size_t slots_leased() {
    return on.slots(slot_of(set.stream.slot_bytes), true).stats().live_bytes /
           slot_of(set.stream.slot_bytes);
  }
  // Without what lies with Windows for a wait: a slot, or a buffer after a flow.
  std::size_t held() {
    const std::size_t windows = on.outstanding(), slots = slots_leased(), buffers = leased(on);
    const std::size_t of_slots = std::min(slots, windows);
    return (slots - of_slots) * slot_of(set.stream.slot_bytes) +
           (buffers - std::min(buffers, windows - of_slots)) * set.buffer +
           (pages.out - pages_before);
  }
  std::size_t buffers_free() const noexcept { return sends.available(); }
};

using world = fixture<ipv4_endpoint>;
using stream = world::stream_type;

// Every case over a fixture of its own; it leaves no request.
template <class Fixture = world>
bool passes_all(options with) {
  bool all = true;
  for (const char* const name : io::testing::receive_case_names) {
    std::printf("%s\n", name); // a case that stalls ends in a panic of its fixture
    std::fflush(stdout);
    Fixture in(with);
    const io::testing::report said = io::testing::run_receive_case(in, name);
    print(said);
    all &= said.ok();
  }
  return all;
}

// A receiving end, whose peer is a plain socket that the test writes to itself.
struct one_end {
  iocp::tcp_stream peer;
  stream ours;
  std::uint32_t sent = 0;
};
task<void> connects(world& in, one_end& out, iocp::tcp_stream& plain) {
  auto [a, b] = co_await connected_sockets<ipv4_endpoint>(in.events, false, true);
  in.prepare(a.socket());
  in.prepare(b.socket());
  out.peer = std::move(a);
  plain = std::move(b);
}
std::optional<one_end> connected(world& in) {
  std::optional<one_end> out(std::in_place);
  iocp::tcp_stream plain;
  VTR_ASSERT(in.run(connects(in, *out, plain)));
  auto made = in.adopt(plain);
  if (!made)
    return {};
  out->ours = std::move(*made);
  in.pages_before = in.pages.out;
  return out;
}
// The next `count` bytes of the pattern.
void sends(one_end& to, std::size_t count) {
  std::vector<char> bytes;
  for (std::size_t i = 0; i < count; ++i)
    bytes.push_back(static_cast<char>(cases::sent_byte(to.sent++)));
  VTR_ASSERT(::send(to.peer.socket(), bytes.data(), static_cast<int>(count), 0) ==
             static_cast<int>(count));
}

// How a wait ended, seen from outside.
struct outcome {
  bool over = false;
  arrival said = arrival::data;
  io::error failed{};
};
task<void> waits(stream& on, std::size_t beyond, io::cancel_token stop, outcome& out) {
  out = {};
  try {
    out.said = co_await on.wait(beyond, stop);
  } catch (const state_conflict& failure) {
    out.failed = failure.is(io::error::closed) ? io::error::closed : io::error::io_failure;
  } catch (const connection_failure& failure) {
    out.failed = static_cast<io::error>(failure.code());
  }
  out.over = true;
}
// Begins it, and runs nothing.
void begin(stream& on, outcome& out, std::size_t beyond = 0, io::cancel_token stop = {}) {
  start_detached(waits(on, beyond, stop, out));
}
bool is_over(world& in, const outcome& got, time::duration limit = time::milliseconds(400)) {
  return in.pump([&] { return got.over; }, limit);
}
bool shows(const stream& on, std::size_t count, std::size_t from = 0) {
  return on.data().size() == count && cases::is_sent(on.data(), from);
}

// Memory for three slots and no buffer, all of it in leases.
constexpr options three_slots{.buffers = 0, .slots = 3};
struct none_left {
  world in{three_slots};
  std::vector<std::optional<one_end>> ends; // three that had something, and hold nothing now
  std::vector<lease> held;
  none_left() {
    for (int i = 0; i < 3; ++i) {
      ends.push_back(connected(in));
      VTR_ASSERT(ends.back().has_value());
    }
    for (auto& end : ends) {
      sends(*end, 100);
      outcome got;
      begin(end->ours, got);
      VTR_ASSERT(is_over(in, got));
      held.push_back(end->ours.take(100));
    }
  }
};

} // namespace

TEST_CASE("rio receive: the contract's cases hold over IPv4") { CHECK(passes_all({})); }
TEST_CASE("rio receive: the contract's cases hold over IPv6") {
  CHECK(passes_all<fixture<ipv6_endpoint>>({}));
}
TEST_CASE("rio receive: the contract's cases hold with slots and buffers of few bytes") {
  CHECK(passes_all({.buffer = 256, .stream = {.slot_bytes = 16, .most_unread = 64 * 1024}}));
}
TEST_CASE("rio receive: the contract's cases hold with four slots and four buffers") {
  CHECK(passes_all({.buffer = 1024, .buffers = 4, .slots = 4}));
}

TEST_CASE("rio receive: a small request lies in the slot where it came, by one receive") {
  world in;
  auto end = connected(in);
  CHECK_EQ(in.slots_leased(), 0u); // nobody waits yet
  const auto before = in.on.stats();
  for (int i = 0; i < 3; ++i) {
    outcome got;
    begin(end->ours, got);
    in.passes(time::milliseconds(10));
    CHECK_EQ(in.slots_leased(), 1u); // with Windows
    sends(*end, 256);
    CHECK(is_over(in, got));
    CHECK(shows(end->ours, 256, static_cast<std::size_t>(i) * 256));
    CHECK_EQ(in.slots_leased(), 1u);
    end->ours.consume(256);
    CHECK_EQ(in.slots_leased(), 0u);
  }
  CHECK_EQ(in.on.stats().completions - before.completions, 3u);
  CHECK_EQ(leased(in.on), 0u);
}

TEST_CASE("rio receive: a flow comes in buffers, and after the answer a slot lies there again") {
  world in({.socket_buffers = 0});
  auto end = connected(in);
  sends(*end, 20'000);
  in.passes(time::milliseconds(20));
  std::size_t at = 0;
  for (int receives = 0; at < 20'000; ++receives) {
    REQUIRE(receives < 7); // 272 bytes, and then 4048 each time
    outcome got;
    begin(end->ours, got);
    CHECK(is_over(in, got));
    CHECK_EQ(leased(in.on), receives == 0 ? 0u : 1u);
    const std::size_t here = end->ours.data().size();
    CHECK(shows(end->ours, here, at));
    at += here;
    end->ours.consume(here);
  }
  lease answer = in.buffer();
  (void)answer.append(10);
  CHECK(in.run([](stream& on, lease bytes) -> task<void> {
    (void)co_await on.write(std::move(bytes));
  }(end->ours, std::move(answer))));
  outcome got;
  begin(end->ours, got);
  in.passes(time::milliseconds(10));
  CHECK_EQ(leased(in.on), 0u);
  CHECK_EQ(in.slots_leased(), 1u);
  sends(*end, 1);
  CHECK(is_over(in, got));
}

TEST_CASE("rio receive: who fills a slot is given a buffer while the limit is far") {
  for (const std::uint32_t most : {0u, 1000u}) {
    world in({.buffers = most, .slots = most, .socket_buffers = 0});
    auto end = connected(in);
    CHECK(!in.on.nears_limit());
    sends(*end, 272);
    in.passes(time::milliseconds(10));
    outcome got;
    begin(end->ours, got, 30'000);
    in.passes(time::milliseconds(30));
    CHECK_EQ(in.slots_leased(), 1u); // where the 272 lie
    CHECK_EQ(leased(in.on), 1u);
    sends(*end, 30'001 - 272);
    CHECK(is_over(in, got));
    CHECK(shows(end->ours, 30'001));
  }
}

TEST_CASE("rio receive: a silent connection holds one slot near the limit, whatever it has sent") {
  for (const std::size_t sent : {5, 271, 272, 273, 544, 272 + 4048, 272 + 2 * 4048, 20'000}) {
    world in({.buffers = 8, .slots = 4, .socket_buffers = 0});
    (void)in.on.buffers().try_acquire(); // registers some
    REQUIRE(in.on.nears_limit());
    auto end = connected(in);
    sends(*end, sent);
    in.passes(time::milliseconds(10));
    outcome got;
    begin(end->ours, got, 30'000);
    in.passes(time::milliseconds(30));
    std::printf("%zu bytes: %zu slots, %zu buffers\n", sent, in.slots_leased(), leased(in.on));
    CHECK_EQ(in.slots_leased(), 1u);
    CHECK_EQ(leased(in.on), 0u);
    CHECK(shows(end->ours, sent));
    sends(*end, 30'001 - sent);
    CHECK(is_over(in, got));
    CHECK(shows(end->ours, 30'001));
  }
}

TEST_CASE("rio receive: where the program keeps every slot, a wait takes a free buffer") {
  world in({.buffers = 4, .slots = 4});
  (void)in.on.buffers().try_acquire(); // registers some
  auto end = connected(in);
  REQUIRE(end.has_value());
  std::vector<lease> kept;
  for (;;) {
    lease slot = in.on.slots(slot_of(in.set.stream.slot_bytes), true).try_acquire();
    if (slot.empty())
      break;
    kept.push_back(std::move(slot));
    REQUIRE(kept.size() < 1000);
  }
  outcome got;
  begin(end->ours, got);
  in.passes(time::milliseconds(10));
  CHECK(!in.on.has_line());
  CHECK_EQ(leased(in.on), 1u);
  sends(*end, 10);
  CHECK(is_over(in, got));
  CHECK(shows(end->ours, 10));
}

TEST_CASE("rio receive: each connection that is taken can wait, and one more is refused") {
  world in({.slots = 5});
  std::vector<std::optional<one_end>> ends;
  for (int i = 0; i < 5; ++i) {
    ends.push_back(connected(in));
    REQUIRE(ends.back().has_value());
  }
  CHECK_EQ(in.slots_leased(), 0u); // nobody waits, and the slots are promised
  CHECK(!connected(in).has_value());
  outcome got[5];
  for (std::size_t i = 0; i < 5; ++i) {
    begin(ends[i]->ours, got[i], 300); // no buffer is there: after a filled slot neither
    sends(*ends[i], 272);
  }
  in.passes(time::milliseconds(20));
  CHECK(!in.on.has_line());
  CHECK_EQ(in.slots_leased(), 5u);
  for (std::size_t i = 0; i < 5; ++i) {
    sends(*ends[i], 29);
    CHECK(is_over(in, got[i]));
    CHECK(shows(ends[i]->ours, 301));
  }
  ends.pop_back();
  CHECK(in.pump([&] { return in.on.connections() == 4; }));
  CHECK(connected(in).has_value());
}

TEST_CASE("rio receive: a part is joined by what comes behind it, in a block of pages") {
  world in;
  auto end = connected(in);
  outcome got;
  begin(end->ours, got, 999);
  for (int i = 0; i < 2; ++i) {
    sends(*end, 100);
    in.passes(time::milliseconds(10));
    CHECK_EQ(in.slots_leased(), 1u); // with Windows
    CHECK_EQ(in.pages.out - in.pages_before, 4096u);
  }
  sends(*end, 800);
  CHECK(is_over(in, got));
  CHECK(shows(end->ours, 1000));
  end->ours.consume(1000);
  CHECK_EQ(in.slots_leased(), 0u);
}

TEST_CASE("rio receive: a reader who always leaves a rest receives an upload in large pieces") {
  constexpr std::size_t total = 4'000'000;
  world in({.buffer = 16384, .stream = {.most_unread = 1024 * 1024}, .socket_buffers = 0});
  auto end = connected(in);
  u_long no_wait = 1;
  VTR_ASSERT(::ioctlsocket(end->peer.socket(), FIONBIO, &no_wait) == 0);
  std::vector<std::byte> all(total);
  for (std::size_t at = 0; at < total; ++at)
    all[at] = cases::sent_byte(at);
  const auto before = in.on.stats().completions;
  std::size_t sent = 0, at = 0;
  std::size_t most_pages = 0;
  bool right = true;
  while (right && at + 10 < total) {
    while (sent < total) {
      const int n = ::send(end->peer.socket(), reinterpret_cast<const char*>(all.data() + sent),
                           static_cast<int>(std::min<std::size_t>(total - sent, 65536)), 0);
      if (n <= 0)
        break;
      sent += static_cast<std::size_t>(n);
    }
    outcome got;
    begin(end->ours, got, end->ours.data().size());
    right = is_over(in, got, time::seconds(5)) && cases::is_sent(end->ours.data(), at);
    most_pages = std::max(most_pages, in.pages.out - in.pages_before);
    const std::size_t used = end->ours.data().size() - 10;
    end->ours.consume(used);
    at += used;
  }
  CHECK(right);
  const auto receives = in.on.stats().completions - before;
  std::printf("4 MB: %llu receives, %zu bytes of pages\n",
              static_cast<unsigned long long>(receives), most_pages);
  CHECK(receives < 400);
  CHECK(most_pages <= 4096); // for the rest alone: it is moved in front of what comes
}

TEST_CASE("rio receive: what Windows brings while nobody waits moves nothing that lies here") {
  world in;
  auto end = connected(in);
  outcome got;
  sends(*end, 272); // a slot, filled
  begin(end->ours, got);
  CHECK(is_over(in, got));
  const auto looked_at = end->ours.data();
  CHECK_EQ(looked_at.size(), 272u);
  {
    auto gone = end->ours.wait(272);
    CHECK(!gone.await_ready());
    gone.await_suspend(std::noop_coroutine());
  }
  const auto again = end->ours.data();
  sends(*end, 250);
  in.passes(time::milliseconds(20));
  CHECK(end->ours.data().data() == again.data() && shows(end->ours, 272));
  begin(end->ours, got, 272);
  CHECK(got.over); // it is here, and lies behind the rest now
  CHECK(shows(end->ours, 522));
}

TEST_CASE("rio receive: every end finds a wait that Windows has a slot of") {
  for (const int how : {0, 1, 2, 3}) {
    world in;
    auto end = connected(in);
    outcome got;
    io::cancel_source stop;
    begin(end->ours, got, 0, stop.token());
    if (how == 0)
      stop.request_cancel();
    else if (how == 1)
      end->ours.close();
    else if (how == 2)
      end->ours.abort();
    else
      end->ours = stream();
    CHECK(!got.over); // from the port, not from inside the call
    CHECK(is_over(in, got));
    CHECK(how == 0 ? got.said == arrival::canceled : got.failed == io::error::closed);
    if (how == 0) { // the slot is there still, and what comes is the next wait's
      CHECK_EQ(in.on.outstanding(), 1u);
      sends(*end, 100);
      in.passes(time::milliseconds(20));
      begin(end->ours, got);
      CHECK(got.over && shows(end->ours, 100));
    }
    end.reset();
    CHECK(in.pump([&] { return in.on.outstanding() == 0 && in.on.connections() == 0; }));
    CHECK_EQ(in.slots_leased(), 0u);
  }
}

TEST_CASE("rio receive: closed when Windows has written and nobody has heard") {
  world in;
  auto end = connected(in);
  outcome got;
  begin(end->ours, got);
  sends(*end, 100);
  const auto until = iocp::monotonic_clock{}.now() + time::milliseconds(20);
  while (iocp::monotonic_clock{}.now() < until) {
  }
  end->ours.close();
  CHECK(is_over(in, got));
  CHECK(got.failed == io::error::closed && end->ours.data().empty());
  CHECK_EQ(in.slots_leased(), 0u);
}

TEST_CASE("rio receive: with bytes unread a close waits for nothing, else for the peer's end") {
  for (const bool unread : {false, true}) {
    world in;
    auto end = connected(in);
    sends(*end, 100);
    outcome got;
    begin(end->ours, got);
    CHECK(is_over(in, got));
    if (!unread)
      end->ours.consume(100);
    end->ours.close();
    in.passes(time::milliseconds(20));
    CHECK_EQ(in.on.closing(), unread ? 0u : 1u);
    CHECK_EQ(in.slots_leased(), 0u);
    char none = 0;
    CHECK(::recv(end->peer.socket(), &none, 1, 0) <= 0);
    end->peer.close();
    CHECK(in.pump([&] { return in.on.closing() == 0; }, time::seconds(1)));
    CHECK_EQ(in.on.stats().closed_clean, unread ? 0u : 1u);
  }
}

TEST_CASE("rio receive: who finds no memory waits without a spin, and has the first that comes") {
  none_left none;
  world& in = none.in;
  stream& ours = none.ends[0]->ours;
  outcome got;
  begin(ours, got);
  sends(*none.ends[0], 50);
  in.passes(time::milliseconds(20));
  CHECK(in.on.has_line());
  const auto before = in.events.stats().dequeues;
  in.events.wait(iocp::monotonic_clock{}.now() + time::milliseconds(200)); // one sleep, no turn
  CHECK(in.events.stats().dequeues - before <= 2);
  CHECK(!got.over);
  none.held.pop_back();
  CHECK(is_over(in, got));
  CHECK(shows(ours, 50, 100) && !in.on.has_line());
}

TEST_CASE("rio receive: the line keeps its order, and who comes later stands behind") {
  none_left none;
  world& in = none.in;
  outcome got[3];
  for (const std::size_t i : {2, 0, 1}) {
    sends(*none.ends[i], 50);
    begin(none.ends[i]->ours, got[i]);
    if (i != 0) // the third comes in the moment in which memory is back
      in.passes(time::milliseconds(20));
    if (i == 0)
      none.held.pop_back();
  }
  for (const std::size_t i : {2, 0, 1}) {
    CHECK(in.pump([&] { return got[0].over || got[1].over || got[2].over; },
                  time::milliseconds(400)));
    in.passes(time::milliseconds(20));
    CHECK_EQ(got[0].over + got[1].over + got[2].over, 1);
    CHECK(got[i].over);
    got[i].over = false;
    none.ends[i]->ours.consume(50); // the next one's
  }
}

TEST_CASE("rio receive: two in the line have memory that came back at once without a sleep") {
  none_left none;
  world& in = none.in;
  outcome got[2];
  for (std::size_t i = 0; i < 2; ++i) {
    begin(none.ends[i]->ours, got[i]);
    in.passes(time::milliseconds(5));
  }
  none.held.clear();
  const auto until = iocp::monotonic_clock{}.now() + time::seconds(1);
  in.events.wait(until); // nobody sends: only the line can keep it awake
  CHECK(iocp::monotonic_clock{}.now() < until);
  in.passes(time::milliseconds(5));
  CHECK(!in.on.has_line());
  CHECK_EQ(in.on.outstanding(), 2u);
}

TEST_CASE("rio receive: who leaves the line takes no memory from the others in it") {
  for (const int how : {0, 1, 2}) {
    none_left none;
    world& in = none.in;
    sends(*none.ends[1], 50);
    outcome first, second;
    io::cancel_source stop;
    std::unique_ptr<io::receive_wait> gone;
    if (how == 2) {
      gone.reset(new io::receive_wait(none.ends[0]->ours.wait()));
      CHECK(!gone->await_ready());
      gone->await_suspend(std::noop_coroutine());
    } else {
      begin(none.ends[0]->ours, first, 0, stop.token());
    }
    begin(none.ends[1]->ours, second);
    in.passes(time::milliseconds(20));
    none.held.pop_back();
    if (how == 0)
      stop.request_cancel();
    else if (how == 1)
      none.ends[0]->ours.close();
    else
      gone.reset();
    CHECK(is_over(in, second));
    CHECK(second.said == arrival::data);
    if (how != 2) {
      CHECK(is_over(in, first));
      CHECK(how == 1 ? first.failed == io::error::closed : first.said == arrival::canceled);
    }
    CHECK(!in.on.has_line());
  }
}

TEST_CASE("rio receive: who each hold a part and want more don't wait for each other") {
  world in(three_slots);
  std::vector<std::optional<one_end>> ends;
  outcome got[3];
  for (outcome& one : got) {
    ends.push_back(connected(in));
    REQUIRE(ends.back().has_value());
    begin(ends.back()->ours, one, 1999);
  }
  for (int i = 0; i < 20; ++i) {
    for (auto& end : ends)
      sends(*end, 100);
    in.passes(time::milliseconds(3));
  }
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(is_over(in, got[i], time::seconds(2)));
    CHECK(shows(ends[i]->ours, 2000));
  }
}

TEST_CASE("rio receive: who comes behind the line with a part gives the slot it lies in to it") {
  none_left none;
  world& in = none.in;
  stream &first = none.ends[0]->ours, &second = none.ends[1]->ours;
  outcome one, two;
  none.held.pop_back();
  sends(*none.ends[1], 50);
  begin(second, two);
  REQUIRE(is_over(in, two)); // the last slot holds its part
  begin(first, one);
  in.passes(time::milliseconds(5));
  CHECK(in.on.has_line());
  begin(second, two, 50);
  sends(*none.ends[0], 50);
  CHECK(is_over(in, one));
  CHECK(!two.over);
  first.consume(50);
  sends(*none.ends[1], 50);
  CHECK(is_over(in, two));
  CHECK(shows(second, 100, 100));
}

TEST_CASE("rio receive: what cannot receive is refused, and keeps its socket") {
  world in;
  std::optional<std::pair<iocp::tcp_stream, iocp::tcp_stream>> plain;
  CHECK(in.run([](world& f, auto& out) -> task<void> {
    out.emplace(co_await connected_sockets<ipv4_endpoint>(f.events));
  }(in, plain)));
  const auto refuses = [&](rio::receive_options with) {
    try {
      (void)rio::tcp_receive_stream::adopt(in.on, std::move(plain->first), with);
    } catch (const invalid_argument&) {
      return plain->first.socket() != iocp::no_socket;
    }
    return false;
  };
  CHECK(refuses({.slot_bytes = 0}));
  CHECK(refuses({.slot_bytes = 4096 - 48}));
  CHECK(refuses({.slot_bytes = 0xffff'ffff}));
  CHECK(refuses({.most_unread = 0}));
  CHECK(refuses({.most_unread = io::received_pieces::largest + 1}));
  CHECK(refuses({.sends = 0}));
  CHECK_EQ(in.slots_leased(), 0u);
}

TEST_CASE("rio receive: a second wait beside the first panics") {
  CHECK(vtr::testing::panics_saying("a wait began while another is out", [] {
    world in;
    auto end = connected(in);
    outcome one, two;
    begin(end->ours, one);
    begin(end->ours, two);
  }));
}

namespace {

// A reader that does at random what the contract permits, and checks each byte.
task<void> reads_at_random(world& in, stream& from, std::size_t total, std::uint64_t seed,
                           bool& right) {
  std::mt19937_64 dice(seed);
  std::vector<std::pair<lease, std::size_t>> taken;
  std::size_t at = 0;
  while (at < total && right) {
    const std::size_t here = from.data().size();
    const std::size_t beyond =
        std::min<std::size_t>(total - at - 1, dice() % 3 == 0 ? here + dice() % 6000 : here);
    io::cancel_source stop;
    outcome got;
    begin(from, got, beyond, stop.token());
    if (dice() % 3 == 0) {
      co_await in.pause(time::microseconds(static_cast<std::int64_t>(dice() % 300)));
      stop.request_cancel();
    }
    while (!got.over)
      co_await in.pause(time::microseconds(50));
    right = got.said == arrival::data ? from.data().size() > beyond
                                      : got.said == arrival::canceled && stop.token().requested();
    const auto looked_at = from.data();
    if (dice() % 4 == 0)
      co_await in.pause(time::microseconds(200)); // what comes meanwhile moves nothing
    right = right && looked_at.data() == from.data().data() && cases::is_sent(looked_at, at);
    const std::size_t n = from.data().empty() ? 0 : dice() % (from.data().size() + 1);
    if (n != 0 && dice() % 4 == 0)
      taken.emplace_back(from.take(n), at);
    else
      from.consume(n);
    at += n;
    if (taken.size() > 1 || dice() % 2 == 0) {
      for (const auto& [bytes, place] : taken)
        right = right && cases::is_sent(bytes.bytes(), place);
      taken.clear();
    }
  }
}
task<void> sends_slowly(world& in, one_end& to, std::size_t total, std::uint64_t seed) {
  std::mt19937_64 dice(seed);
  while (to.sent < total) {
    sends(to, std::min<std::size_t>(total - to.sent, 1 + dice() % (dice() % 2 == 0 ? 100 : 5000)));
    co_await in.pause(time::microseconds(static_cast<std::int64_t>(dice() % 400)));
  }
}

} // namespace

TEST_CASE("rio receive: readers at random share little memory, and each has all of its bytes") {
  for (std::uint64_t seed = 1; seed <= 12; ++seed) {
    // Each of three readers keeps one piece at most in a lease while it waits.
    world in({.buffer = 1024, .buffers = seed % 2 == 0 ? 2u : 8u, .slots = 4, .socket_buffers = 0});
    std::vector<std::optional<one_end>> ends;
    bool right[3] = {true, true, true};
    for (int i = 0; i < 3; ++i) {
      ends.push_back(connected(in));
      REQUIRE(ends.back().has_value());
    }
    const auto one = [&](std::size_t i) -> task<void> {
      return [](world& f, one_end& end, std::uint64_t dice, bool& ok) -> task<void> {
        co_await when_all(sends_slowly(f, end, 60'000, dice),
                          reads_at_random(f, end.ours, 60'000, dice, ok));
      }(in, *ends[i], seed * 10 + i, right[i]);
    };
    const bool ended = in.run([](auto a, auto b, auto c) -> task<void> {
      co_await when_all(std::move(a), std::move(b), std::move(c));
    }(one(0), one(1), one(2)));
    if (!ended || !right[0] || !right[1] || !right[2])
      std::printf("seed %llu: ended %d\n", static_cast<unsigned long long>(seed), ended);
    REQUIRE(ended && right[0] && right[1] && right[2]);
  }
}
