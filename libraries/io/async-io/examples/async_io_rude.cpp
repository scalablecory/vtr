// The greeting server of the first program, with visitors who do not play along: one says
// nothing, one leaves at once, one hangs up hard in the middle of its name. Each gets a
// limit of 200 ms, and a failed connection ends only its own visit.
#include "greet.hpp"

#include <cstdio>
#include <string>
#include <string_view>
#include <tuple>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace {

// guide: limit
// One visit, with 200 ms for the visitor to say its name; a failed connection ends this
// visit only.
vtr::task<void> welcome(vtr::exec::executor& loop, vtr::uring::tcp_stream visitor,
                        vtr::buffer_pool& buffers) {
  try {
    const visit_end end =
        co_await io::within(loop, vtr::time::milliseconds(200),
                            [&](io::cancel_token stop) { return greet(visitor, buffers, stop); });
    std::printf("server: %s\n", describe(end).data());
  } catch (const vtr::failure& f) {
    std::printf("server: the visit failed: %s\n", io::to_string(f.code()).data());
  }
}
// guide: end

// Each visitor in a task of its own, `count` of them, or until the listener closes.
vtr::task<void> serve(vtr::exec::executor& loop, vtr::uring::tcp_listener& listener,
                      vtr::buffer_pool& buffers, int count) {
  for (int taken = 0; taken < count;) {
    auto visitor = co_await listener.accept();
    if (!visitor) {
      if (visitor.error() == io::error::closed)
        co_return;
      co_await io::pause_until(loop, loop.now() + vtr::time::milliseconds(100), {});
      continue;
    }
    ++taken;
    if (!loop.spawn(welcome(loop, std::move(*visitor), buffers)))
      std::printf("server: no memory for a visit: hung up\n");
  }
}

enum class manner { polite, silent, leaves, hangs_up_hard };
int arrived = 0; // visitors who connected

// One visitor, in its manner; gives what it heard. Each but the last waits until the
// server hangs up, so that the server's lines keep the visitors' order.
vtr::task<std::string> visit(vtr::uring::ring& ring, io::ipv4_endpoint server,
                             vtr::buffer_pool& buffers, manner how) {
  try {
    auto connected = co_await vtr::uring::connect(ring, server);
    if (!connected)
      co_return "no connection";
    ++arrived;
    vtr::lease line = buffers.try_acquire();
    if (line.empty())
      co_return "no memory";
    if (how == manner::polite)
      line.append("Ada\n");
    if (how == manner::hangs_up_hard)
      line.append("Gra");
    if (line.size() > 0) {
      auto sent = co_await io::write_all(*connected, std::move(line));
      if (!sent.status)
        co_return "not sent";
    }
    if (how == manner::hangs_up_hard) {
      connected->abort(); // a reset: the server's next read fails
      co_return "";
    }
    if (how == manner::leaves)
      connected->shutdown_write(); // the server reads the end of the stream
    vtr::lease answer = buffers.try_acquire();
    while (!answer.empty() && answer.tailroom() > 0) {
      auto read = co_await connected->read(std::move(answer));
      answer = std::move(read.buffer);
      if (!read.status || *read.status == 0)
        break;
    }
    if (answer.size() == 0)
      co_return "the server hung up without a word";
    const std::string_view text(reinterpret_cast<const char*>(answer.bytes().data()),
                                answer.size());
    co_return std::string(text.substr(0, text.find('\n')));
  } catch (const vtr::failure& f) {
    co_return f.what();
  }
}

vtr::task<std::string> visitors(vtr::uring::ring& ring, vtr::uring::tcp_listener& listener,
                                vtr::buffer_pool& buffers) {
  const io::ipv4_endpoint server = listener.local_endpoint();
  std::string heard;
  for (const manner how : {manner::polite, manner::silent, manner::leaves}) {
    const std::string answer = co_await visit(ring, server, buffers, how);
    heard += "visitor heard: " + answer + "\n";
  }
  co_await visit(ring, server, buffers, manner::hangs_up_hard);
  if (arrived < 4)
    listener.close(); // the server would wait for visitors who never came
  co_return heard;
}

vtr::task<void> afternoon(vtr::exec::executor& loop, vtr::uring::ring& ring,
                          vtr::uring::tcp_listener& listener, vtr::buffer_pool& buffers,
                          std::string& heard) {
  try {
    std::tie(std::ignore, heard) = co_await vtr::when_all(serve(loop, listener, buffers, 4),
                                                          visitors(ring, listener, buffers));
  } catch (const vtr::failure& f) { // the listener itself failed
    std::printf("the server failed: %s\n", f.what());
  }
}

} // namespace

int main() {
  vtr::uring::ring ring;
  if (const auto ready = ring.init(); !ready) { // an old kernel, or io_uring forbidden here
    std::printf("no io_uring here: %s\n", io::to_string(ready.error()).data());
    return 1;
  }
  vtr::uring::tcp_listener listener;
  try {
    listener =
        vtr::uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  } catch (const vtr::failure& f) {
    std::printf("cannot listen: %s\n", f.what());
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers{2048};
  std::string heard;
  vtr::exec::run(loop, afternoon(loop, ring, listener, buffers, heard), ring);
  vtr::exec::drain(loop, ring); // the visits that are still being ended
  std::printf("%s", heard.c_str());
}
