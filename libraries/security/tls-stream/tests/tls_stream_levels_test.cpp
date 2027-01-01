// What a TLS stream does with the write levels (decision 0293), seen from the transport under
// it: what is written with io::more waits for a record, a flush reaches the transport also when
// TLS holds nothing, and every promise that TLS makes to its transport is kept. (The simulated
// stream panics when it is destroyed with one that was not.)
#include "rig.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using rig::bytes;

namespace {

// Whether the client's transport is busy: a write that begins meanwhile waits.
class business {
public:
  void hold() { held_ = true; }
  void let_go() {
    held_ = false;
    tls::detail::wake(waiting_);
  }
  task<void> over() {
    while (held_) {
      tls::detail::slot_wait turn{&waiting_};
      co_await turn;
    }
  }

private:
  bool held_ = false;
  std::coroutine_handle<> waiting_{};
};

// A simulated stream that can be busy (by itself it takes every write at once).
struct client_transport {
  sim::stream under;
  business* busy;
  using written = io::completion<std::size_t>;
  static task<written> writes(client_transport* self, lease some, io::cancel_token token,
                              io::write_mode how) {
    co_await self->busy->over();
    co_return co_await self->under.write(std::move(some), token, how);
  }
  auto read(lease room, io::cancel_token token = {}) { return under.read(std::move(room), token); }
  tls::detail::task_op<written> write(lease some, io::cancel_token token = {},
                                      io::write_mode how = io::write) {
    return tls::detail::task_op<written>(writes(this, std::move(some), token, how));
  }
  void shutdown_write() { under.shutdown_write(); }
  void close() noexcept { under.close(); }
};

using client_side = rig::side<rig::client_t, client_transport>;
using server_side = rig::side<rig::server_t, sim::stream>;
using counts = sim::stream::mode_counts;

struct both {
  explicit both(std::size_t plain)
      : world(3), io(world), ends(sim::make_stream_pair(io)),
        client(keys.client_config(), client_transport{std::move(ends.first), &busy}, plain),
        server(keys.server_config(), std::move(ends.second), plain) {}
  ~both() { (void)world.run(stop()); }
  task<void> stop() {
    client.state.close();
    server.state.close();
    co_await client.state.quiesce();
    co_await server.state.quiesce();
  }
  static task<void> greets(auto& state) { CHECK(co_await state.handshake()); }
  task<void> connect() { co_await when_all(greets(client.state), greets(server.state)); }

  // How often the client's transport was written to since `before`.
  counts since(const counts& before) {
    const counts now = this->now();
    return {.more = now.more - before.more,
            .write = now.write - before.write,
            .flush = now.flush - before.flush,
            .ended = now.ended - before.ended};
  }
  counts now() { return client.state.transport().under.write_modes(); }

  sim::world world;
  sim::io_backend io;
  rig::credentials keys;
  business busy;
  std::pair<sim::stream, sim::stream> ends;
  client_side client;
  server_side server;
};

task<void> says(both& on, std::string_view text, io::write_mode how) {
  bytes copy(text.size() + 1);
  lease some = lease::borrow(copy);
  std::memcpy(some.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  const auto wrote = co_await on.client.state.write(std::move(some), {}, how);
  CHECK_EQ(wrote.status.value_or(text.size() + 1), text.size());
}
task<void> hears(both& on, std::size_t count, std::string& heard) {
  bytes room(4096);
  while (heard.size() < count) {
    const auto got = co_await on.server.state.read(lease::borrow(room), {});
    REQUIRE(got.status.has_value());
    REQUIRE(*got.status != 0u);
    heard.append(reinterpret_cast<const char*>(got.buffer.bytes().data()), got.buffer.size());
  }
}

} // namespace

namespace {
task<void> one_record(both& on, counts& promised, counts& kept, std::string& heard) {
  co_await on.connect();
  const counts before = on.now();
  co_await says(on, "head ", io::more);
  co_await says(on, "and ", io::more);
  promised = on.since(before);
  co_await says(on, "body", io::write);
  kept = on.since(before);
  co_await hears(on, 13, heard);
}
} // namespace

TEST_CASE("tls levels: what is given with io::more leaves in one record with the write after it") {
  both on(4096);
  counts promised, kept;
  std::string heard;
  REQUIRE(on.world.run(one_record(on, promised, kept, heard)));
  CHECK_EQ(promised.more + promised.write + promised.flush, 0u);
  CHECK_EQ(kept.more, 0u);
  CHECK_EQ(kept.write, 1u);
  CHECK_EQ(kept.flush, 0u);
  CHECK(heard == "head and body");
}

namespace {
// A side's state as the byte_stream that tls::stream makes of it.
template <class State>
struct stream_of {
  State* state;
  auto read(lease room, io::cancel_token token = {}) { return state->read(std::move(room), token); }
  auto write(lease some, io::cancel_token token = {}, io::write_mode how = io::write) {
    return state->write(std::move(some), token, how);
  }
  void shutdown_write() { state->shutdown_write(); }
  void close() noexcept { state->close(); }
};

// What a chunk of HTTP/1.1 is: a size line, bytes that lie elsewhere, and an end of line.
task<void> one_table(both& on, counts& got, std::string& heard) {
  co_await on.connect();
  const counts before = on.now();
  const auto range = [](std::string_view text) { return std::as_bytes(std::span(text)); };
  bytes room(1024);
  lease table = lease::borrow(room);
  REQUIRE(io::gather::begin(table));
  REQUIRE(io::gather::add_copy(table, range("5\r\n")));
  REQUIRE(io::gather::add_borrowed(table, range("bytes")));
  REQUIRE(io::gather::add_copy(table, range("\r\n")));
  stream_of client{&on.client.state};
  const auto wrote = co_await io::write_all_gather(client, std::move(table));
  CHECK_EQ(wrote.status.value_or(0), 10u);
  got = on.since(before);
  co_await hears(on, 10, heard);
}
} // namespace

TEST_CASE("tls levels: a table of pieces leaves in one record") {
  both on(4096);
  counts got;
  std::string heard;
  REQUIRE(on.world.run(one_table(on, got, heard)));
  CHECK_EQ(got.write, 1u); // a record is a write here
  CHECK_EQ(got.more + got.flush, 0u);
  CHECK(heard == "5\r\nbytes\r\n");
}

namespace {
task<void> flushes_nothing(both& on, counts& got) {
  co_await on.connect();
  co_await says(on, "gone already", io::write);
  const counts before = on.now();
  co_await says(on, "", io::flush);
  got = on.since(before);
}
} // namespace

TEST_CASE("tls levels: a flush reaches the transport when TLS itself holds nothing") {
  both on(4096);
  counts got;
  REQUIRE(on.world.run(flushes_nothing(on, got)));
  CHECK_EQ(got.flush, 1u);
  CHECK_EQ(got.more + got.write + got.ended, 0u);
}

namespace {
task<void> fills(both& on, std::size_t count, counts& got, counts& redeemed, std::string& heard) {
  co_await on.connect();
  const counts before = on.now();
  const std::string text(count, 'm');
  co_await says(on, text, io::more);
  got = on.since(before);
  co_await says(on, "", io::write);
  redeemed = on.since(before);
  co_await hears(on, count, heard);
}
} // namespace

TEST_CASE("tls levels: a full buffer of io::more is sealed and passed on as io::more, and an empty "
          "write redeems it below") {
  both on(1024);
  counts got, redeemed;
  std::string heard;
  REQUIRE(on.world.run(fills(on, 1024, got, redeemed, heard)));
  CHECK_EQ(got.more, 1u);
  CHECK_EQ(got.write + got.flush, 0u);
  CHECK_EQ(redeemed.more, 1u);
  CHECK_EQ(redeemed.write, 1u);
  CHECK_EQ(heard.size(), 1024u);
}

namespace {
task<void> many(both& on, std::size_t count, std::string& heard) {
  co_await on.connect();
  const std::string text(count, 'm');
  co_await says(on, text, io::more);
  co_await says(on, "", io::flush);
  co_await hears(on, count, heard);
}
} // namespace

TEST_CASE("tls levels: a write with io::more that is larger than the buffer completes") {
  both on(1024);
  std::string heard;
  REQUIRE(on.world.run(many(on, 10'000, heard)));
  CHECK_EQ(heard.size(), 10'000u);
}

namespace {
task<void> ends_with(both& on, bool shuts, counts& got, std::string& heard) {
  co_await on.connect();
  const counts before = on.now();
  co_await says(on, "last ", io::more);
  if (shuts)
    on.client.state.shutdown_write();
  else
    co_await says(on, "words", io::more | io::end);
  co_await hears(on, shuts ? 5 : 10, heard);
  got = on.since(before);
}
} // namespace

TEST_CASE("tls levels: an end lets go of what waits, in one transport write that ends too") {
  for (const bool shuts : {false, true}) {
    both on(4096);
    counts got;
    std::string heard;
    REQUIRE(on.world.run(ends_with(on, shuts, got, heard)));
    CHECK_EQ(got.ended, 1u);
    CHECK_EQ(got.more + got.write + got.flush, 0u); // each write is counted once
    CHECK(heard == (shuts ? "last " : "last words"));
  }
}

namespace {
task<void> new_key(both& on, counts& updated, counts& kept, std::string& heard) {
  co_await on.connect();
  const counts before = on.now();
  co_await says(on, "old or new", io::more);
  CHECK(on.client.state.update_key(false));
  updated = on.since(before);
  co_await says(on, "", io::write);
  kept = on.since(before);
  co_await hears(on, 10, heard);
}
} // namespace

TEST_CASE("tls levels: a new key goes at once and leaves what waits, which follows under it") {
  both on(4096);
  counts updated, kept;
  std::string heard;
  REQUIRE(on.world.run(new_key(on, updated, kept, heard)));
  CHECK_EQ(updated.write, 1u);
  CHECK_EQ(kept.write, 2u);
  CHECK_EQ(kept.more + kept.flush, 0u);
  CHECK(heard == "old or new");
}

namespace {
task<void> answers_a_new_key(both& on, counts& got, std::string& heard) {
  co_await on.connect();
  co_await says(on, "held", io::more);
  const counts before = on.now();
  CHECK(on.server.state.update_key(true)); // and asks for ours
  bytes one(1), room(16);
  lease some = lease::borrow(one);
  some.append(1);
  (void)co_await on.server.state.write(std::move(some));
  CHECK((co_await on.client.state.read(lease::borrow(room), {})).status.has_value());
  got = on.since(before);
  co_await says(on, "", io::write);
  co_await hears(on, 4, heard);
}
} // namespace

TEST_CASE("tls levels: an answer to the peer's new key goes at once and leaves what waits") {
  both on(4096);
  counts got;
  std::string heard;
  REQUIRE(on.world.run(answers_a_new_key(on, got, heard)));
  CHECK_EQ(got.write, 1u);
  CHECK_EQ(got.more + got.flush, 0u);
  CHECK(heard == "held");
}

namespace {
task<void> alerts(both& on, counts& got) {
  co_await on.connect();
  const counts before = on.now();
  on.busy.hold();
  co_await says(on, "a", io::write);
  co_await says(on, "never sent", io::write);
  bytes forged(37), room(16); // a record under no key that the client has
  lease some = lease::borrow(forged);
  const auto record = some.append(37);
  std::ranges::fill(record, std::byte{0x5a});
  std::ranges::copy(
      std::to_array({std::byte{23}, std::byte{3}, std::byte{3}, std::byte{0}, std::byte{32}}),
      record.begin());
  (void)co_await on.server.state.transport().write(std::move(some));
  bool refused = false;
  try {
    (void)co_await on.client.state.read(lease::borrow(room), {});
  } catch (const failure&) {
    refused = true;
  }
  CHECK(refused);
  on.busy.let_go();
  co_await on.client.state.quiesce();
  got = on.since(before);
}
} // namespace

TEST_CASE("tls levels: an alert goes at once, though a write waits that it cuts off") {
  both on(4096);
  counts got;
  REQUIRE(on.world.run(alerts(on, got)));
  CHECK_EQ(got.write, 2u); // "a" and the alert
  CHECK_EQ(got.more + got.flush, 0u);
}

namespace {
task<void> behind_a_busy_one(both& on, counts& got, std::string& heard) {
  co_await on.connect();
  const counts before = on.now();
  on.busy.hold();
  co_await says(on, "a", io::write);
  co_await says(on, "due", io::write);
  co_await says(on, " and promised", io::more);
  on.busy.let_go();
  co_await hears(on, 17, heard);
  got = on.since(before);
}
} // namespace

TEST_CASE("tls levels: behind a busy transport, a promise doesn't hold back the write before it") {
  both on(4096);
  counts got;
  std::string heard;
  REQUIRE(on.world.run(behind_a_busy_one(on, got, heard)));
  CHECK_EQ(got.write, 2u);
  CHECK_EQ(got.more + got.flush, 0u);
  CHECK(heard == "adue and promised");
}

namespace {
task<void> flushes(both& on, bool& flushed) {
  co_await says(on, "", io::flush);
  flushed = true;
}
task<void> lets_go(both& on, const bool& flushed, bool& early) {
  early = flushed;
  on.busy.let_go();
  co_return;
}
task<void> flushes_a_busy_one(both& on, bool& early, counts& got) {
  co_await on.connect();
  const counts before = on.now();
  on.busy.hold();
  co_await says(on, "a", io::write);
  bool flushed = false;
  co_await when_all(flushes(on, flushed), lets_go(on, flushed, early));
  CHECK(flushed);
  got = on.since(before);
}
} // namespace

TEST_CASE("tls levels: a flush of nothing waits for the busy transport and then reaches it") {
  both on(4096);
  bool early = true;
  counts got;
  REQUIRE(on.world.run(flushes_a_busy_one(on, early, got)));
  CHECK(!early);
  CHECK_EQ(got.write, 1u);
  CHECK_EQ(got.flush, 1u);
}

namespace {
task<void> canceled_before_a_byte(both& on, counts& got, counts& redeemed, std::string& heard) {
  co_await on.connect();
  const counts before = on.now();
  on.busy.hold();
  co_await says(on, "a", io::write);
  co_await says(on, std::string(1024, 'm'), io::more); // `plain` is full
  io::cancel_source gone;
  gone.request_cancel();
  bytes one(1);
  lease some = lease::borrow(one);
  some.append(1);
  const auto wrote = co_await on.client.state.write(std::move(some), gone.token(), io::write);
  CHECK(!wrote.status.has_value());
  on.busy.let_go();
  co_await hears(on, 1025, heard);
  got = on.since(before);
  co_await says(on, "", io::write);
  redeemed = on.since(before);
}
} // namespace

TEST_CASE("tls levels: a write canceled before it took a byte leaves the promise before it") {
  both on(1024);
  counts got, redeemed;
  std::string heard;
  REQUIRE(on.world.run(canceled_before_a_byte(on, got, redeemed, heard)));
  CHECK_EQ(heard.size(), 1025u);
  CHECK_EQ(got.more, 1u);
  CHECK_EQ(got.write, 1u);
  CHECK_EQ(redeemed.write, 2u);
}
