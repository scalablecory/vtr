// A bus whose host missed something, or was late with it: the way out of a contact and an unload
// that went wrong, and memory that is the host's for as long as a channel's rings are.
#include "vmbus_fixture.hpp"
#include <string>
#include <utility>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

using model::bus_fixture;
using model::said;
using type = vtr::hyperv::channel_message_type;
using vtr::hyperv::error;
using vtr::hyperv::vmbus_channel;
using vtr::time::milliseconds;
using vtr::time::seconds;

const std::string ok = "ok", canceled = "canceled";

} // namespace

TEST_CASE("a bus whose contact was never answered is left by an unload, and used again") {
  bus_fixture f;
  f.host.mute = {type::initiate_contact};
  CHECK_EQ(f.connect(), said(error::host_timeout));
  CHECK_EQ(f.connect(), said(error::bus_connected)); // not before the host has forgotten it
  f.host.mute.clear();
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.host.count(type::unload), std::size_t{1});
  CHECK_EQ(f.connect(), ok);
  CHECK_EQ(f.disconnect(), ok);
}

TEST_CASE("a canceled contact is left the same way") {
  bus_fixture f;
  f.host.mute = {type::initiate_contact};
  vtr::io::cancel_source source;
  f.loop.after(milliseconds(2), [&] { source.request_cancel(); });
  CHECK_EQ(f.connect({.vp = 3}, source.token()), canceled);
  f.host.mute.clear();
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.connect(), ok);
}

TEST_CASE("an unload is said again to a host that was still connecting") {
  // It answers the contact during the wait for the unload, or before the unload is asked for.
  for (const int late : {15, 12}) {
    bus_fixture f;
    f.host.late[type::initiate_contact] = seconds(late);
    CHECK_EQ(f.connect(), said(error::host_timeout)); // after 10 s
    if (late == 12)
      f.pass(seconds(3));
    CHECK_EQ(f.disconnect(), ok);
    CHECK_EQ(f.host.count(type::unload), std::size_t{late == 12 ? 1u : 2u});
    CHECK((f.loop.now() - vtr::time::instant{1'000'000'000}).count_ms() < 15'100);
    CHECK_EQ(f.bus->unexpected(), std::uint64_t{0});
    f.host.late.clear();
    CHECK_EQ(f.connect(), ok);
  }
}

TEST_CASE("only the first late answer to a contact has the unload said again") {
  bus_fixture f;
  f.host.late[type::initiate_contact] = seconds(12);
  f.host.twice = {type::initiate_contact};
  CHECK_EQ(f.connect(), said(error::host_timeout));
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.host.count(type::unload), std::size_t{2});
  CHECK_EQ(f.bus->unexpected(), std::uint64_t{1});
}

TEST_CASE("a contact that is refused late has made no connection, and there is nothing to leave") {
  for (const bool version : {true, false})
    for (const int late : {15, 12}) {
      bus_fixture f;
      if (version)
        f.host.versions = {0x40000};
      else
        f.host.contact_state = 1;
      f.host.late[type::initiate_contact] = seconds(late);
      CHECK_EQ(f.connect(), said(error::host_timeout));
      if (late == 12)
        f.pass(seconds(3));
      CHECK_EQ(f.disconnect(), ok);
      CHECK_EQ(f.host.count(type::unload), std::size_t{late == 12 ? 0u : 1u});
      f.host.late.clear();
      f.host.contact_state = 0;
      CHECK_EQ(f.connect(), ok);
    }
}

TEST_CASE("an unload that could not be posted is posted again, and gives the memory back") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  CHECK_EQ(f.share(f.offered(), f.memory.take(1)), ok);
  f.host.failing = {type::unload};
  f.host.post_failure = 6;
  CHECK_EQ(f.disconnect(), said(error::access_denied));
  CHECK_EQ(f.disconnect(), said(error::access_denied)); // it is asked each time
  CHECK_EQ(f.connect(), said(error::bus_connected));
  f.host.failing.clear();
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.unshare(f.shared), ok);
  CHECK_EQ(f.connect(), ok);
}

TEST_CASE("memory that a channel's packets name comes back with its rings, however late") {
  for (const bool by_unload : {false, true}) {
    model::host_device echo = model::echo_device();
    bus_fixture f;
    f.host.add(echo);
    std::optional<vmbus_channel> channel(f.ex);
    CHECK_EQ(f.open(*channel, f.offered()), ok);
    if (by_unload)
      f.host.mute = {type::gpadl_teardown};
    else
      f.host.late[type::gpadl_teardown] = seconds(3);
    f.bus->hold(*channel, f.memory.take(3));
    f.interrupts.detach(*channel);
    channel.reset();
    CHECK_EQ(f.bus->withheld_pages(), std::size_t{8 + 3});
    f.pass(seconds(2));
    CHECK_EQ(f.memory.out, 2);
    if (by_unload)
      CHECK_EQ(f.disconnect(), ok);
    else
      f.pass(seconds(2));
    CHECK_EQ(f.memory.out, 0);
    CHECK_EQ(f.bus->withheld_pages(), std::size_t{0});
  }
}

TEST_CASE("memory held for a channel whose rings are back is released at once") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  CHECK_EQ(f.close(channel), ok);
  f.returned.reset();
  f.bus->hold(channel, f.memory.take(3));
  CHECK_EQ(f.memory.out, 0);
}

TEST_CASE("held memory needs no slot, and a channel has one piece of it each time it is open") {
  model::host_device echo = model::echo_device();
  bus_fixture<4, 1> f;
  f.host.add(echo);
  vmbus_channel channel(f.ex);
  for (int turn = 0; turn < 2; ++turn) {
    CHECK_EQ(f.open(channel, f.offered()), ok);
    f.bus->hold(channel, f.memory.take(3));
    CHECK(vtr::testing::panics([&] { f.bus->hold(channel, f.memory.take(1)); }));
    CHECK_EQ(f.close(channel), ok);
    f.returned.reset();
    CHECK_EQ(f.memory.out, 0);
  }
}

TEST_CASE("a bus destroyed while it holds memory for the host never releases it") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  f.host.mute = {type::gpadl_teardown};
  {
    vmbus_channel channel(f.ex);
    CHECK_EQ(f.open(channel, f.offered()), ok);
    f.bus->hold(channel, f.memory.take(3));
    f.interrupts.detach(channel);
  }
  f.bus.reset();
  CHECK_EQ(f.memory.out, 2);
}
