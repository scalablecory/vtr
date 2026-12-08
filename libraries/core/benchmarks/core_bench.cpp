// What callers pay for in core: reading and writing header fields at the unaligned
// offsets frames put them (a TCP header behind a 14-byte Ethernet and 20-byte IPv4
// header), and the intrusive queues and lists the executor and wait lists run on.
#include <vtr/bench/bench.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/core/intrusive.hpp>

namespace {
struct tcp_fields {
  std::uint16_t sport, dport, window, checksum, urgent;
  std::uint32_t seq, ack;
  std::uint8_t offset, flags;
};
struct node : vtr::queue_hook, vtr::list_hook {};
} // namespace

BENCHMARK("core: read a TCP header's fields at offset 34", n) {
  alignas(64) static std::byte frame[64]{};
  const std::byte* h = frame + 34;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(frame);
    tcp_fields f{vtr::load_be16(h),
                 vtr::load_be16(h + 2),
                 vtr::load_be16(h + 14),
                 vtr::load_be16(h + 16),
                 vtr::load_be16(h + 18),
                 vtr::load_be32(h + 4),
                 vtr::load_be32(h + 8),
                 std::to_integer<std::uint8_t>(h[12]),
                 std::to_integer<std::uint8_t>(h[13])};
    vtr::bench::do_not_optimize(f);
  }
}

BENCHMARK("core: write a TCP header's fields at offset 34", n) {
  alignas(64) static std::byte frame[64]{};
  std::byte* h = frame + 34;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto v = static_cast<std::uint32_t>(i);
    vtr::store_be16(h, static_cast<std::uint16_t>(v));
    vtr::store_be16(h + 2, 80);
    vtr::store_be32(h + 4, v * 1460);
    vtr::store_be32(h + 8, v ^ 0x5a5a5a5a);
    vtr::store_be16(h + 14, 65535);
    vtr::store_be16(h + 16, 0);
    vtr::bench::do_not_optimize(frame);
  }
}

// The executor's ready queue: a task is pushed when woken and popped when run.
BENCHMARK("core: intrusive_queue push and pop (64 queued)", n) {
  static node nodes[64];
  vtr::intrusive_queue<node> q;
  for (auto& x : nodes)
    q.push(x);
  for (std::uint64_t i = 0; i < n; ++i) {
    node* x = q.pop();
    vtr::bench::do_not_optimize(x);
    q.push(*x);
  }
  while (q.pop())
    ;
}

// Wait lists: a waiter links itself, then is unlinked when woken or canceled.
BENCHMARK("core: intrusive_list push_back and remove (64 linked)", n) {
  static node nodes[65];
  vtr::intrusive_list<node> l;
  for (int k = 0; k < 64; ++k)
    l.push_back(nodes[k]);
  for (std::uint64_t i = 0; i < n; ++i) {
    l.push_back(nodes[64]);
    vtr::bench::do_not_optimize(l);
    vtr::intrusive_list<node>::erase(nodes[64]);
  }
  while (!l.empty())
    l.pop_front();
}

VTR_BENCH_MAIN
