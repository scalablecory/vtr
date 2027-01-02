// Registered I/O sockets against iocp's, the same work through each on one port: TCP
// exchanges on one and on many connections, bulk TCP, and UDP datagrams in bursts, these with
// blocking calls too; and, on rio alone, small and large sends with one or many writes
// outstanding. All on loopback, both ends in this program.
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/receive.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/rio/datagram.hpp>
#include <vtr/rio/receive.hpp>
#include <vtr/rio/stream.hpp>

#include "blocking_udp.hpp"

using namespace vtr;

namespace {
const io::ipv4_endpoint loopback{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr std::uint32_t bulk_bytes = 65536;
constexpr std::uint32_t ask_bytes = 64;
constexpr std::uint32_t datagram_bytes = 1200;
constexpr std::uint32_t burst = 32;
fixed_buffer_pool<bulk_bytes, 16> bulk_pool; // too large for the stack
fixed_buffer_pool<2048, 256> small_pool;
fixed_buffer_pool<16384, 128> receive_pool;

void require(bool ok) {
  if (!ok)
    __builtin_trap();
}

constexpr rio::engine_options setup{.buffer_size = bulk_bytes, .close_wait = time::seconds(1)};

// The two backends under one face. A read gives the bytes that it brought.
struct ordinary {
  static constexpr bool registered = false;
  using stream = iocp::tcp_stream;
  using socket = iocp::udp_socket;
  static stream make(rio::engine&, iocp::receive_buffers&, iocp::tcp_stream&& from) {
    return std::move(from);
  }
  static task<std::size_t> read(stream& s, buffer_pool& pool) {
    auto got = co_await s.read(pool.try_acquire());
    require(got.status.has_value());
    co_return *got.status;
  }
  static task<void> write(stream& s, buffer_pool& pool, std::uint32_t size) {
    lease out = pool.try_acquire();
    out.append(size);
    require((co_await io::write_all(s, std::move(out))).status.has_value());
  }
  static socket bind(rio::engine& on) { return iocp::udp_socket::bind(on.owner(), loopback); }
};
template <std::uint32_t Slot = rio::stream_options{}.slot_bytes,
          std::uint32_t Sends = rio::stream_options{}.sends>
struct over_rio {
  static constexpr bool registered = true;
  using stream = rio::tcp_stream;
  using socket = rio::udp_socket;
  static stream make(rio::engine& on, iocp::receive_buffers&, iocp::tcp_stream&& from) {
    auto made = rio::tcp_stream::adopt(on, std::move(from), {.sends = Sends, .slot_bytes = Slot});
    require(made.has_value());
    return std::move(*made);
  }
  static task<std::size_t> read(stream& s, buffer_pool&) {
    const auto got = co_await s.read();
    require(got.has_value());
    co_return got->size();
  }
  static task<void> write(stream& s, buffer_pool&, std::uint32_t size) {
    lease out = s.buffers().try_acquire();
    out.append(size);
    require((co_await s.write(out.bytes())).has_value());
  }
  static socket bind(rio::engine& on) {
    return rio::udp_socket::bind(on, loopback,
                                 {.receives = 2 * burst,
                                  .receive_size = datagram_bytes,
                                  .sends = burst,
                                  .send_size = burst * datagram_bytes});
  }
};
// The same two, received by wait, look and consume (decision 0297).
template <class Stream>
task<std::size_t> wait_and_consume(Stream& s) {
  require(co_await s.wait() == io::arrival::data);
  const std::size_t came = s.data().size();
  s.consume(came);
  co_return came;
}
struct ordinary_waits : ordinary {
  using stream = iocp::tcp_receive_stream;
  static stream make(rio::engine&, iocp::receive_buffers& buffers, iocp::tcp_stream&& from) {
    return {std::move(from), buffers};
  }
  static task<std::size_t> read(stream& s, buffer_pool&) { return wait_and_consume(s); }
  static task<void> write(stream& s, buffer_pool& pool, std::uint32_t size) {
    lease out = pool.try_acquire();
    out.append(size);
    require((co_await s.write(std::move(out))).status == size);
  }
};
struct over_rio_waits : over_rio<> {
  using stream = rio::tcp_receive_stream;
  static stream make(rio::engine& on, iocp::receive_buffers&, iocp::tcp_stream&& from) {
    auto made = stream::adopt(on, std::move(from));
    require(made.has_value());
    return std::move(*made);
  }
  static task<std::size_t> read(stream& s, buffer_pool&) { return wait_and_consume(s); }
  static task<void> write(stream& s, buffer_pool&, std::uint32_t size) {
    lease out = s.buffers().try_acquire();
    out.append(size);
    require((co_await s.write(out.bytes())).has_value());
  }
};

template <class Backend>
struct connections {
  struct pair {
    typename Backend::stream client, server;
  };
  iocp::port port;
  rio::engine on{port, setup};
  iocp::receive_buffers buffers{port, receive_pool};
  std::vector<std::unique_ptr<pair>> pairs;
  unsigned running = 0;

  explicit connections(unsigned count) {
    const iocp::tcp_options options{.nodelay = true, .registered_io = Backend::registered};
    auto listener = iocp::tcp_listener::listen(port, loopback, 128, options);
    for (unsigned i = 0; i < count; ++i) {
      pairs.push_back(std::make_unique<pair>());
      running += 2;
      start_detached(accept(listener, pairs.back()->server));
      start_detached(connect(listener.local_endpoint(), options, pairs.back()->client));
      run();
    }
  }
  // Runs the port until every task that was started has ended.
  void run() {
    while (running != 0)
      port.wait(time::instant::max());
  }
  task<void> accept(iocp::tcp_listener& listener, typename Backend::stream& out) {
    auto stream = co_await listener.accept();
    require(stream.has_value());
    out = Backend::make(on, buffers, std::move(*stream));
    --running;
  }
  task<void> connect(io::ipv4_endpoint to, iocp::tcp_options options,
                     typename Backend::stream& out) {
    auto stream = co_await iocp::connect(port, to, {}, options);
    require(stream.has_value());
    out = Backend::make(on, buffers, std::move(*stream));
    --running;
  }
  task<void> answer(pair& p, std::uint64_t n) {
    for (std::uint64_t i = 0; i < n; ++i) {
      require(co_await Backend::read(p.server, small_pool) == ask_bytes);
      co_await Backend::write(p.server, small_pool, ask_bytes);
    }
    --running;
  }
  task<void> ask(pair& p, std::uint64_t n) {
    for (std::uint64_t i = 0; i < n; ++i) {
      co_await Backend::write(p.client, small_pool, ask_bytes);
      require(co_await Backend::read(p.client, small_pool) == ask_bytes);
    }
    --running;
  }
  task<void> send_bulk(pair& p, std::uint64_t n) {
    for (std::uint64_t i = 0; i < n; ++i)
      co_await Backend::write(p.client, bulk_pool, bulk_bytes);
    --running;
  }
  // Writes of `size` bytes, one after another, until `left`, shared with others, is 0.
  task<void> send_shared(pair& p, std::uint32_t size, std::uint64_t* left) {
    while (*left != 0) {
      --*left;
      co_await Backend::write(p.client, bulk_pool, size);
    }
    --running;
  }
  task<void> read_bulk(pair& p, std::uint64_t n, std::uint32_t size = bulk_bytes) {
    for (std::uint64_t left = n * size; left != 0;)
      left -= co_await Backend::read(p.server, bulk_pool);
    --running;
  }
};

// `n` exchanges, shared by `count` connections that are all busy at once.
template <class Backend>
void exchanges(std::uint64_t n, unsigned count) {
  connections<Backend> all(count);
  for (unsigned i = 0; i < count; ++i) {
    const std::uint64_t share = n / count + (i < n % count);
    all.running += 2;
    start_detached(all.answer(*all.pairs[i], share));
    start_detached(all.ask(*all.pairs[i], share));
  }
  all.run();
}
// What the connection carried before the transfer. `first`: one that was read to its end;
// Windows then serves a registered connection faster (README, "Benchmarks"). `kept_alive`:
// some exchanges, as before an upload.
enum class before { nothing, first, kept_alive };
template <class Backend, before Before = before::nothing>
void bulk(std::uint64_t n) {
  connections<Backend> one(1);
  const auto move = [&](std::uint64_t count) {
    one.running = 2;
    start_detached(one.read_bulk(*one.pairs[0], count));
    start_detached(one.send_bulk(*one.pairs[0], count));
    one.run();
  };
  if constexpr (Before == before::first) {
    move(1);
  } else if constexpr (Before == before::kept_alive) {
    one.running = 2;
    start_detached(one.answer(*one.pairs[0], 20));
    start_detached(one.ask(*one.pairs[0], 20));
    one.run();
  }
  move(n);
}

// `n` writes of `size` bytes on one connection, `outstanding` at once, of which Windows holds
// up to max_sends; read as they come.
void sends(std::uint64_t n, std::uint32_t size, unsigned outstanding) {
  using backend = over_rio<rio::stream_options{}.slot_bytes, rio::max_sends>;
  connections<backend> one(1);
  one.running = 1 + outstanding;
  std::uint64_t left = n;
  start_detached(one.read_bulk(*one.pairs[0], n, size));
  for (unsigned i = 0; i < outstanding; ++i)
    start_detached(one.send_shared(*one.pairs[0], size, &left));
  one.run();
}

template <class Backend>
struct datagrams {
  iocp::port port;
  rio::engine on{port, setup};
  typename Backend::socket from = Backend::bind(on);
  typename Backend::socket to = Backend::bind(on);
  unsigned running = 0;

  task<void> send_one() {
    lease out = small_pool.try_acquire();
    out.append(datagram_bytes);
    const auto sent = co_await from.send_to(std::move(out), to.local_endpoint());
    require(sent.status.has_value());
    --running;
  }
  task<void> send_together(std::uint32_t count) {
    lease out = bulk_pool.try_acquire();
    out.append(count * datagram_bytes);
    const auto sent =
        co_await from.send_segments(std::move(out), to.local_endpoint(), datagram_bytes);
    require(sent.status.has_value());
    --running;
  }
  task<void> receive_one() {
    const auto got = co_await to.receive_from(small_pool.try_acquire());
    require(got.status && got.status->size == datagram_bytes);
    --running;
  }
  void run() {
    while (running != 0)
      port.wait(time::instant::max());
  }
};
// `n` datagrams, `burst` under way at once, each burst received before the next.
template <class Backend, bool together = false>
void bursts(std::uint64_t n) {
  datagrams<Backend> all;
  while (n != 0) {
    const auto count = static_cast<std::uint32_t>(n < burst ? n : burst);
    n -= count;
    all.running = count;
    for (std::uint32_t i = 0; i < count; ++i)
      start_detached(all.receive_one());
    if constexpr (together) {
      ++all.running;
      start_detached(all.send_together(count));
    } else {
      all.running += count;
      for (std::uint32_t i = 0; i < count; ++i)
        start_detached(all.send_one());
    }
    all.run();
  }
}
// The same with calls that block, on one thread and without coroutines. Each burst is received
// after all of it was sent, so no call ever waits: the least that such calls can cost.
template <bool together = false>
void blocking_bursts(std::uint64_t n) {
  const iocp::port winsock; // starts Winsock
  rio::benchmarks::blocking_udp from{1000}, to{1000};
  if constexpr (together)
    from.cut_sends(datagram_bytes);
  const auto address = to.address();
  static char out[burst * datagram_bytes];
  char in[2048];
  iocp::socket_address source;
  while (n != 0) {
    const auto count = static_cast<std::uint32_t>(n < burst ? n : burst);
    n -= count;
    if constexpr (together)
      require(from.send(out, static_cast<int>(count * datagram_bytes), address));
    else
      for (std::uint32_t i = 0; i < count; ++i)
        require(from.send(out, datagram_bytes, address));
    for (std::uint32_t i = 0; i < count; ++i)
      require(to.receive(in, sizeof in, source) == datagram_bytes);
  }
}
constexpr unsigned many = 64;
} // namespace

BENCHMARK("iocp: TCP 64-byte exchange, 1 connection", n) { exchanges<ordinary>(n, 1); }
BENCHMARK("rio:  TCP 64-byte exchange, 1 connection", n) { exchanges<over_rio<>>(n, 1); }
BENCHMARK("rio, no slot: TCP 64-byte exchange, 1 connection", n) { exchanges<over_rio<0>>(n, 1); }
BENCHMARK("iocp, by wait: TCP 64-byte exchange, 1 connection", n) {
  exchanges<ordinary_waits>(n, 1);
}
BENCHMARK("rio, by wait: TCP 64-byte exchange, 1 connection", n) {
  exchanges<over_rio_waits>(n, 1);
}
BENCHMARK("iocp, by wait: TCP bulk, per 64 KiB", n) { bulk<ordinary_waits>(n); }
BENCHMARK("rio, by wait: TCP bulk, per 64 KiB", n) { bulk<over_rio_waits>(n); }
BENCHMARK("iocp: TCP 64-byte exchange, 64 connections", n) { exchanges<ordinary>(n, many); }
BENCHMARK("rio:  TCP 64-byte exchange, 64 connections", n) { exchanges<over_rio<>>(n, many); }
BENCHMARK("rio, no slot: TCP 64-byte exchange, 64 connections", n) {
  exchanges<over_rio<0>>(n, many);
}
BENCHMARK("iocp: TCP bulk, per 64 KiB", n) { bulk<ordinary>(n); }
BENCHMARK("rio:  TCP bulk, per 64 KiB", n) { bulk<over_rio<>>(n); }
BENCHMARK("rio, no slot: TCP bulk, per 64 KiB", n) { bulk<over_rio<0>>(n); }
BENCHMARK("iocp: TCP bulk after a first transfer, per 64 KiB", n) {
  bulk<ordinary, before::first>(n);
}
BENCHMARK("rio:  TCP bulk after a first transfer, per 64 KiB", n) {
  bulk<over_rio<>, before::first>(n);
}
BENCHMARK("rio, no slot: TCP bulk after a first transfer, per 64 KiB", n) {
  bulk<over_rio<0>, before::first>(n);
}
BENCHMARK("iocp: TCP bulk after 20 exchanges, per 64 KiB", n) {
  bulk<ordinary, before::kept_alive>(n);
}
BENCHMARK("rio:  TCP bulk after 20 exchanges, per 64 KiB", n) {
  bulk<over_rio<>, before::kept_alive>(n);
}
BENCHMARK("rio, no slot: TCP bulk after 20 exchanges, per 64 KiB", n) {
  bulk<over_rio<0>, before::kept_alive>(n);
}
BENCHMARK("rio:  TCP sends of 64 bytes, 1 outstanding", n) { sends(n, ask_bytes, 1); }
BENCHMARK("rio:  TCP sends of 64 bytes, 16 outstanding", n) { sends(n, ask_bytes, 16); }
BENCHMARK("rio:  TCP sends of 64 KiB, 1 outstanding", n) { sends(n, bulk_bytes, 1); }
BENCHMARK("rio:  TCP sends of 64 KiB, 16 outstanding", n) { sends(n, bulk_bytes, 16); }
BENCHMARK("iocp: UDP 1200-byte datagram in bursts of 32", n) { bursts<ordinary>(n); }
BENCHMARK("rio:  UDP 1200-byte datagram in bursts of 32", n) { bursts<over_rio<>>(n); }
BENCHMARK("rio:  the same, each burst one segmented send", n) { bursts<over_rio<>, true>(n); }
BENCHMARK("blocking calls: UDP 1200-byte datagram in bursts of 32", n) { blocking_bursts(n); }
BENCHMARK("blocking calls: the same, each burst one segmented send", n) {
  blocking_bursts<true>(n);
}

VTR_BENCH_MAIN
