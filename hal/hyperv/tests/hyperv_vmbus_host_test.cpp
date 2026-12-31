// What the simulated host says of a guest that lends it memory it still has: that it notices,
// and that it does not where the guest had been told the memory is its own again.
#include "vmbus_fixture.hpp"
#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using model::bus_fixture;
using model::said;
using type = hyperv::channel_message_type;

namespace {

const std::string ok = "ok";
using reports = std::vector<std::string>;
const reports lent_twice = {"lent memory the host has"};

// Pages the test lends as often as it likes; nothing hears of their release.
struct own_pages {
  std::vector<hyperv::page> pages;
  explicit own_pages(std::size_t count) : pages(count) {}
  lease all() { return some(0, pages.size()); }
  lease some(std::size_t first, std::size_t count) {
    return lease::borrow(
        {pages[first].bytes, count * static_cast<std::size_t>(hyperv::shared_page_bytes)});
  }
};

// What the host has recorded, which the fixture is then not told of.
reports taken(model::vmbus_host& host) { return std::exchange(host.violations, {}); }

} // namespace

TEST_CASE("the simulated host reports memory lent twice, whatever part of it") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  own_pages memory(40); // more than one message describes
  const auto offer = f.offered();
  CHECK_EQ(f.share(offer, memory.all()), ok);
  CHECK(taken(f.host).empty());
  CHECK_EQ(f.share(offer, memory.some(39, 1)), ok); // the last page, named by the second message
  CHECK(taken(f.host) == lent_twice);
  CHECK_EQ(f.share(offer, memory.all()), ok); // forty pages, reported once
  CHECK(taken(f.host) == lent_twice);
}

TEST_CASE("the simulated host has a rescinded channel's memory until it tells the guest") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  f.host.answers_rescinded = false;
  own_pages rings(8);
  hyperv::vmbus_channel channel(f.ex);
  const auto open = [&] { return f.open_on(channel, f.offered(), rings.all()); };
  CHECK_EQ(open(), ok);
  f.host.rescind(echo);
  f.host.add(echo);
  CHECK_EQ(f.close(channel), said(error::host_timeout));
  f.pass(time::milliseconds(1));
  CHECK(f.host.holds(rings.pages[7].bytes, 1));
  CHECK(taken(f.host).empty());
  // The device is back, and the guest takes the same rings for it.
  CHECK_EQ(open(), ok);
  CHECK(taken(f.host) == lent_twice);
  CHECK_EQ(f.close(channel), ok);
  f.returned.reset();
  // An answered unload ends all of it.
  CHECK_EQ(f.disconnect(), ok);
  CHECK(!f.host.holds(rings.pages[0].bytes, 8 * sizeof(hyperv::page)));
  CHECK_EQ(open(), ok);
  CHECK_EQ(f.close(channel), ok);
  CHECK(taken(f.host).empty());
}

TEST_CASE("memory released while a core has it is reported, and any part of it counts") {
  bus_fixture f;
  lease rings = f.memory.take(4), others = f.memory.take(1);
  const std::span<const std::byte> all{rings.storage(), rings.capacity()};
  f.memory.in_use(2, all.last(1));
  others.reset();
  CHECK(taken(f.host).empty()); // another piece
  rings.reset();
  CHECK(taken(f.host) == reports({"released memory that core 2 still has"}));

  lease first = f.memory.take(1), second = f.memory.take(1);
  f.memory.in_use(1, {first.storage(), first.capacity()});
  f.memory.in_use(2, {second.storage(), second.capacity()});
  f.memory.done(1);
  first.reset();
  CHECK(taken(f.host).empty());
  second.reset();
  CHECK_EQ(taken(f.host).size(), std::size_t{1});
}

TEST_CASE("a frame released on another core than its pool's is reported") {
  bus_fixture f;
  lease own = f.memory.take_of(1, 1), stray = f.memory.take_of(1, 1), anybodys = f.memory.take(1);
  f.memory.core = 1;
  own.reset();
  CHECK(taken(f.host).empty());
  f.memory.core = 0;
  anybodys.reset();
  CHECK(taken(f.host).empty());
  stray.reset();
  CHECK(taken(f.host) == reports({"released on another core than its pool's"}));
}

TEST_CASE("the simulated host takes memory again that it gave back or refused") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  own_pages memory(2);
  const auto offer = f.offered();
  f.host.refuse_gpadls = 1;
  CHECK_EQ(f.share(offer, memory.all()), said(error::share_refused));
  for (int turn = 0; turn < 3; ++turn) {
    CHECK_EQ(f.share(offer, memory.all()), ok);
    CHECK_EQ(f.unshare(f.shared), ok);
  }
  CHECK(taken(f.host).empty());
}

TEST_CASE("the simulated host keeps what a withdrawn device still writes to, answered or not") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  f.host.closes_after = time::milliseconds(900);
  own_pages memory(1);
  const auto offer = f.offered();
  CHECK_EQ(f.share(offer, memory.all()), ok);
  const std::uint32_t id = f.shared;
  f.host.rescind(echo);
  // The teardown's answer comes at once, and the bus waits for the margin all the same.
  bool answered = false, held = false, let_go = false;
  f.loop.after(time::milliseconds(899), [&] {
    answered = f.host.count(type::gpadl_teardown) == 1;
    held = f.host.holds(memory.pages[0].bytes, 1);
  });
  f.loop.after(time::milliseconds(901), [&] { let_go = !f.host.holds(memory.pages[0].bytes, 1); });
  CHECK_EQ(f.unshare(id), ok);
  CHECK(answered);
  CHECK(held);
  CHECK(let_go);
}

TEST_CASE("an unload ends the simulated host's withdrawn devices, and what it had answered for") {
  for (const bool answers : {true, false}) {
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    f.host.closes_after = time::milliseconds(900);
    f.host.answers_rescinded = answers;
    f.host.late[type::unload] = time::seconds(5);
    own_pages memory(1);
    CHECK_EQ(f.share(f.offered(), memory.all()), ok);
    f.host.rescind(echo);
    f.bus->release(f.shared);
    f.pass(time::milliseconds(500));
    CHECK_EQ(f.host.count(type::gpadl_teardown), std::size_t{1});
    CHECK(f.host.holds(memory.pages[0].bytes, 1));
    bool held = false;
    f.loop.after(time::milliseconds(1), [&] { held = f.host.holds(memory.pages[0].bytes, 1); });
    CHECK_EQ(f.disconnect(), ok);
    CHECK_EQ(held, !answers); // unanswered, the guest knows it by the unload's answer
    CHECK(!f.host.holds(memory.pages[0].bytes, 1));
  }
}

TEST_CASE("a late answer of the simulated host gives back only what was lent before it") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  own_pages memory(1);
  CHECK_EQ(f.share(f.offered(), memory.all()), ok);
  // The guest gives up on its unload and starts again, as another program would.
  f.host.late[type::unload] = time::seconds(1000);
  CHECK_EQ(f.disconnect(), said(error::host_timeout));
  CHECK(f.host.holds(memory.pages[0].bytes, 1));
  f.bus.emplace(f.ex, f.host, f.synic, f.offers, f.gpadls);
  const auto offer = f.offered();
  CHECK(!f.host.holds(memory.pages[0].bytes, 1)); // the contact was answered
  CHECK_EQ(f.share(offer, memory.all()), ok);
  f.pass(time::seconds(1000)); // the unload is answered at last
  CHECK(f.host.holds(memory.pages[0].bytes, 1));
}

TEST_CASE("a device withdrawn while it waits to be offered again is not offered") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.host.rescind(echo);
  f.host.add(echo); // the guest has not released the last one
  f.host.rescind(echo);
  CHECK_EQ(f.close(channel), ok);
  f.pass(time::seconds(5));
  CHECK(!f.bus->find_offer(model::echo_class).has_value());
  f.host.add(echo);
  f.pass(time::seconds(1));
  CHECK(f.bus->find_offer(model::echo_class).has_value());
}

TEST_CASE("a late or doubled answer of the simulated host to an open opens no other channel") {
  // The offer is withdrawn before the answer, and its number belongs to the next one.
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  int opened = 0;
  echo.on_open = [&](model::vmbus_host&, model::host_channel&) { ++opened; };
  hyperv::vmbus_channel channel(f.ex);
  const auto offer = f.offered();
  f.host.late[type::open] = time::seconds(5);
  f.loop.after(time::seconds(1), [&] {
    f.host.rescind(echo);
    f.host.add(echo);
  });
  CHECK_EQ(f.open(channel, offer), said(error::offer_gone));
  f.pass(time::seconds(3)); // the memory is back, and the device offered again
  REQUIRE(f.host.channel_of(echo) != nullptr);
  CHECK_EQ(f.host.channel_of(echo)->relid, offer.relid);
  f.pass(time::seconds(3));
  CHECK_EQ(opened, 0);
  CHECK(!f.host.channel_of(echo)->open);

  // An answer that comes twice opens once, also when the channel was closed in between.
  f.host.late[type::open] = time::milliseconds(1);
  f.host.twice = {type::open};
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK_EQ(opened, 1);
  CHECK_EQ(f.close(channel), ok);
  f.pass(time::seconds(1));
  CHECK_EQ(opened, 1);
  CHECK(!f.host.channel_of(echo)->open);
}
