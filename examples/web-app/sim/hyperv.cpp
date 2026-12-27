// The Hyper-V twin's own scenarios (board_hyperv.hpp): the image's bring-up, every way the
// host ends the adapter while clients are served, the ends the image cannot recover from, and
// a disk that changes, goes and comes back under it.
#include "twin.hpp"

#include <vtr/exec/event_loop.hpp>

using namespace m1_sim;
using web_app::hyperv::adapter_end;
using web_app::hyperv::boot;

namespace {
bool said(std::string_view text) { return serial.find(text) != serial.npos; }

unsigned times_said(std::string_view text) {
  unsigned count = 0;
  for (auto at = serial.find(text); at != serial.npos; at = serial.find(text, at + 1))
    ++count;
  return count;
}

// A world whose clients come back within three minutes and whose resolver asks often.
world_cfg serving(std::uint64_t seed) {
  world_cfg c;
  c.seed = seed;
  c.clients = {seconds(30), minutes(2), instant{seconds(60).ns}};
  c.clients_per_host = 10;
  c.resolve_every = seconds(30);
  return c;
}
// One without clients.
world_cfg alone(std::uint64_t seed = 1) {
  world_cfg c;
  c.seed = seed;
  c.clients_per_host = 0;
  return c;
}

void check_served(sim_world& w) {
  const auto resolved = w.sh.resolved;
  std::fill(w.sh.client_succeeded.begin(), w.sh.client_succeeded.end(), false);
  w.run_for(minutes(3));
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK(w.sh.resolved > resolved);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK_EQ(w.spins, 0u);
  CHECK(w.app->device_clean());
}

// Ends the adapter with `lose` while clients are served, lets it come back with `restore`
// after `away`, and checks what a client, the DHCP server and an mDNS querier see: the lease
// confirmed, the name probed for again, and every client served.
template <class Lose, class Restore>
void lose_and_recover(std::uint64_t seed, duration away, const char* cause, Lose lose,
                      Restore restore) {
  sim_world w(serving(seed));
  w.start();
  w.run_for(minutes(2));
  REQUIRE(w.app->dhcp->current() == dhcp::state::bound);
  const auto address = w.app->st->interface().address;
  const unsigned events = w.app->link_changes();
  const dhcp_server_stats before = w.server_stats;
  const auto reprobes = w.app->service->responder.stats().reprobes;
  lose(*w.app);
  w.run_for(away);
  CHECK(!w.app->net_adapter.nic.running());
  CHECK_EQ(w.app->net_adapter.losses(), 1u);
  CHECK_EQ(w.app->link_changes(), events + 1); // down
  CHECK(said(std::string("network: the adapter ended: ") + cause));
  restore(*w.app);
  w.run_for(seconds(75)); // the longest pause between attempts, and an attempt
  REQUIRE(w.app->net_adapter.nic.running());
  CHECK_EQ(w.app->net_adapter.recoveries(), 1u);
  CHECK_EQ(w.app->link_changes(), events + 2); // and up
  CHECK_EQ(w.server_stats.reboots, before.reboots + 1);
  CHECK_EQ(w.server_stats.discovers, before.discovers); // the lease was not lost
  CHECK(w.app->st->interface().address == address);
  CHECK(w.app->service->responder.stats().reprobes > reprobes);
  check_served(w);
  CHECK_EQ(w.app->net_adapter.losses(), 1u);
}

// The console's line for a disk with these contents.
std::string line_of(const model::scsi_disk& disk) {
  char line[96];
  std::snprintf(line, sizeof line,
                "disk: unit 0, %llu blocks of 512 bytes, the first 8 read, digest %08x\n",
                static_cast<unsigned long long>(disk.blocks),
                boot_disk::digest_of(std::span(disk.stable).first(boot_disk::first_bytes)));
  return line;
}
constexpr auto enumerate_bus = static_cast<std::uint32_t>(hv::storage_operation::enumerate_bus);

// The twin's memory for an adapter, with the pages of each piece taken written down.
struct counted_pages {
  model::guest_memory* from;
  std::vector<std::size_t>* taken;
  lease take(std::size_t pages) noexcept {
    taken->push_back(pages);
    return from->take(pages);
  }
};
using sized_adapter = web_app::hyperv::adapter<counted_pages>;

task<void> start_and_stop(hv::vmbus& bus, sized_adapter& adapter, bool& out_ran) {
  (void)co_await bus.connect({.vp = 0});
  const adapter_end end = co_await adapter.start({});
  out_ran = end == adapter_end::started && adapter.nic.running();
  (void)co_await adapter.nic.stop();
}

// A peer of the echo service: what it sends and what comes back.
struct echo_peer {
  std::vector<std::byte> sent, got;
  bool closed = false; // by the service, once this has sent all it had
};
template <class Stream>
task<void> send_all(Stream& stream, echo_peer& peer, io::cancel_token stop) {
  lease data = lease::borrow(peer.sent);
  (void)data.append(data.capacity());
  (void)co_await io::write_all(stream, std::move(data), stop);
}
template <class Stream>
task<void> receive_all(Stream& stream, echo_peer& peer, io::cancel_token stop) {
  std::vector<std::byte> storage(4096);
  while (peer.got.size() < peer.sent.size()) {
    auto part = co_await stream.read(lease::borrow(storage), stop);
    if (!part.status || *part.status == 0)
      co_return;
    peer.got.insert(peer.got.end(), part.buffer.bytes().begin(), part.buffer.bytes().end());
  }
}
task<void> ask_echo(net::stack& stack, io::ipv4_address server, echo_peer& peer,
                    io::cancel_token stop) {
  auto stream =
      co_await net::legacy::tcp_connect(stack, {server, web_app::hyperv::echo_port}, stop);
  if (!stream)
    co_return;
  co_await when_all(send_all(*stream, peer, stop), receive_all(*stream, peer, stop));
  stream->close();
  peer.closed = true;
}
} // namespace

TEST_CASE("m1-sim hyperv: the echo service gives back what it is sent, one peer after another") {
  std::array<echo_peer, 2> peers; // outlive the world, whose tasks use them
  random::seeded_source bytes(7);
  for (echo_peer& peer : peers) {
    peer.sent.resize(300'000); // more than every buffer on the way
    (void)bytes.fill(peer.sent);
  }
  sim_world w(alone(46));
  w.start();
  w.run_for(seconds(30));
  for (std::size_t i = 0; i < peers.size(); ++i)
    w.n->ex.spawn(
        ask_echo(w.n->hosts[2 + i]->net, w.app->st->interface().address, peers[i], w.stop.token()));
  w.run_for(seconds(20));
  for (const echo_peer& peer : peers) {
    CHECK(peer.closed);
    CHECK_EQ(peer.got.size(), peer.sent.size());
    CHECK(peer.got == peer.sent);
  }
}

TEST_CASE("m1-sim hyperv: an adapter takes the memory its settings say, and records to match") {
  using web_host::hyperv_guest::adapter_config;
  struct sizes {
    adapter_config config;
    std::vector<std::size_t> pages; // the rings, the receive buffer, the headers, the records
  };
  for (const sizes& each : {sizes{{}, {128, 256, 39, 41}},
                            sizes{{.ring_pages = 8, .receive_pages = 32}, {16, 32, 5, 6}}}) {
    sim_world w(alone());
    app_host& host = *w.app;
    std::vector<std::size_t> taken;
    sized_adapter adapter(host.own_ex, host.bus, host.interrupts, 0, {&host.memory, &taken}, &print,
                          each.config);
    bool ran = false;
    exec::run(host.own_ex, start_and_stop(host.bus, adapter, ran), host.loop, host.bus,
              host.interrupts, adapter.nic);
    CHECK(ran);
    CHECK(taken == each.pages);
  }
  CHECK((adapter_config{.ring_pages = 4095, .receive_pages = 3840}.valid()));
  CHECK(!(adapter_config{.ring_pages = 4096}.valid()));
  CHECK(!(adapter_config{.ring_pages = 1}.valid()));
  CHECK(!(adapter_config{.receive_pages = 3841}.valid()));
  CHECK(!(adapter_config{.receive_pages = 0}.valid()));
}

TEST_CASE("m1-sim hyperv: bring-up says what it found, and serves") {
  sim_world w(alone());
  w.start();
  w.run_for(seconds(30));
  CHECK(w.app->booted == boot::netvsc);
  CHECK(said("vmbus: version 6.0\n"));
  CHECK(said("network: NetVSC 6.1, 00:15:5d:01:02:03, link up\n"));
  CHECK(w.app->net_adapter.nic.mac() == w.app->mac);
  REQUIRE(w.app->disk.present());
  CHECK(said(line_of(w.app->medium)));
  CHECK_EQ(w.app->disk.reads(), 1u);
  CHECK_EQ(w.app->medium.flushes, 1);
  CHECK_EQ(w.app->storage.count(0x2a) + w.app->storage.count(0x8a), 0u); // never written
  CHECK(said("ready: vtr.local serving HTTP at "));
  CHECK_EQ(w.app->link_changes(), 0u);
  CHECK(w.app->device_clean());
}

TEST_CASE("m1-sim hyperv: a boot without a bus or an adapter says why, for the next device") {
  for (const bool bus : {false, true}) {
    sim_world w(alone());
    if (bus)
      w.app->host.rescind(w.app->port_model.device); // before the guest asks: not offered
    else
      w.app->host.absent = true;
    w.app->own_ex.spawn(w.app->bring_up());
    w.run_for(seconds(10));
    CHECK(w.app->booted == boot::no_adapter);
    CHECK_EQ(said("vmbus: no network adapter offered\n"), bus);
    CHECK_EQ(times_said("vmbus: "), bus ? 2u : 1u);
  }
}

TEST_CASE("m1-sim hyperv: an adapter that does not start is tried again, ever more slowly") {
  sim_world w(alone());
  w.app->port_model.device.refuse_open = true;
  w.app->own_ex.spawn(w.app->bring_up());
  w.run_for(minutes(10));
  // At 0, 1, 3, 7, 15, 31 and 63 s, then every 60 s.
  CHECK(!w.app->brought_up);
  CHECK_EQ(w.app->net_adapter.failed_starts(), 15u);
  CHECK_EQ(times_said("network: the adapter does not start: "), 15u);
  w.app->port_model.device.refuse_open = false;
  w.run_for(seconds(61));
  CHECK(w.app->booted == boot::netvsc);
  CHECK(w.app->device_clean());
}

TEST_CASE("m1-sim hyperv: a host that keeps the channel of a failed start ends the boot") {
  sim_world w(alone());
  w.app->port_model.versions.clear(); // the start fails with the channel open
  w.app->host.mute.insert(hv::channel_message_type::gpadl_teardown);
  w.app->own_ex.spawn(w.app->bring_up());
  w.run_for(minutes(2));
  CHECK(w.app->booted == boot::channel_kept);
  CHECK_EQ(w.app->net_adapter.failed_starts(), 1u); // it is not tried again
  CHECK(said("network: the host does not let go of the adapter: "));
  w.app->host.mute.clear();
}

TEST_CASE("m1-sim hyperv: memory that is refused at a start is waited for") {
  sim_world w(alone());
  w.app->refuse_shared = true;
  w.app->own_ex.spawn(w.app->bring_up());
  w.run_for(seconds(5));
  CHECK(!w.app->brought_up);
  CHECK(said("network: no memory to share with the host\n"));
  CHECK_EQ(w.app->net_adapter.failed_starts(), 0u);
  w.app->refuse_shared = false;
  w.run_for(seconds(5));
  CHECK(w.app->booted == boot::netvsc);
}

TEST_CASE("m1-sim hyperv: offers there is no memory for are said on the console") {
  {
    sim_world w(alone());
    w.app->refuse_records = true;
    w.app->own_ex.spawn(w.app->bring_up());
    w.run_for(seconds(10));
    CHECK(w.app->booted == boot::no_adapter);
    CHECK(said("vmbus: no memory for the host's offers: 2 dropped\n"));
  }
  sim_world w(alone());
  w.start();
  w.run_for(seconds(30));
  REQUIRE(w.app->booted == boot::netvsc);
  CHECK_EQ(times_said("no memory for the host's offers"), 0u);
  // More than fit in the page that holds the first two.
  constexpr std::size_t more = 60;
  static_assert(more > hv::detail::slot_table<hv::offer_slot>::per_page);
  std::array<model::host_device, more> devices;
  for (std::size_t i = 0; i < more; ++i) {
    devices[i].type = hv::parse_guid("00000001-0002-0003-0405-060708090a0b");
    devices[i].instance.bytes[0] = static_cast<std::uint8_t>(i);
  }
  w.app->refuse_records = true;
  for (auto& device : devices)
    w.app->host.add(device);
  w.run_for(seconds(5));
  const std::uint64_t dropped = w.app->bus.offers_dropped();
  CHECK_EQ(dropped, more + 2 - hv::detail::slot_table<hv::offer_slot>::per_page);
  CHECK(said("vmbus: no memory for the host's offers: " + std::to_string(dropped) + " dropped\n"));
  const unsigned lines = times_said("no memory for the host's offers");
  w.run_for(seconds(5));
  CHECK_EQ(times_said("no memory for the host's offers"), lines); // each loss once
  for (auto& device : devices)
    w.app->host.rescind(device);
  w.run_for(seconds(5));
}

TEST_CASE("m1-sim hyperv: an adapter taken away and offered again is recovered") {
  lose_and_recover(
      41, seconds(90), "", [](app_host& h) { h.host.rescind(h.port_model.device); },
      [](app_host& h) { h.host.add(h.port_model.device); });
}

TEST_CASE("m1-sim hyperv: a host that takes the adapter and keeps its memory is recovered from") {
  lose_and_recover(
      45, seconds(90), "",
      [](app_host& h) {
        h.host.answers_rescinded = false;
        h.host.rescind(h.port_model.device);
      },
      [](app_host& h) {
        // Two rings of 64 pages, 256 for what comes in, and 39 with the driver's own messages.
        CHECK_EQ(h.bus.withheld_pages(), 423u);
        h.host.add(h.port_model.device);
      });
}

TEST_CASE("m1-sim hyperv: a HALT is recovered") {
  lose_and_recover(
      42, seconds(5), hv::describe(hv::netvsc_error::halted),
      [](app_host& h) {
        h.port_model.device.refuse_open = true;
        h.port_model.say_rndis({3, 12, 0});
      },
      [](app_host& h) { h.port_model.device.refuse_open = false; });
}

TEST_CASE("m1-sim hyperv: a host that falls silent is noticed and recovered") {
  lose_and_recover(
      43, seconds(30), hv::describe(hv::error::host_timeout),
      [](app_host& h) { h.stall_switch(true); }, [](app_host& h) { h.stall_switch(false); });
}

TEST_CASE("m1-sim hyperv: a device that worked for less than a minute is not restarted at once") {
  sim_world w(alone(44));
  w.start();
  w.run_for(minutes(2));
  for (int i = 0; i < 6; ++i) { // the first at once, then after 1, 2, 4, 8 and 16 s
    w.app->port_model.say_rndis({3, 12, 0});
    w.run_for(milliseconds(100));
    CHECK_EQ(w.app->net_adapter.nic.running(), i == 0);
    w.run_for(seconds(i == 0 ? 0 : 1 << (i - 1)));
    REQUIRE(w.app->net_adapter.nic.running());
  }
  CHECK_EQ(w.app->net_adapter.recoveries(), 6u);
  CHECK(w.app->device_clean());
}

TEST_CASE("m1-sim hyperv: a host that keeps the adapter's channel ends the service, not the app") {
  sim_world w(alone(45));
  w.start();
  w.run_for(minutes(2));
  w.app->host.mute.insert(hv::channel_message_type::gpadl_teardown);
  w.app->port_model.say_rndis({3, 12, 0});
  w.run_for(minutes(2));
  CHECK(w.app->ended == adapter_end::channel_kept);
  CHECK(said("cannot go on: the host keeps the network adapter's channel; a reset in 60 s\n"));
  CHECK_EQ(w.app->resets, 1u);
  CHECK(said("network: the host does not let go of the adapter: "));
  CHECK_EQ(w.app->net_adapter.recoveries(), 0u);
  CHECK_EQ(w.app->link_changes(), 1u);
  CHECK(w.app->disk.present());
  CHECK_EQ(w.spins, 0u);
  w.app->host.mute.clear();
}

TEST_CASE("m1-sim hyperv: another adapter in the first one's place gets a lease of its own, and "
          "every client is served") {
  sim_world w(serving(46));
  w.start();
  w.run_for(minutes(2));
  REQUIRE(w.app->dhcp->current() == dhcp::state::bound);
  const dhcp_server_stats before = w.server_stats;
  w.app->host.rescind(w.app->port_model.device);
  w.run_for(seconds(5));
  w.app->port_model.mac[5] ^= 1;
  w.app->host.add(w.app->port_model.device);
  w.run_for(milliseconds(100));
  CHECK(w.app->net_adapter.nic.running());
  CHECK(w.app->st->mac() == w.app->net_adapter.nic.mac());
  CHECK(!w.app->st->interface().configured()); // the first adapter's lease is not used
  w.run_for(seconds(15));
  CHECK(w.app->dhcp->current() == dhcp::state::bound);
  CHECK_EQ(w.server_stats.discovers, before.discovers + 1);
  CHECK_EQ(w.server_stats.reboots, before.reboots);
  check_served(w);
  CHECK_EQ(w.app->net_adapter.recoveries(), 1u);
  CHECK_EQ(w.app->resets, 0u);
}

TEST_CASE("m1-sim hyperv: a disk swapped, removed and put back is read again, clients served") {
  model::scsi_disk other(1024); // outlives the world
  std::ranges::fill(other.stable, std::byte{0x3c});
  sim_world w(serving(47));
  w.start();
  w.run_for(minutes(2));
  REQUIRE(w.app->disk.present());
  other.attentions = {model::scsi_sense{6, 0x3f, 3}}; // INQUIRY DATA HAS CHANGED
  w.app->storage.attach(other, 0);
  w.app->storage.say_operation(enumerate_bus);
  w.run_for(seconds(20));
  CHECK(said(line_of(other)));
  CHECK(w.app->disk.present());
  w.app->storage.detach(0); // moved to another unit in one step
  w.app->storage.attach(other, 3);
  w.app->storage.say_operation(enumerate_bus);
  w.run_for(seconds(5));
  CHECK(said("disk: unit 3, 1024 blocks "));
  w.app->storage.detach(3);
  w.app->storage.say_operation(enumerate_bus);
  w.run_for(seconds(5));
  CHECK(!w.app->disk.present());
  CHECK(said("disk: none\n"));
  const auto commands = w.app->storage.heard.size();
  check_served(w);
  CHECK_EQ(w.app->storage.heard.size(), commands); // no disk is asked about on a timer
  w.app->storage.attach(w.app->medium, 0);
  w.app->storage.say_operation(enumerate_bus);
  w.run_for(seconds(5));
  CHECK(w.app->disk.present());
  CHECK_EQ(times_said(line_of(w.app->medium)), 2u);
  CHECK_EQ(w.app->disk.losses(), 0u);
  CHECK_EQ(w.app->net_adapter.losses(), 0u);
  CHECK_EQ(w.app->medium.flushes, 1); // at boot only
  CHECK(w.app->device_clean());
}

TEST_CASE("m1-sim hyperv: a disk that changes at every look is looked at once a second") {
  sim_world w(alone(52));
  w.app->storage.ending = [&](std::uint8_t operation, model::scsi_ending&) {
    if (operation == 0x12) // INQUIRY, the first command of an open(): the next one hears it
      w.app->medium.attentions = {model::scsi_sense{6, 0x2a, 9}}; // its size changed
  };
  w.start();
  w.run_for(minutes(1));
  CHECK(w.app->disk.reads() >= 50u);
  CHECK(w.app->disk.reads() <= 61u);
  CHECK_EQ(w.spins, 0u);
}

TEST_CASE("m1-sim hyperv: a disk smaller than what is read, and one of large blocks") {
  {
    sim_world w(alone(53));
    w.app->medium.blocks = 3;
    w.start();
    w.run_for(seconds(5));
    CHECK(said("disk: unit 0, 3 blocks of 512 bytes, the first 3 read, "));
  }
  model::scsi_disk large(16, 8192); // outlives the world
  sim_world w(alone(54));
  w.app->storage.attach(large, 0);
  w.start();
  w.run_for(minutes(2));
  CHECK_EQ(w.app->disk.failures(), 1u);
  CHECK(!w.app->disk.present());
}

TEST_CASE("m1-sim hyperv: a disk that never answers well is left alone after five tries") {
  sim_world w(alone(48));
  bool failing = true;
  w.app->storage.ending = [&](std::uint8_t operation, model::scsi_ending& end) {
    if (failing && operation == 0x28) {
      end = model::refused_with(model::scsi_sense{3, 0x11, 0});   // a medium error
      w.app->medium.attentions = {model::scsi_sense{6, 0x2a, 1}}; // and it has news
    }
  };
  w.start();
  w.run_for(minutes(5));
  CHECK_EQ(w.app->disk.failures(), 5u);
  CHECK(!w.app->disk.present());
  CHECK(w.app->service->responder.current() == mdns::state::serving);
  failing = false;
  w.app->storage.say_operation(enumerate_bus); // the host says that something changed
  w.run_for(seconds(5));
  CHECK(w.app->disk.present());
}

TEST_CASE("m1-sim hyperv: a refused flush, a lost controller and no disk do not stop the image") {
  sim_world w(alone(49));
  w.app->medium.refuses_flush = true;
  w.start();
  w.run_for(seconds(30));
  CHECK(said("disk: the host refuses a flush: "));
  CHECK_EQ(w.app->disk.failures(), 1u);
  CHECK(w.app->disk.present());
  w.app->host.rescind(w.app->storage.device);
  w.run_for(seconds(90));
  CHECK_EQ(w.app->disk.losses(), 1u);
  CHECK(!w.app->disk.present());
  CHECK(said("disk: the controller ended\n"));
  w.app->host.add(w.app->storage.device);
  w.run_for(seconds(61));
  CHECK(w.app->disk.present());
  CHECK_EQ(w.app->disk.reads(), 2u);
  CHECK(w.app->service->responder.current() == mdns::state::serving);
  CHECK_EQ(w.app->net_adapter.losses(), 0u);
  CHECK_EQ(w.spins, 0u);
  CHECK(w.app->device_clean());
}

TEST_CASE("m1-sim hyperv: a machine without a storage controller serves, and says so") {
  sim_world w(alone(50));
  w.app->host.rescind(w.app->storage.device);
  w.start();
  w.run_for(seconds(30));
  CHECK(said("disk: no controller offered\n"));
  CHECK(!w.app->disk.present());
  CHECK(said("ready: vtr.local serving HTTP at "));
}

TEST_CASE("m1-sim hyperv: a host that keeps the disk's channel costs the disk, not the service") {
  sim_world w(serving(51));
  w.start();
  w.run_for(minutes(2));
  w.app->host.mute.insert(hv::channel_message_type::gpadl_teardown);
  model::host_channel& channel = *w.app->storage.channel();
  w.app->host.set_index(channel, true, 0, 3); // no such place in the ring: it is broken
  w.app->host.interrupt(channel);
  w.run_for(minutes(3));
  CHECK(said("disk: the host does not let go of the controller: "));
  CHECK(!w.app->disk.present());
  check_served(w);
  CHECK_EQ(w.app->disk.failures(), 1u); // it is not tried again
  CHECK_EQ(w.app->net_adapter.losses(), 0u);
  w.app->host.mute.clear();
}

TEST_CASE("m1-sim hyperv: an image that cannot go on says why, and resets after a minute, once") {
  sim_world w(alone(55));
  w.start();
  w.run_for(minutes(2));
  w.app->host.mute.insert(hv::channel_message_type::gpadl_teardown);
  w.app->port_model.say_rndis({3, 12, 0});
  int waited = 0;
  for (; w.app->ended != adapter_end::channel_kept && waited < 60; ++waited)
    w.run_for(seconds(1));
  CHECK(said("cannot go on: the host keeps the network adapter's channel; a reset in 60 s\n"));
  w.run_for(seconds(58));
  CHECK_EQ(w.app->resets, 0u);
  w.run_for(seconds(3));
  CHECK_EQ(w.app->resets, 1u);
  w.run_for(minutes(3));
  CHECK_EQ(w.app->resets, 1u);
  CHECK_EQ(w.spins, 0u);
  w.app->host.mute.clear();
}

TEST_CASE("m1-sim hyperv: an image stopped while it waits to reset does not reset") {
  sim_world w(alone(56));
  w.start();
  w.run_for(minutes(2));
  io::cancel_source stop;
  w.app->own_ex.spawn(
      web_app::hyperv::reset_after(w.app->own_ex, &print, [&w] { ++w.app->resets; }, stop.token()));
  w.run_for(seconds(30));
  CHECK(said("cannot go on: the host keeps the network adapter's channel; a reset in 60 s\n"));
  stop.request_cancel();
  w.run_for(minutes(2));
  CHECK_EQ(w.app->resets, 0u);
}
