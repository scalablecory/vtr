// A burglar alarm tells its watchman over TCP what the night was like: a log of many lines,
// a window that is broken, and good night. Each write says whether more is coming.
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace io = vtr::io;

namespace {

// Text in a buffer of the pool's.
vtr::lease text(vtr::buffer_pool& buffers, std::string_view words) {
  vtr::lease out = buffers.try_acquire();
  if (out.tailroom() < words.size())
    vtr::raise<vtr::out_of_space>(io::error::no_buffer_space);
  out.append(words);
  return out;
}

// guide: night
template <io::converted_stream S>
vtr::task<void> report(S& watchman, vtr::buffer_pool& buffers) {
  // The log: the next line follows at once, so each may wait for it.
  static constexpr std::array<std::string_view, 3> log{"22:00 door locked\n", "23:10 lights out\n",
                                                       "02:40 cat in the kitchen\n"};
  for (std::string_view line : log)
    (void)co_await io::write_all(watchman, text(buffers, line), {}, io::more);
  // The end of the log: nothing follows soon. A write that names nothing says io::write.
  (void)co_await io::write_all(watchman, text(buffers, "that was all\n"));

  // Not to be held by anybody, to go with others or for any other reason.
  (void)co_await io::write_all(watchman, text(buffers, "03:15 WINDOW BROKEN\n"), {}, io::flush);

  // The last words, and the end of the stream with them.
  (void)co_await io::write_all(watchman, text(buffers, "good night\n"), {}, io::write | io::end);
}
// guide: end

vtr::task<void> house(vtr::uring::ring& ring, io::ipv4_endpoint at, vtr::buffer_pool& buffers) {
  auto watchman = co_await vtr::uring::connect(ring, at);
  if (!watchman)
    vtr::raise<vtr::connection_failure>(watchman.error());
  co_await report(*watchman, buffers);
  // Not away before the watchman has read it all: he hangs up then.
  (void)co_await watchman->read(text(buffers, ""));
}

// Prints what comes, until the house has said all.
vtr::task<void> watch(vtr::uring::tcp_listener& listener, vtr::buffer_pool& buffers) {
  auto alarm = co_await listener.accept();
  if (!alarm)
    vtr::raise<vtr::connection_failure>(alarm.error());
  for (;;) {
    auto got = co_await alarm->read(text(buffers, ""));
    if (!got.status || *got.status == 0)
      co_return;
    std::printf("%.*s", static_cast<int>(got.buffer.size()),
                reinterpret_cast<const char*>(got.buffer.bytes().data()));
  }
}

vtr::task<void> both(vtr::uring::ring& ring, vtr::uring::tcp_listener& listener,
                     vtr::buffer_pool& buffers, int& exit_code) {
  try {
    co_await vtr::when_all(watch(listener, buffers),
                           house(ring, listener.local_endpoint(), buffers));
    exit_code = 0;
  } catch (const vtr::failure& f) {
    std::printf("the line failed: %s\n", f.what());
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
  int exit_code = 1;
  vtr::exec::run(loop, both(ring, listener, buffers, exit_code), ring);
  return exit_code;
}
