// What a TLS stream does with the write levels (decision 0293), seen from the transport under
// it: what is written with io::more waits for a record, a flush reaches the transport also when
// TLS holds nothing, and every promise that TLS makes to its transport is kept. (The simulated
// stream panics when it is destroyed with one that was not.)
#include "rig.hpp"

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

using client_side = rig::side<rig::client_t, sim::stream>;
using server_side = rig::side<rig::server_t, sim::stream>;
using counts = sim::stream::mode_counts;

struct both {
  explicit both(std::size_t plain)
      : world(3), io(world), ends(sim::make_stream_pair(io)),
        client(keys.client_config(), std::move(ends.first), plain),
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
    const counts now = client.state.transport().write_modes();
    return {.more = now.more - before.more,
            .write = now.write - before.write,
            .flush = now.flush - before.flush,
            .ended = now.ended - before.ended};
  }
  counts now() { return client.state.transport().write_modes(); }

  sim::world world;
  sim::io_backend io;
  rig::credentials keys;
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
task<void> closes(both& on, std::string& heard) {
  co_await on.connect();
  co_await says(on, "last words", io::more);
  on.client.state.close();
  co_await hears(on, 10, heard);
}
} // namespace

TEST_CASE("tls levels: a close sends what was promised") {
  both on(4096);
  std::string heard;
  REQUIRE(on.world.run(closes(on, heard)));
  CHECK(heard == "last words");
}
