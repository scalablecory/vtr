// A machine with little memory whose UDP sockets are flooded while nobody reads them, however
// many they were asked to hold: a TCP connection still opens and carries bytes, and the network
// card gets its frames. All of the program's pages are chunks from here, under a limit.
#include "ipv4_test.hpp"

#include <new>
#include <vector>
#include <vtr/allocators/pages.hpp>

namespace {
constexpr std::size_t chunk = VTR_ALLOC_PAGE_CHUNK_BYTES;
std::size_t most_chunks = 1000, chunks_out = 0;
} // namespace

namespace vtr::alloc {
void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  if (chunks_out + bytes / chunk > most_chunks)
    return nullptr;
  void* const got = ::operator new(bytes, std::align_val_t{align}, std::nothrow);
  if (got != nullptr)
    chunks_out += bytes / chunk;
  return got;
}
void give_system_chunks(void* block, std::size_t bytes) noexcept {
  chunks_out -= bytes / chunk;
  ::operator delete(block, std::align_val_t{chunk});
}
void cool_system_pages(void*, std::size_t) noexcept {}
} // namespace vtr::alloc

namespace {
constexpr std::size_t datagram_bytes = 1200;

struct small_machine {
  sim_network link{21};
  net::testing::sim_host& client = link.add_host(1);
  net::testing::sim_host& host = link.add_host(2);
  raw_peer peer{link.seg};
  std::vector<net::udp_socket> sockets;

  // `count` sockets at the ports from 5000 on, each asked to hold more than there is memory
  // for; and from now on there are two chunks more than what is in use.
  explicit small_machine(std::size_t count) {
    // The client stands for another machine: it has its first connection slots before the flood,
    // from a connect that is refused.
    net::tcp_stream none;
    link.ex.spawn(connect_into(client.net, {addr(2), 81}, &none));
    advance(link, seconds(1));
    REQUIRE(!none.valid());
    for (std::size_t i = 0; i < count; ++i) {
      sockets.push_back(host.net.udp_bind(static_cast<std::uint16_t>(5000 + i)));
      REQUIRE(sockets.back().hold_datagrams(100'000));
    }
    most_chunks = chunks_out + 2;
  }
  ~small_machine() { most_chunks = 1000; }

  // Sends `count` datagrams, to each socket in turn.
  void flood(std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
      const auto port = static_cast<std::uint16_t>(5000 + i % sockets.size());
      peer.send(ipv4_frame(host.port.mac(), addr(2), ip::proto::udp,
                           udp_datagram(addr(2), port, datagram_bytes, 0),
                           static_cast<std::uint16_t>(i), 0, false));
      if (i % 32 == 31) // the peer has 64 frames
        advance(link, milliseconds(1));
    }
    advance(link, milliseconds(1));
  }
  std::uint64_t drops() { return host.net.stats().udp_queue_drops; }
};

// write_bytes and read_bytes with the pool outside of the frame, which would itself be the
// largest request here.
task<void> write_from(buffer_pool& pool, net::tcp_stream& out, std::size_t total) {
  for (std::size_t sent = 0; sent < total;) {
    auto piece = pool.try_acquire();
    piece.append(static_cast<std::uint32_t>(std::min<std::size_t>(1000, total - sent)));
    const auto wrote = co_await io::write_all(out, std::move(piece));
    if (!wrote.status)
      co_return;
    sent += *wrote.status;
  }
}
task<void> read_into(buffer_pool& pool, net::tcp_stream& in, std::size_t total, std::size_t* got) {
  while (*got < total) {
    const auto read = co_await in.read(pool.try_acquire());
    if (!read.status || *read.status == 0)
      co_return;
    *got += *read.status;
  }
}

void others_have_room(std::size_t sockets) {
  fixed_buffer_pool<2048, 4> pool; // outlives the tasks
  small_machine at(sockets);
  // Until every socket has been full for a while: 4 MiB are left, and what an earlier case gave
  // back to the heap.
  std::size_t sent = 0;
  while (at.drops() < 2000 && sent < 30'000) {
    at.flood(1000);
    sent += 1000;
  }
  CHECK(at.drops() >= 2000);
  CHECK(sent - at.drops() > 2000); // held: memory was there, and was used

  auto listener = at.host.net.tcp_listen(80);
  net::tcp_stream here, there;
  at.link.ex.spawn(accept_into(listener, &there));
  at.link.ex.spawn(connect_into(at.client.net, {addr(2), 80}, &here));
  const auto before = at.drops();
  at.flood(1000);
  REQUIRE(here.valid());
  REQUIRE(there.valid());
  constexpr std::size_t total = 50'000;
  std::size_t got = 0;
  at.link.ex.spawn(write_from(pool, here, total));
  at.link.ex.spawn(read_into(pool, there, total, &got));
  at.flood(1000);
  CHECK(got > 0); // while the flood went on
  advance(at.link, seconds(5));
  CHECK_EQ(got, total);
  // Each datagram of these reached the stack, which dropped it: the card had a frame for it.
  CHECK_EQ(at.drops(), before + 2000);
}
} // namespace

TEST_CASE("netstack-udp-memory: a full socket that nobody reads leaves room for a connection and "
          "for the card's frames") {
  others_have_room(1);
}

TEST_CASE("netstack-udp-memory: eight full sockets leave the same room together") {
  others_have_room(8);
}
