// A connection whose large buffers go back while nobody sends anything (resting_pages.hpp): when it
// gives them back and when it doesn't, what comes next, and that nothing is left in them. The test
// is the client, by hand, and the system under the server's stream, so it says how the bytes of
// each record come, and when a write is taken.
#include "rig.hpp"
#include <algorithm>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/allocators/pages.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/testing/keeping_stream.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls_stream/resting_pages.hpp>

using namespace vtr;
using io::testing::keeping_stream;
using io::testing::keeping_wire;

namespace {

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool pages_from_new = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr bool pages_from_new = true;
#else
constexpr bool pages_from_new = false;
#endif
#else
constexpr bool pages_from_new = false;
#endif

// A connection that can be told that it holds a part of a handshake message: no honest client sends
// one after its handshake (tls_connection_test has a real part).
struct half_server : rig::server_t {
  using rig::server_t::server_t;
  bool half = false;
  [[nodiscard]] bool mid_message() const noexcept { return half || rig::server_t::mid_message(); }
  std::size_t message_room = tls::max_record; // what the stream gave it last for such messages
  [[nodiscard]] bool move_messages(std::span<std::byte> storage) noexcept {
    const bool moved = rig::server_t::move_messages(storage);
    if (moved)
      message_room = storage.size();
    return moved;
  }
};

// The server's end.
class line {
public:
  using state_type =
      tls::stream_state<half_server, keeping_stream, alloc::default_pool, tls::resting_hook>;
  line(tls::two_rooms& rooms, const tls::stream_rooms& first, rig::credentials& keys,
       keeping_stream below)
      : large(first.buffers.in.data()), config_(keys.server_config()),
        conn_(config_, first.messages), state_(conn_, below, first.buffers) {
    state_.hook().use(rooms);
  }
  state_type& state() noexcept { return state_; }
  half_server& connection() noexcept { return conn_; }
  const std::byte* const large; // where the large part was at first

private:
  tls::server_config<rig::provider, rig::signer> config_;
  half_server conn_;
  state_type state_;
};
using pages = tls::resting_pages<line>;
// The large part's size: two records, 4 KiB and 16.
constexpr std::size_t large_size = 2 * tls::max_record + 4096 + 16384;

std::string pattern(std::size_t size) {
  std::string text(size, 'x');
  for (std::size_t at = 0; at < size; ++at)
    text[at] = static_cast<char>('a' + at * 7 % 26);
  return text;
}

struct world {
  // Keeps the heap's chunk, so that a part that went back is found in the same place.
  void* const pin = alloc::pages::allocate(alloc::pages::page_size());
  rig::credentials keys;
  keeping_wire on;
  std::optional<io::cancel_source> stop{std::in_place}; // of the server's reads
  fixed_buffer_pool<8192, 2> pool;
  pages* block = pages::make(keys, keeping_stream(on));
  tls::client_config<rig::provider, rig::auth_t> config = keys.client_config();
  rig::buffers room;
  rig::client_t client{config, room.storage};
  std::string heard;     // by the client, not looked at yet
  std::size_t taken = 0; // of `on.went`
  std::string says;      // records of the client's, not on their way yet
  std::string on_way;    // what `on.comes` looks into
  std::string at_client; // text
  std::string at_server;
  std::string ended; // how the server's last read did
  std::optional<task<void>> shaking, reading, writing;

  // Before its handshake is over only when asked for; `says` is the client's first message then.
  explicit world(bool connected = true) {
    shaking.emplace(shakes(block->inside()));
    shaking->handle().resume();
    const auto n = client.start(room.out);
    REQUIRE(n.has_value());
    says.assign(reinterpret_cast<const char*>(room.out.data()), *n);
    if (!connected)
      return;
    for (int turns = 0; turns < 8 && !(client.connected() && shaking->handle().done()); ++turns) {
      sends(says.size());
      hears();
    }
    REQUIRE(client.connected());
    REQUIRE(shaking->handle().done());
    shaking.reset();
  }
  ~world() {
    reading.reset();
    writing.reset();
    if (block != nullptr)
      goes();
    on.kept.reset();
    alloc::pages::deallocate(pin, alloc::pages::page_size());
  }
  static task<void> shakes(line& with) { (void)co_await with.state().handshake(); }
  line::state_type& state() { return block->inside().state(); }
  void goes() {
    state().close();
    on.take_write();
    pages::free(std::exchange(block, nullptr));
  }

  // The first `size` bytes of what the client says reach the server.
  void sends(std::size_t size) {
    REQUIRE(on.comes.empty());
    on_way = says.substr(0, size);
    says.erase(0, size);
    on.comes = on_way;
    while (on.poll()) {
    }
  }
  void client_writes(std::string_view text) {
    while (!text.empty()) {
      const auto w = client.write(std::as_bytes(std::span(text)), room.out);
      REQUIRE(w.has_value());
      says.append(reinterpret_cast<const char*>(room.out.data()), w->written);
      text.remove_prefix(w->consumed);
    }
  }
  // The client opens what the server sent.
  void hears() {
    heard.append(on.went, taken);
    taken = on.went.size();
    for (;;) {
      const tls::step st =
          client.receive(std::as_writable_bytes(std::span(heard)), std::span(room.out));
      REQUIRE(st.what != tls::event::failed);
      says.append(reinterpret_cast<const char*>(room.out.data()), st.written);
      if (st.what == tls::event::data)
        at_client.append(reinterpret_cast<const char*>(st.data.data()), st.data.size());
      heard.erase(0, st.consumed);
      if (st.consumed == 0 && st.written == 0)
        return;
    }
  }
  static task<void> reads(world& at, io::cancel_token until) {
    at.ended = "waits";
    try {
      const auto got = co_await at.state().read(at.pool.try_acquire(), until);
      at.ended = !got.status ? "canceled" : *got.status == 0 ? "end" : "data";
      const auto bytes = got.buffer.bytes();
      at.at_server.append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    } catch (const vtr::failure&) {
      at.ended = "failed";
    }
  }
  void begins_read() {
    reading.emplace(reads(*this, stop->token()));
    reading->handle().resume();
  }
  // The server reads until nothing more is there; then one read waits.
  void reads_on() {
    do
      begins_read();
    while (ended == "data");
  }
  // As a server does at its quiet time: the read that waits is ended, and then the stream rests.
  void falls_quiet() {
    REQUIRE(state().can_rest());
    stop->request_cancel();
    while (on.poll()) {
    }
    REQUIRE(ended == "canceled");
    stop.emplace();
    state().rest();
  }
  static task<void> writes(line::state_type& to, std::string text, io::write_mode how) {
    lease all = lease::borrow(std::as_writable_bytes(std::span(text)));
    all.set_region(0, static_cast<std::uint32_t>(text.size()));
    (void)co_await to.write(std::move(all), {}, how);
  }
  void server_writes(std::string_view text, io::write_mode how = io::write) {
    writing.emplace(writes(state(), std::string(text), how));
    writing->handle().resume();
  }
  // Whether the large part is nobody's. The page heap gives the lowest that fits.
  [[nodiscard]] bool gave_back(bool* clean = nullptr) const {
    void* const again = alloc::pages::allocate(large_size);
    const bool same = again == block->inside().large;
    if (same && clean != nullptr) {
      const std::span all(static_cast<const std::byte*>(again), large_size);
      *clean = std::ranges::count(all, std::byte{0}) == std::ptrdiff_t{large_size};
    }
    alloc::pages::deallocate(again, large_size);
    return same;
  }
  // The same, where it can be seen.
  [[nodiscard]] bool has(bool large) const { return pages_from_new || gave_back() != large; }
};

} // namespace

TEST_CASE("tls stream: one that rests has no large buffers, and the next record of any size is "
          "whole, in any pieces") {
  for (const std::size_t size : {1u, 100u, 2025u, 2026u, 2027u, 5000u, 16384u, 40'000u}) {
    for (const std::size_t first : {std::size_t{1}, std::size_t{5}, std::size_t{2048}, size + 22}) {
      world at;
      at.reads_on();
      const std::string text = pattern(size);
      for (int pauses = 0; pauses < 3; ++pauses) {
        CHECK(at.has(true));
        at.falls_quiet();
        CHECK(at.has(false));
        at.begins_read();
        CHECK(at.ended == "waits");
        CHECK(at.has(false)); // a read that waits needs none
        CHECK_EQ(at.block->inside().connection().message_room, 0u);
        at.at_server.clear();
        at.at_client.clear();
        at.client_writes(text);
        at.sends(std::min(first, at.says.size()));
        CHECK(at.has(true));
        for (;;) {
          if (at.ended == "data")
            at.reads_on();
          if (at.says.empty())
            break;
          at.sends(at.says.size());
        }
        CHECK(at.at_server == text);
        CHECK(at.block->inside().connection().message_room > 0);
        const std::uint64_t records = at.client.stats().records_received;
        at.server_writes(text);
        while (at.writing && !at.writing->handle().done())
          at.on.poll();
        at.hears();
        CHECK(at.at_client == text);
        // A busy one's records are large again.
        CHECK(at.client.stats().records_received - records <= size / 4096 + 1);
      }
    }
  }
}

TEST_CASE("tls stream: nothing is left in the large buffers that went back") {
  world at;
  at.reads_on();
  at.client_writes(pattern(9000));
  at.sends(at.says.size());
  at.reads_on();
  at.server_writes(pattern(3000));
  CHECK_EQ(at.at_server.size(), 9000u);
  at.falls_quiet();
  bool clean = false;
  // (A sanitizer's allocator takes them elsewhere, and writes into what goes back.)
  CHECK(at.gave_back(&clean) || pages_from_new);
  CHECK(clean || pages_from_new);
}

TEST_CASE("tls stream: nothing is left in either part when the connection goes, resting or not") {
  for (const bool rests : {false, true}) {
    world at;
    at.reads_on();
    at.client_writes(pattern(9000));
    at.sends(at.says.size());
    at.reads_on();
    at.server_writes(pattern(3000));
    if (rests) {
      at.falls_quiet();
      at.begins_read();
      at.server_writes(pattern(200)); // through the small ones
    }
    at.stop->request_cancel();
    CHECK(at.on.poll());
    const auto is_clean = [](const void* was, std::size_t size) {
      void* const again = alloc::pages::allocate(size);
      const std::span all(static_cast<const std::byte*>(again), size);
      const bool clean =
          again == was && std::ranges::count(all, std::byte{0}) == std::ptrdiff_t(size);
      alloc::pages::deallocate(again, size);
      return clean;
    };
    const void* const block = at.block;
    const void* const large = at.block->inside().large;
    at.goes();
    CHECK(pages_from_new || is_clean(large, large_size));
    CHECK(pages_from_new || is_clean(block, sizeof(pages)));
  }
}

// What came after the pause is written into the large buffers by several ways: a record that had to
// be moved there, a large one that came whole, and output once the small buffer is empty.
TEST_CASE("tls stream: nothing is left in the large buffers after a second pause") {
  for (const std::size_t size : {100u, 5000u, 16384u}) {
    world at;
    at.reads_on();
    at.falls_quiet();
    at.begins_read();
    at.client_writes(pattern(size));
    at.sends(at.says.size());
    while (at.ended == "data")
      at.reads_on();
    at.server_writes(pattern(size));
    while (!at.writing->handle().done())
      at.on.poll();
    CHECK_EQ(at.at_server.size(), size);
    at.falls_quiet();
    bool clean = false;
    CHECK(at.gave_back(&clean) || pages_from_new);
    CHECK(clean || pages_from_new);
  }
}

TEST_CASE("tls stream: the large buffers stay while anything needs them") {
  // Each makes one thing that is in the way, asks, and takes it away again.
  const auto asks = [](auto&& makes, auto&& ends) {
    world at;
    at.reads_on();
    makes(at);
    CHECK(!at.state().can_rest());
    at.state().rest();
    CHECK(at.has(true));
    ends(at);
    if (at.ended == "data")
      at.reads_on();
    CHECK(at.state().can_rest());
    at.falls_quiet();
    CHECK(at.has(false));
  };
  const auto sends_rest = [](world& at) { at.sends(at.says.size()); };
  // A part of a record.
  asks(
      [](world& at) {
        at.client_writes("half");
        at.sends(3);
      },
      sends_rest);
  // Text that was opened, of which a read took a half.
  asks(
      [](world& at) {
        at.client_writes(pattern(16384));
        at.sends(at.says.size());
        CHECK_EQ(at.at_server.size(), 8192u);
      },
      [](world&) {});
  // A record that the system hasn't taken.
  asks(
      [](world& at) {
        at.on.writes_wait = true;
        at.server_writes("slow");
      },
      [](world& at) {
        at.on.writes_wait = false;
        at.on.take_write();
      });
  // A part of a handshake message.
  asks([](world& at) { at.block->inside().connection().half = true; },
       [](world& at) { at.block->inside().connection().half = false; });
  // Text that waits for more.
  asks([](world& at) { at.server_writes("and", io::more); },
       [](world& at) { at.server_writes(" so on"); });
}

TEST_CASE("tls stream: one that is ending, or that lost its read, keeps its large buffers") {
  const auto asks = [](auto&& makes) {
    world at;
    at.reads_on();
    makes(at);
    at.state().rest();
    CHECK(at.has(true));
  };
  asks([](world& at) { // the client's close_notify
    const auto n = at.client.close(at.room.out);
    REQUIRE(n.has_value());
    at.says.append(reinterpret_cast<const char*>(at.room.out.data()), *n);
    at.sends(at.says.size());
    CHECK(at.ended == "end");
    CHECK(!at.state().can_rest());
  });
  asks([](world& at) { // the transport's end
    at.on.closed = true;
    CHECK(at.on.poll());
    CHECK(at.ended == "failed");
    CHECK(!at.state().can_rest());
  });
  asks([](world& at) { // the server's own
    at.server_writes("bye", io::write | io::end);
    CHECK(!at.state().can_rest());
  });
  asks([](world& at) { at.reading.reset(); }); // the system may still write into `in`
  asks([](world&) {});                         // a read is under way
}

TEST_CASE("tls stream: a KeyUpdate that comes while it rests is answered, and both keys go on") {
  world at;
  at.reads_on();
  for (int times = 0; times < 2; ++times) {
    at.falls_quiet();
    at.begins_read();
    const auto n = at.client.update_key(true, at.room.out);
    REQUIRE(n.has_value());
    at.says.append(reinterpret_cast<const char*>(at.room.out.data()), *n);
    at.sends(at.says.size());
    CHECK(at.ended == "waits");
    at.hears();
    at.client_writes("new key");
    at.sends(at.says.size());
    at.reads_on();
    at.server_writes("mine too");
    at.hears();
  }
  CHECK(at.at_server == "new keynew key");
  CHECK(at.at_client == "mine toomine too");
  CHECK_EQ(at.client.stats().key_updates_received, 2u);
}

TEST_CASE("tls stream: what is written while it rests arrives, also when the client speaks in "
          "the middle") {
  const std::string text = pattern(10'000);
  for (const bool speaks : {false, true}) {
    world at;
    at.reads_on();
    at.falls_quiet();
    at.begins_read();
    at.on.writes_wait = true;
    at.server_writes(text);
    CHECK(at.has(false));
    if (speaks) {
      at.client_writes(pattern(5000));
      at.sends(at.says.size());
      CHECK(at.has(true));
    }
    int turns = 0;
    for (; at.on.writing && turns < 1000; ++turns)
      at.on.take_write();
    REQUIRE(at.writing->handle().done());
    if (speaks) // large records from the second on, though there was always more to send
      CHECK(turns < 8);
    else
      CHECK(turns > 100);
    at.hears();
    CHECK(at.at_client == text);
    if (speaks)
      at.reads_on();
    CHECK_EQ(at.at_server.size(), speaks ? 5000u : 0u);
    at.falls_quiet();
    CHECK(at.has(false));
  }
}

TEST_CASE(
    "tls stream: text that waits for more while it rests comes along when the client speaks") {
  world at;
  at.reads_on();
  at.falls_quiet();
  at.begins_read();
  at.server_writes("and", io::more);
  at.client_writes("hello");
  at.sends(at.says.size());
  const std::size_t before = at.on.went.size();
  at.server_writes(pattern(4000));
  CHECK_EQ(at.on.went.size() - before, 4003u + 22); // one record
  at.hears();
  CHECK(at.at_client == "and" + pattern(4000));
}

// The answer to a KeyUpdate is put behind a record that is being written, and moves to the front
// afterwards.
TEST_CASE("tls stream: nothing is left of what was queued while a write was under way") {
  world at;
  at.reads_on();
  at.on.writes_wait = true;
  at.server_writes(pattern(4096));
  const auto n = at.client.update_key(true, at.room.out);
  REQUIRE(n.has_value());
  at.says.append(reinterpret_cast<const char*>(at.room.out.data()), *n);
  at.sends(at.says.size());
  for (int turns = 0; at.on.writing && turns < 10; ++turns)
    at.on.take_write();
  at.hears();
  CHECK_EQ(at.client.stats().key_updates_received, 1u);
  at.falls_quiet();
  bool clean = false;
  CHECK(at.gave_back(&clean) || pages_from_new);
  CHECK(clean || pages_from_new);
}

// One delivery has the first part of a handshake message, which is kept, and a record that ends the
// connection before anything else is read.
TEST_CASE("tls stream: nothing is left of a handshake message whose connection failed at once") {
  world at(false);
  const std::string hello = std::exchange(at.says, {}).substr(5);
  const auto record = [](char type, std::string_view text) {
    return std::string{type, 3, 1, 0, static_cast<char>(text.size())} + std::string(text);
  };
  at.says = record(22, hello.substr(0, 100)) + record(99, "no such type");
  at.sends(at.says.size());
  REQUIRE(at.shaking->handle().done());
  CHECK(at.block->inside().connection().mid_message());
  at.shaking.reset();
  const std::byte* const large = at.block->inside().large;
  at.goes();
  void* const again = alloc::pages::allocate(large_size);
  if (again == large) {
    const std::span all(static_cast<const std::byte*>(again), large_size);
    CHECK(std::ranges::count(all, std::byte{0}) == std::ptrdiff_t{large_size});
  } else {
    CHECK(pages_from_new);
  }
  alloc::pages::deallocate(again, large_size);
}

TEST_CASE("tls stream: a transport read that outlives a connection keeps its pages, resting or "
          "not") {
  for (const bool rests : {true, false}) {
    world at;
    at.reads_on();
    at.server_writes(pattern(3000));
    if (rests) {
      at.falls_quiet();
      at.begins_read();
    }
    const std::byte* const large = at.block->inside().large;
    at.reading.reset();
    REQUIRE(!at.on.kept.empty());
    const std::span<std::byte> room = at.on.kept.spare();
    CHECK_EQ(room.size(), rests ? 2048u : tls::max_record);
    const auto* const inside = reinterpret_cast<const std::byte*>(&at.block->inside());
    at.goes();
    CHECK(std::ranges::count(std::span(inside, sizeof(line)), std::byte{0}) ==
          std::ptrdiff_t{sizeof(line)});
    if (!rests) { // and everything beside `in`, at once
      const std::span others(large + tls::max_record, large_size - tls::max_record);
      CHECK(std::ranges::count(others, std::byte{0}) == std::ssize(others));
    }
    std::memset(room.data(), 0xee, room.size()); // on linux-asan: it is memory still
    at.on.kept.reset();
    if (!rests && !pages_from_new) { // what the system wrote is gone too
      void* const again = alloc::pages::allocate(large_size);
      REQUIRE(again == large);
      CHECK(std::ranges::count(std::span(large, large_size), std::byte{0}) ==
            std::ptrdiff_t{large_size});
      alloc::pages::deallocate(again, large_size);
    }
  }
}

TEST_CASE("tls stream: before its handshake is over it keeps its large buffers") {
  rig::credentials keys;
  keeping_wire on;
  pages* const block = pages::make(keys, keeping_stream(on));
  REQUIRE(block != nullptr);
  CHECK(!block->inside().state().can_rest());
  block->inside().state().rest();
  pages::free(block);
}
