// TCP segmentation offload (TSO) over IPv4, through the simulator: a stack with a device
// that segments (offload_port, in sim_network.hpp) sends data in frames of several
// segments, which arrive as ordinary segments with correct checksums; without the large
// pool, or with an unresolved next hop, it sends ordinary frames. IPv6 has its case in
// ipv6_test.cpp.
#include "sim_network.hpp"

#include <cstring>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
constexpr std::uint32_t tso_max = 65536;

std::byte pattern_at(std::size_t i) { return std::byte(static_cast<unsigned char>(i * 7 + 3)); }

task<void> send_pattern(net::stack& st, std::uint16_t port, buffer_pool& pool, std::size_t total,
                        std::size_t* sent_out) {
  auto l = st.tcp_listen(port);
  VTR_ASSERT(l.has_value());
  auto s = co_await l->accept();
  VTR_ASSERT(s.has_value());
  std::size_t sent = 0;
  while (sent < total) {
    auto b = pool.try_acquire();
    VTR_ASSERT(!b.empty());
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(1800, total - sent));
    auto out = b.append(n);
    for (std::uint32_t i = 0; i < n; ++i)
      out[i] = pattern_at(sent + i);
    auto c = co_await io::write_all(*s, std::move(b));
    if (!c.status)
      break;
    sent += n;
  }
  *sent_out = sent;
  s->close();
}

task<void> receive_pattern(net::stack& st, io::ipv4_endpoint to, buffer_pool& pool,
                           std::size_t* got, bool* intact) {
  auto s = co_await st.tcp_connect(to);
  VTR_ASSERT(s.has_value());
  *intact = true;
  for (;;) {
    auto c = co_await s->read(pool.try_acquire());
    if (!c.status || *c.status == 0)
      break;
    auto b = c.buffer.bytes();
    for (std::size_t i = 0; i < b.size(); ++i)
      *intact = *intact && b[i] == pattern_at(*got + i);
    *got += b.size();
  }
  s->close();
}

struct result {
  std::size_t sent = 0, got = 0;
  bool intact = false;
};

// Host 1 sends `total` bytes to host 2; host 1 has the offload NIC when `offload`, with
// `large` frames when given.
result transfer(sim_network& n, std::size_t total, bool offload, buffer_pool* large,
                std::uint16_t port = 5001) {
  auto& a = *n.hosts[0];
  auto& b = *n.hosts[1];
  if (offload) {
    // A pool whose frames are too small for a segment: ordinary frames.
    static fixed_buffer_pool<256, 4> small;
    a.enable_offload(tso_max, large ? *large : static_cast<buffer_pool&>(small));
  }
  fixed_buffer_pool<2048, 64> wpool, rpool;
  result r;
  struct both {
    static task<void> run(task<void> x, task<void> y) {
      co_await when_all(std::move(x), std::move(y));
    }
  };
  VTR_ASSERT(n.run(both::run(send_pattern(a.net, port, wpool, total, &r.sent),
                             receive_pattern(b.net, {addr(1), port}, rpool, &r.got, &r.intact)),
                   seconds(600)));
  return r;
}

void big_buffers(sim_network& n) {
  n.tcp_rx_buffer = 65536;
  n.tcp_tx_buffer = 65536;
  n.add_host(1);
  n.add_host(2);
}
} // namespace

TEST_CASE("netstack-tso: data goes in multi-segment frames the device cuts; every byte "
          "arrives with valid checksums") {
  sim_network n(81);
  big_buffers(n);
  fixed_buffer_pool<tso_max, 8> large;
  const auto r = transfer(n, 2'000'000, true, &large);
  CHECK_EQ(r.sent, 2'000'000u);
  CHECK_EQ(r.got, 2'000'000u);
  CHECK(r.intact);
  auto& nic = *n.hosts[0]->nic;
  const auto& st = n.hosts[0]->net.stats();
  CHECK(st.tso_frames > 0u);
  CHECK_EQ(nic.frames_segmented, st.tso_frames);
  CHECK(nic.largest_frame > 1514u); // several segments in one frame
  CHECK(nic.largest_frame <= tso_max);
  CHECK(nic.largest_piece <= 1514u); // each one fits the link
  CHECK_EQ(nic.bad_frames, 0u);
  CHECK_EQ(nic.pieces_lost, 0u);
  // The receiver found every checksum good (the NIC completed them).
  CHECK_EQ(n.hosts[1]->net.stats().bad_tcp, 0u);
  CHECK_EQ(n.hosts[1]->net.stats().bad_ip, 0u);
  CHECK_EQ(st.tcp_segments_refused, 0u);
}

TEST_CASE("netstack-tso: over a lossy link segmented data still arrives whole") {
  sim::link_config link;
  link.loss = 0.02;
  sim_network n(82, link);
  big_buffers(n);
  fixed_buffer_pool<tso_max, 8> large;
  const auto r = transfer(n, 1'000'000, true, &large);
  CHECK_EQ(r.got, 1'000'000u);
  CHECK(r.intact);
  CHECK(n.hosts[0]->net.stats().tso_frames > 0u);
  CHECK(n.hosts[0]->net.stats().tcp_retransmissions > 0u);
}

TEST_CASE("netstack-tso: without large frames, or without the offload, frames are "
          "ordinary") {
  for (const bool offload : {false, true}) {
    sim_network n(83);
    big_buffers(n);
    const auto r = transfer(n, 300'000, offload, nullptr);
    CHECK_EQ(r.got, 300'000u);
    CHECK(r.intact);
    CHECK_EQ(n.hosts[0]->net.stats().tso_frames, 0u);
    if (offload) {
      CHECK_EQ(n.hosts[0]->nic->frames_segmented, 0u);
      CHECK(n.hosts[0]->nic->checksums_completed > 0u); // checksum offload still used
    }
  }
}

TEST_CASE("netstack-tso: a frame the device cuts is never left waiting for address "
          "resolution") {
  // One connection sends, goes idle past the ARP entry's 60 s, and sends again: the first
  // frame after the pause finds the entry stale (sent, and a resolution started), and the
  // data behind it goes in ordinary frames that wait for the answer; none is refused.
  sim_network n(84);
  big_buffers(n);
  fixed_buffer_pool<tso_max, 8> large;
  n.hosts[0]->enable_offload(tso_max, large);
  fixed_buffer_pool<2048, 64> wpool, rpool;
  struct paused {
    static task<void> send(sim_network& n, buffer_pool& pool, std::size_t* sent,
                           std::uint64_t* requests) {
      auto l = n.hosts[0]->net.tcp_listen(5003);
      VTR_ASSERT(l.has_value());
      auto s = co_await l->accept();
      VTR_ASSERT(s.has_value());
      for (int phase = 0; phase < 2; ++phase) {
        if (phase == 1) {
          co_await n.ex.sleep_for(seconds(70));
          *requests = n.hosts[0]->net.stats().arp_requests;
        }
        for (std::size_t i = 0; i < 100; ++i) {
          auto b = pool.try_acquire();
          VTR_ASSERT(!b.empty());
          auto out = b.append(1800);
          for (std::uint32_t k = 0; k < 1800; ++k)
            out[k] = pattern_at(*sent + k);
          if (!(co_await io::write_all(*s, std::move(b))).status)
            co_return;
          *sent += 1800;
        }
      }
      s->close();
    }
    static task<void> both(task<void> x, task<void> y) {
      co_await when_all(std::move(x), std::move(y));
    }
  };
  result r;
  std::uint64_t requests = 0;
  REQUIRE(n.run(
      paused::both(paused::send(n, wpool, &r.sent, &requests),
                   receive_pattern(n.hosts[1]->net, {addr(1), 5003}, rpool, &r.got, &r.intact)),
      seconds(600)));
  CHECK_EQ(r.got, 360'000u);
  CHECK(r.intact);
  CHECK(n.hosts[0]->net.stats().arp_requests > requests); // it did resolve again
  CHECK(n.hosts[0]->net.stats().tso_frames > 0u);
  CHECK_EQ(n.hosts[0]->net.stats().tcp_segments_refused, 0u);
}

TEST_CASE("netstack-tso: a device with segmentation but no checksum offload is not given "
          "segments to cut") {
  sim_network n(85);
  big_buffers(n);
  fixed_buffer_pool<tso_max, 8> large;
  n.hosts[0]->enable_offload(tso_max, large, false);
  const auto r = transfer(n, 300'000, false, nullptr);
  CHECK_EQ(r.got, 300'000u);
  CHECK(r.intact);
  CHECK_EQ(n.hosts[0]->net.stats().tso_frames, 0u);
  CHECK_EQ(n.hosts[0]->nic->frames_segmented, 0u);
}

TEST_CASE("netstack-tso: frames stay within an IP packet's 65,535 bytes whatever the device "
          "takes") {
  sim_network n(86);
  n.tcp_rx_buffer = 262144;
  n.tcp_tx_buffer = 262144;
  n.add_host(1);
  n.add_host(2);
  fixed_buffer_pool<131072, 4> large;
  n.hosts[0]->enable_offload(131072, large);
  const auto r = transfer(n, 2'000'000, false, nullptr);
  CHECK_EQ(r.got, 2'000'000u);
  CHECK(r.intact);
  auto& nic = *n.hosts[0]->nic;
  CHECK(nic.frames_segmented > 0u);
  CHECK(nic.largest_frame > 32768u);        // the large frames were used
  CHECK(nic.largest_frame <= 14u + 65535u); // and kept to what IPv4 can say
  CHECK_EQ(nic.bad_frames, 0u);
}
