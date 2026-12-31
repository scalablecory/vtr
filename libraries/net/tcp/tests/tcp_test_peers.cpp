// tcp_test: peer behaviour, exchange by exchange; the deviations of decision 0022; the
// phase 7 review (one file: the later sections use the scripted peer). The scaffolding
// and the list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

// --- peer behaviour, exchange by exchange ------------------------------------------------

// Peer behaviour: for every exchange the connection starts, a peer that accepts, refuses
// (RST), answers late (after our retransmission), answers twice, or never answers. The
// test plays the peer segment by segment. Our ISS is 1000, the peer's 5000.
// A cell names the test "tcp: peer: <cell> ..."; quoted cells are whole test names.
//
//   exchange        accepts     refuses     late        twice       never
//   active open     active      active      active      active      "an unanswered SYN ..."
//   passive open    passive     passive     passive     passive     passive
//   data            data        data        data        data        "a peer that falls silent"
//   our FIN first   FIN-WAIT    FIN-WAIT    FIN-WAIT    TIME-WAIT   FIN-WAIT, "an orphaned ..."
//   our FIN second  LAST-ACK    LAST-ACK    LAST-ACK    CLOSE-WAIT  LAST-ACK
//   keep-alive      keep-alive  keep-alive  keep-alive  keep-alive  "keep-alive probes ..."
//   window probe    "a probe the peer accepts ...", "probes the peer refuses ...",
//                   "a lost probe ..."
namespace {
const std::byte zeros[65536]{};

struct scripted {
  std::vector<std::byte> mem = std::vector<std::byte>(4 * 8192);
  tcp::connection c;
  instant now{};

  explicit scripted(const tcp::config& cfg = test_config()) {
    c.reset({mem.data(), 8192}, {mem.data() + 8192, 8192}, cfg);
  }
  // What the connection sends now; payloads stand in as zeros of the right length.
  std::vector<tcp::segment> out() {
    std::vector<tcp::segment> v;
    while (auto o = c.next_output(now)) {
      o->seg.payload = std::span(zeros, o->payload_length);
      v.push_back(o->seg);
    }
    return v;
  }
  void in(std::uint8_t flags, std::uint32_t sequence, std::uint32_t ack, std::size_t payload = 0) {
    tcp::segment s;
    s.flags = flags;
    s.sequence = tcp::seq{sequence};
    s.acknowledgment = tcp::seq{ack};
    s.window = 8192;
    if (flags & tcp::flag::syn)
      s.mss = 1000;
#if VTR_TCP_SACK
    if (flags & tcp::flag::syn)
      s.sack_permitted = sack;
#endif
    s.payload = std::span(zeros, payload);
    c.on_segment(s, now);
  }
  bool sack = false; // the peer's SYN permits SACK
  // Lets `d` pass, firing timers; everything sent meanwhile.
  std::vector<tcp::segment> wait(duration d) {
    const instant end = now + d;
    auto v = out();
    while (c.next_deadline() <= end) {
      now = c.next_deadline();
      c.on_timer(now);
      for (auto& s : out())
        v.push_back(s);
    }
    now = end;
    return v;
  }
  // Fires the next timer only (the retransmission timer, where nothing else is armed).
  std::vector<tcp::segment> next_timer() {
    now = c.next_deadline();
    c.on_timer(now);
    return out();
  }
  // Established by our active open: SND.NXT 1001, RCV.NXT 5001.
  void active() {
    c.open_active({1000}, now, 0);
    (void)out();
    in(tcp::flag::syn | tcp::flag::ack, 5000, 1001);
    (void)out();
  }
  // SYN-RECEIVED from the peer's SYN; our SYN-ACK sent.
  void syn_received() {
    tcp::segment syn;
    syn.flags = tcp::flag::syn;
    syn.sequence = tcp::seq{5000};
    syn.window = 8192;
    syn.mss = 1000;
    c.open_passive(syn, {1000}, now, 0);
    (void)out();
  }
  // 100 bytes sent at 1001, not acknowledged.
  void data_in_flight() {
    active();
    c.write(std::span(zeros, 100));
    (void)out();
  }
  // FIN-WAIT-1: our FIN at 1001, not acknowledged.
  void fin_wait_1() {
    active();
    c.shutdown_write();
    (void)out();
  }
  // LAST-ACK: the peer's FIN taken (RCV.NXT 5002), our FIN at 1001 sent.
  void last_ack() {
    active();
    in(tcp::flag::fin | tcp::flag::ack, 5001, 1001);
    (void)out();
    c.shutdown_write();
    (void)out();
  }
};

bool is(const tcp::segment& s, std::uint8_t flags) { return s.flags == flags; }
std::size_t count(const std::vector<tcp::segment>& v, std::uint8_t flags) {
  return static_cast<std::size_t>(
      std::count_if(v.begin(), v.end(), [&](const tcp::segment& s) { return is(s, flags); }));
}
constexpr std::uint8_t SYN = tcp::flag::syn, ACK = tcp::flag::ack, RST = tcp::flag::rst,
                       FIN = tcp::flag::fin;
} // namespace

// Active open.
TEST_CASE("tcp: peer: active open the peer accepts is acknowledged and established") {
  scripted p;
  p.c.open_active({1000}, p.now, 0);
  auto syn = p.out();
  REQUIRE(syn.size() == 1u);
  CHECK(is(syn[0], SYN));
  p.in(SYN | ACK, 5000, 1001);
  auto ack = p.out();
  REQUIRE(ack.size() == 1u);
  CHECK(is(ack[0], ACK));
  CHECK(ack[0].acknowledgment == tcp::seq{5001});
  CHECK(p.c.current() == tcp::state::established);
}
TEST_CASE("tcp: peer: active open the peer refuses fails with connection refused") {
  scripted p;
  p.c.open_active({1000}, p.now, 0);
  (void)p.out();
  p.in(RST | ACK, 0, 1001);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_refused);
  CHECK(p.out().empty()); // no answer to a RST
}
TEST_CASE("tcp: peer: a SYN-ACK after our SYN retransmission still establishes") {
  scripted p;
  p.c.open_active({1000}, p.now, 0);
  (void)p.out();
  auto resent = p.wait(milliseconds(1500)); // the 1 s RTO fired once
  REQUIRE(count(resent, SYN) == 1u);
  p.in(SYN | ACK, 5000, 1001);
  CHECK(p.c.current() == tcp::state::established);
  CHECK(p.wait(seconds(10)).size() == 1u); // the ACK of the SYN-ACK, no more SYNs
}
TEST_CASE("tcp: peer: a duplicate SYN-ACK when established is acknowledged again, no more") {
  scripted p;
  p.active();
  p.in(SYN | ACK, 5000, 1001);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], ACK));
  CHECK(v[0].acknowledgment == tcp::seq{5001});
  CHECK(p.c.current() == tcp::state::established);
  CHECK(!p.c.error().has_value());
}

// Passive open.
TEST_CASE("tcp: peer: passive open the peer accepts is established") {
  scripted p;
  p.syn_received();
  p.in(ACK, 5001, 1001);
  CHECK(p.c.current() == tcp::state::established);
  CHECK(p.out().empty());
}
TEST_CASE("tcp: peer: passive open the peer resets is refused, not reset") {
  scripted p;
  p.syn_received();
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_refused);
  CHECK(p.out().empty());
}
TEST_CASE("tcp: peer: the ACK after our SYN-ACK retransmission still establishes") {
  scripted p;
  p.syn_received();
  auto resent = p.wait(milliseconds(1500));
  REQUIRE(count(resent, SYN | ACK) == 1u);
  p.in(ACK, 5001, 1001);
  CHECK(p.c.current() == tcp::state::established);
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: a retransmitted SYN in SYN-RECEIVED gets the SYN-ACK again") {
  scripted p;
  p.syn_received();
  p.in(SYN, 5000, 0);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], SYN | ACK));
  CHECK(v[0].sequence == tcp::seq{1000});
  CHECK(p.c.current() == tcp::state::syn_received);
}
TEST_CASE("tcp: peer: an unanswered SYN-ACK is retried, then the connection times out") {
  scripted p;
  p.syn_received();
  auto v = p.wait(seconds(600));
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::timed_out);
  CHECK_EQ(count(v, SYN | ACK), 7u); // max_syn_retransmissions
}

// Data.
TEST_CASE("tcp: peer: acknowledged data leaves the send buffer and is not resent") {
  scripted p;
  p.data_in_flight();
  p.in(ACK, 5001, 1101);
  CHECK_EQ(p.c.unsent_or_unacked(), 0u);
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: a reset in answer to data fails the connection with reset") {
  scripted p;
  p.data_in_flight();
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_reset);
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: an ACK after the retransmission ends retransmitting") {
  scripted p;
  p.data_in_flight();
  auto resent = p.next_timer();
  CHECK_EQ(p.c.stats().retransmissions, 1u);
  REQUIRE(!resent.empty());
  p.in(ACK, 5001, 1101);
  CHECK_EQ(p.c.unsent_or_unacked(), 0u);
  CHECK(p.wait(seconds(30)).empty());
  CHECK_EQ(p.c.stats().retransmissions, 1u);
}
TEST_CASE("tcp: an ACK sent while retransmitting carries the highest sequence number sent") {
  // After a timeout the connection resends from SND.UNA. Its ACKs must still be numbered
  // at the highest byte sent: one numbered below the peer's RCV.NXT is unacceptable there
  // and its acknowledgment discarded (two such peers dropped each other's ACKs until both
  // timed out). The peer here received all 3000 bytes; their ACK was lost.
  scripted p;
  p.active();
  p.c.write(std::span(zeros, 3000));
  REQUIRE(p.out().size() == 3u); // 1001..4001
  auto resent = p.next_timer();
  REQUIRE(!resent.empty());
  CHECK(resent[0].sequence == tcp::seq{1001});
  p.in(ACK, 5101, 1001, 100); // out of order: acknowledged at once
  auto v = p.out();
  REQUIRE(!v.empty());
  const auto& ack = v.back();
  CHECK(ack.acknowledgment == tcp::seq{5001});
  CHECK(ack.sequence == tcp::seq{4001});
}

TEST_CASE("tcp: an abort while retransmitting resets at the highest sequence number sent") {
  scripted p;
  p.active();
  p.c.write(std::span(zeros, 3000));
  (void)p.out();
  (void)p.next_timer();
  p.c.abort();
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], RST | ACK));
  CHECK(v[0].sequence == tcp::seq{4001}); // the peer's RCV.NXT: an exact reset (RFC 5961)
}

TEST_CASE("tcp: peer: a repeated ACK changes nothing and sends nothing") {
  scripted p;
  p.data_in_flight();
  p.in(ACK, 5001, 1101);
  p.in(ACK, 5001, 1101);
  CHECK(p.out().empty());
  CHECK(p.c.current() == tcp::state::established);
  CHECK_EQ(p.c.stats().retransmissions, 0u);
}

// Our FIN, first (FIN-WAIT-1).
TEST_CASE("tcp: peer: our FIN acknowledged moves to FIN-WAIT-2, the peer's FIN to TIME-WAIT") {
  scripted p;
  p.fin_wait_1();
  p.in(ACK, 5001, 1002);
  CHECK(p.c.current() == tcp::state::fin_wait_2);
  p.in(FIN | ACK, 5001, 1002);
  CHECK(p.c.current() == tcp::state::time_wait);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(v[0].acknowledgment == tcp::seq{5002});
}
TEST_CASE("tcp: peer: a reset in FIN-WAIT-1 closes the connection") {
  scripted p;
  p.fin_wait_1();
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: our FIN acknowledged after its retransmission moves to FIN-WAIT-2") {
  scripted p;
  p.fin_wait_1();
  auto resent = p.next_timer();
  REQUIRE(count(resent, FIN | ACK) == 1u);
  p.in(ACK, 5001, 1002);
  CHECK(p.c.current() == tcp::state::fin_wait_2);
}
TEST_CASE("tcp: peer: an unanswered FIN is retried, then the connection times out") {
  scripted p;
  p.fin_wait_1();
  auto v = p.wait(seconds(1800));
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::timed_out);
  CHECK_EQ(count(v, FIN | ACK), 12u); // max_retransmissions
}
TEST_CASE("tcp: peer: a FIN repeated in TIME-WAIT is acknowledged and restarts 2 MSL") {
  scripted p;
  p.fin_wait_1();
  p.in(FIN | ACK, 5001, 1002); // FIN-WAIT-1 straight to TIME-WAIT
  (void)p.out();
  REQUIRE(p.c.current() == tcp::state::time_wait);
  (void)p.wait(seconds(50));
  p.in(FIN | ACK, 5001, 1002); // our ACK was lost: the peer sends its FIN again
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(is(v[0], ACK));
  CHECK(v[0].acknowledgment == tcp::seq{5002});
  (void)p.wait(seconds(50)); // 100 s after entering, 50 after the repeat
  CHECK(p.c.current() == tcp::state::time_wait);
  (void)p.wait(seconds(11));
  CHECK(p.c.finished());
  CHECK(!p.c.error().has_value());
}

// Our FIN, second (LAST-ACK).
TEST_CASE("tcp: peer: our FIN acknowledged in LAST-ACK closes cleanly") {
  scripted p;
  p.last_ack();
  REQUIRE(p.c.current() == tcp::state::last_ack);
  p.in(ACK, 5002, 1002);
  CHECK(p.c.finished());
  CHECK(!p.c.error().has_value());
}
TEST_CASE("tcp: peer: a reset in LAST-ACK closes the connection") {
  scripted p;
  p.last_ack();
  p.in(RST, 5002, 0);
  CHECK(p.c.finished());
  CHECK(p.wait(seconds(10)).empty());
}
TEST_CASE("tcp: peer: the ACK after our FIN's retransmission in LAST-ACK closes cleanly") {
  scripted p;
  p.last_ack();
  auto resent = p.next_timer();
  REQUIRE(count(resent, FIN | ACK) == 1u);
  p.in(ACK, 5002, 1002);
  CHECK(p.c.finished());
  CHECK(!p.c.error().has_value());
}
TEST_CASE("tcp: peer: a FIN repeated in CLOSE-WAIT is acknowledged again") {
  scripted p;
  p.active();
  p.in(FIN | ACK, 5001, 1001);
  (void)p.out();
  REQUIRE(p.c.current() == tcp::state::close_wait);
  p.in(FIN | ACK, 5001, 1001);
  auto v = p.out();
  REQUIRE(v.size() == 1u);
  CHECK(v[0].acknowledgment == tcp::seq{5002});
  CHECK(p.c.current() == tcp::state::close_wait);
}
TEST_CASE("tcp: peer: an unanswered FIN in LAST-ACK is retried, then the connection times out") {
  scripted p;
  p.last_ack();
  auto v = p.wait(seconds(1800));
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::timed_out);
  CHECK_EQ(count(v, FIN | ACK), 12u);
}

// Keep-alive.
namespace {
tcp::config keepalive_config() {
  auto ka = test_config();
  ka.keepalive = true;
  ka.keepalive_idle = seconds(10);
  ka.keepalive_interval = seconds(1);
  ka.keepalive_probes = 3;
  return ka;
}
} // namespace
TEST_CASE("tcp: peer: an answered keep-alive probe keeps the connection, idle timer restarted") {
  scripted p(keepalive_config());
  p.active();
  auto v = p.wait(seconds(10));
  REQUIRE(v.size() == 1u); // the probe
  p.in(ACK, 5001, 1001);
  CHECK(p.wait(seconds(9)).empty()); // a full idle period again before the next
  CHECK(p.c.current() == tcp::state::established);
}
TEST_CASE("tcp: peer: a reset in answer to a keep-alive probe fails the connection") {
  scripted p(keepalive_config());
  p.active();
  (void)p.wait(seconds(10));
  p.in(RST, 5001, 0);
  CHECK(p.c.finished());
  CHECK(p.c.error() == io::error::connection_reset);
}
TEST_CASE("tcp: peer: an answer to the second keep-alive probe keeps the connection") {
  scripted p(keepalive_config());
  p.active();
  auto v = p.wait(seconds(11) + milliseconds(500)); // the probe and one repeat
  REQUIRE(v.size() == 2u);
  p.in(ACK, 5001, 1001);
  (void)p.wait(seconds(5));
  CHECK(p.c.current() == tcp::state::established);
  CHECK(!p.c.error().has_value());
}
TEST_CASE("tcp: peer: two answers to one keep-alive probe change nothing") {
  scripted p(keepalive_config());
  p.active();
  (void)p.wait(seconds(10));
  p.in(ACK, 5001, 1001);
  p.in(ACK, 5001, 1001);
  CHECK(p.out().empty());
  CHECK(p.c.current() == tcp::state::established);
}

// --- The accepted deviations of decision 0022, each as the record describes it ----------

TEST_CASE("tcp: deviation: the initial window is 10 segments, and initial_window sets it") {
  for (const std::uint32_t iw : {10u, 4u}) {
    tcp::config cfg = test_config(); // MSS 1000
    cfg.initial_window = iw;
    harness h(cfg, cfg, 32768, 32768, 32768);
    h.connect();
    CHECK_EQ(h.c[0].cwnd(), iw * 1000u);
    h.w.on_way.clear();
    const auto before = h.data_segments[0];
    const auto data = pattern(20000, 5);
    h.c[0].write(data);
    h.flush(0); // the first flight, before any ACK
    CHECK_EQ(h.data_segments[0] - before, std::uint64_t{iw});
  }
}

TEST_CASE("tcp: deviation: the RTO floor is 200 ms, and rto_min sets it") {
  for (const auto floor : {milliseconds(200), milliseconds(50)}) {
    tcp::config cfg = test_config();
    cfg.rto_min = floor;
    scripted p(cfg);
    p.active(); // an RTT sample of zero from the handshake
    p.c.write(std::span(zeros, 100));
    const instant sent = p.now;
    REQUIRE(p.out().size() == 1u);
    CHECK((p.c.next_deadline() - sent) == floor);
  }
}

TEST_CASE("tcp: deviation: TIME-WAIT lasts 2 MSL, 60 s (MSL 30 s)") {
  scripted p;
  p.active();
  p.c.shutdown_write();
  (void)p.out();
  p.in(FIN | ACK, 5001, 1002); // acknowledges our FIN and closes theirs
  (void)p.out();
  REQUIRE(p.c.current() == tcp::state::time_wait);
  (void)p.wait(seconds(60) - nanoseconds(1));
  CHECK(p.c.current() == tcp::state::time_wait);
  (void)p.wait(nanoseconds(1));
  CHECK(p.c.current() == tcp::state::closed);
}

TEST_CASE("tcp: deviation: ICMP unreachable is a soft error once synchronized") {
  // In SYN-SENT a hard error aborts (tested at the stack level, RFC 5927); established,
  // the same error is only remembered and reported if the connection times out.
  scripted p;
  p.data_in_flight();
  CHECK(p.c.on_icmp_error(io::error::connection_refused, true, tcp::seq{1001}));
  CHECK(p.c.current() == tcp::state::established);
  CHECK(!p.c.error().has_value());
  // The retransmissions go unanswered until the connection gives up.
  for (int i = 0; i < 64 && p.c.current() != tcp::state::closed; ++i)
    (void)p.next_timer();
  REQUIRE(p.c.current() == tcp::state::closed);
  CHECK(p.c.error() == io::error::connection_refused); // not timed_out
}

// --- phase 7 review: pushes, FINs and probes at a closed window --------------------------

namespace {
// A passive connection that sent `n` bytes, all acknowledged by a peer that then closed
// its window: what remains is held for the persist timer.
struct zero_window_sender {
  tcp::config cfg{};
  std::vector<std::byte> rx = std::vector<std::byte>(8192), tx = std::vector<std::byte>(8192);
  tcp::connection c;
  instant now{};
  std::uint32_t acked = 0;
  explicit zero_window_sender(std::size_t n) {
    cfg.mss = 1000;
    cfg.nodelay = false; // a push is about what Nagle's algorithm holds
    c.reset(rx, tx, cfg);
    tcp::segment syn;
    syn.flags = tcp::flag::syn;
    syn.sequence = {100};
    syn.window = 65535;
    syn.mss = 1000;
    c.open_passive(syn, {5000}, now, 0);
    (void)c.next_output(now);
    peer_ack(3000);
    std::vector<std::byte> data(n, std::byte{'x'});
    c.write(data);
    while (auto o = c.next_output(now))
      acked += static_cast<std::uint32_t>(o->payload_length);
    now = now + milliseconds(10);
    peer_ack(0); // everything acknowledged, window closed
    while (c.next_output(now)) {
    }
  }
  void peer_ack(std::uint16_t window) {
    tcp::segment a;
    a.flags = tcp::flag::ack;
    a.sequence = {101};
    a.acknowledgment = {5001 + acked};
    a.window = window;
    c.on_segment(a, now);
  }
  // Runs timers until `end`; `answer` makes the peer ACK each probe (window still 0).
  bool rst_sent = false;
  void run_until(instant end, bool answer) {
    while (now < end && c.current() != tcp::state::closed) {
      const instant t = c.next_deadline();
      if (t == instant::max() || t > end)
        break;
      now = t;
      c.on_timer(now);
      bool probed = false;
      while (auto o = c.next_output(now)) {
        rst_sent |= (o->seg.flags & tcp::flag::rst) != 0;
        probed |= o->payload_length > 0 || (o->seg.flags & tcp::flag::fin) != 0;
      }
      if (answer && probed && c.current() != tcp::state::closed)
        peer_ack(0);
    }
  }
};
} // namespace

// Phase 7 review: a push is spent when everything written before it has been sent, by
// whatever path gets SND.NXT there; it used to be cleared only on the ordinary send path,
// so a later small write went out unheld by Nagle.
TEST_CASE("tcp: a push spent by a zero-window probe does not push later writes") {
  zero_window_sender z(1000);
  const std::vector<std::byte> one(1, std::byte{'p'});
  REQUIRE(z.c.write(one) == 1u);
  z.c.push();
  REQUIRE(!z.c.next_output(z.now).has_value()); // the window is closed: held
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  z.now = t;
  z.c.on_timer(t);
  const auto probe = z.c.next_output(z.now);
  REQUIRE(probe.has_value());
  REQUIRE(probe->payload_length == 1u); // the pushed byte, as the probe
  z.acked += 1;
  z.peer_ack(8000);
  // 1500 bytes: a full segment goes; the 500-byte tail is held behind it (Nagle), unless
  // the stale push sends it.
  const std::vector<std::byte> more(1500, std::byte{'s'});
  REQUIRE(z.c.write(more) == 1500u);
  const auto first = z.c.next_output(z.now);
  REQUIRE(first.has_value());
  CHECK_EQ(first->payload_length, 1000u);
  CHECK(!z.c.next_output(z.now).has_value()); // the push was spent
}

// Phase 7 review: a FIN with no data to ride on went out at once whatever the peer's
// window, outside a closed one, and its RTO counted the peer's refusals as losses.
TEST_CASE("tcp: a FIN with no room in a closed window waits for the persist timer") {
  zero_window_sender z(1000); // everything acknowledged, window closed
  z.c.shutdown_write();
  CHECK(!z.c.next_output(z.now).has_value()); // not sent outside the window
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  CHECK(t - z.now >= milliseconds(200)); // the persist timer, not at once
  z.now = t;
  z.c.on_timer(t);
  const auto fin = z.c.next_output(z.now);
  REQUIRE(fin.has_value());
  CHECK((fin->seg.flags & tcp::flag::fin) != 0);
  CHECK_EQ(fin->payload_length, 0u);
  CHECK_EQ(z.c.stats().window_probes, 1u); // sent as the probe
  CHECK_EQ(z.c.stats().retransmissions, 0u);
  z.acked += 1; // the peer accepts the FIN at its closed window (as Linux and vtr do)
  z.peer_ack(0);
  CHECK(z.c.current() == tcp::state::fin_wait_2);
}

TEST_CASE("tcp: a FIN probe the peer never answers ends in a reset (R2), not a loop") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  while (z.c.next_output(z.now)) {
  }
  z.run_until(z.now + seconds(24 * 3600), false);
  REQUIRE(z.c.current() == tcp::state::closed);
  CHECK(z.c.error() == io::error::timed_out);
  CHECK(z.rst_sent);
  CHECK(z.c.stats().window_probes >= 2u);  // the FIN went again at each expiry
  CHECK(z.c.stats().window_probes <= 13u); // max_retransmissions probes, then reset
}

TEST_CASE("tcp: a FIN probe answered with the window still closed is resent at the next expiry") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  REQUIRE(!z.c.next_output(z.now).has_value()); // arms the persist timer
  for (int i = 1; i <= 3; ++i) {
    const instant t = z.c.next_deadline();
    REQUIRE(t != instant::max());
    z.now = t;
    z.c.on_timer(t);
    const auto fin = z.c.next_output(z.now);
    REQUIRE(fin.has_value());
    CHECK((fin->seg.flags & tcp::flag::fin) != 0);
    z.peer_ack(0); // the peer refuses it: acknowledges nothing new, window 0
  }
  CHECK_EQ(z.c.stats().window_probes, 3u);
  CHECK(z.c.current() == tcp::state::fin_wait_1); // answered probes never time it out
  z.peer_ack(4000); // the window opens: the FIN goes at once, under the RTO
  const auto fin = z.c.next_output(z.now);
  REQUIRE(fin.has_value());
  CHECK((fin->seg.flags & tcp::flag::fin) != 0);
}

// M3 review M3N-1: a FIN probe lost on the way, then a window update opening the window,
// left the FIN outstanding with no RTO and no persist timer: FIN-WAIT-1 for good.
TEST_CASE("tcp: a lost FIN probe is resent when the window opens") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  REQUIRE(!z.c.next_output(z.now).has_value());
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  z.now = t;
  z.c.on_timer(t);
  const auto lost = z.c.next_output(z.now); // the FIN probe, dropped on the wire
  REQUIRE(lost.has_value());
  REQUIRE((lost->seg.flags & tcp::flag::fin) != 0);
  z.peer_ack(4000); // a window update: ACK = SND.UNA, the window open
  auto fin = z.c.next_output(z.now);
  if (!fin) { // at the latest when a timer expires
    const instant d = z.c.next_deadline();
    REQUIRE(d != instant::max());
    z.now = d;
    z.c.on_timer(d);
    fin = z.c.next_output(z.now);
  }
  REQUIRE(fin.has_value());
  CHECK((fin->seg.flags & tcp::flag::fin) != 0);
  z.acked += 1;
  z.peer_ack(4000);
  CHECK(z.c.current() == tcp::state::fin_wait_2);
}

// M3 review M3N-13: a FIN probe the host could not send (no transmit buffer) goes again.
TEST_CASE("tcp: a FIN probe the host could not send goes again") {
  zero_window_sender z(1000);
  z.c.shutdown_write();
  REQUIRE(!z.c.next_output(z.now).has_value());
  const instant t = z.c.next_deadline();
  REQUIRE(t != instant::max());
  z.now = t;
  z.c.on_timer(t);
  const auto refused = z.c.next_output(z.now);
  REQUIRE(refused.has_value());
  REQUIRE((refused->seg.flags & tcp::flag::fin) != 0);
  z.c.not_sent(*refused);
  const auto again = z.c.next_output(z.now); // at once, not at the next persist expiry
  REQUIRE(again.has_value());
  CHECK((again->seg.flags & tcp::flag::fin) != 0);
}

namespace {
// A passive connection with a 2000-byte receive ring that the peer has filled: our
// window is zero. Returns the peer's next sequence number.
struct full_receiver {
  tcp::config cfg{};
  std::vector<std::byte> rx = std::vector<std::byte>(2000), tx = std::vector<std::byte>(8192);
  std::vector<std::byte> data = std::vector<std::byte>(1000, std::byte{1});
  tcp::connection c;
  instant now{};
  full_receiver() {
    cfg.mss = 1000;
    c.reset(rx, tx, cfg);
    tcp::segment syn;
    syn.flags = tcp::flag::syn;
    syn.sequence = {100};
    syn.window = 65535;
    syn.mss = 1000;
    c.open_passive(syn, {5000}, now, 0);
    (void)c.next_output(now);
    c.on_segment(peer(101), now);
    for (std::uint32_t i = 0; i < 2; ++i) {
      tcp::segment d = peer(101 + 1000 * i);
      d.payload = data;
      c.on_segment(d, now);
      while (c.next_output(now)) {
      }
    }
    now = now + seconds(1);
  }
  static tcp::segment peer(std::uint32_t seq) {
    tcp::segment a;
    a.flags = tcp::flag::ack;
    a.sequence = {seq};
    a.acknowledgment = {5001};
    a.window = 65535;
    return a;
  }
};
} // namespace

TEST_CASE("tcp: a window probe at a zero receive window is answered with the window") {
  // RFC 9293 3.10.7.4, RFC 1122 4.2.2.17. Before, it was dropped without an ACK.
  full_receiver f;
  REQUIRE(f.c.readable_bytes() == 2000u); // the ring is full: the window is zero
  tcp::segment p = full_receiver::peer(2101);
  p.payload = std::span(f.data).first(1);
  f.c.on_segment(p, f.now);
  auto o = f.c.next_output(f.now);
  REQUIRE(o.has_value());
  CHECK_EQ(o->seg.acknowledgment.v, 2101u); // the probe byte is not taken
  CHECK_EQ(o->seg.window, 0u);
  CHECK_EQ(f.c.readable_bytes(), 2000u);
}

TEST_CASE("tcp: a FIN at a zero receive window is accepted and acknowledged") {
  full_receiver f;
  tcp::segment fin = full_receiver::peer(2101);
  fin.flags = tcp::flag::fin | tcp::flag::ack;
  f.c.on_segment(fin, f.now);
  CHECK(f.c.current() == tcp::state::close_wait);
  bool acked = false;
  while (auto o = f.c.next_output(f.now))
    acked |= o->seg.acknowledgment.v == 2102u;
  CHECK(acked);
  CHECK_EQ(f.c.readable_bytes(), 2000u); // the data before it is still there to read
}

TEST_CASE("tcp: a peer that stops answering zero-window probes is reset (R2), even orphaned") {
  // Before: probes were never counted, so a closed (orphaned) connection stayed in
  // FIN-WAIT-1 probing every 60 s forever, holding its slot.
  zero_window_sender z(6000);
  z.now = z.now + seconds(30);
  z.c.shutdown_write();
  z.c.orphan(z.now);
  while (z.c.next_output(z.now)) {
  }
  z.run_until(z.now + seconds(24 * 3600), false);
  REQUIRE(z.c.current() == tcp::state::closed);
  CHECK(z.c.error() == io::error::timed_out);
  CHECK(z.rst_sent);
  CHECK(z.c.stats().window_probes <= 13u); // max_retransmissions (12) probes, then reset
}

TEST_CASE("tcp: a zero window the peer keeps answering stays open (RFC 1122 4.2.2.17)") {
  zero_window_sender z(6000);
  z.run_until(z.now + seconds(24 * 3600), true);
  CHECK(z.c.current() == tcp::state::established);
  CHECK(z.c.stats().window_probes > 100u); // a day of probes, one a minute
  // The window opens: the held data goes.
  z.peer_ack(3000);
  bool sent = false;
  while (auto o = z.c.next_output(z.now))
    sent |= o->payload_length > 0;
  CHECK(sent);
}

#if VTR_TCP_SACK
namespace {
// The ACKs `s` sends in the next 300 ms (delayed ones included).
std::vector<tcp::segment> acks(scripted& s) { return s.wait(milliseconds(300)); }
using blist = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
blist blocks(const tcp::segment& g) {
  blist v;
  for (unsigned i = 0; i < g.sack_count; ++i)
    v.emplace_back(g.sack[i].begin.v, g.sack[i].end.v);
  return v;
}
} // namespace

TEST_CASE("tcp: D-SACK: data received twice below RCV.NXT is reported once, first "
          "(RFC 2883 4.1.1)") {
  scripted s;
  s.sack = true;
  s.active();
  s.in(ACK, 5001, 1001, 100);
  REQUIRE(!acks(s).empty());
  s.in(ACK, 5001, 1001, 100); // all of it again: the acceptability test drops it
  auto v = acks(s);
  REQUIRE(v.size() == 1u);
  CHECK_EQ(v[0].acknowledgment, tcp::seq{5101});
  CHECK(blocks(v[0]) == (blist{{5001, 5101}}));
  s.in(ACK, 5101, 1001, 100); // new data: no D-SACK again
  v = acks(s);
  REQUIRE(!v.empty());
  CHECK_EQ(v.back().sack_count, 0u);
}

TEST_CASE("tcp: D-SACK: a duplicate inside what was taken is reported, not all of it") {
  scripted s;
  s.sack = true;
  s.active();
  s.in(ACK, 5001, 1001, 300);
  (void)acks(s);
  s.in(ACK, 5101, 1001, 100);
  auto v = acks(s);
  REQUIRE(v.size() == 1u);
  CHECK(blocks(v[0]) == (blist{{5101, 5201}}));
}

TEST_CASE("tcp: D-SACK: the old part of a segment partly received before is reported") {
  scripted s;
  s.sack = true;
  s.active();
  s.in(ACK, 5001, 1001, 100);
  (void)acks(s);
  s.in(ACK, 5051, 1001, 100); // 5051..5101 again, 5101..5151 new
  auto v = acks(s);
  REQUIRE(!v.empty());
  CHECK_EQ(v[0].acknowledgment, tcp::seq{5151});
  CHECK(blocks(v[0]) == (blist{{5051, 5101}}));
  // A segment repeating data in two places reports the first (RFC 2883 4).
  s.in(ACK, 5251, 1001, 50); // held: [5251, 5301)
  (void)acks(s);
  s.in(ACK, 5101, 1001, 180); // 5101..5151 again, 5151..5251 new, 5251..5281 again
  v = acks(s);
  REQUIRE(!v.empty());
  CHECK_EQ(v[0].acknowledgment, tcp::seq{5301});
  CHECK(blocks(v[0]) == (blist{{5101, 5151}}));
}

TEST_CASE("tcp: D-SACK: a duplicate in a held range comes first, then that range, then the "
          "others (RFC 2883 4.1.2)") {
  scripted s;
  s.sack = true;
  s.active();
  s.in(ACK, 5201, 1001, 100);
  auto v = acks(s);
  REQUIRE(!v.empty());
  CHECK(blocks(v.back()) == (blist{{5201, 5301}}));
  s.in(ACK, 5401, 1001, 100);
  v = acks(s);
  REQUIRE(!v.empty());
  CHECK(blocks(v.back()) == (blist{{5401, 5501}, {5201, 5301}}));
  s.in(ACK, 5221, 1001, 50); // inside the first range
  v = acks(s);
  REQUIRE(v.size() == 1u);
  CHECK(blocks(v[0]) == (blist{{5221, 5271}, {5201, 5301}, {5401, 5501}}));
  s.in(ACK, 5001, 1001, 200); // the hole filled
  v = acks(s);
  REQUIRE(!v.empty());
  CHECK_EQ(v.back().acknowledgment, tcp::seq{5301});
  CHECK(blocks(v.back()) == (blist{{5401, 5501}}));
}

TEST_CASE("tcp: D-SACK: no blocks without SACK, and none for a pure ACK received twice") {
  scripted s;
  s.active(); // the peer did not permit SACK
  s.in(ACK, 5001, 1001, 100);
  (void)acks(s);
  s.in(ACK, 5001, 1001, 100);
  auto v = acks(s);
  REQUIRE(!v.empty());
  CHECK_EQ(v[0].sack_count, 0u);
  scripted t;
  t.sack = true;
  t.active();
  t.in(ACK, 5001, 1001, 0);
  t.in(ACK, 5001, 1001, 0);
  for (const auto& g : acks(t))
    CHECK_EQ(g.sack_count, 0u);
}
#endif
