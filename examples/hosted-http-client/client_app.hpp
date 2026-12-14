// The hosted-http-client composition, generic over the stream and timers: the io_uring
// tool (client.cpp) and its simulated twin on the native stack (sim.cpp) run this code.
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace client_app {

inline constexpr auto accept_any = vtr::http::prepare_request_fields([] {
  return std::array{vtr::http::field{"Accept", "*/*"}, vtr::http::field{"User-Agent", "vtr"}};
});

// One request on `c`; the body goes to `out`. False on any failure.
template <class Client>
vtr::task<bool> fetch(Client& c, std::string_view method, std::string_view path,
                      std::string_view host, std::string_view body, std::string* out, int* status) {
  if (!c.begin(vtr::http::prepared_request{method, path, accept_any}, host))
    co_return false;
  if (!body.empty() && !co_await c.write(body))
    co_return false;
  if (!co_await c.finish())
    co_return false;
  // The response's head and trailers: an arena of its own, given back once it is read.
  vtr::alloc::block_arenas<vtr::alloc::default_pool> arenas(16 * 1024);
  vtr::alloc::owned_arena arena(arenas, arenas.acquire());
  auto head = co_await c.receive(arena);
  if (!head)
    co_return false;
  *status = (*head)->status;
  for (;;) {
    auto piece = co_await c.read();
    if (!piece)
      co_return false;
    if (piece->empty())
      co_return true;
    out->append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
}

// The origin of the self test: answers "hello METHOD PATH BODY-SIZE".
struct greeter {
  void operator()(const vtr::http::request& rq, vtr::http::response& rs) {
    rs.write("hello ");
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.path());
    rs.write(" ");
    rs.write_number(rq.body.size());
  }
};

// The server's state, in a frame that outlives the client's.
struct origin {
  greeter g;
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
};

struct exchange_result {
  bool ok = false; // both requests completed
  int first_status = 0, second_status = 0;
  std::string first, second;
};

// The self test's exchange on one connection: GET /first, then POST /second with `body`.
template <class Stream, class Timers>
vtr::task<void> exchange(Stream& s, Timers& t, vtr::buffer_pool& pool, std::string_view body,
                         exchange_result* out) {
  vtr::http::client_config cfg;
  vtr::http::client_stats stats;
  vtr::http::client<Stream, Timers> c(s, t, pool, cfg, stats);
  out->ok =
      co_await fetch(c, "GET", "/first", "localhost", {}, &out->first, &out->first_status) &&
      co_await fetch(c, "POST", "/second", "localhost", body, &out->second, &out->second_status);
}

} // namespace client_app
