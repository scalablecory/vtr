// A pipelined HTTP/1.1 client on io_uring kernel sockets (decision 0052): WORKERS coroutines
// share one connection to 127.0.0.1:PORT and make COUNT requests between them, GET /<i>
// (HEAD for every fifth), the next one starting while earlier responses are outstanding.
// Prints one line per request, "<i> <method> <status> <body>", in completion order, then
// the client's counters on stderr. Exits 0 when every request got a response.
//
//   http_pipeline_client PORT COUNT WORKERS
//
// The interop test (tests/pipeline_interop_test.py) runs it against Python's http.server
// and the vtr server and checks each line against what the server should have sent.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/allocators/arena.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/uring/legacy.hpp>

using namespace vtr;
using client_t = http::pipelined_client<uring::legacy::tcp_stream, exec::executor, sync::wait_list>;

namespace {
fixed_buffer_pool<16384, 8> pool;
// Each response's head and trailers go into an arena of its own, lent from here and given
// back when the response has been printed.
alloc::block_arenas<alloc::default_pool> arenas(16 * 1024);

task<void> worker(client_t& c, unsigned* next, unsigned count, unsigned* failures) {
  while (*next < count) {
    const unsigned i = (*next)++;
    const bool head = i % 5 == 4;
    const std::string target = "/" + std::to_string(i);
    auto r = co_await c.begin(head ? "HEAD" : "GET", target, "127.0.0.1");
    if (!r) {
      std::printf("%u error begin %s\n", i, io::to_string(r.error()).data());
      ++*failures;
      continue;
    }
    const bool finished = co_await r->finish();
    if (!finished) {
      std::printf("%u error finish\n", i);
      ++*failures;
      continue;
    }
    alloc::owned_arena arena(arenas, arenas.acquire());
    auto h = co_await r->receive(arena);
    if (!h) {
      std::printf("%u error receive %s\n", i, io::to_string(h.error()).data());
      ++*failures;
      continue;
    }
    std::string body;
    bool ok = true;
    for (;;) {
      auto p = co_await r->read();
      if (!p) {
        ok = false;
        break;
      }
      if (p->empty())
        break;
      body.append(reinterpret_cast<const char*>(p->data()), p->size());
    }
    if (!ok) {
      std::printf("%u error body\n", i);
      ++*failures;
      continue;
    }
    // One line each: a newline in the body is shown as '|'.
    for (char& ch : body)
      if (ch == '\n')
        ch = '|';
    std::printf("%u %s %u %s\n", i, head ? "HEAD" : "GET", static_cast<unsigned>((*h)->status),
                body.c_str());
  }
}

task<void> run_all(uring::ring& ring, exec::executor& ex, std::uint16_t port, unsigned count,
                   unsigned workers, int* result) {
  auto s =
      co_await uring::legacy::connect(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!s) {
    std::fprintf(stderr, "connect: %s\n", io::to_string(s.error()).data());
    *result = 2;
    co_return;
  }
  http::pipeline_config cfg;
  http::pipeline_stats stats;
  unsigned next = 0, failures = 0;
  {
    client_t c(*s, ex, ex, pool, cfg, stats);
    exec::task_scope scope(ex);
    for (unsigned w = 0; w < workers; ++w)
      scope.spawn(worker(c, &next, count, &failures));
    co_await scope.join();
  }
  s->close();
  std::fprintf(stderr, "requests %llu responses %llu sends %llu handoffs %llu retired %llu\n",
               static_cast<unsigned long long>(stats.requests),
               static_cast<unsigned long long>(stats.responses),
               static_cast<unsigned long long>(stats.sends),
               static_cast<unsigned long long>(stats.handoffs),
               static_cast<unsigned long long>(stats.retired));
  *result = failures == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    std::fprintf(stderr, "usage: %s PORT COUNT WORKERS\n", argv[0]);
    return 2;
  }
  uring::sized_ring<> ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  int result = 2;
  exec::run(ex,
            run_all(ring, ex, static_cast<std::uint16_t>(std::atoi(argv[1])),
                    static_cast<unsigned>(std::atoi(argv[2])),
                    static_cast<unsigned>(std::atoi(argv[3])), &result),
            ring);
  return result;
}
