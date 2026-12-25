// A board with no operating system serves a page on port 80, and a laptop on the same cable
// asks for it twice. The cable and both machines exist only in this program, and its clock is a
// number, so the run takes no time.
#include <cstdio>
#include <string_view>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace exec = vtr::exec;
namespace io = vtr::io;
namespace net = vtr::net;

namespace {

// guide: serve
constexpr std::string_view page = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\n"
                                  "Hello from a board with no operating system.\n";

bool has_blank_line(std::span<const std::byte> head) {
  const std::string_view text(reinterpret_cast<const char*>(head.data()), head.size());
  return text.find("\r\n\r\n") != std::string_view::npos;
}

// One visitor: its request up to the blank line, then the page. Five seconds at most.
vtr::task<void> answer(net::tcp_stream guest, vtr::buffer_pool& buffers, exec::executor& loop) {
  io::cancel_source late;
  const exec::executor::deadline limit(loop, late, loop.now() + vtr::time::seconds(5));
  vtr::lease request = buffers.try_acquire(); // 2 KiB: a longer request gets no page
  while (!request.empty() && !has_blank_line(request.bytes())) {
    if (request.tailroom() == 0)
      co_return;
    auto got = co_await guest.read(std::move(request), late.token());
    if (!got.status || *got.status == 0)
      co_return; // too slow, out of memory, or the visitor stopped sending
    request = std::move(got.buffer);
  }
  vtr::lease reply = buffers.try_acquire();
  if (reply.empty())
    co_return; // out of memory: the visitor is turned away at once
  reply.append(page);
  (void)co_await io::write_all(guest, std::move(reply), late.token(),
                               io::write_option::flush_and_shutdown_write);
} // the stream closes here; the board finishes the connection in the background

vtr::task<void> visitor(net::tcp_stream guest, vtr::buffer_pool& buffers, exec::executor& loop) {
  try {
    co_await answer(std::move(guest), buffers, loop);
  } catch (const vtr::failure&) {
    // The visitor reset the connection, or vanished: nobody to tell.
  }
}

// Takes visitors until the scope stops, each in a task of its own.
vtr::task<void> take_visitors(net::tcp_listener& door, vtr::buffer_pool& buffers,
                              exec::executor& loop, exec::open_scope& visitors) {
  while (true) {
    auto guest = co_await door.accept(visitors.token());
    if (!guest && guest.error() == io::error::canceled)
      co_return;
    if (!guest)
      continue; // a visitor who reset while waiting in the queue
    try {
      visitors.start(visitor(std::move(*guest), buffers, loop));
    } catch (const vtr::out_of_space&) {
      // No memory for one more: this visitor's connection is closed, the others go on.
    }
  }
}

// Serves until `stop`, and returns when the last visitor is done.
vtr::task<void> serve(net::stack& board, exec::executor& loop, io::cancel_token stop) {
  vtr::paged_buffer_pool<> buffers{2048}; // takes pages as visitors come, gives them back after
  net::tcp_listener door = board.tcp_listen(80);
  co_await exec::with_scope(stop, [&](exec::open_scope& visitors) {
    return take_visitors(door, buffers, loop, visitors);
  });
}
// guide: end

// guide: ask
// The laptop's side: connect, ask, and read until the board has said all.
vtr::task<void> ask(net::stack& laptop, exec::executor& loop, io::ipv4_endpoint board) {
  vtr::paged_buffer_pool<> buffers{2048};
  const auto asked = loop.now();
  auto connected = co_await laptop.tcp_connect(board);
  if (!connected)
    co_return; // canceled, or every connection slot of the laptop is busy
  net::tcp_stream link = std::move(*connected);
  vtr::lease request = buffers.try_acquire();
  request.append("GET / HTTP/1.0\r\n\r\n");
  (void)co_await io::write_all(link, std::move(request));
  vtr::lease reply = buffers.try_acquire();
  while (reply.tailroom() > 0) {
    auto got = co_await link.read(std::move(reply));
    reply = std::move(got.buffer);
    if (!got.status || *got.status == 0)
      break;
  }
  const std::string_view text(reinterpret_cast<const char*>(reply.bytes().data()), reply.size());
  const std::string_view status = text.substr(0, text.find("\r\n"));
  std::printf("the laptop got \"%.*s\", %zu bytes, in %.2f ms\n", static_cast<int>(status.size()),
              status.data(), text.size(), static_cast<double>((loop.now() - asked).ns) / 1e6);
}
// guide: end

vtr::task<void> visit_twice(net::stack& laptop, exec::executor& loop, io::ipv4_endpoint board,
                            io::cancel_source& stop) {
  co_await ask(laptop, loop, board);
  co_await ask(laptop, loop, board);
  stop.request_cancel();
}

vtr::task<void> both(net::stack& board, net::stack& laptop, exec::executor& loop) {
  io::cancel_source stop;
  co_await exec::when_all(stop, serve(board, loop, stop.token()),
                          visit_twice(laptop, loop, {board.interface().address, 80}, stop));
}

} // namespace

int main() {
  net::testing::sim_network office;            // one cable, 20 microseconds long
  net::stack& board = office.add_host(2).net;  // 10.0.0.2
  net::stack& laptop = office.add_host(9).net; // 10.0.0.9
  return office.run(both(board, laptop, office.ex)) ? 0 : 1;
}
