// A room, its slices and the list of what was written (vtr/http/room.hpp), without a server: the
// order, what stops the program, who holds a buffer and until when, refused memory, who waits in
// line, and random writers beside a plain model.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/http/room.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using http::room;
using http::detail::room_list;
using http::detail::room_waiter;

namespace {

// The memory of a list's table: counted, and refused from the `refuse_after`th on.
struct table_memory {
  int held = 0, taken = 0, refuse_after = 1000;
  alloc::page_supply supply{
      .take = [](void* ctx, std::size_t bytes, std::size_t) noexcept -> void* {
        auto& of = *static_cast<table_memory*>(ctx);
        if (of.taken >= of.refuse_after)
          return nullptr;
        ++of.taken;
        ++of.held;
        return std::malloc(bytes);
      },
      .give =
          [](void* ctx, void* at, std::size_t, std::size_t) noexcept {
            --static_cast<table_memory*>(ctx)->held;
            std::free(at);
          },
      .ctx = this};
};

struct fixture {
  table_memory table;
  fixed_buffer_pool<1024, 32> pool;
  room_list list;
  fixture() { list.open(&table.supply); }
  room lend() { return list.lend(pool.try_acquire()); }
  // The next piece's bytes, sent.
  std::string send() {
    const lease piece = list.take();
    return {reinterpret_cast<const char*>(piece.bytes().data()), piece.size()};
  }
  std::string send_all() {
    std::string all;
    while (!list.empty())
      all += send();
    return all;
  }
};

http::slice filled(room& of, std::size_t at, std::string_view text) {
  http::slice piece = of.slice(at, text.size());
  std::memcpy(piece.bytes().data(), text.data(), text.size());
  return piece;
}
bool write(room_list& to, http::slice piece, io::write_level level = io::more) {
  return to.claim(piece) && to.add(std::move(piece), level);
}
// The panic's message, or nothing when it did not panic.
template <class F>
std::string stopped(F call) {
  auto [panicked, text] = testing::panics_with(call);
  return panicked ? text : std::string();
}
bool has(const std::string& text, std::string_view part) {
  return text.find(part) != std::string::npos;
}

} // namespace

TEST_CASE("room: the order of the writes is the order of the body, wherever the slices lie") {
  fixture f;
  room buf = f.lend();
  CHECK(write(f.list, filled(buf, 6, "first ")));
  CHECK(write(f.list, filled(buf, 0, "second")));
  buf.consume(12);
  CHECK(write(f.list, filled(buf, 0, " third")));
  CHECK(write(f.list, filled(buf, 6, " fourth"))); // it touches the third: one piece
  CHECK_EQ(f.list.bytes(), 25u);
  CHECK_EQ(f.send(), "first ");
  CHECK_EQ(f.send(), "second");
  CHECK_EQ(f.send(), " third fourth");
  CHECK(f.list.empty());
  CHECK_EQ(f.list.bytes(), 0u);
}

TEST_CASE("room: a slice over written bytes stops the program, sent or not, until consume") {
  fixture f;
  room buf = f.lend();
  CHECK(write(f.list, filled(buf, 0, "abcd")));
  CHECK(has(stopped([&] { (void)buf.slice(0, 4); }), "are written: consume() them"));
  CHECK(has(stopped([&] { (void)buf.slice(3, 4); }), "are written: consume() them"));
  CHECK_EQ(f.send_all(), "abcd");
  CHECK(has(stopped([&] { (void)buf.slice(0, 1); }), "are written: consume() them"));
  CHECK_EQ(buf.slice(4, 4).size(), 4u); // the first bytes behind them
  CHECK(write(f.list, filled(buf, 4, "efgh")));
  for (const std::size_t at : {0u, 4u}) // two that touch are one, and both are known
    CHECK(has(stopped([&] { (void)buf.slice(at, 1); }), "are written: consume() them"));
  CHECK_EQ(f.send_all(), "efgh");
  buf.consume(8);
  CHECK(write(f.list, filled(buf, 0, "efgh")));
  CHECK_EQ(f.send_all(), "efgh");
}

TEST_CASE("room: a write that overlaps a written slice stops the program") {
  fixture f;
  room buf = f.lend();
  http::slice early = buf.slice(2, 4); // before the write of 0 to 4
  http::slice behind = buf.slice(4, 4);
  http::slice nothing = buf.slice(1, 3).first(0);
  CHECK(write(f.list, filled(buf, 0, "abcd")));
  CHECK(write(f.list, std::move(nothing))); // no bytes overlap nothing
  CHECK(has(stopped([&] { (void)f.list.claim(early); }), "these bytes are written already"));
  std::memcpy(behind.bytes().data(), "efgh", 4);
  CHECK(write(f.list, std::move(behind)));
  CHECK_EQ(f.send_all(), "abcdefgh");
}

TEST_CASE("room: what goes past the end stops the program, also after a consume") {
  fixture f;
  room buf = f.lend();
  const std::size_t whole = buf.size();
  CHECK(whole >= 1024 - 112 && whole < 1024);
  CHECK_EQ(buf.slice(whole - 1, 1).size(), 1u);
  CHECK_EQ(buf.slice(whole, 0).size(), 0u);
  CHECK(has(stopped([&] { (void)buf.slice(whole, 1); }), "a slice past its end"));
  CHECK(has(stopped([&] { (void)buf.slice(whole + 1, 0); }), "a slice past its end"));
  CHECK(has(stopped([&] { (void)buf.slice(1, ~std::size_t{0}); }), "a slice past its end"));
  CHECK(has(stopped([&] { buf.consume(whole + 1); }), "consume() of more bytes"));
  buf.consume(whole - 2);
  CHECK_EQ(buf.size(), 2u);
  CHECK(has(stopped([&] { (void)buf.slice(0, 3); }), "a slice past its end"));
  CHECK(has(stopped([&] { (void)buf.slice(0, 2).first(3); }), "first() of more bytes"));
  CHECK_EQ(buf.slice(0, 2).first(2).size(), 2u);
}

TEST_CASE("room: an empty room, and a slice that was moved from, stop the program when used") {
  fixture f;
  room none;
  CHECK(!none);
  CHECK_EQ(none.size(), 0u);
  CHECK(has(stopped([&] { (void)none.slice(0, 1); }), "past its end"));
  CHECK(has(stopped([&] { (void)none.slice(0, 0); }), "a slice of an empty room"));
  room buf = f.lend();
  http::slice piece = filled(buf, 0, "abcd");
  CHECK(write(f.list, std::move(piece)));
  // NOLINTBEGIN(bugprone-use-after-move): that is what is tried
  CHECK(has(stopped([&] { (void)f.list.claim(piece); }), "written after it was moved from"));
  CHECK(has(stopped([&] { (void)piece.lease(); }), "after it was moved from"));
  // NOLINTEND(bugprone-use-after-move)
}

TEST_CASE("room: a slice of another response stops the program") {
  fixture f;
  room_list other;
  other.open(&f.table.supply);
  room buf = f.lend();
  http::slice piece = buf.slice(0, 4);
  CHECK(has(stopped([&] { (void)other.claim(piece); }), "written to another response"));
}

#ifdef VTR_DEBUG_FILL
TEST_CASE(
    "room: a Debug build stops at a slice longer than what was filled, and at a late change") {
  fixture f;
  room buf = f.lend();
  http::slice line = buf.slice(0, 32);
  std::memcpy(line.bytes().data(), "short", 5);
  CHECK(has(stopped([&] { (void)f.list.claim(line); }), "cut it with first()"));
  std::byte* const kept = line.bytes().data();
  CHECK(write(f.list, std::move(line).first(5)));
  kept[1] = std::byte{'X'};
  CHECK(has(stopped([&] { (void)f.list.take(); }), "changed after it was written"));
  kept[1] = std::byte{'h'};
  CHECK_EQ(f.send_all(), "short");
  // Bytes that a peer could guess are only bytes: what a returned buffer is filled with.
  CHECK(write(f.list, filled(buf, 50, std::string(16, static_cast<char>(vtr::returned_byte)))));
  // What another place of a new room holds is no less so.
  http::slice copied = buf.slice(70, 8);
  std::memcpy(copied.bytes().data(), buf.slice(200, 8).bytes().data(), 8);
  CHECK(write(f.list, std::move(copied)));
  CHECK_EQ(f.send_all().size(), 24u);
  // One that was read into may end in anything.
  http::slice read = buf.slice(100, 32);
  {
    const lease into = read.lease();
  }
  CHECK(write(f.list, std::move(read)));
  CHECK_EQ(f.list.bytes(), 32u);
}
#endif

TEST_CASE("room: the last of the room, its slices, their leases and the pieces gives the buffer "
          "back") {
  // Four holders, let go in each order; the buffer is back with the last and not before.
  std::vector<int> order{0, 1, 2, 3};
  do {
    fixture f;
    room buf = f.lend();
    std::vector<http::slice> kept;
    kept.push_back(buf.slice(8, 4));
    std::vector<lease> read;
    {
      http::slice into = buf.slice(16, 4);
      read.push_back(into.lease());
    }
    CHECK(write(f.list, filled(buf, 0, "abcd")));
    CHECK_EQ(f.list.reads(), 1u);
    for (const int each : order) {
      CHECK_EQ(f.pool.in_use(), 1u);
      if (each == 0)
        buf = {};
      else if (each == 1)
        kept.clear();
      else if (each == 2)
        read.clear();
      else
        CHECK_EQ(f.send(), "abcd");
    }
    CHECK_EQ(f.pool.in_use(), 0u);
    CHECK_EQ(f.list.reads(), 0u);
  } while (std::next_permutation(order.begin(), order.end()));
}

TEST_CASE("room: what is kept past the response's end is nobody's, and a write of it says no") {
  fixture f;
  room buf;
  std::vector<http::slice> kept;
  std::vector<lease> read;
  {
    room_list ended;
    ended.open(&f.table.supply);
    buf = ended.lend(f.pool.try_acquire());
    kept.push_back(filled(buf, 0, "abcd"));
    read.push_back(kept[0].lease());
    CHECK(write(ended, filled(buf, 8, "sent never")));
  }
  CHECK_EQ(f.table.held, 0);
  CHECK_EQ(f.pool.in_use(), 1u);
  CHECK_EQ(buf.slice(4, 4).size(), 4u); // still memory of its own
  CHECK(!f.list.claim(kept[0]));
  read.clear();
  CHECK_EQ(f.list.reads(), 0u);
  kept.clear();
  buf = {};
  CHECK_EQ(f.pool.in_use(), 0u);
}

TEST_CASE("room: a closed list takes nothing, lets go of its pieces, and calls who waits") {
  fixture f;
  room buf = f.lend();
  CHECK(write(f.list, filled(buf, 0, "abcd"), io::flush));
  CHECK(f.list.due());
  room_waiter first(f.list), second(f.list), third(f.list), fourth(f.list);
  buf = {};
  CHECK_EQ(f.pool.in_use(), 1u);
  f.list.close();
  CHECK_EQ(f.pool.in_use(), 0u);
  CHECK(f.list.closed() && f.list.empty() && !f.list.due());
  CHECK(first.called() && second.called() && third.called() && fourth.called());
  room late = f.lend();
  http::slice piece = filled(late, 0, "abcd");
  CHECK(!f.list.claim(piece));
}

TEST_CASE("room: a refused table refuses the write, and what is in the list is still sent") {
  for (const int allowed : {0, 1}) { // the first table, and a larger one
    fixture f;
    f.table.refuse_after = allowed;
    room buf = f.lend();
    std::string sent;
    for (std::size_t i = 0;; ++i) {
      const std::string text(1, static_cast<char>('a' + i));
      const bool taken = write(f.list, filled(buf, i * 2, text)); // apart: a place for each
      CHECK_EQ(taken, i < (allowed == 0 ? 0u : 8u));
      if (!taken)
        break;
      sent += text;
    }
    CHECK_EQ(f.send_all(), sent);
    buf = {};
    CHECK_EQ(f.pool.in_use(), 0u);
  }
}

TEST_CASE("room: a buffer too small to be a room lends an empty one") {
  room_list list;
  fixed_buffer_pool<64, 2> small;
  CHECK(!list.lend(small.try_acquire()));
  CHECK_EQ(small.in_use(), 0u);
}

TEST_CASE("room: four buffers with a piece are the most, of any length, and one is called for "
          "each that is sent") {
  fixture f;
  for (int i = 0; i < 4; ++i) {
    CHECK(f.list.has_room());
    room each = f.lend();
    CHECK(write(f.list, filled(each, 0, "a")));
    CHECK(write(f.list, filled(each, 8, "b"))); // two pieces of one buffer count once
  }
  CHECK(f.list.full() && !f.list.has_room());
  CHECK_EQ(f.list.sent(), 0u);
  {
    std::optional<room_waiter> first, second;
    first.emplace(f.list);
    second.emplace(f.list);
    {
      const room_waiter left(f.list);
    } // it gave up
    room_waiter third(f.list);
    CHECK_EQ(f.send(), "a");
    CHECK(!first->called()); // its buffer has another piece
    CHECK_EQ(f.list.sent(), 0u);
    CHECK_EQ(f.send(), "b");
    CHECK_EQ(f.list.sent(), 1u);
    CHECK(first->called() && !second->called() && !third.called());
    CHECK(!f.list.full() && !f.list.has_room()); // two are in line before a newcomer
    first.reset(); // whether it took its room or was destroyed before it could
    CHECK(second->called() && !third.called());
    const room taken = f.lend();
    second.reset();
    CHECK(third.called());
  }
  CHECK(f.list.has_room());
}

TEST_CASE("room: who was called and goes calls nobody while there is no room for the next") {
  fixture f;
  std::vector<room> rooms;
  for (int i = 0; i < 4; ++i) {
    rooms.push_back(f.lend());
    CHECK(write(f.list, filled(rooms.back(), 0, "a")));
  }
  std::optional<room_waiter> first;
  first.emplace(f.list);
  const room_waiter second(f.list);
  CHECK_EQ(f.send(), "a");
  CHECK(first->called());
  {
    const room_waiter flushes(f.list, http::detail::room_line::going);
    f.list.going();
  }
  CHECK(!second.called()); // the one place is the first's still
  room fifth = f.lend();
  CHECK(write(f.list, filled(fifth, 0, "a"))); // four again
  first.reset();
  CHECK(!second.called());
  CHECK_EQ(f.send(), "a");
  CHECK(second.called());
}

TEST_CASE("room: all who flush are called when what is written goes, and nobody who waits for "
          "room") {
  fixture f;
  const room_waiter one(f.list, http::detail::room_line::going);
  const room_waiter two(f.list, http::detail::room_line::going);
  const room_waiter for_room(f.list);
  {
    const room_waiter left(f.list, http::detail::room_line::going);
  }
  f.list.ask();
  CHECK(f.list.due() && !one.called());
  f.list
      .look_again(); // who flushes looks, and what was asked for while a send went stays asked for
  CHECK(f.list.due());
  CHECK(one.called() && two.called() && !for_room.called());
  f.list.going();
  CHECK(!f.list.due());
  const room_waiter late(f.list, http::detail::room_line::going);
  CHECK(!late.called());
  f.list.abandon();
  CHECK(late.called() && for_room.called());
  CHECK(f.list.closed() && f.list.abandoned());
}

TEST_CASE("room: where no body is sent a slice asks as it would, and nothing is kept") {
  fixture f;
  room buf = f.lend();
  const std::size_t whole = buf.size();
  const auto pass = [&](std::string_view text, io::write_level level, std::uint64_t written) {
    http::slice piece = filled(buf, 0, text);
    CHECK(f.list.claim(piece));
    f.list.pass_over(std::move(piece), level, written);
    buf.consume(text.size());
  };
  pass("abcd", io::more, whole - 1);
  CHECK(!f.list.due());
  pass("abcd", io::more, whole);
  CHECK(f.list.due());
  f.list.going();
  pass("abcd", io::write, 4);
  CHECK(f.list.due());
  CHECK(f.list.empty());
  buf = {};
  CHECK_EQ(f.pool.in_use(), 0u);
}

TEST_CASE("room: a room in hand with nothing written does not count") {
  fixture f;
  std::vector<room> hoard;
  for (int i = 0; i < 9; ++i) {
    CHECK(f.list.has_room());
    hoard.push_back(f.lend());
  }
  CHECK(!f.list.full());
}

TEST_CASE("room: more waits to be asked for, and a buffer's worth goes by itself") {
  fixture f;
  room buf = f.lend();
  CHECK(write(f.list, filled(buf, 0, "abcd")));
  CHECK(!f.list.due());
  CHECK(write(f.list, buf.slice(4, 0), io::flush)); // no bytes, and the ask counts
  CHECK(f.list.due());
  f.list.going();
  CHECK(!f.list.due());
  CHECK(write(f.list, filled(buf, 4, "efgh"), io::write));
  CHECK(f.list.due());
  f.list.going();
  room next = f.lend(); // a second buffer: the first is used up
  CHECK(write(f.list, filled(next, 0, "ijkl")));
  CHECK(f.list.due());
  CHECK_EQ(f.send_all(), "abcdefghijkl");

  fixture g;
  room one = g.lend();
  const std::string text(one.size(), 'x');
  CHECK(write(g.list, filled(one, 0, text.substr(1))));
  CHECK(!g.list.due());
  CHECK(write(g.list, filled(one, text.size() - 1, "x")));
  CHECK(g.list.due());
}

TEST_CASE("room: of five stretches the shortest is forgotten, never a gap taken for written, and "
          "a consume frees places") {
  fixture f;
  room buf = f.lend();
  CHECK(write(f.list, filled(buf, 0, "abcdef")));
  CHECK(write(f.list, filled(buf, 100, "abcdef")));
  CHECK(write(f.list, filled(buf, 108, "ab"))); // the shortest
  CHECK(write(f.list, filled(buf, 300, "abcdef")));
  CHECK_EQ(buf.slice(106, 2).size(), 2u); // a gap between two stretches is free
  CHECK(has(stopped([&] { (void)buf.slice(108, 2); }), "are written"));
  CHECK(write(f.list, filled(buf, 500, "abcdef")));
  CHECK_EQ(buf.slice(6, 94).size(), 94u);
  CHECK_EQ(buf.slice(106, 194).size(), 194u); // over the one that is forgotten
  for (const std::size_t at : {0u, 100u, 300u, 500u})
    CHECK(has(stopped([&] { (void)buf.slice(at + 5, 1); }), "are written"));
  buf.consume(306);
  for (const std::size_t at : {0u, 50u, 100u}) // with that at 500 there are four again
    CHECK(write(f.list, filled(buf, at, "ab")));
  for (const std::size_t at : {0u, 50u, 100u})
    CHECK(has(stopped([&] { (void)buf.slice(at, 1); }), "are written"));
}

TEST_CASE("room: slices taken first and written in any order are all taken") {
  // The odd ones first, which are five stretches, and then the others into the gaps.
  std::vector<std::size_t> order{1, 3, 5, 7, 9, 0, 2, 4, 6, 8, 10};
  std::mt19937 any(5);
  for (int round = 0; round < 1000; ++round) {
    fixture f;
    room buf = f.lend();
    std::vector<http::slice> all;
    std::string want;
    for (std::size_t i = 0; i < order.size(); ++i)
      all.push_back(filled(buf, i, std::string(1, static_cast<char>('a' + i))));
    for (const std::size_t each : order) {
      want += static_cast<char>('a' + each);
      CHECK(write(f.list, std::move(all[each])));
    }
    CHECK_EQ(f.send_all(), want);
    for (std::size_t i = order.size() - 1; i != 0; --i)
      std::swap(order[i], order[any() % (i + 1)]);
  }
}

namespace {

// Up to three rooms cut into slices, each filled, kept for a while and written in a random order.
// `want` has what the client must read.
struct writers {
  struct open_room {
    room it;
    std::size_t next = 0;
    std::vector<std::pair<http::slice, std::string>> kept;
  };
  fixture under;
  std::vector<open_room> rooms;
  std::string want;
  std::size_t kept_most = 0;

  void step(std::mt19937& any) {
    if (rooms.size() < 3 && under.list.has_room() && any() % 4 == 0)
      rooms.push_back({under.lend(), 0, {}});
    if (rooms.empty())
      return;
    const std::size_t at = any() % rooms.size();
    open_room& of = rooms[at];
    const std::size_t size = any() % 40;
    // Up to nine at once, so more gaps than a room keeps count of.
    if (of.next + size <= of.it.size() && of.kept.size() < 9 && any() % 3 != 0) {
      std::string text(size, '\0');
      for (char& each : text)
        each = static_cast<char>('a' + any() % 26);
      of.kept.emplace_back(filled(of.it, of.next, text), text);
      of.next += size;
    } else if (!of.kept.empty()) {
      const std::size_t which = any() % of.kept.size();
      auto [piece, text] = std::move(of.kept[which]);
      of.kept.erase(of.kept.begin() + static_cast<std::ptrdiff_t>(which));
      if (any() % 8 != 0) { // else it is dropped: its bytes are never sent
        want += text;
        CHECK(write(under.list, std::move(piece)));
      }
    } else if (of.next != 0) {
      of.it.consume(of.next);
      of.next = 0;
    }
    kept_most = std::max(kept_most, of.kept.size());
    if (of.it.size() < 40 && of.kept.empty())
      rooms.erase(rooms.begin() + static_cast<std::ptrdiff_t>(at));
  }
};

} // namespace

TEST_CASE("room: random writers against a plain string") {
  std::mt19937 any(11);
  std::size_t kept_most = 0, full = 0, tables = 0;
  for (int round = 0; round < 400; ++round) {
    writers all;
    std::string got;
    for (int turn = 0; turn < 300; ++turn) {
      all.step(any);
      full += all.under.list.full() ? 1 : 0;
      if (any() % 3 == 0 && !all.under.list.empty())
        got += all.under.send();
      CHECK_EQ(all.under.list.bytes(), all.want.size() - got.size());
    }
    got += all.under.send_all();
    CHECK(got == all.want);
    kept_most = std::max(kept_most, all.kept_most);
    tables += static_cast<std::size_t>(all.under.table.taken);
    all.rooms.clear();
    CHECK_EQ(all.under.pool.in_use(), 0u);
  }
  // It was where it should have been: slices kept, places full, tables that grew.
  CHECK_EQ(kept_most, 9u);
  CHECK(full > 0);
  CHECK(tables > 400);
}
