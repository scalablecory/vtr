// Fuzzes http::pipelined_client's receive side over a pipelined response stream: up to
// four requests in flight, the response bytes fed in data-derived segments, then EOF.
// Every request must settle (a response read to its end, or an error), none left
// suspended; responses are taken in request order; the connection buffer and pools come
// back.
//
// Input: byte 0: bits 0-1 the number of requests less one, bits 2-4 which of the first
// three requests are HEAD, bit 5 the first request is abandoned (its response drained by
// the next), bit 6 LF becomes CR LF; byte 1: the segment size (0 means 1); the response
// stream follows. (The flags are ASCII so seeds can be written as plain text: 'B' is
// three GETs with CR LF, 'b' the same with the first abandoned.)
#include <cstdint>
#include <string>
#include <vtr/exec/executor.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/http/testing/entries.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/sync/sync.hpp>

namespace {
using stream_t = vtr::io::legacy_stream<vtr::io::testing::scripted_stream<false, 65536>>;
using client_t =
    vtr::http::pipelined_client<stream_t, vtr::exec::executor, vtr::sync::wait_list, 4>;

struct still_clock {
  vtr::time::instant now() const noexcept { return vtr::time::instant{1}; }
};

struct slot {
  bool done = false;
  vtr::http::testing::entries<> arena; // the response's head and trailers
};

vtr::task<void> one(client_t& c, bool head, bool abandon, slot* out) {
  auto r = co_await c.begin(head ? "HEAD" : "GET", "/", "h");
  if (r) {
    const bool finished = co_await r->finish();
    if (finished && !abandon) {
      auto h = co_await r->receive(out->arena);
      if (h) {
        for (;;) {
          auto p = co_await r->read();
          if (!p || p->empty())
            break;
        }
      }
    }
  }
  out->done = true;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 3 || size > 32768)
    return 0;
  static stream_t* s = new stream_t;
  *s = stream_t{};
  s->auto_writes = true;
  still_clock clk;
  vtr::exec::executor ex{vtr::time::clock_ref(clk)};
  vtr::fixed_buffer_pool<4096, 8> pool;
  vtr::http::pipeline_config cfg;
  cfg.max_drain = 2048;
  vtr::http::pipeline_stats st;
  const unsigned n = (data[0] & 3) + 1;
  const bool crlf = (data[0] & 0x40) != 0;
  std::string bytes;
  for (std::size_t i = 2; i < size; ++i) {
    if (crlf && data[i] == '\n' && (bytes.empty() || bytes.back() != '\r'))
      bytes += '\r';
    bytes += static_cast<char>(data[i]);
  }
  if (bytes.size() > stream_t::capacity)
    return 0;
  const std::size_t seg = data[1] ? data[1] : 1;
  {
    client_t c(*s, ex, ex, pool, cfg, st);
    slot out[4];
    for (unsigned i = 0; i < n; ++i)
      ex.spawn(one(c, i < 3 && ((data[0] >> (2 + i)) & 1) != 0, i == 0 && (data[0] & 0x20) != 0,
                   &out[i]));
    auto settle = [&] {
      for (int k = 0; k < 100000; ++k) {
        bool p = ex.run_ready(64) > 0;
        p |= s->poll();
        if (!p)
          return;
      }
      __builtin_trap(); // a spin
    };
    settle();
    for (std::size_t at = 0; at < bytes.size(); at += seg) {
      s->feed(std::string_view(bytes).substr(at, seg));
      settle();
    }
    s->feed_eof();
    settle();
    for (unsigned i = 0; i < n; ++i)
      if (!out[i].done)
        __builtin_trap(); // left suspended
  }
  if (ex.stats().live_tasks != 0 || pool.available() != pool.count())
    __builtin_trap();
  return 0;
}
