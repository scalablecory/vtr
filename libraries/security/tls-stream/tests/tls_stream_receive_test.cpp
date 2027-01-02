// tls::stream under the receive contract (io::receive_stream), over simulated streams that
// deliver whole and in small pieces.
#include "pairs.hpp"
#include <cstdio>
#include <list>
#include <string_view>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/receive_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using vtr::time::microseconds;
namespace cases = io::testing::receive_cases;

namespace {

using plain_stream = tls::stream<rig::either, sim::stream>;
static_assert(io::receive_stream<plain_stream> && io::converted_stream<plain_stream>);

// A small write returns when the transport has taken it, so that it hears of a reset before it:
// what TLS only keeps for the pump can't say so. A large one may stay in TLS, where cases send
// before anybody reads.
struct flushing : plain_stream {
  flushing() = default;
  explicit flushing(plain_stream s) noexcept : plain_stream(std::move(s)) {}
  auto write(lease bytes, io::cancel_token stop = {}, io::write_mode mode = io::write) {
    const bool small = bytes.size() <= 10;
    return plain_stream::write(std::move(bytes), stop, small ? io::write_mode(io::flush) : mode);
  }
  // Counts what is taken until it goes back: the stream doesn't know it any more.
  lease take(std::size_t count) noexcept {
    struct taken {
      lease of;
      std::size_t* sum;
    };
    auto* const one = new taken{plain_stream::take(count), &taken_bytes};
    taken_bytes += count;
    lease given(
        one->of.bytes().data(), one->of.size(),
        [](void* ctx, std::byte*) noexcept {
          auto* const all = static_cast<taken*>(ctx);
          *all->sum -= all->of.size();
          delete all;
        },
        one);
    given.commit(count);
    return given;
  }
  static inline std::size_t taken_bytes = 0;
};

struct lab {
  using stream_type = flushing;
  static constexpr vtr::time::duration settles = vtr::time::milliseconds(5);
  explicit lab(sim::stream_config how = {}, std::uint64_t seed = 1) : world(seed), config(how) {}
  ~lab() { (void)world.run(rig::quiesce_all(pairs)); }
  sim::world world;
  sim::io_backend devices{world};
  fixed_buffer_pool<2048, 512> pool;
  sim::stream_config config;
  rig::credentials keys;
  std::list<rig::pair<sim::stream>> pairs;

  task<std::pair<flushing, flushing>> connect() {
    auto [a, b] = sim::make_stream_pair(devices, config);
    auto& p = pairs.emplace_back(keys, std::move(a), std::move(b));
    const bool connected = co_await p.connects();
    VTR_ASSERT(connected);
    co_return std::pair{flushing(p.cs.handle()), flushing(p.ss.handle())};
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> work) { return world.run(std::move(work)); }
  struct event_awaiter {
    sim::world& world;
    vtr::time::duration after;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) {
      world.after(after, [h] { h.resume(); });
    }
    void await_resume() const noexcept {}
  };
  task<void> pause(vtr::time::duration how_long) { co_await event_awaiter{world, how_long}; }
  // Over a pipe without a bound nothing stops a sender.
  std::size_t most_unread() const noexcept {
    return config.capacity == 0
               ? 0
               : tls::stream_state<rig::either, sim::stream>::most_unread + tls::max_plaintext;
  }
  // The transport's, TLS's blocks, and what was taken from either.
  std::size_t held() const noexcept {
    std::size_t all = devices.received_held() + flushing::taken_bytes;
    for (const auto& p : pairs)
      all += p.cs.received_block() + p.ss.received_block();
    return all;
  }
};

const sim::stream_config shapes[] = {
    {},
    {.latency = microseconds(300), .max_chunk = 700, .partial_write = 0.3},
    {.max_chunk = 3, .capacity = 4096},
    {.max_chunk = 1400, .capacity = 40'000},
};

template <class RunCase>
bool passes(RunCase run_case, const char* name) {
  bool all = true;
  for (const sim::stream_config& shape : shapes) {
    lab lab(shape);
    const io::testing::report said = run_case(lab, name);
    if (!said.ok()) {
      std::printf("%s: %s (line %d), pieces of %u, pipe of %u\n", name, said.expr, said.line,
                  shape.max_chunk, shape.capacity);
      all = false;
    }
  }
  return all;
}

} // namespace

TEST_CASE("tls stream: it keeps every rule of the receive contract, whatever its pieces are") {
  for (const char* name : io::testing::receive_case_names)
    CHECK(passes(io::testing::run_receive_case<lab>, name));
}
