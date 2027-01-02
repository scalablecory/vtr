// TCP segmentation offload (TSO) over IPv4, through the simulator: a stack with a device
// that segments (offload_port, in sim_network.hpp) sends data in frames of several
// segments, which arrive as ordinary segments with correct checksums; without the large
// pool, or with an unresolved next hop, it sends ordinary frames. IPv6 has its case in
// ipv6_test_tcp.cpp.
#include <vtr/net/testing/sim_network.hpp>

#include <cstring>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/segmentation_contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
constexpr std::uint32_t tso_max = 65536;

std::byte pattern_at(std::size_t i) { return std::byte(static_cast<unsigned char>(i * 7 + 3)); }

// `piece` bytes a write; with `pausing`, 50 ms of its clock after each, so that all of it is
// acknowledged before the next.
task<void> send_pattern(net::stack& st, std::uint16_t port, buffer_pool& pool, std::size_t total,
                        std::size_t* sent_out, std::uint32_t piece = 1800,
                        sim_network* pausing = nullptr) {
  auto listener = st.tcp_listen(port);
  auto s = co_await listener.accept();
  VTR_ASSERT(s.has_value());
  std::size_t sent = 0;
  while (sent < total) {
    auto b = pool.try_acquire();
    VTR_ASSERT(!b.empty());
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(piece, total - sent));
    auto out = b.append(n);
    for (std::uint32_t i = 0; i < n; ++i)
      out[i] = pattern_at(sent + i);
    auto c = co_await io::write_all(*s, std::move(b));
    if (!c.status)
      break;
    sent += n;
    if (pausing != nullptr)
      co_await pausing->ex.sleep_for(milliseconds(50));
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
// `large` frames when given. `whole_writes`: 100 KB each, with a pause after it.
result transfer(sim_network& n, std::size_t total, bool offload, buffer_pool* large,
                std::uint16_t port = 5001, bool whole_writes = false) {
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
  fixed_buffer_pool<100'000, 1> whole;
  VTR_ASSERT(n.run(
      both::run(send_pattern(a.net, port, whole_writes ? static_cast<buffer_pool&>(whole) : wpool,
                             total, &r.sent, whole_writes ? 100'000 : 1800,
                             whole_writes ? &n : nullptr),
                receive_pattern(b.net, {addr(1), port}, rpool, &r.got, &r.intact)),
      seconds(600)));
  return r;
}

void big_buffers(sim_network& n) {
  n.tcp_largest_window = 65536;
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
      auto listener = n.hosts[0]->net.tcp_listen(5003);
      auto s = co_await listener.accept();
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
  n.tcp_largest_window = 262144;
  n.tcp_tx_buffer = 262144;
  n.add_host(1);
  n.add_host(2);
  fixed_buffer_pool<131072, 4> large;
  n.hosts[0]->enable_offload(131072, large);
  const auto r = transfer(n, 2'000'000, false, nullptr, 5001, true);
  CHECK_EQ(r.got, 2'000'000u);
  CHECK(r.intact);
  auto& nic = *n.hosts[0]->nic;
  CHECK(nic.frames_segmented > 0u);
  CHECK(nic.largest_frame > 32768u);        // the large frames were used
  CHECK(nic.largest_frame <= 14u + 65535u); // and kept to what IPv4 can say
  CHECK_EQ(nic.bad_frames, 0u);
}

// Review P9D-10: the reference segmenter's flags, on a frame with every flag it treats
// specially (no frame the stack sends carries CWR in a burst, so only this reaches it):
// CWR on the first piece only (RFC 3168 6.1.2), FIN and PSH on the last only, the rest
// (ECE, ACK) on every piece; the sequence numbers advance by the pieces' payloads.
TEST_CASE("netstack-tso: the reference segmenter keeps CWR on the first piece, FIN and PSH on "
          "the last") {
  for (const bool v6 : {false, true}) {
    const std::size_t ip = 14, tcp = ip + (v6 ? 40u : 20u), payload = 2500;
    std::vector<std::byte> f(tcp + 20 + payload, std::byte{0});
    store_be16(f.data() + 12, v6 ? 0x86dd : 0x0800);
    if (v6) {
      f[ip] = std::byte{0x60};
      store_be16(f.data() + ip + 4, static_cast<std::uint16_t>(20 + payload));
      f[ip + 6] = std::byte{6};
    } else {
      f[ip] = std::byte{0x45};
      store_be16(f.data() + ip + 2, static_cast<std::uint16_t>(20 + 20 + payload));
      f[ip + 9] = std::byte{6};
    }
    store_be32(f.data() + tcp + 4, 1000);
    f[tcp + 12] = std::byte{0x50};
    f[tcp + 13] = std::byte{0x80 | 0x40 | 0x10 | 0x08 | 0x01}; // CWR ECE ACK PSH FIN
    std::vector<std::byte> scratch(tcp + 20 + 1000);
    std::vector<std::uint8_t> flags;
    std::vector<std::uint32_t> seqs;
    REQUIRE(net::segment_tcp_frame(f, 1000, scratch, [&](std::span<const std::byte> p) {
      flags.push_back(std::to_integer<std::uint8_t>(p[tcp + 13]));
      seqs.push_back(load_be32(p.data() + tcp + 4));
    }));
    REQUIRE(flags.size() == 3u);
    CHECK_EQ(flags[0], 0x80 | 0x40 | 0x10);
    CHECK_EQ(flags[1], 0x40 | 0x10);
    CHECK_EQ(flags[2], 0x40 | 0x10 | 0x08 | 0x01);
    CHECK_EQ(seqs[0], 1000u);
    CHECK_EQ(seqs[1], 2000u);
    CHECK_EQ(seqs[2], 3000u);
  }
}

// The shared segmentation contract (review P9R-3) on the simulator's offload port: the
// third implementation, beside virtio-net over its device model and the Linux TAP.
namespace {
struct segmenting_fixture {
  using device_type = net::testing::offload_port;
  segmenting_fixture()
      : w(4), b(w), seg(b), port(seg, {{0x02, 0, 0, 0, 0, 1}}), peer(seg, {{0x02, 0, 0, 0, 0, 2}}),
        dev(port, tso_max) {}
  sim::world w;
  sim::io_backend b;
  sim::ethernet_segment seg;
  sim::packet_port port;
  sim::packet_port peer;
  net::testing::offload_port dev;
  fixed_buffer_pool<2048, 64> pool;
  fixed_buffer_pool<4096, 4> large;
  device_type& device() { return dev; }
  lease buffer() { return pool.try_acquire(); }
  lease large_buffer() { return large.try_acquire(); }
  task<std::size_t> capture(std::span<std::byte> out) {
    auto c = co_await peer.receive(pool.try_acquire());
    const std::size_t n = c.status ? *c.status : 0;
    std::memcpy(out.data(), c.buffer.bytes().data(), n);
    co_return n;
  }
  bool run(task<void> t) { return w.run(std::move(t)); }
};
} // namespace

TEST_CASE("netstack-tso: segmentation contract on the simulator's offload port") {
  for (const char* name : io::testing::segmentation_case_names) {
    segmenting_fixture f;
    const auto r = io::testing::run_segmentation_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  case %s: %s (line %d)\n", r.suite_case, r.expr, r.line);
    CHECK(r.ok());
    CHECK_EQ(f.dev.bad_frames, 0u);
  }
}
