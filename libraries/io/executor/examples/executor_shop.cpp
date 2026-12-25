// Questions over real sockets: one with a limit, one put to three shops at once. One source
// for Linux and Windows; the shops are in the same program.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/exec/this_machine.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
// guide: machine
#ifdef _WIN32
#include <vtr/iocp/net.hpp>
namespace net = vtr::iocp;
using machine = net::port;
#else
#include <vtr/uring/net.hpp>
namespace net = vtr::uring;
using machine = net::ring;
#endif
// guide: end

using namespace vtr;

namespace {

constexpr auto here = io::ipv4_address::from_octets(127, 0, 0, 1);
constexpr io::ipv4_endpoint nobody{here, 1};

lease said(std::string_view text) {
  static paged_buffer_pool<> buffers(256);
  lease words = buffers.try_acquire();
  if (!text.empty())
    std::memcpy(words.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
                text.size());
  return words;
}
lease empty() { return said({}); }

void show(const char* how, const std::optional<lease>& answer) {
  if (answer)
    std::printf("%s: %.*s\n", how, static_cast<int>(answer->size()),
                reinterpret_cast<const char*>(answer->bytes().data()));
  else
    std::printf("%s: no answer\n", how);
}

// guide: ask
// What the shop at that address answers; nothing when `stop` came first.
task<std::optional<lease>> ask(machine& m, io::ipv4_endpoint shop, io::cancel_token stop) {
  auto stream = co_await net::connect(m, shop, stop); // throws when nobody is there
  if (!stream)
    co_return std::nullopt;
  const auto sent = co_await stream->write(said("a lamp?"), stop);
  if (!sent.status)
    co_return std::nullopt;
  auto got = co_await stream->read(empty(), stop);
  if (!got.status)
    co_return std::nullopt;
  co_return std::move(got.buffer);
}
// guide: end

// Answers one customer after another, and takes a while for each.
task<void> keep_shop(exec::executor& ex, net::tcp_listener& door, time::duration takes,
                     const char* price, io::cancel_token stop) {
  while (!stop.requested()) {
    auto customer = co_await door.accept(stop);
    if (!customer) { // the door is stuck, which may last: not again at once
      (void)co_await ex.sleep_for(100_ms, stop);
      continue;
    }
    const auto question = co_await customer->read(empty(), stop);
    if (!question.status || !co_await ex.sleep_for(takes, stop))
      continue;
    (void)co_await customer->write(said(price), stop);
  }
}

// guide: shopping
task<void> go_shopping(exec::executor& ex, machine& m, io::ipv4_endpoint quick,
                       io::ipv4_endpoint slow) {
  show("the quick shop",
       co_await io::within(ex, 5_s, [&](auto stop) { return ask(m, quick, stop); }));
  show("the slow shop",
       co_await io::within(ex, 50_ms, [&](auto stop) { return ask(m, slow, stop); }));

  const auto first = co_await exec::first_answer([&](auto stop) { return ask(m, nobody, stop); },
                                                 [&](auto stop) { return ask(m, slow, stop); },
                                                 [&](auto stop) { return ask(m, quick, stop); });
  show("the first of three", first.value);
}
// guide: end

// guide: town
task<void> town(exec::executor& ex, machine& m) {
  auto quick = net::tcp_listener::listen(m, {here, 0}); // 0: any free port
  auto slow = net::tcp_listener::listen(m, {here, 0});
  co_await exec::when_any(
      [&](auto) { return go_shopping(ex, m, quick.local_endpoint(), slow.local_endpoint()); },
      [&](auto stop) { return keep_shop(ex, quick, 5_ms, "9 euros", stop); },
      [&](auto stop) { return keep_shop(ex, slow, 10_s, "7 euros", stop); });
  std::puts("the shops are closed");
}
// guide: end

} // namespace

int main() {
  machine m;
#ifndef _WIN32
  if (!m.init()) {
    std::puts("this kernel gives no io_uring");
    return 1;
  }
#endif
  exec::run(m, town);
}
