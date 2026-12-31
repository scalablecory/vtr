// Compile-fail tests (http2_rooms_refused_*): how a handler says that it takes rooms
// (vtr/http/room.hpp). Case 0 has the forms that compile, and which of them has rooms; each other
// case must not compile, with the message that says what to write.
#include <vtr/exec/executor.hpp>
#include <vtr/http/server.hpp>
#include <vtr/http2/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/scripted_stream.hpp>

namespace http = vtr::http;
using vtr::task;
using stream = vtr::io::legacy_stream<vtr::io::testing::scripted_stream<>>;
using request = http::request_head;

template <class Handler>
using over_2 = vtr::http2::server_connection<stream, vtr::exec::executor, Handler>;
template <class Handler>
using over_1 = http::connection<stream, vtr::exec::executor, Handler>;

// Calls the handler as its server does.
template <class Server, class Handler>
task<void> call(Handler& to, const request& head, typename Server::body_reader& body,
                typename Server::response_stream& out) {
  return to.stream(head, body, out);
}
#define SERVED(server, handler)                                                                    \
  template task<void> call<server<handler>, handler>(                                              \
      handler&, const request&, server<handler>::body_reader&, server<handler>::response_stream&)

#if VTR_CASE == 0
struct plain {
  task<void> stream(const request&, auto&, auto& out) { co_await out.write("text"); }
};
struct with_rooms {
  task<void> stream(const request&, auto&, http::room_stream auto& out) {
    (void)co_await out.send_room();
  }
};
struct either : with_rooms {
  using with_rooms::stream;
  task<void> stream(const request&, auto&, http::plain_stream auto& out) {
    co_await out.write("text");
  }
};
template <bool Takes>
struct one_for_all {
  static constexpr bool takes_rooms = Takes;
  task<void> stream(const request&, auto&, auto& out) {
    if constexpr (http::room_stream<decltype(out)>)
      (void)co_await out.send_room();
    else
      co_await out.write("text");
  }
};
using asks = one_for_all<true>;
using declines = one_for_all<false>;
SERVED(over_2, plain);
SERVED(over_1, plain);
SERVED(over_2, with_rooms);
SERVED(over_2, either);
SERVED(over_1, either);
SERVED(over_2, asks);
SERVED(over_1, asks);
SERVED(over_2, declines);
template <class Handler>
constexpr bool has = http::room_handler<Handler, typename over_2<Handler>::body_reader>;
static_assert(!has<plain> && has<with_rooms> && has<either> && has<asks> && !has<declines>);
// A reference is asked as its response is.
static_assert(http::room_stream<over_2<asks>::response_stream&>);
static_assert(http::plain_stream<over_2<declines>::response_stream&>);
static_assert(http::plain_stream<over_1<asks>::response_stream&>);
#elif VTR_CASE == 1 // a room of a response that was not asked for rooms
struct handler {
  task<void> stream(const request&, auto&, auto& out) { (void)co_await out.send_room(); }
};
SERVED(over_2, handler);
#elif VTR_CASE == 2 // the second function takes any response: both would be the plain one's
struct handler {
  task<void> stream(const request&, auto&, http::room_stream auto&) { co_return; }
  task<void> stream(const request&, auto&, auto&) { co_return; }
};
SERVED(over_2, handler);
#elif VTR_CASE == 3 // one function that asks, and nothing outside says so
struct handler {
  task<void> stream(const request&, auto&, auto& out) {
    if constexpr (http::room_stream<decltype(out)>)
      co_return;
  }
};
SERVED(over_2, handler);
#elif VTR_CASE == 4 // a handler for rooms alone, over HTTP/1.1
struct handler {
  task<void> stream(const request&, auto&, http::room_stream auto&) { co_return; }
};
SERVED(over_1, handler);
#elif VTR_CASE == 5 // a room over HTTP/1.1
struct handler {
  task<void> stream(const request&, auto&, auto& out) { (void)co_await out.send_room(); }
};
SERVED(over_1, handler);
#endif

int main() { return 0; }
