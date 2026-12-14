// Client request throughput: the sequential http::client against http::pipelined_client
// with one and with eight coroutines sharing the connection (decision 0052), over an
// in-memory stream whose every operation completes on the executor's next turn (so a
// send is in flight while other coroutines run, as on a real transport). Each benchmark
// also checks the sends per request it expects; those are counts, not timings.
//
// Not measured here yet (README): contention from other connections on the executor,
// mixed streaming uploads, latency percentiles and executor hops per request.
#include <cstring>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/http/testing/entries.hpp>
#include <vtr/sync/sync.hpp>

using namespace vtr;

namespace {

constexpr std::string_view request = "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n";
constexpr std::string_view response =
    "HTTP/1.1 200 OK\r\nContent-Length: 16\r\n\r\nHello from vtr!\n";

struct mem_state {
  exec::executor* ex = nullptr;
  std::uint64_t owed = 0;  // responses the "server" owes (requests written)
  std::uint64_t sends = 0; // writes made
  std::uint64_t bytes = 0; // bytes written
  struct op* pending_read = nullptr;
};

// One operation: its result is computed when it starts (a read with nothing owed waits
// for a write) and delivered on the executor's next turn.
struct op {
  mem_state* st;
  lease l;
  bool write;
  exec::schedule_node node{};
  io::completion<std::size_t> res{std::size_t{0}, {}};
  op(mem_state* s, lease b, bool w) noexcept : st(s), l(std::move(b)), write(w) {}
  op(const op&) = delete;
  ~op() {
    if (node.queued())
      st->ex->unpost(node);
    if (st->pending_read == this)
      st->pending_read = nullptr;
  }
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept {
    node.handle = h;
    if (write) {
      const std::size_t n = l.size();
      st->sends++;
      st->bytes += n;
      st->owed += n / request.size();
      res = {n, std::move(l)};
      st->ex->post(node);
      if (op* r = st->pending_read) {
        st->pending_read = nullptr;
        r->fill();
        st->ex->post(r->node);
      }
    } else if (st->owed) {
      fill();
      st->ex->post(node);
    } else {
      st->pending_read = this;
    }
  }
  void fill() noexcept {
    std::size_t n = 0;
    while (st->owed && l.tailroom() >= response.size()) {
      std::memcpy(l.append(static_cast<std::uint32_t>(response.size())).data(), response.data(),
                  response.size());
      n += response.size();
      --st->owed;
    }
    res = {n, std::move(l)};
  }
  io::completion<std::size_t> await_resume() noexcept { return std::move(res); }
};

struct mem_stream {
  mem_state* st;
  op read(lease l, io::cancel_token = {}) noexcept { return {st, std::move(l), false}; }
  op write(lease l, io::cancel_token = {}, io::write_option = io::write_option::none) noexcept {
    return {st, std::move(l), true};
  }
  io::result<void> shutdown_write() noexcept { return {}; }
  void close() noexcept {}
};
static_assert(io::byte_stream<mem_stream>);

struct still_clock {
  time::instant now() const noexcept { return time::instant{1'000'000'000}; }
};

using seq_client = http::client<mem_stream, exec::executor>;
using pipe_client = http::pipelined_client<mem_stream, exec::executor, sync::wait_list>;

task<void> seq_worker(seq_client& c, std::uint64_t n, std::uint64_t* done) {
  http::testing::entries<> arena; // each response's head, emptied for the next
  for (std::uint64_t i = 0; i < n; ++i) {
    if (!c.begin("GET", "/", "vtr.local"))
      __builtin_trap();
    const bool finished = co_await c.finish();
    if (!finished)
      __builtin_trap();
    auto h = co_await c.receive(arena);
    if (!h)
      __builtin_trap();
    for (;;) {
      auto p = co_await c.read();
      if (!p)
        __builtin_trap();
      if (p->empty())
        break;
    }
    ++*done;
  }
}

task<void> pipe_worker(pipe_client& c, std::uint64_t n, std::uint64_t* done) {
  http::testing::entries<> arena; // each response's head, emptied for the next
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = co_await c.begin("GET", "/", "vtr.local");
    if (!r)
      __builtin_trap();
    const bool finished = co_await r->finish();
    if (!finished)
      __builtin_trap();
    auto h = co_await r->receive(arena);
    if (!h)
      __builtin_trap();
    for (;;) {
      auto p = co_await r->read();
      if (!p)
        __builtin_trap();
      if (p->empty())
        break;
    }
    ++*done;
  }
}

// Runs `n` requests; returns the sends made.
std::uint64_t run(std::uint64_t n, unsigned workers, bool pipelined) {
  still_clock clk;
  exec::executor ex{time::clock_ref(clk)};
  fixed_buffer_pool<4096, 8> pool;
  mem_state st{&ex};
  mem_stream s{&st};
  std::uint64_t done = 0;
  if (pipelined) {
    http::pipeline_config cfg;
    http::pipeline_stats stats;
    pipe_client c(s, ex, ex, pool, cfg, stats);
    for (unsigned w = 0; w < workers; ++w)
      ex.spawn(pipe_worker(c, n / workers, &done));
    while (done < n / workers * workers)
      if (ex.run_ready(256) == 0)
        __builtin_trap(); // stuck
  } else {
    http::client_config cfg;
    http::client_stats stats;
    seq_client c(s, ex, pool, cfg, stats);
    ex.spawn(seq_worker(c, n, &done));
    while (done < n)
      if (ex.run_ready(256) == 0)
        __builtin_trap();
  }
  while (ex.run_ready(256) > 0) {
  }
  bench::do_not_optimize(st.bytes);
  return st.sends;
}

} // namespace

BENCHMARK("http client: sequential, one request at a time (1 send per request)", n) {
  if (run(n, 1, false) != n)
    __builtin_trap();
}
BENCHMARK("http client: pipelined, one coroutine (1 send per request)", n) {
  if (run(n, 1, true) != n)
    __builtin_trap();
}
BENCHMARK("http client: pipelined, eight coroutines on one connection (batched sends)", n) {
  const std::uint64_t rounded = n < 8 ? 8 : n - n % 8;
  // Writers that queue while a send is in flight leave together: fewer sends than requests.
  if (run(rounded, 8, true) >= rounded)
    __builtin_trap();
}

VTR_BENCH_MAIN
