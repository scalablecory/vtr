// The bus against the simulated host: versions, offers, shared memory, opening and closing,
// and what becomes of all that when the host refuses, is late, never answers, withdraws a
// channel or lies.
#include "vmbus_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using hyperv::vmbus_version;
using model::bus_fixture;
using model::said;
using type = hyperv::channel_message_type;

namespace {

const std::string ok = "ok", canceled = "canceled";

// Requests cancellation once `delay` has passed.
struct cancel_after {
  cancel_after(exec::executor& ex, time::duration delay) : at(ex, source, ex.now() + delay) {}
  io::cancel_source source;
  exec::executor::deadline at;
};

} // namespace

// --- versions ---------------------------------------------------------------------------

TEST_CASE("the newest version both sides know is agreed, going down the list") {
  // The host's newest, and how many contacts it takes to find it.
  struct {
    vmbus_version newest;
    std::size_t contacts;
  } const hosts[] = {{vmbus_version::v6_0, 1}, {vmbus_version::v5_3, 2}, {vmbus_version::v5_2, 3},
                     {vmbus_version::v5_1, 4}, {vmbus_version::v5_0, 5}, {vmbus_version::v4_1, 6},
                     {vmbus_version::v4_0, 7}};
  for (const auto& each : hosts) {
    bus_fixture f;
    std::erase_if(f.host.versions,
                  [&](std::uint32_t v) { return v > static_cast<std::uint32_t>(each.newest); });
    CHECK_EQ(f.connect(), ok);
    REQUIRE(f.version.has_value());
    CHECK(*f.version == each.newest);
    CHECK(f.bus->version() == each.newest);
    CHECK_EQ(f.host.version, static_cast<std::uint32_t>(each.newest));
    CHECK_EQ(f.host.contact_vp, 3u);
    CHECK_EQ(f.host.count(type::initiate_contact), each.contacts);
    CHECK_EQ(f.host.count(type::request_offers), 1u);
    CHECK_EQ(f.bus->unexpected(), 0u);
  }
}

TEST_CASE("a host without the 5.x contact connection is asked for the versions before it") {
  bus_fixture f;
  f.host.has_contact_connection = false;
  f.host.versions = {0x40000};
  CHECK_EQ(f.connect(), ok);
  CHECK(f.bus->version() == vmbus_version::v4_0);
  CHECK_EQ(f.host.count(type::initiate_contact), 2u); // 4.1 and 4.0; none of 5.x got there
}

TEST_CASE("a configuration without a version or with no time to answer is the caller's error") {
  CHECK(hyperv::vmbus_config{.vp = 0}.valid());
  const hyperv::vmbus_config refused[] = {{.vp = 0, .versions = {}},
                                          {.vp = 0, .reply_timeout = time::duration{0}},
                                          {.vp = 0, .unload_timeout = time::duration{0}}};
  for (const auto& config : refused) {
    CHECK(!config.valid());
    CHECK(vtr::testing::panics([&] {
      bus_fixture f;
      (void)f.connect(config);
    }));
  }
}

TEST_CASE("only the versions the caller names are proposed") {
  bus_fixture f;
  constexpr vmbus_version only[] = {vmbus_version::v5_1};
  CHECK_EQ(f.connect({.vp = 0, .versions = only}), ok);
  CHECK(f.bus->version() == vmbus_version::v5_1);
}

TEST_CASE("no VMBus, no common version and a refused connection are told apart") {
  {
    bus_fixture f;
    f.host.absent = true;
    CHECK_EQ(f.connect(), said(error::no_vmbus));
    f.host.absent = false; // nothing was left behind: it can be tried again
    CHECK_EQ(f.connect(), ok);
  }
  {
    bus_fixture f;
    f.host.versions = {0x20004};
    CHECK_EQ(f.connect(), said(error::no_common_version));
    CHECK_EQ(f.host.count(type::initiate_contact), 7u);
  }
  {
    bus_fixture f;
    f.host.contact_state = 1;
    CHECK_EQ(f.connect(), said(error::contact_refused));
    CHECK_EQ(f.host.count(type::initiate_contact), 1u);
  }
  {
    bus_fixture f;
    f.host.failing = {type::initiate_contact};
    f.host.post_failure = 6;
    CHECK_EQ(f.connect(), said(error::access_denied));
  }
}

TEST_CASE("a 5.x reply without a connection ends the attempt") {
  bus_fixture f;
  f.host.mute = {type::initiate_contact};
  f.loop.after(time::milliseconds(1), [&] {
    constexpr std::byte reply[] = {std::byte{15}, {}, {}, {}, {}, {}, {}, {}, std::byte{1}};
    f.host.say(reply);
  });
  CHECK_EQ(f.connect(), said(error::bad_version_reply));
  CHECK_EQ(f.connect(), said(error::bus_connected));
}

TEST_CASE("a contact never answered ends at its bound, and the bus is to be left first") {
  bus_fixture f;
  f.host.mute = {type::initiate_contact};
  const time::instant start = f.loop.now();
  CHECK_EQ(f.connect({.vp = 3, .reply_timeout = time::seconds(2)}), said(error::host_timeout));
  CHECK_EQ((f.loop.now() - start).count_ms(), 2000);
  CHECK(f.loop.sleeps < 10);                             // it slept, and did not spin
  f.host.say_numbers(type::version_response, {1, 0x51}); // late
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.bus->unexpected(), 0u);                     // it is what was asked
  f.host.say_numbers(type::version_response, {1, 0x51}); // and again
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.bus->unexpected(), 1u);
  CHECK(!f.bus->connected());
  CHECK_EQ(f.connect(), said(error::bus_connected));
}

TEST_CASE("the wait for the offers has a bound too") {
  bus_fixture f;
  f.host.mute = {type::request_offers};
  CHECK_EQ(f.connect(), said(error::host_timeout));
  CHECK(f.bus->connected());
  CHECK_EQ(f.disconnect(), ok);
}

TEST_CASE("a canceled contact leaves the bus usable only if it was never posted") {
  {
    bus_fixture f;
    f.host.busy_posts = 3; // after 1, 2 and 4 ms
    cancel_after soon(f.ex, time::milliseconds(2));
    CHECK_EQ(f.connect({.vp = 3}, soon.source.token()), canceled);
    CHECK_EQ(f.host.count(type::initiate_contact), 0u);
    f.host.busy_posts = 0;
    CHECK_EQ(f.connect(), ok);
  }
  {
    bus_fixture f;
    f.host.mute = {type::initiate_contact};
    cancel_after soon(f.ex, time::milliseconds(2));
    CHECK_EQ(f.connect({.vp = 3}, soon.source.token()), canceled);
    CHECK_EQ(f.connect(), said(error::bus_connected));
  }
}

TEST_CASE("a bus the firmware left connected starts afresh") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  {
    // The firmware's driver: its own bus object, a channel open, and gone without a word.
    hyperv::vmbus_channel firmware(f.ex);
    CHECK_EQ(f.open(firmware, f.offered()), ok);
    f.interrupts.detach(firmware);
  }
  f.bus.reset();
  f.bus.emplace(f.ex, f.host, f.synic, f.offers, f.gpadls);
  CHECK_EQ(f.host.gpadls(), 1u);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK_EQ(f.host.gpadls(), 1u); // the new one: the contact dropped the firmware's
  CHECK_EQ(f.close(channel), ok);
}

// --- offers -----------------------------------------------------------------------------

TEST_CASE("offers are found by class and number, first channels only") {
  model::host_device first = model::echo_device(1), second = model::echo_device(2),
                     sub = model::echo_device(3), other = model::echo_device(4);
  sub.subchannel = 1;
  other.type = model::other_class;
  bus_fixture f;
  for (auto* device : {&sub, &first, &other, &second})
    f.host.add(*device);
  CHECK_EQ(f.connect(), ok);
  const auto one = f.bus->find_offer(model::echo_class), two = f.bus->find_offer(first.type, 1);
  REQUIRE(one.has_value() && two.has_value());
  CHECK(one->instance == first.instance);
  CHECK(two->instance == second.instance);
  CHECK(!f.bus->find_offer(model::echo_class, 2).has_value());
  CHECK(f.bus->find_offer(model::other_class)->instance == other.instance);
}

namespace {
task<void> wait_for_offer(hyperv::vmbus& bus, time::instant deadline,
                          std::optional<hyperv::channel_offer>& out) {
  out = co_await bus.wait_offer(model::echo_class, 0, deadline);
}
} // namespace

TEST_CASE("an offer made later is waited for, up to a deadline") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  CHECK_EQ(f.connect(), ok);
  std::optional<hyperv::channel_offer> got;
  f.run(wait_for_offer(*f.bus, f.loop.now() + time::seconds(1), got));
  CHECK(!got.has_value());
  f.loop.after(time::seconds(5), [&] { f.host.add(echo); });
  const time::instant start = f.loop.now();
  f.run(wait_for_offer(*f.bus, time::instant::max(), got));
  CHECK(got.has_value());
  CHECK_EQ((f.loop.now() - start).count_ms(), 5000);
}

TEST_CASE("offers beyond the slots are dropped and counted") {
  std::vector<model::host_device> devices;
  for (std::uint8_t i = 0; i < 3; ++i)
    devices.push_back(model::echo_device(i));
  bus_fixture<2> f;
  for (auto& device : devices)
    f.host.add(device);
  CHECK_EQ(f.connect(), ok);
  CHECK(f.bus->find_offer(model::echo_class, 1).has_value());
  CHECK_EQ(f.bus->offers_dropped(), 1u);
}

TEST_CASE("an offer nobody uses is released when it is rescinded, and its slot used again") {
  model::host_device echo = model::echo_device();
  bus_fixture<1> f;
  f.host.add(echo);
  const auto old = f.offered();
  for (int round = 1; round <= 3; ++round) {
    f.host.rescind(echo);
    f.pass(time::milliseconds(1));
    CHECK(!f.bus->find_offer(model::echo_class).has_value());
    CHECK_EQ(f.host.count(type::relid_released), static_cast<std::size_t>(round));
    f.host.add(echo);
    f.pass(time::milliseconds(1));
    CHECK(f.bus->find_offer(model::echo_class).has_value());
  }
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, old), said(error::offer_gone)); // even if the relid were the same
  CHECK_EQ(f.memory.out, 0);
}

// --- opening and closing ----------------------------------------------------------------

TEST_CASE("an open tells the host where the rings are, and a close gives the memory back") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  hyperv::vmbus_channel channel(f.ex);
  CHECK(channel.ended());
  CHECK_EQ(f.open(channel, offer, 9, 5), ok);
  CHECK(!channel.ended());
  model::host_channel* const seen = f.host.channel_of(echo);
  REQUIRE(seen != nullptr);
  CHECK(seen->open);
  CHECK_EQ(seen->in_page, 5u);
  CHECK_EQ(seen->target_vp, 3u);
  CHECK_EQ(f.host.ring_bytes(*seen, false), 4 * std::size_t{4096});
  CHECK_EQ(f.host.ring_bytes(*seen, true), 3 * std::size_t{4096});
  CHECK_EQ(f.host.index(*seen, false, 16), 1u); // the ring the guest writes: its features
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.close(channel), ok);
  CHECK(channel.ended());
  CHECK(!seen->open);
  CHECK_EQ(f.host.gpadls(), 0u);
  CHECK_EQ(f.returned.capacity(), 9u * 4096);
  f.returned.reset();
  CHECK_EQ(f.memory.out, 0);
  CHECK(f.host.heard[f.host.heard.size() - 2] == type::close); // before the teardown
}

TEST_CASE("a closed channel's offer opens again, with the same object or another") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  for (int i = 0; i < 5; ++i) {
    CHECK_EQ(f.open(channel, f.offered()), ok);
    CHECK_EQ(f.close(channel), ok);
  }
  hyperv::vmbus_channel another(f.ex);
  CHECK_EQ(f.open(another, f.offered()), ok);
  CHECK_EQ(f.close(another), ok);
  CHECK_EQ(f.host.count(type::open), 6u);
  CHECK_EQ(f.bus->unexpected(), 0u);
}

namespace {
task<void> open_with_user_bytes(bus_fixture<>& f, hyperv::vmbus_channel& channel) {
  const auto offer = f.bus->find_offer(model::echo_class);
  std::array<std::byte, 120> user;
  user.fill(std::byte{0xa5});
  (void)co_await f.bus->open(channel, *offer, f.memory.take(4),
                             {.vp = 0, .out_ring_bytes = 8192, .user = user});
}
} // namespace

TEST_CASE("the device's own bytes go with the open") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  (void)f.offered();
  hyperv::vmbus_channel channel(f.ex);
  f.run(open_with_user_bytes(f, channel));
  const auto* const seen = f.host.channel_of(echo);
  REQUIRE(seen != nullptr && seen->user.size() == 120);
  CHECK(std::ranges::all_of(seen->user, [](std::byte b) { return b == std::byte{0xa5}; }));
}

TEST_CASE("memory of any size is described page by page, in as many messages as it takes") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  // The header takes 26 page numbers and a body 28; the last is the most there can be.
  struct {
    std::size_t pages, bodies;
  } const sizes[] = {{1, 0}, {26, 0}, {27, 1}, {54, 1}, {55, 2}, {8190, 292}};
  for (const auto& size : sizes) {
    lease part = f.memory.take(size.pages);
    const std::byte* const start = part.storage();
    const std::size_t before = f.host.count(type::gpadl_body);
    CHECK_EQ(f.share(offer, std::move(part)), ok);
    CHECK_EQ(f.host.count(type::gpadl_body) - before, size.bodies);
    bool all = true;
    for (std::size_t i = 0; i < size.pages; ++i)
      all = all && f.host.holds(start + i * 4096, 4096);
    CHECK(all);
    CHECK_EQ(f.unshare(f.shared), ok);
    CHECK(f.returned.storage() == start);
    f.returned.reset();
  }
  CHECK_EQ(f.share(offer, f.memory.take(8191)), said(error::bad_shared_memory));
  CHECK_EQ(f.memory.out, 0);
}

TEST_CASE("what cannot be opened or shared is refused before the host hears of it") {
  model::host_device echo = model::echo_device(), second = model::echo_device(2);
  bus_fixture<4, 2> f;
  f.host.add(echo);
  f.host.add(second);
  hyperv::vmbus_channel channel(f.ex), another(f.ex);
  CHECK_EQ(f.open(channel, {}), said(error::bus_not_connected));
  const auto offer = f.offered();
  CHECK_EQ(f.open(channel, {}), said(error::offer_gone));
  CHECK_EQ(f.open(channel, offer, 8, 1), said(error::bad_shared_memory)); // no data page
  CHECK_EQ(f.open(channel, offer, 8, 7), said(error::bad_shared_memory)); // nor in the other
  static hyperv::page shifted[4];
  CHECK_EQ(f.share(offer, lease::borrow({shifted[0].bytes + 8, 8192})),
           said(error::bad_shared_memory));
  CHECK_EQ(f.share(offer, lease::borrow({shifted[0].bytes, 4000})), said(error::bad_shared_memory));
  CHECK_EQ(f.share(offer, {}), said(error::bad_shared_memory));
  CHECK_EQ(f.host.count(type::gpadl_header), 0u);

  CHECK_EQ(f.open(channel, offer), ok);
  CHECK_EQ(f.open(another, offer), said(error::channel_in_use));
  CHECK_EQ(f.open(channel, *f.bus->find_offer(model::echo_class, 1)), said(error::channel_in_use));
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::too_many_shares));
  CHECK_EQ(f.memory.out, 2);
  CHECK_EQ(f.unshare(f.shared), ok);
  CHECK_EQ(f.close(channel), ok);
}

TEST_CASE("a host that refuses the memory or the open leaves both as they were") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  hyperv::vmbus_channel channel(f.ex);
  f.host.refuse_gpadls = 1;
  CHECK_EQ(f.open(channel, offer), said(error::share_refused));
  CHECK_EQ(f.memory.out, 0); // never the host's
  CHECK_EQ(f.host.count(type::gpadl_teardown), 0u);
  echo.refuse_open = true;
  CHECK_EQ(f.open(channel, offer), said(error::open_refused));
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.memory.out, 0); // once torn down
  CHECK_EQ(f.host.count(type::gpadl_teardown), 1u);
  CHECK_EQ(f.host.count(type::close), 0u);
  echo.refuse_open = false;
  CHECK_EQ(f.open(channel, offer), ok);
  CHECK_EQ(f.close(channel), ok);
}

TEST_CASE("a channel object destroyed while open closes behind the caller's back") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  {
    hyperv::vmbus_channel channel(f.ex);
    CHECK_EQ(f.open(channel, f.offered()), ok);
  }
  CHECK_EQ(f.memory.out, 1); // the host was not told yet
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.host.count(type::close), 1u);
}

// --- a host that is late, or silent -----------------------------------------------------

TEST_CASE("memory whose sharing was given up is the host's until it answers") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  f.host.late[type::gpadl_header] = time::seconds(12); // the bound is 10
  CHECK_EQ(f.share(offer, f.memory.take(30)), said(error::host_timeout));
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.bus->withheld_pages(), 30u);
  CHECK_EQ(f.host.count(type::gpadl_teardown), 0u); // the host would not know of it yet
  f.pass(time::seconds(3));
  CHECK_EQ(f.host.count(type::gpadl_teardown), 1u);
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.bus->withheld_pages(), 0u);
}

TEST_CASE("an open given up is closed if the host says yes later, before its rings go") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  hyperv::vmbus_channel channel(f.ex);
  f.host.late[type::open] = time::seconds(12);
  CHECK_EQ(f.open(channel, offer), said(error::host_timeout));
  CHECK_EQ(f.open(channel, offer), said(error::channel_in_use)); // the answer is outstanding
  CHECK_EQ(f.host.count(type::gpadl_teardown), 0u);
  f.pass(time::seconds(3));
  CHECK_EQ(f.host.count(type::close), 1u);
  CHECK_EQ(f.memory.out, 0);
  f.host.late.clear();
  CHECK_EQ(f.open(channel, offer), ok);
  CHECK_EQ(f.close(channel), ok);
}

TEST_CASE("an open given up needs no close if the host says no later") {
  model::host_device echo = model::echo_device();
  echo.refuse_open = true;
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  f.host.late[type::open] = time::seconds(12);
  CHECK_EQ(f.open(channel, f.offered()), said(error::host_timeout));
  f.pass(time::seconds(3));
  CHECK_EQ(f.host.count(type::close), 0u);
  CHECK_EQ(f.memory.out, 0);
}

TEST_CASE("an open given up and then rescinded is closed without an answer") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  f.host.mute = {type::open};
  CHECK_EQ(f.open(channel, f.offered()), said(error::host_timeout));
  CHECK_EQ(f.memory.out, 1);
  f.host.rescind(echo);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.host.count(type::close), 1u);
  CHECK_EQ(f.memory.out, 1);
  f.pass(hyperv::rescind_linger);
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.host.count(type::relid_released), 1u);
}

TEST_CASE("memory the host never lets go of is withheld until the bus is disconnected") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.host.mute = {type::gpadl_teardown};
  const time::instant start = f.loop.now();
  CHECK_EQ(f.close(channel), said(error::host_timeout));
  CHECK_EQ((f.loop.now() - start).count_ms(), 10000);
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.bus->withheld_pages(), 8u);
  CHECK_EQ(f.open(channel, f.offered()), ok); // the offer is free all the same
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.memory.out, 1); // the channel's own, until it is closed
  CHECK_EQ(f.close(channel), ok);
  f.returned.reset();
  CHECK_EQ(f.memory.out, 0);
}

TEST_CASE("a bus destroyed with memory still the host's never releases it") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  f.host.mute = {type::gpadl_teardown};
  CHECK_EQ(f.unshare(f.shared), said(error::host_timeout));
  f.host.refuse_gpadls = 1; // and one that is ours, whose release is due
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::share_refused));
  f.bus.reset();
  CHECK_EQ(f.memory.out, 1);
}

TEST_CASE("answers given twice change nothing the second time") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  f.host.twice = {type::initiate_contact, type::gpadl_header, type::gpadl_teardown, type::open,
                  type::unload};
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK_EQ(f.close(channel), ok);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK_EQ(f.close(channel), ok);
  CHECK_EQ(f.disconnect(), ok);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.bus->unexpected(), 1u + 2 * 3 + 1);
}

TEST_CASE("an operation canceled at any moment is undone, and the channel opens afterwards") {
  bool open_canceled = false, close_canceled = false, neither = false;
  for (int microseconds = 0; microseconds < 60; ++microseconds) {
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    const auto offer = f.offered();
    hyperv::vmbus_channel channel(f.ex);
    {
      cancel_after soon(f.ex, time::microseconds(microseconds));
      const std::string how = f.open(channel, offer, 40, 20, soon.source.token());
      CHECK(how == ok || how == canceled);
      if (how == ok) {
        const std::string closed = f.close(channel, soon.source.token());
        CHECK(closed == ok || closed == canceled);
        f.returned.reset();
        (closed == ok ? neither : close_canceled) = true;
      } else {
        open_canceled = true;
      }
    }
    f.pass(time::milliseconds(1));
    CHECK_EQ(f.memory.out, 0);
    CHECK_EQ(f.host.gpadls(), 0u);
    CHECK_EQ(f.open(channel, offer), ok);
    CHECK_EQ(f.close(channel), ok);
    CHECK_EQ(f.bus->unexpected(), 0u);
  }
  CHECK(open_canceled && close_canceled && neither);
}

// --- a host short of buffers ------------------------------------------------------------

TEST_CASE("a message the host has no buffer for is sent again after a growing pause") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  f.host.busy_posts = 5;
  const time::instant start = f.loop.now();
  const std::uint64_t sleeps = f.loop.sleeps;
  CHECK_EQ(f.share(offer, f.memory.take(30)), ok);
  CHECK((f.loop.now() - start).count_ms() == 1 + 2 + 4 + 8 + 16);
  CHECK(f.loop.sleeps - sleeps < 12);
  CHECK_EQ(f.host.count(type::gpadl_header), 1u);
  f.host.unknown_connection_posts = 2; // passing trouble too, once connected
  CHECK_EQ(f.unshare(f.shared), ok);
}

TEST_CASE("a host with no buffers at all is given up on, at the operation's bound") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  f.host.busy_posts = 1 << 20;
  const std::uint64_t before = f.host.posts;
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::host_timeout));
  CHECK_EQ(f.memory.out, 0); // it never heard of it
  CHECK(f.host.posts - before < 60);
  f.host.busy_posts = 0;
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  CHECK_EQ(f.unshare(f.shared), ok);
}

TEST_CASE("with no bound of the caller's, the attempts are counted") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.busy_posts = 1 << 20;
  CHECK_EQ(f.connect({.vp = 3, .reply_timeout = time::seconds(1000)}),
           said(error::host_unreachable));
  CHECK_EQ(f.host.posts, 100u);
}

TEST_CASE("a message refused outright leaves with the host what it may have") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  hyperv::vmbus_channel channel(f.ex);
  f.host.post_failure = 6;
  f.host.failing = {type::gpadl_header};
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::share_refused));
  CHECK_EQ(f.memory.out, 0);
  f.host.failing = {type::gpadl_body}; // the header got there
  CHECK_EQ(f.share(offer, f.memory.take(30)), said(error::host_unreachable));
  CHECK_EQ(f.memory.out, 1);
  f.host.failing = {type::open};
  CHECK_EQ(f.open(channel, offer), said(error::open_refused));
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.memory.out, 1);
  f.host.failing.clear();
  CHECK_EQ(f.open(channel, offer), ok);
  f.host.failing = {type::close}; // so the host still uses the rings
  CHECK_EQ(f.close(channel), said(error::host_unreachable));
  f.host.failing.clear();
  // Nothing more is given to a device that still has the channel open.
  CHECK_EQ(f.open(channel, offer), said(error::channel_in_use));
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::channel_in_use));
  f.pass(time::seconds(1));
  CHECK_EQ(f.host.count(type::gpadl_teardown), 1u); // of the refused open only
  CHECK_EQ(f.bus->withheld_pages(), 30u + 8);
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.memory.out, 0);
}

// --- rescinds ---------------------------------------------------------------------------

TEST_CASE("a rescinded channel's memory comes back by its teardown, after the margin at least") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK_EQ(f.share(f.offered(), f.memory.take(3)), ok);
  const time::instant start = f.loop.now();
  f.host.rescind(echo);
  f.pass(time::milliseconds(1));
  CHECK(channel.ended());
  CHECK(f.bus->next_deadline() == start + hyperv::rescind_linger);
  CHECK_EQ(f.memory.out, 2);
  CHECK_EQ(f.close(channel), ok);
  CHECK(f.loop.now() == start + hyperv::rescind_linger);
  f.returned.reset();
  CHECK_EQ(f.memory.out, 1);
  f.pass(time::seconds(30));
  CHECK_EQ(f.host.count(type::relid_released), 0u); // it is still in use here
  const time::instant later = f.loop.now();
  CHECK_EQ(f.unshare(f.shared), ok);
  CHECK(f.loop.now() == later + f.host.delay); // the margin was over: the answer is enough
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.host.count(type::close), 1u);
  CHECK_EQ(f.host.count(type::gpadl_teardown), 2u);
  CHECK_EQ(f.host.count(type::relid_released), 1u);
  CHECK(f.host.heard.back() == type::relid_released);
  CHECK(f.bus->next_deadline() == time::instant::max());
}

TEST_CASE("memory given up is torn down by nobody waiting, and released when the host lets go") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  CHECK_EQ(f.connect(), ok);
  CHECK_EQ(f.share(f.offered(), f.memory.take(3)), ok);
  const std::uint32_t first = f.shared;
  CHECK_EQ(f.share(f.offered(), f.memory.take(2)), ok);
  f.host.late[type::gpadl_teardown] = time::milliseconds(50);
  f.bus->release(first);
  f.pass(time::milliseconds(49));
  CHECK_EQ(f.memory.out, 2); // the host has it still
  f.pass(time::milliseconds(2));
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.host.count(type::gpadl_teardown), 1u);
  CHECK_EQ(f.unshare(f.shared), ok); // the other is where it was
  CHECK_EQ(f.returned.capacity(), 2 * sizeof(hyperv::page));
}

TEST_CASE("a close after a rescind ends with the memory, however short the bound on answers") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  CHECK_EQ(f.connect({.vp = 3, .reply_timeout = time::milliseconds(100)}), ok);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  const time::instant start = f.loop.now();
  // The teardown is posted before the rescind, which comes while close() waits.
  f.host.late[type::gpadl_teardown] = time::milliseconds(50);
  f.loop.after(time::milliseconds(20), [&] { f.host.rescind(echo); });
  CHECK_EQ(f.close(channel), ok);
  CHECK((f.loop.now() - start).count_ms() == 20 + 1000);
  f.returned.reset();
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.host.count(type::gpadl_teardown), 1u);
}

TEST_CASE("a host silent about a rescinded channel keeps its memory, and the device returns") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  f.host.answers_rescinded = false;
  f.host.closes_after = time::seconds(20);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.host.rescind(echo);
  f.host.add(echo); // offered once the last channel's id is released
  const time::instant start = f.loop.now();
  CHECK_EQ(f.close(channel), said(error::host_timeout));
  CHECK_EQ((f.loop.now() - start).count_ms(), 10000);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.host.count(type::gpadl_teardown), 1u);
  CHECK_EQ(f.host.count(type::relid_released), 1u);
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.bus->withheld_pages(), 8u);
  CHECK(f.bus->next_deadline() == time::instant::max());
  // Its memory is nothing to the next channel, which has the id again.
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK_EQ(f.close(channel), ok);
  f.returned.reset();
  f.pass(time::seconds(30));
  CHECK_EQ(f.memory.out, 1);
  // The host may name the memory still: too late to take it, in time to tear it down.
  f.host.say_numbers(type::gpadl_created, {f.offered().relid, f.gpadls[0].id, 0});
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.bus->unexpected(), 1u);
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.memory.out, 0);
}

TEST_CASE("an answer that comes after the bus gave up on a rescinded channel still counts") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.host.late[type::gpadl_teardown] = time::seconds(12); // the bound is 10
  f.host.answers_rescinded = false;
  f.loop.after(time::milliseconds(11'999), [&] { f.host.answers_rescinded = true; });
  f.host.rescind(echo);
  f.host.add(echo);
  CHECK_EQ(f.close(channel), said(error::host_timeout));
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.host.count(type::relid_released), 1u);
  CHECK_EQ(f.memory.out, 1);
  f.pass(time::seconds(3));
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.bus->unexpected(), 0u);
  // The answer was nothing to the device that has the slot now.
  f.host.rescind(echo);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.host.count(type::relid_released), 2u);
}

TEST_CASE("an answer before the margin is over does not count, however short the bound") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  CHECK_EQ(f.connect({.vp = 3, .reply_timeout = time::milliseconds(100)}), ok);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.host.late[type::gpadl_teardown] = time::milliseconds(500);
  f.host.closes_after = time::milliseconds(900);
  f.host.rescind(echo);
  CHECK_EQ(f.close(channel), said(error::host_timeout));
  f.pass(time::milliseconds(800));
  CHECK_EQ(f.memory.out, 1);
  f.pass(time::milliseconds(101));
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.host.count(type::relid_released), 1u);
}

TEST_CASE("nothing is begun about memory once its channel is rescinded") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  f.host.busy_posts = 1; // so the first message is due again at the moment of the rescind
  f.loop.after(time::milliseconds(1), [&] { f.host.rescind(echo); });
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::offer_gone));
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.host.count(type::gpadl_header), 0u);
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.host.count(type::relid_released), 1u);
}

TEST_CASE("each teardown after a rescind has the whole bound, however late it is asked for") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  const std::uint32_t first = f.shared;
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  f.host.rescind(echo);
  f.host.late[type::gpadl_teardown] = time::seconds(8);
  f.pass(time::seconds(6));
  f.bus->release(first); // at 6 s, answered at 14 s
  f.pass(time::seconds(6));
  f.bus->release(f.shared); // at 12 s, answered at 20 s
  f.pass(time::seconds(7));
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.host.count(type::relid_released), 0u);
  f.pass(time::seconds(2));
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.host.count(type::relid_released), 1u);
}

namespace {
// Where the sharing or the return of memory is when the host stops helping.
enum class stopped { posting, creating, closing, tearing, stuck_posting, stuck_open };

// Brings a piece of memory there, and its caller to give up. How that ended.
std::string give_up_at(bus_fixture<>& f, hyperv::vmbus_channel& channel, stopped at) {
  const auto offer = f.offered();
  if (at == stopped::stuck_open) {
    CHECK_EQ(f.open(channel, offer), ok);
    f.host.failing = {type::close};
    return f.close(channel);
  }
  if (at == stopped::posting) // the first of two messages
    f.host.busy_after = f.host.posts + 1;
  if (at == stopped::creating)
    f.host.mute = {type::gpadl_header};
  if (at == stopped::stuck_posting)
    f.host.failing = {type::gpadl_body};
  const std::string shared = f.share(offer, f.memory.take(30));
  if (at != stopped::closing && at != stopped::tearing)
    return shared;
  CHECK_EQ(shared, ok);
  if (at == stopped::closing)
    f.host.busy_after = f.host.posts;
  else
    f.host.mute = {type::gpadl_teardown};
  return f.unshare(f.shared);
}
} // namespace

// What the host had heard of and can still answer comes back; the rest stays the host's.
TEST_CASE("a rescind finishes what can be finished of a sharing or a return, and no more") {
  for (const stopped at : {stopped::posting, stopped::creating, stopped::closing, stopped::tearing,
                           stopped::stuck_posting, stopped::stuck_open}) {
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    f.host.closes_after = time::milliseconds(900);
    f.host.post_failure = 6;
    hyperv::vmbus_channel channel(f.ex);
    const bool stuck = at == stopped::stuck_posting || at == stopped::stuck_open;
    CHECK_EQ(give_up_at(f, channel, at),
             said(stuck ? error::host_unreachable : error::host_timeout));
    CHECK_EQ(f.memory.out, 1);
    f.host.busy_after = ~std::uint64_t{0};
    f.host.failing.clear();
    f.host.mute.clear();
    f.host.rescind(echo);
    f.pass(hyperv::rescind_linger - time::microseconds(1));
    CHECK_EQ(f.memory.out, 1);
    CHECK_EQ(f.host.count(type::relid_released), 0u);
    f.pass(time::milliseconds(1));
    const bool back = at == stopped::posting || at == stopped::closing || at == stopped::stuck_open;
    CHECK_EQ(f.memory.out, back ? 0 : 1);
    CHECK_EQ(f.host.count(type::relid_released), back ? 1u : 0u);
    CHECK_EQ(f.host.count(type::gpadl_teardown), back || at == stopped::tearing ? 1u : 0u);
    CHECK_EQ(f.host.count(type::close), at == stopped::stuck_open ? 1u : 0u);
    f.host.answers_rescinded = false; // it lets the channel go with memory it never answered for
    f.pass(time::seconds(10));
    CHECK_EQ(f.memory.out, back ? 0 : 1);
    CHECK_EQ(f.bus->withheld_pages(), back ? 0u : 30u);
    CHECK_EQ(f.host.count(type::relid_released), 1u);
  }
}

TEST_CASE("a rescinded channel waits for what the host had no buffer to be told") {
  for (const stopped at : {stopped::posting, stopped::closing}) {
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    hyperv::vmbus_channel channel(f.ex);
    CHECK_EQ(give_up_at(f, channel, at), said(error::host_timeout));
    f.host.rescind(echo);
    f.pass(time::seconds(11)); // longer than an answer may take
    CHECK_EQ(f.host.count(type::relid_released), 0u);
    f.host.busy_after = ~std::uint64_t{0};
    f.host.late[type::gpadl_header] = time::seconds(1);
    f.pass(time::seconds(2));
    CHECK_EQ(f.memory.out, 0);
    CHECK_EQ(f.host.count(type::relid_released), 1u);
  }
}

TEST_CASE("a device withdrawn and offered again ten times costs no slot, channel id or page") {
  model::host_device echo = model::echo_device();
  bus_fixture<1, 2> f; // no slot to spare
  f.host.add(echo);
  f.host.closes_after = time::milliseconds(5);
  const std::uint32_t relid = f.offered().relid;
  for (int round = 1; round <= 10; ++round) {
    const time::instant start = f.loop.now();
    const auto offer = f.offered();
    CHECK_EQ(offer.relid, relid);
    hyperv::vmbus_channel channel(f.ex);
    CHECK_EQ(f.open(channel, offer), ok);
    CHECK_EQ(f.share(offer, f.memory.take(30)), ok);
    f.host.rescind(echo);
    f.host.add(echo); // offered once the last channel's id is released
    CHECK_EQ(f.close(channel), ok);
    CHECK_EQ(f.unshare(f.shared), ok);
    f.returned.reset();
    f.pass(time::milliseconds(1));
    CHECK_EQ(f.host.count(type::relid_released), static_cast<std::size_t>(round));
    CHECK_EQ(f.memory.out, 0);
    CHECK_EQ(f.bus->withheld_pages(), 0u);
    CHECK_EQ(f.host.gpadls(), 0u);
    CHECK((f.loop.now() - start).count_ms() < 1010);
  }
  CHECK_EQ(f.bus->offers_dropped(), 0u);
  CHECK_EQ(f.bus->unexpected(), 0u);
  CHECK_EQ(f.host.late_writes, 10);
}

TEST_CASE("a device that writes to the rings after the rescind writes to memory nobody has") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  f.host.closes_after = time::milliseconds(900);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.host.rescind(echo);
  bool written = false;
  f.loop.after(time::milliseconds(901), [&] {
    written = f.host.late_writes == 1;
    CHECK(!f.returned);
    CHECK_EQ(f.memory.out, 1);
  });
  CHECK_EQ(f.close(channel), ok);
  CHECK(written);
  const std::byte* const in_ring = f.returned.storage() + 5 * hyperv::shared_page_bytes;
  CHECK(*in_ring == std::byte{0xee}); // so the write was there before the memory came back
}

TEST_CASE("no answer ends the margin early, asked for or not") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, offer), ok);
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  const time::instant start = f.loop.now();
  f.host.late[type::gpadl_teardown] = time::milliseconds(50);
  f.loop.after(time::milliseconds(20), [&] {
    f.host.rescind(echo);
    f.host.say_numbers(type::gpadl_torndown, {f.shared}); // which nobody asked for
  });
  CHECK_EQ(f.close(channel), ok);
  CHECK((f.loop.now() - start).count_ms() == 20 + 1000);
  CHECK_EQ(f.bus->unexpected(), 1u);
  CHECK_EQ(f.unshare(f.shared), ok);
  CHECK((f.loop.now() - start).count_ms() == 20 + 1000 + 50); // its own teardown was asked for
}

namespace {
// A device withdrawn while its channel was open, and offered again under the same id. The new
// channel and its memory can only take the slots the old ones had.
struct reoffered : bus_fixture<1, 1> {
  model::host_device echo = model::echo_device();
  hyperv::vmbus_channel channel{ex};
  std::uint32_t old_gpadl = 0, old_open = 0, relid = 0;

  reoffered() {
    host.add(echo);
    const auto offer = offered();
    relid = offer.relid;
    CHECK_EQ(open(channel, offer), ok);
    old_gpadl = gpadls[0].id;
    old_open = offers[0].request.open_id;
    host.rescind(echo);
    host.add(echo);
    CHECK_EQ(close(channel), ok);
    returned.reset();
    pass(time::milliseconds(1));
    CHECK_EQ(offered().relid, relid);
  }
  // An answer about the old channel, while the new one waits for its own, which differs.
  void answer_late(type kind, std::vector<std::uint32_t> numbers) {
    loop.after(time::microseconds(5), [this, kind, numbers] { host.say_numbers(kind, numbers); });
  }
};
} // namespace

TEST_CASE("late answers about a rescinded channel's memory do not touch the slot's next user") {
  reoffered f;
  f.host.refuse_gpadls = 1;
  f.answer_late(type::gpadl_created, {f.relid, f.old_gpadl, 0});
  CHECK_EQ(f.share(f.offered(), f.memory.take(1)), said(error::share_refused));
  CHECK_EQ(f.bus->unexpected(), 1u);
  CHECK_EQ(f.share(f.offered(), f.memory.take(1)), ok);
  const time::instant start = f.loop.now();
  f.host.late[type::gpadl_teardown] = time::milliseconds(20);
  f.answer_late(type::gpadl_torndown, {f.old_gpadl});
  CHECK_EQ(f.unshare(f.shared), ok);
  CHECK((f.loop.now() - start).count_ms() == 20);
  CHECK_EQ(f.bus->unexpected(), 2u);
}

TEST_CASE("a late answer to a rescinded channel's open does not open the id's next channel") {
  reoffered f;
  f.echo.refuse_open = true;
  f.host.late[type::gpadl_header] = time::microseconds(1); // so that the OPEN is out by then
  f.answer_late(type::open_result, {f.relid, f.old_open, 0});
  CHECK_EQ(f.open(f.channel, f.offered()), said(error::open_refused));
  CHECK_EQ(f.bus->unexpected(), 1u);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.memory.out, 0);
}

TEST_CASE("each rescind has its own margin, and takes back that channel's memory only") {
  std::vector<model::host_device> devices;
  for (std::uint8_t i = 1; i <= 3; ++i)
    devices.push_back(model::echo_device(i));
  bus_fixture f;
  for (model::host_device& device : devices)
    f.host.add(device);
  CHECK_EQ(f.connect(), ok);
  std::array<std::uint32_t, 3> shares;
  for (unsigned i = 0; i < 3; ++i) {
    CHECK_EQ(f.share(f.offers[i].offer, f.memory.take(1)), ok);
    shares[i] = f.shared;
  }
  f.host.rescind(devices[0]);
  f.bus->release(shares[0]);
  f.pass(time::milliseconds(600));
  f.host.rescind(devices[1]);
  f.bus->release(shares[1]);
  f.pass(time::milliseconds(500));
  CHECK_EQ(f.memory.out, 2);
  f.pass(time::milliseconds(400));
  CHECK_EQ(f.memory.out, 2);
  f.pass(time::milliseconds(200));
  CHECK_EQ(f.memory.out, 1); // the third is still the host's
  CHECK_EQ(f.host.count(type::relid_released), 2u);
}

TEST_CASE("a disconnect during the margin gives everything back, once") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, offer), ok);
  f.host.mute = {type::gpadl_header};
  CHECK_EQ(f.share(offer, f.memory.take(2)), said(error::host_timeout));
  f.host.mute.clear();
  f.host.rescind(echo);
  f.pass(time::milliseconds(10));
  CHECK_EQ(f.memory.out, 2);
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.memory.out, 1); // the channel's, until it is closed
  CHECK_EQ(f.close(channel), ok);
  f.returned.reset();
  CHECK_EQ(f.memory.out, 0);
  f.host.add(echo);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.pass(hyperv::rescind_linger * 2); // the old margin ends, and is nothing to the new channel
  CHECK(!channel.ended());
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.close(channel), ok);
}

TEST_CASE("a rescind at any moment of an open or close ends it, and nothing is left over") {
  bool ended[3] = {};
  for (int microseconds = 0; microseconds < 60; ++microseconds) {
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    const auto offer = f.offered();
    f.loop.after(time::microseconds(microseconds), [&] { f.host.rescind(echo); });
    hyperv::vmbus_channel channel(f.ex);
    const std::string how = f.open(channel, offer, 40, 20);
    CHECK(how == ok || how == said(error::offer_gone));
    if (how == ok) {
      const bool before = channel.ended();
      CHECK_EQ(f.close(channel), ok);
      f.returned.reset();
      ended[before ? 1 : 2] = true;
    } else {
      ended[0] = true;
      CHECK(f.loop.now().ns < 1'001'000'000); // from 1 s: open() does not wait for the margin
    }
    CHECK(f.loop.now().ns < 2'100'000'000); // from 1 s: the margin, but no bound was waited out
    f.pass(hyperv::rescind_linger);
    CHECK_EQ(f.memory.out, 0);
    CHECK_EQ(f.host.gpadls(), 0u);
    CHECK_EQ(f.host.count(type::relid_released), 1u);
    CHECK_EQ(f.bus->unexpected(), 0u);
  }
  CHECK(ended[0] && ended[2]);
}

TEST_CASE("a silent host's rescind at any moment costs at most the memory, never the channel") {
  bool kept = false, back = false;
  for (int microseconds = 0; microseconds < 60; ++microseconds) {
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    f.host.answers_rescinded = false;
    const auto offer = f.offered();
    f.loop.after(time::microseconds(microseconds), [&] {
      f.host.rescind(echo);
      f.host.add(echo);
    });
    hyperv::vmbus_channel channel(f.ex);
    const std::string how = f.open(channel, offer, 40, 20);
    CHECK(how == ok || how == said(error::offer_gone));
    if (how == ok) {
      const std::string closed = f.close(channel);
      CHECK(closed == ok || closed == said(error::host_timeout));
      f.returned.reset();
    }
    f.pass(time::seconds(11));
    CHECK_EQ(f.bus->withheld_pages(), f.memory.out == 0 ? 0u : 40u);
    (f.memory.out == 0 ? back : kept) = true;
    CHECK_EQ(f.host.count(type::relid_released), 1u);
    CHECK_EQ(f.open(channel, f.offered(), 40, 20), ok);
    CHECK_EQ(f.close(channel), ok);
  }
  CHECK(kept && back);
}

// --- disconnecting ----------------------------------------------------------------------

TEST_CASE("a disconnect ends every channel, and a new connection knows nothing of them") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel old(f.ex), channel(f.ex);
  CHECK_EQ(f.open(old, f.offered()), ok);
  CHECK_EQ(f.disconnect(), ok);
  CHECK(old.ended());
  CHECK(!f.bus->connected());
  CHECK_EQ(f.disconnect(), ok); // nothing to do
  CHECK_EQ(f.host.count(type::unload), 1u);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  // The old channel's slot is freed without a word about a relid the host uses again.
  const std::size_t said_before = f.host.heard.size();
  CHECK_EQ(f.close(old), ok);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.host.heard.size(), said_before);
  CHECK(f.host.channel_of(echo)->open);
  CHECK_EQ(f.close(channel), ok);
}

TEST_CASE("a disconnect waits as long as a host may flush, and a late answer still counts") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  CHECK_EQ(f.share(f.offered(), f.memory.take(1)), ok);
  f.host.late[type::unload] = time::seconds(250);
  CHECK_EQ(f.disconnect(), said(error::host_timeout)); // at 100 s
  CHECK_EQ(f.connect(), said(error::bus_connected));
  CHECK_EQ(f.disconnect(), said(error::host_timeout));
  CHECK_EQ(f.memory.out, 1);
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.host.count(type::unload), 1u);
  CHECK_EQ(f.unshare(f.shared), ok);
  CHECK_EQ(f.connect(), ok);
}

// --- a host that lies -------------------------------------------------------------------

TEST_CASE("messages about what the bus does not have are counted and change nothing") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, offer), ok);
  CHECK_EQ(f.share(offer, f.memory.take(1)), ok);
  const std::uint32_t relid = offer.relid, id = f.shared;
  unsigned told = 0;
  const auto tell = [&](type kind, std::initializer_list<std::uint32_t> numbers) {
    f.host.say_numbers(kind, std::vector<std::uint32_t>(numbers));
    ++told;
  };
  tell(type::rescind, {relid + 1});
  tell(type::open_result, {relid, id, 0}); // it is open already
  tell(type::open_result, {relid + 1, id, 0});
  tell(type::gpadl_created, {relid, id, 1}); // it was created already
  tell(type::gpadl_created, {relid, id + 9, 0});
  tell(type::gpadl_torndown, {id}); // nobody asked
  tell(type::gpadl_torndown, {id + 9});
  tell(type::version_response, {1, 7});
  tell(type::unload_response, {});
  tell(type::offers_delivered, {});
  tell(type::open, {relid, 1, 1}); // a guest's own message
  tell(static_cast<type>(24), {relid, 0});
  tell(type::rescind, {}); // cut short
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.bus->unexpected(), told);
  CHECK_EQ(f.memory.out, 2);
  CHECK(f.bus->connected() && !channel.ended());
  CHECK_EQ(f.unshare(id), ok);
  CHECK_EQ(f.close(channel), ok);
}

TEST_CASE("a SynIC message of another type than VMBus's is counted") {
  bus_fixture f;
  CHECK_EQ(f.connect(), ok);
  f.hyper.post(hyperv::vmbus_source, 2, std::span<const std::byte>{});
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.bus->unexpected(), 1u);
}

TEST_CASE("an offer of a channel already offered does not replace it") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  std::vector<std::byte> again(196);
  again[0] = std::byte{1};
  again[8] = std::byte{0x77};
  std::memcpy(again.data() + 184, &offer.relid, 4);
  f.host.say(again);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.bus->unexpected(), 1u);
  CHECK(f.bus->find_offer(model::echo_class)->serial == offer.serial);
}

TEST_CASE("answers for another request than the one outstanding are not taken for it") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  const auto offer = f.offered();
  f.host.mute = {type::gpadl_header};
  f.loop.after(time::milliseconds(1), [&] {
    const std::uint32_t id = f.gpadls[0].id;
    f.host.say_numbers(type::gpadl_created, {offer.relid + 1, id, 0}); // another channel's
    f.host.say_numbers(type::gpadl_created, {offer.relid, id + 1, 0});
    f.host.say_numbers(type::gpadl_torndown, {id}); // no teardown was asked for
  });
  CHECK_EQ(f.share(offer, f.memory.take(1)), said(error::host_timeout));
  CHECK_EQ(f.bus->unexpected(), 3u);
  CHECK_EQ(f.memory.out, 1);
  f.host.mute = {type::open};
  hyperv::vmbus_channel channel(f.ex);
  f.loop.after(time::milliseconds(1), [&] {
    f.host.say_numbers(type::open_result, {offer.relid, f.offers[0].request.open_id + 1, 0});
  });
  CHECK_EQ(f.open(channel, offer), said(error::host_timeout));
  CHECK_EQ(f.bus->unexpected(), 4u);
}

TEST_CASE("a storm of plausible messages costs time, not safety") {
  for (const std::uint64_t seed : {1u, 2u, 3u, 4u}) {
    random::seeded_source random(seed);
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    hyperv::vmbus_channel channel(f.ex);
    int storms = 200;
    std::function<void()> storm = [&] {
      for (int i = 0; i < 3; ++i) {
        std::uint32_t words[4];
        CHECK(random.fill(std::as_writable_bytes(std::span(words))));
        f.host.say_numbers(static_cast<type>(words[0] % 19),
                           {words[1] % 4, words[2] % 6, words[3] % 2, 0});
      }
      if (--storms > 0)
        f.loop.after(time::microseconds(3), storm);
    };
    CHECK_EQ(f.connect(), ok);
    f.loop.after(time::microseconds(1), storm);
    for (int i = 0; i < 6 && f.bus->connected(); ++i)
      if (const auto offer = f.bus->find_offer(model::echo_class))
        if (f.open(channel, *offer) == ok)
          (void)f.close(channel);
    f.pass(time::seconds(40));
    CHECK_EQ(storms, 0);
    CHECK(f.loop.sleeps < 20000);
    f.host.violations.clear(); // answers it made up let the guest take steps out of turn
  }
}

TEST_CASE("a bus destroyed with a channel open is the caller's error") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK(vtr::testing::panics([&] { f.bus.reset(); }));
  CHECK_EQ(f.close(channel), ok);
}
