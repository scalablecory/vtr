// Stateful TCP: two tcp::connection objects joined by a wire the input controls. The input
// is a program: deliver, reorder, drop, duplicate or corrupt queued segments; write, read,
// shut down, abort and change options on either side; let time pass. Oracles:
//  - no crash, and next_output() always runs dry (no endless output);
//  - as long as no corrupted segment has been delivered, what each side reads is exactly
//    the byte stream the other side wrote, in order, whatever the wire did.
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>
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

struct side {
  tcp::connection c;
  std::deque<packet> out; // segments on the wire towards the other side
  std::uint64_t written = 0, read = 0;
  bool opened = false;
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{data, size};
  side s[2];
  time::instant now{1'000'000'000};
  const std::uint8_t setup = in.u8();
  const std::size_t rx0 = 128u << (in.u8() % 7), rx1 = 128u << (in.u8() % 7);
  const std::size_t tx0 = 128u << (in.u8() % 7), tx1 = 128u << (in.u8() % 7);
  std::vector<std::byte> mem(rx0 + rx1 + tx0 + tx1);
  tcp::config cfg[2];
  for (int i = 0; i < 2; ++i) {
    cfg[i].mss = static_cast<std::uint16_t>(16 + in.u16() % 1500);
    cfg[i].min_mss = static_cast<std::uint16_t>(in.u8());
    cfg[i].nodelay = (setup >> (i * 3)) & 1;
    cfg[i].quickack = (setup >> (i * 3 + 1)) & 1;
    cfg[i].window_scaling = (setup >> (i * 3 + 2)) & 1;
  }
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
  s[0].c.reset({mem.data(), rx0}, {mem.data() + rx0, tx0}, cfg[0], &limiter);
  s[1].c.reset({mem.data() + rx0 + tx0, rx1}, {mem.data() + rx0 + tx0 + rx1, tx1}, cfg[1],
               &limiter);
  s[0].c.open_active(tcp::seq{in.u16() * 65537u}, now);
  s[0].opened = true;
  const tcp::seq iss1{in.u16() * 40503u};
  bool corrupted = false;

  auto flush = [&](int from) {
    for (int k = 0;; ++k) {
      if (k > 4096)
        __builtin_trap(); // next_output never runs dry
      auto o = s[from].c.next_output(now);
      if (!o)
        break;
      o->seg.source_port = from == 0 ? 1000 : 80;
      o->seg.destination_port = from == 0 ? 80 : 1000;
      const std::size_t hl = tcp::header_length(o->seg);
      std::vector<std::byte> buf(hl + o->payload_length);
      s[from].c.copy_payload(*o, std::span(buf).subspan(hl));
      tcp::write(buf, o->seg, from == 0 ? A : B, from == 0 ? B : A);
      auto& q = s[from].out;
      if (q.size() >= 64)
        q.pop_front();
      std::uint8_t ecn = 0;
#if VTR_TCP_ECN
      ecn = o->seg.ecn;
#endif
      q.push_back({std::move(buf), ecn});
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
      if (seg->has(tcp::flag::syn) && !seg->has(tcp::flag::ack) && !seg->has(tcp::flag::rst)) {
        s[to].c.open_passive(*seg, iss1, now);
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
    case 8: { // the application writes
      const std::size_t n = in.u16() % sizeof buf;
      for (std::size_t i = 0; i < n; ++i)
        buf[i] = pattern(k, s[k].written + i);
      s[k].written += s[k].c.write(std::span(buf, n));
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
    (void)s[0].c.next_deadline();
    (void)s[0].c.urgent_offset();
  }
  return 0;
}
