// tcp_test: what was received and nobody has read, in buffers from a pool (receive_buffer.hpp),
// and the window that follows the reader (io::receive_window). The scaffolding and the list of
// files are in tcp_test.hpp.
#include "tcp_test.hpp"

#include <vtr/testing/panics.hpp>

namespace {

constexpr std::uint32_t buffer = 256;
constexpr std::uint32_t in_each = buffer - 3 * sizeof(void*) - 16; // the head of each

// The number of buffers that are lent.
std::size_t held(const buffer_pool& pool) { return pool.in_use(); }

// One end, and a stranger who sends it what a case asks for.
struct receiver {
  paged_buffer_pool<> pool;
  std::vector<std::byte> sends = std::vector<std::byte>(4096);
  tcp::connection conn;
  instant now{};
  tcp::seq first{};           // the number of the stranger's first byte
  std::vector<std::byte> all; // what the stranger sends, by its place

  explicit receiver(tcp::config cfg = test_config(), [[maybe_unused]] bool sack = false,
                    std::uint32_t start = 0xffff'f000u, duration round_trip = {},
                    std::uint32_t pooled = buffer)
      : pool(pooled), first{start + 1}, all(pattern(1 << 20, 3)) {
    conn.reset(pool, sends, cfg);
    tcp::segment syn;
    syn.flags = tcp::flag::syn;
    syn.sequence = {start};
    syn.window = 65535;
    syn.wscale = 0;
#if VTR_TCP_SACK
    syn.sack_permitted = sack;
#endif
    conn.open_passive(syn, {5000}, now, 0);
    (void)conn.next_output(now);
    now = now + round_trip;
    send(0, 0);
    VTR_ASSERT(conn.current() == tcp::state::established);
  }
  // Bytes `at` to `at + n` come, and the answers leave.
  void send(std::uint32_t at, std::uint32_t n, std::uint8_t more = 0) {
    tcp::segment s;
    s.flags = static_cast<std::uint8_t>(tcp::flag::ack | more);
    s.sequence = first + at;
    s.acknowledgment = {5001};
    s.window = 65535;
    s.payload = std::span(all).subspan(at % all.size(), n); // again from its start after 1 MiB
    conn.on_segment(s, now);
    answer();
  }
  // The last segment that leaves now, and how many do.
  std::optional<tcp::segment> last;
  std::uint32_t edge = 1000; // the stranger may send as many of `all`
  int answer() {
    int count = 0;
    while (const auto o = conn.next_output(now)) {
      last = o->seg;
      edge = std::max(edge, static_cast<std::uint32_t>(last->acknowledgment - first) +
                                (std::uint32_t{last->window} << conn.receive_shift()));
      ++count;
    }
    return count;
  }
  // Time goes by, and what is due leaves.
  void pass(duration time) {
    now = now + time;
    if (conn.next_deadline() <= now)
      conn.on_timer(now);
    answer();
  }
  // Reads `n` bytes at most; true when they are the stream's from `at` on.
  bool reads(std::uint32_t at, std::uint32_t n) {
    std::vector<std::byte> out(n);
    return conn.read(out) == n && std::ranges::equal(out, std::span(all).subspan(at, n));
  }
};

} // namespace

TEST_CASE("tcp: a quiet connection holds no receive buffer, and one that was read none again") {
  receiver r;
  CHECK_EQ(held(r.pool), 0u);
  r.send(0, 1000);
  CHECK_EQ(held(r.pool), (1000 + in_each - 1) / in_each);
  CHECK(r.reads(0, 999));
  CHECK_EQ(held(r.pool), 1u);
  CHECK(r.reads(999, 1));
  CHECK_EQ(held(r.pool), 0u);
  r.send(1000, in_each); // it begins a buffer of its own, and fills it
  CHECK_EQ(held(r.pool), 1u);
  CHECK(r.reads(1000, in_each));
  CHECK_EQ(held(r.pool), 0u);
}

TEST_CASE("tcp: bytes for a waiting reader take no buffer, only what it has no room for") {
  receiver r;
  std::byte room[100];
  r.conn.offer_sink(room);
  r.send(0, 60);
  CHECK_EQ(held(r.pool), 0u);
  CHECK_EQ(r.conn.sunk(), 60u);
  r.send(60, 60);
  CHECK_EQ(held(r.pool), 1u);
  CHECK_EQ(r.conn.take_sunk(), 100u);
  CHECK(r.reads(100, 20));
  CHECK_EQ(held(r.pool), 0u);
}

TEST_CASE("tcp: single bytes are packed: a window of them takes a window's buffers") {
  receiver r(receiving(4000));
  for (std::uint32_t at = 0; at < 4000; ++at)
    r.send(at, 1);
  CHECK_EQ(r.conn.readable_bytes(), 4000u);
  CHECK_EQ(held(r.pool), (4000 + in_each - 1) / in_each);
  r.send(4000, 1); // the window is shut
  CHECK_EQ(r.conn.readable_bytes(), 4000u);
  CHECK(r.reads(0, 4000));
  CHECK_EQ(held(r.pool), 0u);
}

TEST_CASE("tcp: one byte in each buffer's stretch takes a buffer for each range kept") {
  for (const bool sack : {false, true}) {
    receiver r(receiving(40 * in_each), sack);
    // From far to near: without SACK each new range pushes the farthest out.
    for (std::uint32_t i = 39; i > 0; --i)
      r.send(i * in_each, 1);
    CHECK_EQ(held(r.pool), 4u);
    CHECK_EQ(r.conn.readable_bytes(), 0u);
    // From near to far the farther ones are not taken at all.
    for (std::uint32_t i = 1; i < 40; ++i)
      r.send(i * in_each + 100, 1);
    CHECK(held(r.pool) <= 4u);
    if (!sack) { // the nearest four are there: two bytes in each of the first two stretches
      r.send(0, 2 * in_each);
      r.send(2 * in_each + 1, 99);
      CHECK_EQ(r.conn.readable_bytes(), 2 * in_each + 101);
    }
    r.conn.abort();
    r.conn.drop_unread();
    CHECK_EQ(held(r.pool), 0u);
  }
}

TEST_CASE("tcp: bytes behind a gap that come again are not copied again") {
  receiver r;
  const std::vector<std::byte> sent = r.all;
  r.send(1000, 300);
  std::ranges::fill(r.all, std::byte{0}); // other bytes under the same numbers show a copy
  r.send(1000, 300);
  r.all = sent;
  r.send(0, 1000);
  CHECK(r.reads(0, 1300));
}

TEST_CASE("tcp: every end of a connection gives the receive buffers back at the right time") {
  const auto with_a_gap = [](receiver& r) {
    r.send(0, 300);
    r.send(1000, 300);
    REQUIRE(held(r.pool) >= 3u);
  };
  {
    receiver r; // the peer ends: what it sent before stays
    with_a_gap(r);
    r.send(300, 700);
    r.send(1300, 0, tcp::flag::fin);
    CHECK(r.conn.eof());
    CHECK(r.reads(0, 1300));
    CHECK_EQ(held(r.pool), 0u);
  }
  {
    receiver r; // the peer resets: the same, until nobody can read it
    with_a_gap(r);
    r.send(300, 0, tcp::flag::rst);
    REQUIRE(r.conn.finished());
    CHECK(r.reads(0, 100));
    CHECK(held(r.pool) >= 2u);
    r.conn.drop_unread();
    CHECK_EQ(held(r.pool), 0u);
    CHECK_EQ(r.conn.readable_bytes(), 0u);
  }
  {
    receiver r; // the program closes with unread bytes: a reset, and nothing stays
    with_a_gap(r);
    r.conn.orphan(r.now);
    CHECK_EQ(held(r.pool), 0u);
  }
  {
    receiver r; // the object serves another peer
    with_a_gap(r);
    r.conn.reset(r.pool, r.sends, test_config());
    CHECK_EQ(held(r.pool), 0u);
  }
}

TEST_CASE("tcp: whatever order, overlap and reading, the stream is whole and its buffers few") {
  std::mt19937_64 dice(11);
  const auto upto = [&](std::uint32_t n) { return static_cast<std::uint32_t>(dice() % (n + 1)); };
  std::uint64_t gaps = 0, forgotten = 0;
  for (int run = 0; run < 300; ++run) {
    const std::uint32_t window = 200 + upto(8000);
    const bool sack = run % 2 == 0;
    receiver r(receiving(window), sack, static_cast<std::uint32_t>(0u - upto(20'000)));
    std::uint32_t read = 0;
    for (int step = 0; step < 400; ++step) {
      const std::uint32_t next = read + static_cast<std::uint32_t>(r.conn.readable_bytes());
      if (upto(3) == 0) {
        const auto n = std::min(upto(window), next - read);
        REQUIRE(r.reads(read, n));
        read += n;
        r.answer();
      } else {
        // Mostly the next bytes, else some within the window or a little beside it.
        const std::uint32_t at = upto(2) == 0 ? next : next - std::min(next, 50u) + upto(window);
        r.send(at, upto(upto(3) == 0 ? 1 : 1400));
      }
      const auto& pool = r.pool;
      REQUIRE(held(pool) <= window / in_each + 2);
      REQUIRE((held(pool) != 0) == r.conn.unread());
      gaps += r.conn.unread() && r.conn.readable_bytes() == 0;
    }
    forgotten += r.conn.stats().ranges_dropped;
    // The peer sends all again, and the rest of the stream is there.
    while (read < 30'000) {
      const std::uint32_t next = read + static_cast<std::uint32_t>(r.conn.readable_bytes());
      r.send(next, 1000);
      const auto n = static_cast<std::uint32_t>(r.conn.readable_bytes());
      REQUIRE(r.reads(read, n));
      read += n;
      r.answer();
    }
  }
  CHECK(gaps > 1000u);      // it was behind gaps
  CHECK(forgotten > 1000u); // and had a range too many
}

TEST_CASE("tcp: what is looked at stays, and is right, whatever comes, is gathered or is taken") {
  std::mt19937_64 dice(12);
  const auto upto = [&](std::uint32_t n) { return static_cast<std::uint32_t>(dice() % (n + 1)); };
  std::uint64_t large = 0, in_front = 0, over_gaps = 0, settled = 0;
  for (int run = 0; run < 400; ++run) {
    const std::uint32_t window = 200 + upto(8000);
    receiver r(receiving(window), run % 2 == 0, static_cast<std::uint32_t>(0u - upto(20'000)), {},
               run % 4 == 3 ? 16 * 1024 : buffer); // in the large ones a part may settle
    const auto is_stream = [&](std::span<const std::byte> piece, std::uint32_t at) {
      return std::ranges::equal(piece, std::span(r.all).subspan(at, piece.size()));
    };
    struct taken {
      lease bytes;
      std::uint32_t at;
    };
    std::vector<taken> kept;
    std::uint32_t read = 0;
    std::span<const std::byte> looked_at;
    for (int step = 0; step < 400; ++step) {
      const auto there = static_cast<std::uint32_t>(r.conn.readable_bytes());
      const std::uint32_t next = read + there;
      REQUIRE(is_stream(looked_at, read)); // whatever came since
      switch (upto(7)) {
      case 7: {
        const std::size_t before = held(r.pool);
        r.conn.settle();
        settled += held(r.pool) < before;
        looked_at = r.conn.first_readable();
        REQUIRE(r.conn.readable_bytes() == there);
        REQUIRE(is_stream(looked_at, read));
        break;
      }
      case 0: {
        const std::uint32_t beyond = upto(1) == 0 ? upto(there + 10) : upto(40);
        const auto before = r.conn.first_readable();
        r.conn.gather(beyond);
        looked_at = r.conn.first_readable();
        REQUIRE(is_stream(looked_at, read));
        REQUIRE(looked_at.size() == there || looked_at.size() > beyond);
        REQUIRE((before.size() != there && before.size() <= beyond) ||
                looked_at.data() == before.data()); // nothing moves that lies together
        large += looked_at.size() > in_each;
        in_front += looked_at.size() > before.size() && looked_at.size() < there;
        over_gaps += looked_at.size() > before.size() && r.conn.unread();
        break;
      }
      case 1:
      case 2: {
        const std::size_t first = r.conn.first_readable().size();
        const std::uint32_t n = upto(2) == 0 ? static_cast<std::uint32_t>(first)
                                             : upto(static_cast<std::uint32_t>(first));
        if (upto(3) == 0 && n != 0) {
          kept.push_back({r.conn.take(n, r.now), read});
          if (kept.size() > 5)
            kept.erase(kept.begin() + upto(4));
        } else {
          r.conn.consume(n, r.now);
        }
        read += n;
        looked_at = r.conn.first_readable();
        REQUIRE(is_stream(looked_at, read));
        r.answer();
        break;
      }
      case 3: {
        const std::uint32_t n = upto(there);
        REQUIRE(r.reads(read, n));
        read += n;
        looked_at = {};
        r.answer();
        break;
      }
      default: {
        const std::uint32_t at = upto(2) == 0 ? next : next - std::min(next, 50u) + upto(window);
        r.send(at, upto(upto(3) == 0 ? 1 : 1400));
      }
      }
      for (const taken& lent : kept)
        REQUIRE(is_stream(lent.bytes.bytes(), lent.at));
      // The gathered buffer, those that it lies over, and the leases'.
      REQUIRE(held(r.pool) <= window / in_each + 4 + kept.size());
      REQUIRE(!(kept.empty() && !r.conn.unread() && held(r.pool) != 0));
    }
    looked_at = r.conn.first_readable();
    r.conn.abort();
    REQUIRE(r.conn.first_readable().data() == looked_at.data());
    REQUIRE(is_stream(looked_at, read)); // an end from our side leaves it, too
    r.conn.drop_unread();
    REQUIRE(held(r.pool) <= kept.size());
    for (const taken& lent : kept)
      REQUIRE(is_stream(lent.bytes.bytes(), lent.at));
    kept.clear();
    REQUIRE(held(r.pool) == 0u);
  }
  CHECK(large > 1000u);   // in a buffer from the pages
  CHECK(in_front > 300u); // a part of what there was
  CHECK(over_gaps > 1000u);
  CHECK(settled > 100u); // out of a buffer into pages
}

TEST_CASE("tcp: a part that waits for its rest holds no buffer, and moves seldom") {
  receiver r(receiving(60'000), true, 1, {}, 16 * 1024);
  const std::byte* lay = nullptr;
  int moves = 0;
  for (std::uint32_t at = 0; at < 4000; at += 10) {
    r.send(at, 10);
    r.conn.settle();
    REQUIRE(held(r.pool) == 0u);
    REQUIRE(r.conn.first_readable().size() == at + 10);
    moves += std::exchange(lay, r.conn.first_readable().data()) != lay;
  }
  CHECK_EQ(moves, 1); // into one page
  r.send(4000, 200);  // over its end
  CHECK_EQ(held(r.pool), 1u);
  r.conn.settle(); // half a buffer's pages would not hold twice as many
  CHECK_EQ(held(r.pool), 1u);
  CHECK(r.reads(0, 4200));

  r.send(4200, 100);
  r.send(4400, 100); // it lies in the same buffer, behind a gap
  r.conn.settle();
  CHECK_EQ(held(r.pool), 1u);
  r.send(4300, 100);
  r.conn.settle();
  CHECK_EQ(held(r.pool), 0u);
  CHECK(r.reads(4200, 300));

  receiver small(receiving(8000)); // its buffers are less than a page
  small.send(0, 10);
  small.conn.settle();
  CHECK_EQ(held(small.pool), 1u);
}

TEST_CASE("tcp: a message that is looked at after each segment is not copied from its start") {
  receiver r(receiving(60'000));
  const std::byte* lay = nullptr;
  int moves = 0;
  for (std::uint32_t at = 0; at < 50'000; at += 500) {
    r.send(at, 500);
    r.conn.gather(at);
    const auto all = r.conn.first_readable();
    REQUIRE(all.size() == (at == 0 ? in_each : at + 500)); // more than `at`
    moves += all.data() != lay;
    lay = all.data();
  }
  CHECK(moves <= 12); // it moves when its room has to double
  CHECK(std::ranges::equal(r.conn.first_readable(), std::span(r.all).first(50'000)));
}

TEST_CASE("tcp: who looks a fixed way ahead and consumes little does not copy it each time") {
  for (const std::uint32_t ahead : {in_each - 10, in_each + 10, 5 * in_each}) {
    receiver r(receiving(60'000));
    const std::byte* lay = nullptr;
    int moves = 0;
    std::uint32_t sent = ahead + 5, read = 0; // all of it still fits into one buffer, just
    r.send(0, sent);
    for (; read < 50 * ahead; read += 10, sent += 10) {
      r.conn.gather(ahead);
      const auto all = r.conn.first_readable();
      REQUIRE(all.size() > ahead);
      REQUIRE(std::ranges::equal(all.first(ahead), std::span(r.all).subspan(read, ahead)));
      moves += all.data() != lay;
      lay = all.data() + 10;
      r.conn.consume(10, r.now);
      r.send(sent, 10);
    }
    CHECK(moves <= 60); // once for as many bytes as it looks ahead
  }
}

TEST_CASE(
    "tcp: the window is the same for who reads and for who consumes, after a quiet time too") {
  std::mt19937_64 dice(14);
  const auto upto = [&](std::uint32_t n) { return static_cast<std::uint32_t>(dice() % (n + 1)); };
  std::size_t largest = 0;
  int shrank = 0;
  for (int run = 0; run < 4; ++run) {
    receiver reads(receiving(1u << 20), false, 7, milliseconds(20));
    receiver looks(receiving(1u << 20), false, 7, milliseconds(20));
    std::uint32_t at = 0, read = 0;
    for (int step = 0; step < 2000; ++step) {
      const bool keeps_up = step / 200 % 2 == 0;
      const auto to_the_end = static_cast<std::uint32_t>(reads.all.size()) - at % (1u << 20);
      const std::uint32_t room = std::min(reads.edge, looks.edge) - at;
      const std::uint32_t n = std::min(keeps_up ? room : (room + 1) / 2, to_the_end);
      const std::size_t was = looks.conn.most_unread();
      reads.now = looks.now = reads.now + milliseconds(20); // what was told goes there and back
      reads.send(at, n);
      looks.send(at, n);
      at += n;
      if (keeps_up)
        looks.conn.gather(at - read); // used up at once: that is a round
      const auto there = static_cast<std::uint32_t>(looks.conn.first_readable().size());
      for (std::uint32_t left = keeps_up ? at - read : std::min(there, upto(20'000)); left != 0;) {
        const auto piece =
            std::min({left, static_cast<std::uint32_t>(looks.conn.first_readable().size()),
                      (1u << 20) - read % (1u << 20)});
        REQUIRE(piece != 0);
        REQUIRE(reads.reads(read % (1u << 20), piece));
        looks.conn.consume(piece, looks.now);
        reads.answer();
        if (looks.conn.opens_window())
          looks.answer();
        read += piece;
        left -= piece;
      }
      const bool quiet = upto(40) == 0;
      const duration passes = milliseconds(quiet ? 3000 : keeps_up ? 0 : upto(20));
      reads.pass(passes);
      looks.pass(passes);
      if (quiet) { // all has been told
        REQUIRE(reads.last->window == looks.last->window);
        REQUIRE(reads.last->acknowledgment == looks.last->acknowledgment);
        REQUIRE(reads.conn.most_unread() == looks.conn.most_unread());
      }
      largest = std::max(largest, was);
      shrank += looks.conn.most_unread() < was;
    }
  }
  CHECK(largest > 200'000u);
  CHECK(shrank > 20);
}

TEST_CASE("tcp: as much as may lie unread does come, however it is sent and consumed before") {
  std::mt19937_64 dice(13);
  const auto upto = [&](std::uint32_t n) { return static_cast<std::uint32_t>(dice() % (n + 1)); };
  std::uint64_t checked = 0;
  std::uint32_t largest = 0;
  for (int run = 0; run < 40; ++run) {
    receiver r(receiving(65'536u << upto(3)), false, upto(1) == 0 ? 7 : 0xffff'0000u,
               milliseconds(20));
    std::uint32_t sent = 0, consumed = 0;
    std::uint32_t known = r.edge;
    const auto sends = [&](std::uint32_t most) { // within the window
      if (std::exchange(known, r.edge) != r.edge)
        r.now = r.now + milliseconds(20); // what was told goes there and back
      const auto to_the_end = static_cast<std::uint32_t>(r.all.size()) - sent % (1u << 20);
      const std::uint32_t n = std::min({most, r.edge - sent, to_the_end});
      if (n != 0)
        r.send(sent, n);
      sent += n;
      return n;
    };
    for (int step = 0; step < 60; ++step) {
      const bool keeps_up = step % 30 < 15; // the window grows
      if (keeps_up) {
        (void)sends(r.edge - sent);
        r.conn.gather(r.conn.readable_bytes()); // used up at once: that is a round
      }
      for (std::uint32_t i = keeps_up ? 0 : upto(40); i != 0; --i)
        (void)sends(1 + upto(upto(2) == 0 ? 300 : 1459));
      r.pass(milliseconds(keeps_up ? 0 : upto(9) == 0 ? 1500 : upto(20)));
      for (std::uint32_t i = keeps_up ? 1 : upto(12); i != 0; --i) {
        const auto n = std::min(static_cast<std::uint32_t>(r.conn.first_readable().size()),
                                keeps_up || upto(3) == 0 ? 1u << 30 : upto(3000));
        r.conn.consume(n, r.now);
        consumed += n;
        if (r.conn.opens_window())
          r.answer(); // as the stack does; else nobody asks what is due before the wait begins
      }
      const auto promised = static_cast<std::uint32_t>(r.conn.most_unread());
      if (upto(3) != 0)
        continue;
      if (upto(3) == 0)
        r.pass(milliseconds(1500));
      for (int quiet = 0; quiet < 3;) { // the stranger fills what it is told
        quiet = sends(1 + upto(1459)) != 0 ? 0 : quiet + 1;
        r.pass(milliseconds(quiet != 0 ? 300 : 0));
      }
      REQUIRE(sent - consumed >= promised);
      ++checked;
      largest = std::max(largest, promised);
    }
  }
  CHECK(checked > 400u);
  CHECK(largest > 200'000u);
}

TEST_CASE("tcp: what may lie unread is the window, less than a step of its scale short") {
  for (const std::uint32_t largest : {8192u, 1u << 26, 1u << 30}) {
    tcp::config cfg = receiving(largest);
    cfg.quickack = true;
    receiver r(cfg);
    const std::uint32_t step = 1u << r.conn.receive_shift();
    std::uint32_t at = 500;
    r.send(0, at);
    for (;;) { // the stranger fills what it is told
      const std::uint32_t told = std::uint32_t{r.last->window} << r.conn.receive_shift();
      const std::uint32_t n = std::min(told, 500u);
      if (n == 0)
        break;
      const std::size_t most = r.conn.most_unread();
      CHECK(most + step > at + told); // no wait ends with "full" while much can come
      r.send(at, n);
      at += n;
      CHECK(r.conn.most_unread() >= most); // what was promised stays so
      REQUIRE(at < (2u << 20));
    }
    CHECK_EQ(r.conn.readable_bytes(), at);
    CHECK_EQ(r.conn.most_unread(), at);
  }
}

TEST_CASE("tcp: consuming or taking more than lies together stops the program") {
  for (const bool takes : {false, true}) {
    const auto [died, said] = testing::panics_with([&] {
      receiver r;
      r.send(0, 1000); // in several buffers
      const std::size_t more = r.conn.first_readable().size() + 1;
      if (takes)
        (void)r.conn.take(more, r.now);
      else
        r.conn.consume(more, r.now);
    });
    CHECK(died);
    CHECK(said.find(takes ? "bytes <= piece.size()" : "bytes <= first().size()") !=
          std::string::npos);
  }
}

TEST_CASE("tcp: the window grows for a reader that keeps up over a long way, and holds little") {
  constexpr std::size_t most = std::size_t{1} << 22;
  harness h(test_config(), test_config(), 65536, most, most);
  h.w.latency = milliseconds(50);
  h.connect();
  const auto data = pattern(16'000'000, 1);
  std::vector<std::byte> got;
  REQUIRE(transfer(h, 0, data, got));
  CHECK(got == data);
  const std::uint32_t window = std::uint32_t{h.last[1].window} << h.c[1].receive_shift();
  CHECK(window > 1'000'000u);
  CHECK(window <= most);
  CHECK(h.buffers.stats().high_water_live < 65536u);
}

TEST_CASE("tcp: a reader that stops holds the first window and no more") {
  harness h(test_config(), test_config(), 65536, io::receive_window::most, 1 << 20);
  h.connect();
  const auto data = pattern(1 << 20, 1);
  CHECK_EQ(h.c[0].write(data), data.size());
  REQUIRE(h.run_until([&] { return h.c[0].send_window() == 0 && h.w.on_way.empty(); }));
  CHECK(h.c[1].readable_bytes() > 32'768u);
  CHECK(h.c[1].readable_bytes() <= 65536u);
  CHECK(h.buffers.stats().high_water_live <= 65536u + 3 * 4096u);
}

TEST_CASE("tcp: the scale is 10 by default and 14 for the largest window, told in its steps") {
  for (const int shift : {10, 14}) {
    tcp::config cfg = test_config();
    cfg.quickack = true; // each segment is answered, and says the window
    if (shift == 14)
      cfg.largest_window = io::receive_window::most;
    receiver r(cfg);
    CHECK_EQ(r.conn.receive_shift(), shift);
    const std::uint32_t step = 1u << shift;
    const auto told = [&] { return std::uint32_t{r.last->window} << shift; };
    // 65536 bytes less those unread. The edge never seems to go back by a whole step.
    std::uint32_t edge = 0;
    for (std::uint32_t at = 0; at < 65'000; at += 1000) {
      r.send(at, 1000);
      REQUIRE(r.last.has_value());
      CHECK_EQ(told(), (65536 - at - 1000) / step * step);
      CHECK(at + 1000 + told() + step > edge);
      edge = std::max(edge, at + 1000 + told());
    }
    CHECK_EQ(told(), 0u);
    CHECK_EQ(r.conn.readable_bytes(), 65'000u); // also what a window of 0 had told off
    CHECK(r.reads(0, step - 537));
    CHECK_EQ(r.answer(), 0); // no step more: nothing to tell
    CHECK(r.reads(step - 537, 1));
    CHECK_EQ(r.answer(), 1);
    CHECK_EQ(told(), step);
    CHECK(r.reads(step - 536, 65'000 - step + 536));
    CHECK_EQ(r.answer(), 1);
    CHECK_EQ(told(), 65536u);
  }
}

TEST_CASE("tcp: a window that shrank below what lies unread draws no segment for each read") {
  for (const bool quiet : {true, false}) {
    tcp::config cfg = test_config();
    cfg.quickack = true;
    receiver r(cfg, false, 7, milliseconds(50));
    std::vector<std::byte> out(1 << 15);
    const auto piece = static_cast<std::uint32_t>(out.size());
    const auto told = [&] { return std::uint32_t{r.last->window} << r.conn.receive_shift(); };
    std::uint32_t at = piece;
    r.send(0, piece); // its answer is the first whose window has the scale
    REQUIRE(r.conn.read(out) == piece);
    r.answer();
    REQUIRE(r.last.has_value());
    for (int rounds = 0; told() < (4u << 20); ++rounds) { // all that may come, read at once
      REQUIRE(rounds < 100);
      r.now = r.now + milliseconds(50);
      for (std::uint32_t left = told() / piece; left != 0; --left, at += piece) {
        r.send(at, piece);
        REQUIRE(r.conn.read(out) == piece);
        r.answer();
      }
    }
    // After a quiet time 64 KiB are aimed at again, for a slow reader an eighth less: in both
    // cases more is unread than that.
    if (quiet)
      r.now = r.now + seconds(10);
    const std::uint32_t burst = quiet ? 1u << 20 : told() / piece * piece;
    for (std::uint32_t sent = 0; sent < burst; sent += piece)
      r.send(at + sent, piece);
    REQUIRE(r.conn.readable_bytes() == burst);
    int told_of = 0;
    for (std::uint32_t read = 0; read < burst / 16; read += 1024) {
      REQUIRE(r.conn.read(std::span(out).first(1024)) == 1024u);
      r.now = r.now + milliseconds(60);
      told_of += r.answer();
    }
    CHECK(told_of <= (quiet ? 0 : 1)); // (the first read may still find a faster reader)
  }
}

TEST_CASE("tcp: a shut window opens by a segment or half of it, also when it is asked for") {
  for (const std::uint32_t window : {8192u, 600u}) {
    receiver r(receiving(window));
    const std::uint32_t least = std::min(536u, window / 2); // the stranger takes 536 at most
    r.send(0, window);
    CHECK(r.reads(0, least - 1));
    CHECK_EQ(r.answer(), 0);
    r.send(window, 1); // the probe is not taken
    CHECK_EQ(r.last->window, 0u);
    CHECK(r.reads(least - 1, 1));
    CHECK_EQ(r.answer(), 1);
    CHECK_EQ(r.last->window, least);
  }
}

TEST_CASE("tcp: what is read is told in a segment of its own when it adds one to the window") {
  for (const std::uint32_t sent : {500u, 1000u}) { // the stranger takes 536 bytes at most
    tcp::config cfg = receiving(8192);
    cfg.quickack = true;
    receiver r(cfg);
    for (std::uint32_t at = 0; at < sent; at += 500)
      r.send(at, 500);
    CHECK_EQ(r.last->window, 8192 - sent);
    CHECK(r.reads(0, sent));
    CHECK_EQ(r.answer(), sent == 1000 ? 1 : 0);
    r.send(sent, 500); // its acknowledgment tells it in any case
    CHECK_EQ(r.last->window, 7692u);
  }
}

TEST_CASE("tcp: an urgent mark counts from the next byte to read, also after a waiting reader") {
  receiver r;
  std::byte room[100];
  r.conn.offer_sink(room);
  tcp::segment s;
  s.flags = tcp::flag::ack | tcp::flag::urg;
  s.sequence = r.first;
  s.acknowledgment = {5001};
  s.window = 65535;
  s.urgent = 150;
  s.payload = std::span(r.all).first(100);
  r.conn.on_segment(s, r.now);
  CHECK_EQ(r.conn.take_sunk(), 100u);
  REQUIRE(r.conn.urgent_offset().has_value());
  CHECK_EQ(*r.conn.urgent_offset(), 50u);
}

TEST_CASE("tcp: a program whose receive pool has no buffer left ends") {
  CHECK(vtr::testing::panics_saying("out of memory", [] {
    std::vector<std::byte> memory(buffer_pool::memory_required(buffer, 2)), sends(4096);
    buffer_pool two(memory, buffer, 2);
    tcp::connection c;
    c.reset(two, sends, test_config());
    tcp::segment s;
    s.flags = tcp::flag::syn;
    s.window = 65535;
    c.open_passive(s, {5000}, {}, 0);
    (void)c.next_output({});
    const auto data = pattern(3 * buffer, 1);
    s.flags = tcp::flag::ack;
    s.sequence = {1};
    s.acknowledgment = {5001};
    s.payload = data;
    c.on_segment(s, {});
  }));
}
