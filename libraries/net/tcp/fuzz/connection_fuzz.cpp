// Stateful TCP: two tcp::connection objects joined by a wire the input controls. The input is a
// program: deliver, reorder, drop, duplicate or corrupt queued segments; write (by copy or lent,
// with or without a promise of more), read, release what was promised, shut down, abort and change
// options on either side; refuse an output (the host's not_sent), change the path MTU; let time
// pass. The setup chooses per side whether outputs are bursts the "device" cuts (segmentation
// offload), whether side 1 answers the SYN with a SYN cookie (open_from_cookie on the returning
// ACK), and in a build with pacing whether side 0 paces. Oracles:
//  - no crash, and next_output() always runs dry (no endless output);
//  - a burst is cut into whole segments of its segment size, the last possibly shorter;
//  - as long as no corrupted segment has been delivered, what each side reads is exactly
//    the byte stream the other side wrote, in order, whatever the wire did;
//  - a send ring, which is freed as soon as the connection lets go of it, is never used then,
//    and never kept when all is acknowledged or the connection has ended.
// Built in the default configuration (tcp_connection_fuzz) and in others
// (tcp_connection_minimal_fuzz, _cubic_fuzz, _pacing_fuzz: libraries/net/tcp/CMakeLists.txt).
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tcp/tcp.hpp>

using namespace vtr;

namespace {

constexpr io::ipv4_address A{0x0a000001}, B{0x0a000002};

struct input {
  const std::uint8_t* p;
  std::size_t n;
  std::uint8_t u8() noexcept {
    if (!n)
      return 0;
    --n;
    return *p++;
  }
  std::uint16_t u16() noexcept { return static_cast<std::uint16_t>(u8() | (u8() << 8)); }
};

// Byte i of the stream side `s` writes.
std::byte pattern(int s, std::uint64_t i) noexcept {
  return static_cast<std::byte>((i * 31 + (i >> 8) + static_cast<std::uint64_t>(s) * 101) & 0xff);
}

struct packet {
  std::vector<std::byte> bytes;
  std::uint8_t ecn = 0; // the IP header's ECN field
};

// Memory lent with write_external: a slot is busy from the write until take_released
// returns its token, and must not change meanwhile.
constexpr unsigned lent_slots = 8;
constexpr std::size_t lent_size = 700;

constexpr std::uint32_t rx_buffer = 256; // small, so that segments lie across two or more

struct side {
  paged_buffer_pool<> received{rx_buffer};
  tcp::connection c;
  std::unique_ptr<std::byte[]> ring; // the send ring's memory, while `c` has it
  std::deque<packet> out;            // segments on the wire towards the other side
  std::uint64_t written = 0, read = 0;
  bool opened = false;
  std::uint32_t burst = 0; // next_output's burst (0: single segments)
  bool refuse = false;     // the host refuses the next output (not_sent)
  bool lent_busy[lent_slots]{};
  std::byte lent[lent_slots][lent_size]{};
};

// The queries work in every state, and a connection that ended has no timer left.
void check_queries(const tcp::connection& c) {
  (void)c.urgent_offset();
  if (c.next_deadline() != time::instant::max() && c.finished())
    __builtin_trap();
}

// What nobody has read takes the buffers of one window and the two at its ends, whatever the
// peer sends; and when nothing is unread, none.
void check_received(const side& s, std::size_t largest_window) {
  // Less the head of a buffer (`receive_buffer::block`).
  constexpr std::size_t in_each = rx_buffer - 3 * sizeof(void*) - 16;
  const std::size_t held = s.received.stats().live_bytes / rx_buffer;
  if (held > largest_window / in_each + 2 || (held != 0) != s.c.unread())
    __builtin_trap();
}

// The side writes `bytes` by copy, into a send ring of `ring_size` that it lends if need be.
void copy_in(side& s, std::span<const std::byte> bytes, std::size_t ring_size, bool more) {
  if (!bytes.empty() && s.c.can_write() && s.c.needs_send_ring()) {
    s.ring = std::make_unique<std::byte[]>(ring_size);
    s.c.lend_send_ring(s.ring.get());
  }
  s.written += s.c.write(bytes, more);
}

// Lent memory comes back once acknowledged, or as the connection ends.
void take_back(side& s) {
  if (s.c.return_send_ring())
    s.ring.reset(); // ASan sees a later use of it
  else if (s.ring != nullptr && (s.c.unsent_or_unacked() == 0 || s.c.finished()))
    __builtin_trap(); // kept for nothing
  while (auto t = s.c.take_released())
    s.lent_busy[*t % lent_slots] = false;
}

// Side `k` writes `n` bytes that it lends, when it has a free slot.
void lend(side& s, int k, std::size_t n, bool more) {
  unsigned slot = 0;
  while (slot < lent_slots && s.lent_busy[slot])
    ++slot;
  if (slot == lent_slots)
    return;
  for (std::size_t i = 0; i < n; ++i)
    s.lent[slot][i] = pattern(k, s.written + i);
  if (s.c.write_external(std::span(s.lent[slot], n), static_cast<std::uint16_t>(slot), more)) {
    s.lent_busy[slot] = true;
    s.written += n;
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{data, size};
  side s[2];
  time::instant now{1'000'000'000};
  const std::uint8_t setup = in.u8();
  // The low 7 bits of each size byte choose the buffer; the high bits the setup above.
  const std::uint8_t b0 = in.u8(), b1 = in.u8(), b2 = in.u8(), b3 = in.u8();
  const std::size_t rx0 = 128u << ((b0 & 0x7f) % 7), rx1 = 128u << ((b1 & 0x7f) % 7);
  const std::size_t tx0 = 128u << ((b2 & 0x7f) % 7), tx1 = 128u << ((b3 & 0x7f) % 7);
  const bool cookie = (b2 & 0x80) != 0;
  [[maybe_unused]] const bool pace = (b3 & 0x80) != 0;
  tcp::config cfg[2];
  cfg[0].largest_window = static_cast<std::uint32_t>(rx0);
  cfg[1].largest_window = static_cast<std::uint32_t>(rx1);
  for (int i = 0; i < 2; ++i) {
    cfg[i].mss = static_cast<std::uint16_t>(16 + in.u16() % 1500);
    cfg[i].min_mss = static_cast<std::uint16_t>(in.u8());
    cfg[i].nodelay = (setup >> (i * 3)) & 1;
    cfg[i].quickack = (setup >> (i * 3 + 1)) & 1;
    cfg[i].window_scaling = (setup >> (i * 3 + 2)) & 1;
  }
  s[0].burst = (b0 & 0x80) ? 16384 : 0;
  s[1].burst = (b1 & 0x80) ? 9000 : 0;
#if VTR_TCP_PACING
  cfg[0].pacing = pace;
  cfg[1].pacing = false;
#endif
  // Bit 6: side 0 asks for ECN (side 1 accepts, the default). Bit 7: side 1 without SACK
  // or timestamps, so their negotiation fails both ways.
#if VTR_TCP_ECN
  if (setup & 0x40)
    cfg[0].ecn = tcp::config::ecn_use::request;
#endif
  if (setup & 0x80) {
#if VTR_TCP_SACK
    cfg[1].sack = false;
#endif
#if VTR_TCP_TIMESTAMPS
    cfg[1].timestamps = false;
#endif
  }
  tcp::challenge_limiter limiter;
  s[0].c.reset(s[0].received, tx0, cfg[0], &limiter);
  s[1].c.reset(s[1].received, tx1, cfg[1], &limiter);
  s[0].c.open_active(tcp::seq{in.u16() * 65537u}, now, 0);
  s[0].opened = true;
  const tcp::seq iss1{in.u16() * 40503u};
  bool corrupted = false;
  // Side 1 in cookie mode: the MSS index its cookie SYN-ACK kept, once one went.
  bool cookie_sent = false;
  std::uint8_t cookie_index = 0;
  tcp::seq cookie_isn{};

  auto put = [&](int from, tcp::outgoing o) {
    o.seg.source_port = from == 0 ? 1000 : 80;
    o.seg.destination_port = from == 0 ? 80 : 1000;
    const std::size_t hl = tcp::header_length(o.seg);
    std::vector<std::byte> buf(hl + o.payload_length);
    if (o.payload_length > 0)
      s[from].c.copy_payload(o, std::span(buf).subspan(hl));
    tcp::write(buf, o.seg, from == 0 ? A : B, from == 0 ? B : A);
    auto& q = s[from].out;
    if (q.size() >= 64)
      q.pop_front();
    std::uint8_t ecn = 0;
#if VTR_TCP_ECN
    ecn = o.seg.ecn;
#endif
    q.push_back({std::move(buf), ecn});
  };
  auto flush = [&](int from) {
    for (int k = 0;; ++k) {
      if (k > 4096)
        __builtin_trap(); // next_output never runs dry
      auto o = s[from].c.next_output(now, s[from].burst);
      if (!o)
        break;
      if (s[from].refuse) { // the device had no room: taken back, owed again
        s[from].refuse = false;
        s[from].c.not_sent(*o);
        break;
      }
      if (o->segment_size == 0) {
        put(from, *o);
        continue;
      }
      // A burst: whole segments of segment_size, no more than the burst, cut as a device
      // would (FIN and PSH on the last piece only).
      if (s[from].burst == 0 || o->payload_length > s[from].burst ||
          o->payload_length <= o->segment_size)
        __builtin_trap();
      for (std::size_t off = 0; off < o->payload_length; off += o->segment_size) {
        tcp::outgoing piece = *o;
        piece.segment_size = 0;
        piece.payload_offset = o->payload_offset + off;
        piece.payload_length = std::min<std::size_t>(o->segment_size, o->payload_length - off);
        piece.seg.sequence = o->seg.sequence + static_cast<std::uint32_t>(off);
        if (off + piece.payload_length < o->payload_length)
          piece.seg.flags &= static_cast<std::uint8_t>(~(tcp::flag::fin | tcp::flag::psh));
        put(from, piece);
      }
    }
  };
  // `ce`: a router marks it CE if it is ECN-capable.
  auto deliver = [&](int from, std::size_t idx, bool verify, bool ce = false) {
    auto& q = s[from].out;
    if (q.empty())
      return;
    idx %= q.size();
    packet p = std::move(q[idx]);
    q.erase(q.begin() + static_cast<std::ptrdiff_t>(idx));
    const int to = 1 - from;
    auto seg = tcp::parse(p.bytes, from == 0 ? A : B, from == 0 ? B : A, verify);
    if (!seg)
      return;
#if VTR_TCP_ECN
    seg->ecn = ce && p.ecn != 0 ? std::uint8_t{3} : p.ecn;
#else
    (void)ce;
#endif
    if (!verify)
      corrupted = true;
    if (!s[to].opened) {
      const bool syn =
          seg->has(tcp::flag::syn) && !seg->has(tcp::flag::ack) && !seg->has(tcp::flag::rst);
      if (syn && cookie) { // answered without state (RFC 4987 3.6)
        cookie_index = tcp::cookie_mss_index(*seg);
        cookie_isn = seg->sequence;
        tcp::outgoing o;
        o.seg = tcp::cookie_syn_ack(*seg, iss1, cfg[1], now, 0);
        put(1, o);
        cookie_sent = true;
      } else if (syn) {
        s[to].c.open_passive(*seg, iss1, now, 0);
        s[to].opened = true;
      } else if (cookie && cookie_sent && seg->has(tcp::flag::ack) && !seg->has(tcp::flag::syn) &&
                 !seg->has(tcp::flag::rst) && seg->acknowledgment == iss1 + 1 &&
                 seg->sequence == cookie_isn + 1) { // the cookie returns
        // The cookie covers the client's ISN, which the host takes as the ACK's sequence
        // minus one (netstack's check_cookie): a later segment of the client's (data
        // after a lost ACK) fails the check, as it must, or its stream would start there.
        s[to].c.open_from_cookie(tcp::cookie_syn(*seg, cookie_index), *seg, now, 0);
        s[to].opened = true;
      }
      return;
    }
    s[to].c.on_segment(*seg, now);
  };
  std::byte buf[4096];

  while (in.n) {
    const std::uint8_t op = in.u8();
    const int k = op >> 7; // which side
    switch (op & 15) {
    case 0:
    case 1:
    case 2: // deliver the oldest (the common case)
      deliver(k, 0, true);
      break;
    case 3: // deliver out of order, CE-marked if ECN-capable
      deliver(k, in.u8(), true, true);
      break;
    case 4: // drop
      if (!s[k].out.empty())
        s[k].out.erase(s[k].out.begin() + static_cast<std::ptrdiff_t>(in.u8() % s[k].out.size()));
      break;
    case 5: // duplicate
      if (!s[k].out.empty() && s[k].out.size() < 64)
        s[k].out.push_back(s[k].out[in.u8() % s[k].out.size()]);
      break;
    case 6: { // corrupt one byte and deliver without checksum verification
      // Only for one opcode value: corruption ends the stream oracle for the run, so it
      // must stay rare in mutated inputs.
      if ((op & 0x70) != 0x70) {
        deliver(k, 0, true);
        break;
      }
      if (s[k].out.empty())
        break;
      auto& b = s[k].out[in.u8() % s[k].out.size()].bytes;
      b[in.u16() % b.size()] ^= std::byte{static_cast<std::uint8_t>(in.u8() | 1)};
      deliver(k, s[k].out.size() - 1, false);
      break;
    }
    case 7:
    case 8: { // the application writes, by copy, or (8 with 0x40) lending memory
      const bool more = (op & 0x20) != 0;
      if ((op & 15) == 8 && (op & 0x40)) {
        lend(s[k], k, 1 + in.u16() % lent_size, more);
        break;
      }
      const std::size_t n = in.u16() % sizeof buf;
      for (std::size_t i = 0; i < n; ++i)
        buf[i] = pattern(k, s[k].written + i);
      copy_in(s[k], std::span(buf, n), k == 0 ? tx0 : tx1, more);
      break;
    }
    case 9:
    case 10: { // the application reads
      const std::size_t n = s[k].c.read(std::span(buf, in.u16() % sizeof buf));
      if (!corrupted)
        for (std::size_t i = 0; i < n; ++i)
          if (buf[i] != pattern(1 - k, s[k].read + i))
            __builtin_trap(); // the stream was damaged
      s[k].read += n;
      if (!corrupted && s[k].read > s[1 - k].written)
        __builtin_trap(); // read more than was written
      break;
    }
    case 11: { // time passes
      const std::uint16_t d = in.u16();
      now = now + ((op & 0x40) ? time::seconds(d % 4000) : time::milliseconds(d));
      s[0].c.on_timer(now);
      if (s[1].opened)
        s[1].c.on_timer(now);
      break;
    }
    case 12:
      if ((op & 0x70) == 0x70)
        s[k].refuse = true; // the next output this side makes is refused by the host
      else if (op & 0x40)
        s[k].c.release();
      else
        s[k].c.shutdown_write();
      break;
    case 13:
      if ((op & 0x70) == 0x70)
        s[k].c.abort();
      else if (op & 0x40)
        s[k].c.mark_urgent();
      else
        s[k].c.set_keepalive((op & 0x20) != 0, now);
      break;
    case 14:
      if ((op & 0x70) == 0x70) { // a path MTU (ICMP, or black-hole detection's)
        s[k].c.set_path_mtu(in.u16());
        break;
      }
      s[k].c.set_nodelay((op & 0x40) != 0);
      s[k].c.set_quickack((op & 0x20) != 0);
      break;
    default: // an ICMP error quoting something near what this side sent
      (void)s[k].c.on_icmp_error((op & 0x40) ? io::error::host_unreachable
                                             : io::error::connection_refused,
                                 (op & 0x20) != 0, tcp::seq{in.u16() * 65537u});
      break;
    }
    flush(0);
    if (s[1].opened)
      flush(1);
    for (auto& x : s) {
      take_back(x);
      check_queries(x.c);
    }
    check_received(s[0], rx0);
    check_received(s[1], rx1);
  }
  return 0;
}
