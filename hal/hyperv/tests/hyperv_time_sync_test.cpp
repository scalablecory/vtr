// The time synchronization service: the guest's answers to its messages, byte by byte, and a
// reading taken from the simulated service (testing/time_sync_model.hpp) in virtual time.
#include "vmbus_fixture.hpp"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/testing/time_sync_model.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/testing/testing.hpp>

namespace hv = vtr::hyperv;
using hv::time_sync_heard;
using hv::time_sync_version;
using model::time_service;
using vtr::time::instant;

namespace {

constexpr std::int64_t s = 1'000'000'000;
constexpr std::int64_t noon = 1'797'000'000 * s; // a day in December 2026

struct heard {
  time_sync_heard what;
  time_sync_version version;
  hv::host_time time;
  std::vector<std::byte> answer;
};
// Has a copy of `message`, of its exact size, answered.
heard ask(const std::vector<std::byte>& message, instant now = instant{100 * s},
          time_sync_version version = time_sync_version::v4) {
  const std::size_t size = message.size();
  const std::unique_ptr<std::byte[]> copy(new std::byte[size]);
  std::ranges::copy(message, copy.get());
  heard out{.what = {}, .version = version, .time = {}, .answer = {}};
  out.what = hv::answer_time_sync({copy.get(), size}, now, out.version, out.time);
  out.answer.assign(copy.get(), copy.get() + size);
  return out;
}
unsigned byte_of(const heard& from, std::size_t at) {
  return std::to_integer<unsigned>(from.answer[at]);
}

// The offer of versions with these major numbers.
std::vector<std::byte> versions(std::vector<std::uint16_t> frameworks,
                                std::vector<std::uint16_t> kinds) {
  model::hypervisor hyper;
  model::virtual_loop loop;
  model::vmbus_host host(hyper, loop);
  time_service service(host, loop);
  service.frameworks = std::move(frameworks);
  service.kinds = std::move(kinds);
  return service.negotiation();
}

struct time_fixture : model::bus_fixture<> {
  time_service service{host, loop};
  std::optional<hv::host_time> reading;

  time_fixture() { host.add(service.device); }
  std::string read(vtr::time::duration within = vtr::time::seconds(2),
                   vtr::io::cancel_token token = {}) {
    std::string how;
    const hv::channel_offer offer = offered(hv::time_sync_class);
    run(reading_time(*this, offer, loop.now() + within, token, how));
    return how;
  }

private:
  static vtr::task<void> reading_time(time_fixture& self, hv::channel_offer offer, instant deadline,
                                      vtr::io::cancel_token token, std::string& out) {
    try {
      self.reading = co_await hv::read_host_time(self.ex, *self.bus, self.interrupts, offer,
                                                 self.memory.take(4), 3, deadline, token);
      out = self.reading ? "ok" : "canceled";
    } catch (const vtr::failure& failed) {
      out = failed.what();
    }
  }
};

vtr::task<void> cancel_after(vtr::exec::executor& ex, vtr::time::duration span,
                             vtr::io::cancel_source& stop) {
  (void)co_await ex.sleep_for(span);
  stop.request_cancel();
}

} // namespace

TEST_CASE("time sync: of the versions offered the newest understood is agreed on") {
  const heard newest = ask(versions({1, 3}, {1, 3, 4, 9}), {}, time_sync_version::none);
  CHECK(newest.what == time_sync_heard::versions);
  CHECK(newest.version == time_sync_version::v4);
  CHECK_EQ(byte_of(newest, 25), 5u); // an answer
  CHECK_EQ(byte_of(newest, 18), 16u);
  CHECK_EQ(byte_of(newest, 28), 1u); // one framework version, one message version
  CHECK_EQ(byte_of(newest, 30), 1u);
  CHECK_EQ(byte_of(newest, 36), 3u);
  CHECK_EQ(byte_of(newest, 40), 4u);

  const heard older = ask(versions({3}, {1, 3}), {}, time_sync_version::none);
  CHECK(older.version == time_sync_version::v3);
  CHECK_EQ(byte_of(older, 40), 3u);
}

TEST_CASE("time sync: a host with no version understood is told so, and an agreement ends") {
  for (const auto& offer : {versions({1}, {3, 4}), versions({3}, {1, 5}), versions({3}, {1})}) {
    const heard got = ask(offer);
    CHECK(got.what == time_sync_heard::refused);
    CHECK(got.version == time_sync_version::none);
    CHECK_EQ(byte_of(got, 25), 5u);
    CHECK_EQ(byte_of(got, 28), 0u);
    CHECK_EQ(byte_of(got, 30), 0u);
  }
  // 4.1 is not 4.0.
  auto minor = versions({3}, {4, 5});
  minor[42] = std::byte{1};
  CHECK(ask(minor).what == time_sync_heard::refused);
}

TEST_CASE("time sync: an offer that names more versions than it holds gets no answer") {
  auto offer = versions({1, 3}, {3, 4});
  CHECK(ask(offer).what == time_sync_heard::versions);
  offer[30] = std::byte{3};
  const heard got = ask(offer);
  CHECK(got.what == time_sync_heard::malformed);
  CHECK(got.answer == offer);
  // One version alone holds what it says, but not the answer.
  CHECK(ask(versions({3}, {})).what == time_sync_heard::malformed);
  // Every length short of a whole offer.
  const auto whole = versions({3}, {4});
  for (std::size_t length = 0; length < whole.size(); ++length) {
    std::vector<std::byte> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
    if (length >= 28)
      vtr::store_le32(cut.data() + 4, static_cast<std::uint32_t>(length - 8));
    CHECK(ask(cut).what == time_sync_heard::malformed);
  }
}

TEST_CASE("time sync: a reading of version 4 is of the reference time it names") {
  const heard got = ask(time_service::reading(4, noon, instant{90 * s}, 1));
  REQUIRE(got.what == time_sync_heard::time);
  CHECK_EQ(got.time.unix_ns, noon);
  CHECK_EQ(got.time.at.ns, 90 * s);
  CHECK_EQ(got.time.unix_ns_at(instant{100 * s}), noon + 10 * s);
  CHECK_EQ(byte_of(got, 25), 5u);
  CHECK_EQ(byte_of(got, 12), 4u);
  // A sample is a reading too; a probe is not, and is answered.
  CHECK(ask(time_service::reading(4, noon, instant{90 * s}, 2)).what == time_sync_heard::time);
  const heard probe = ask(time_service::reading(4, noon, instant{90 * s}, 0));
  CHECK(probe.what == time_sync_heard::other);
  CHECK_EQ(byte_of(probe, 25), 5u);
}

TEST_CASE("time sync: a reading of version 3 is of the moment it came") {
  const heard got =
      ask(time_service::reading(3, noon, instant{}, 1), instant{100 * s}, time_sync_version::v3);
  REQUIRE(got.what == time_sync_heard::time);
  CHECK_EQ(got.time.unix_ns, noon);
  CHECK_EQ(got.time.at.ns, 100 * s);
}

TEST_CASE("time sync: a reading that cannot be true gets no answer") {
  const auto good = time_service::reading(4, noon, instant{90 * s}, 1);
  const auto with = [&](std::size_t at, std::uint64_t value) {
    auto out = good;
    vtr::store_le64(out.data() + at, value);
    return ask(out).what;
  };
  constexpr std::uint64_t epoch = 116'444'736'000'000'000;
  CHECK(with(28, epoch) == time_sync_heard::time); // 1970 itself
  CHECK(with(28, epoch - 1) == time_sync_heard::malformed);
  CHECK(with(28, epoch + INT64_MAX / 100) == time_sync_heard::time);
  CHECK(with(28, epoch + INT64_MAX / 100 + 1) == time_sync_heard::malformed);
  CHECK(with(28, ~std::uint64_t{0}) == time_sync_heard::malformed);
  CHECK(with(36, 100 * s / 100) == time_sync_heard::time); // now
  CHECK(with(36, 100 * s / 100 + 1) == time_sync_heard::malformed);
  CHECK(with(36, ~std::uint64_t{0}) == time_sync_heard::malformed);
  // Before a version is agreed; of a kind the service has not; cut short.
  for (const auto& reading : {good, time_service::reading(3, noon, instant{90 * s}, 1)})
    CHECK(ask(reading, instant{100 * s}, time_sync_version::none).what ==
          time_sync_heard::malformed);
  CHECK(with(12, 3) == time_sync_heard::malformed);
  auto cut = good;
  cut.resize(44);
  vtr::store_le32(cut.data() + 4, 36);
  CHECK(ask(cut).what == time_sync_heard::malformed);
  // A length past the packet's end.
  CHECK(with(0, std::uint64_t{good.size() - 7} << 32) == time_sync_heard::malformed);
}

TEST_CASE("time sync: a time past what 64 bits hold stays at their end") {
  const hv::host_time last{.unix_ns = INT64_MAX - 5, .at = instant{0}};
  CHECK_EQ(last.unix_ns_at(instant{5}), INT64_MAX);
  CHECK_EQ(last.unix_ns_at(instant{6}), INT64_MAX);
}

TEST_CASE("time sync: the host's time is read once, and the channel closed") {
  time_fixture t;
  CHECK_EQ(t.read(), std::string("ok"));
  REQUIRE(t.reading.has_value());
  CHECK_EQ(t.reading->unix_ns_at(t.loop.now()), t.service.unix_ns_at_zero + t.loop.now().ns);
  CHECK_EQ(unsigned{t.service.agreed}, 4u);
  t.pass(vtr::time::seconds(20));
  CHECK_EQ(t.memory.out, 0);
  CHECK_EQ(t.host.gpadls(), 0u);
  CHECK_EQ(t.service.answers, 2); // to the versions and the one reading
  // And can be read again.
  CHECK_EQ(t.read(), std::string("ok"));
  CHECK_EQ(t.service.opened, 2);
}

TEST_CASE("time sync: after a reading the host says nothing for five seconds, on a new bus too") {
  for (const bool anew : {false, true}) {
    time_fixture t;
    CHECK_EQ(t.read(), std::string("ok"));
    const instant first = t.loop.now();
    if (anew)
      CHECK_EQ(t.disconnect(), std::string("ok"));
    CHECK_EQ(t.read(vtr::time::seconds(2)), std::string(hv::describe(hv::error::host_timeout)));
    // The session that heard nothing has cost nothing: a longer wait gets the time.
    CHECK_EQ(t.read(vtr::time::seconds(10)), std::string("ok"));
    const vtr::time::duration after = t.loop.now() - first;
    CHECK(after >= vtr::time::seconds(5));
    CHECK(after < vtr::time::milliseconds(5100));
    CHECK_EQ(t.service.opened, 3);
  }
}

TEST_CASE("time sync: a reading given up between the versions and the time loses the service") {
  time_fixture t;
  t.service.reading_delay = vtr::time::milliseconds(50);
  (void)t.offered(hv::time_sync_class);
  CHECK_EQ(t.read(vtr::time::milliseconds(20)), std::string(hv::describe(hv::error::host_timeout)));
  t.pass(vtr::time::seconds(2));
  CHECK(!t.bus->find_offer(hv::time_sync_class).has_value());
  CHECK_EQ(t.memory.out, 0);
}

TEST_CASE("time sync: a host that only knows version 3 gives its time as well") {
  time_fixture t;
  t.service.kinds = {1, 3};
  CHECK_EQ(t.read(), std::string("ok"));
  REQUIRE(t.reading.has_value());
  CHECK_EQ(unsigned{t.service.agreed}, 3u);
  const std::int64_t off =
      t.service.unix_ns_at_zero + t.loop.now().ns - t.reading->unix_ns_at(t.loop.now());
  CHECK(off >= 0);
  CHECK(off < s / 1000);
}

TEST_CASE("time sync: a probe is passed over, and the next reading taken") {
  time_fixture t;
  t.service.reading_flags = 0;
  const instant start = t.loop.now();
  CHECK_EQ(t.read(vtr::time::seconds(10)), std::string("ok"));
  CHECK(t.loop.now() - start >= vtr::time::seconds(5));
}

TEST_CASE("time sync: a host that gives no time is given up at the deadline") {
  for (int which = 0; which < 3; ++which) {
    time_fixture t;
    t.service.silent = which == 0;
    t.service.timeless = which == 1;
    if (which == 2) // nothing it says makes sense
      t.service.edit = [](std::vector<std::byte>& bytes) { bytes[4] = std::byte{0xff}; };
    (void)t.offered(hv::time_sync_class);
    const instant start = t.loop.now();
    CHECK_EQ(t.read(vtr::time::seconds(2)), std::string(hv::describe(hv::error::host_timeout)));
    const vtr::time::duration took = t.loop.now() - start;
    CHECK(took >= vtr::time::seconds(2));
    CHECK(took < vtr::time::milliseconds(2100));
    t.pass(vtr::time::seconds(1));
    CHECK_EQ(t.memory.out, 0);
  }
}

TEST_CASE("time sync: a host with other versions is told so, and the reading fails at once") {
  time_fixture t;
  t.service.kinds = {1, 7};
  (void)t.offered(hv::time_sync_class);
  const instant start = t.loop.now();
  CHECK_EQ(t.read(), std::string(hv::describe(hv::error::no_common_version)));
  CHECK(t.loop.now() - start < vtr::time::seconds(1));
  t.pass(vtr::time::seconds(1));
  CHECK_EQ(t.service.answers, 1);
  CHECK_EQ(t.memory.out, 0);
}

TEST_CASE("time sync: a channel withdrawn while the host is asked ends the reading") {
  time_fixture t;
  t.service.timeless = true;
  (void)t.offered(hv::time_sync_class);
  t.loop.after(vtr::time::milliseconds(100), [&] { t.host.rescind(t.service.device); });
  CHECK_EQ(t.read(), std::string(hv::describe(hv::error::channel_ended)));
  t.pass(vtr::time::seconds(2));
  CHECK_EQ(t.memory.out, 0);
}

TEST_CASE("time sync: a reading canceled gives its memory back") {
  time_fixture t;
  t.service.timeless = true;
  (void)t.offered(hv::time_sync_class);
  vtr::io::cancel_source stop;
  t.ex.spawn(cancel_after(t.ex, vtr::time::milliseconds(100), stop));
  CHECK_EQ(t.read(vtr::time::seconds(60), stop.token()), std::string("canceled"));
  t.pass(vtr::time::seconds(1));
  CHECK_EQ(t.memory.out, 0);
}
