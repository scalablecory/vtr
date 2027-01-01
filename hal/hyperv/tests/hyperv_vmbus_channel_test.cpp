// An open channel against the simulated host: packets both ways, who signals whom and when,
// full rings, a channel that ends under its users, and a host that writes nonsense.
#include "vmbus_fixture.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <vtr/exec/scope.hpp>
#include <vtr/hyperv/testing/dynamic_memory.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using hyperv::packet_type;
using hyperv::wait_outcome;
using model::bus_fixture;
using model::said;

namespace {

const std::string ok = "ok";

std::span<const std::byte> bytes_of(const auto& value) {
  return std::as_bytes(std::span(&value, 1));
}
std::uint64_t number_in(std::span<const std::byte> bytes) {
  std::uint64_t out = 0;
  std::memcpy(&out, bytes.data(), std::min(bytes.size(), sizeof out));
  return out;
}

// One channel to an echo device, open.
struct open_channel : bus_fixture<> {
  model::host_device echo = model::echo_device();
  hyperv::vmbus_channel channel{ex};
  open_channel() {
    host.add(echo);
    CHECK_EQ(open(channel, offered()), ok);
  }
  ~open_channel() { interrupts.detach(channel); }
  model::host_channel& peer() { return *host.channel_of(echo); }
  // What a call on the channel throws, or "ok".
  template <class Call>
  static std::string outcome(Call call) {
    try {
      call();
      return ok;
    } catch (const failure& caught) {
      return caught.what();
    }
  }
  std::string receive() {
    std::array<std::byte, 4096> into;
    return outcome([&] { (void)channel.try_receive(into); });
  }
};

struct tally {
  int sent = 0, received = 0, wrong = 0, waits = 0;
  std::string ended = "ok";
};

task<void> send_numbers(open_channel& f, int count, std::size_t length, tally& out) {
  std::vector<std::byte> payload(length);
  for (std::uint64_t i = 0; i < static_cast<std::uint64_t>(count); ++i) {
    std::memcpy(payload.data(), &i, sizeof i);
    while (!f.channel.try_send({.payload = payload})) {
      ++out.waits;
      const auto how = co_await f.channel.writable(hyperv::packet_bytes(0, length),
                                                   f.loop.now() + time::seconds(1));
      if (how != wait_outcome::ready)
        co_return;
    }
    ++out.sent;
  }
}
task<void> receive_numbers(open_channel& f, int count, tally& out) {
  std::vector<std::byte> into(4096);
  while (out.received < count) {
    if (const auto packet = f.channel.try_receive(into)) {
      out.wrong += number_in(packet->payload) == static_cast<std::uint64_t>(out.received) ? 0 : 1;
      ++out.received;
      continue;
    }
    const auto how = co_await f.channel.readable(f.loop.now() + time::seconds(1));
    if (how != wait_outcome::ready)
      co_return;
  }
}
task<void> both_ways(open_channel& f, int count, std::size_t length, tally& out) {
  exec::task_scope both(f.ex);
  both.spawn(receive_numbers(f, count, out));
  both.spawn(send_numbers(f, count, length, out));
  co_await both.join();
}

task<void> wait_readable(open_channel& f, time::duration timeout, io::cancel_token token,
                         wait_outcome& out) {
  out = co_await f.channel.readable(f.loop.now() + timeout, token);
}
task<void> wait_writable(open_channel& f, std::size_t bytes, time::duration timeout,
                         wait_outcome& out, time::instant& when) {
  out = co_await f.channel.writable(bytes, f.loop.now() + timeout);
  when = f.loop.now();
}

// A Dynamic Memory device that knows version 2.0. QEMU's answers repeat the request's
// transaction id, and accept capabilities of none; Hyper-V's hold 0, and do not.
model::host_device memory_device(bool as_qemu) {
  using namespace hyperv::testing;
  model::host_device device = model::echo_device();
  device.type = dynamic_memory_class;
  device.on_packet = [as_qemu](model::vmbus_host& host, model::host_channel& channel,
                               const model::host_packet& packet) {
    dm_version_request asked;
    CHECK(packet.payload.size() >= sizeof asked);
    std::memcpy(&asked, packet.payload.data(), sizeof asked);
    const bool version = asked.header.type == dm_type::version_request;
    struct {
      dm_header header;
      std::uint64_t word;
    } answer{};
    answer.header = {version ? dm_type::version_response : dm_type::capabilities_response,
                     sizeof answer, as_qemu ? asked.header.transaction : 0};
    if (version)
      answer.word = asked.major == 2 && asked.minor == 0 ? 1 : 0;
    else
      answer.word = as_qemu ? 7 : 0;
    CHECK(host.send(channel, 6, 0, 0, {}, bytes_of(answer)));
  };
  return device;
}
task<void> shake(exec::executor& ex, hyperv::vmbus_channel& channel,
                 hyperv::testing::dm_answers& out) {
  out = co_await hyperv::testing::dm_handshake(ex, channel);
}

} // namespace

TEST_CASE("packets come back in order, through many turns of both rings") {
  open_channel f;
  tally t;
  f.run(both_ways(f, 5000, 200, t));
  CHECK_EQ(t.sent, 5000);
  CHECK_EQ(t.received, 5000);
  CHECK_EQ(t.wrong, 0);
  CHECK_EQ(f.peer().idle_signals, 0u); // the host was never signaled for nothing
  CHECK_EQ(f.interrupts.strays(), 0u);
}

TEST_CASE("a version 4.0 host exchanges packets the same way") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.has_contact_connection = false;
  f.host.versions = {0x40000};
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  const std::uint64_t value = 42;
  CHECK(channel.try_send({.payload = bytes_of(value)}));
  std::array<std::byte, 64> into;
  const auto got = channel.try_receive(into);
  REQUIRE(got.has_value());
  CHECK_EQ(number_in(got->payload), 42u);
  CHECK_EQ(f.close(channel), ok);
}

TEST_CASE("the Dynamic Memory handshake ends well with QEMU's answers and with Hyper-V's") {
  for (const bool as_qemu : {true, false}) {
    model::host_device memory = memory_device(as_qemu);
    bus_fixture f;
    f.host.add(memory);
    hyperv::vmbus_channel channel(f.ex);
    CHECK_EQ(f.open(channel, f.offered(hyperv::testing::dynamic_memory_class)), ok);
    hyperv::testing::dm_answers got;
    f.run(shake(f.ex, channel, got));
    CHECK_EQ(got.refused.value_or(99), 0u);
    CHECK_EQ(got.accepted.value_or(99), 1u);
    CHECK_EQ(got.capable.value_or(99), as_qemu ? 7u : 0u);
    CHECK(got.good());
    CHECK_EQ(f.close(channel), ok);
  }
}

TEST_CASE("the host hears of the first packet only, until it has read them") {
  open_channel f;
  f.peer().paused = true;
  const std::uint64_t value = 1, before = f.peer().signals;
  for (int i = 0; i < 10; ++i)
    CHECK(f.channel.try_send({.payload = bytes_of(value)}));
  CHECK_EQ(f.peer().signals - before, 1u);
  f.host.resume(f.peer());
  CHECK(f.channel.try_send({.payload = bytes_of(value)}));
  CHECK_EQ(f.peer().signals - before, 2u);
}

TEST_CASE("a full ring refuses the packet, and room for it is waited for") {
  open_channel f;
  f.peer().paused = true;
  const std::vector<std::byte> payload(1000);
  int fit = 0;
  while (f.channel.try_send({.payload = payload}))
    ++fit;
  CHECK_EQ(fit, 11); // of 1024 bytes each, in 12288 that are never filled
  f.loop.after(time::milliseconds(3), [&] { f.host.resume(f.peer()); });
  wait_outcome how{};
  time::instant when{};
  const time::instant start = f.loop.now();
  f.run(wait_writable(f, 1024, time::seconds(1), how, when));
  CHECK(how == wait_outcome::ready);
  CHECK_EQ((when - start).count_ms(), 3);
  CHECK(f.channel.try_send({.payload = payload}));
}

namespace {
task<void> three_waits(open_channel& f, std::array<wait_outcome, 3>& out,
                       std::array<time::instant, 3>& when) {
  exec::task_scope all(f.ex);
  all.spawn(wait_writable(f, 1024, time::seconds(1), out[0], when[0]));
  all.spawn(wait_writable(f, 8192, time::seconds(1), out[1], when[1]));
  all.spawn(wait_writable(f, 2048, time::seconds(1), out[2], when[2]));
  co_await all.join();
}
} // namespace

TEST_CASE("each of several waits for space ends when there is enough for it") {
  open_channel f;
  f.peer().paused = true;
  const std::vector<std::byte> payload(1000);
  while (f.channel.try_send({.payload = payload}))
    ;
  // The host reads some packets each millisecond.
  const time::instant start = f.loop.now();
  for (int i = 1; i <= 10; ++i)
    f.loop.after(time::milliseconds(i), [&] { (void)f.host.receive(f.peer()); });
  std::array<wait_outcome, 3> how{};
  std::array<time::instant, 3> when{};
  f.run(three_waits(f, how, when));
  for (const wait_outcome each : how)
    CHECK(each == wait_outcome::ready);
  CHECK_EQ((when[0] - start).count_ms(), 1);
  CHECK_EQ((when[2] - start).count_ms(), 2);
  CHECK_EQ((when[1] - start).count_ms(), 8);
}

TEST_CASE("a host that never reads ends the wait for space at its deadline") {
  open_channel f;
  f.peer().paused = true;
  const std::vector<std::byte> payload(1000);
  while (f.channel.try_send({.payload = payload}))
    ;
  wait_outcome how{};
  time::instant when{};
  const time::instant start = f.loop.now();
  f.run(wait_writable(f, 1024, time::seconds(2), how, when));
  CHECK(how == wait_outcome::timed_out);
  CHECK_EQ((when - start).count_ms(), 2000);
}

TEST_CASE("a wait to read ends with a packet, at its deadline or when canceled") {
  open_channel f;
  wait_outcome how{};
  f.run(wait_readable(f, time::milliseconds(5), {}, how));
  CHECK(how == wait_outcome::timed_out);
  io::cancel_source source;
  f.loop.after(time::milliseconds(1), [&] { source.request_cancel(); });
  f.run(wait_readable(f, time::seconds(1), source.token(), how));
  CHECK(how == wait_outcome::canceled);
  f.loop.after(time::milliseconds(1),
               [&] { (void)f.host.send(f.peer(), 6, 0, 0, {}, bytes_of(std::uint64_t{1})); });
  const std::uint64_t interrupts = f.peer().interrupts;
  f.run(wait_readable(f, time::seconds(1), {}, how));
  CHECK(how == wait_outcome::ready);
  CHECK_EQ(f.peer().interrupts - interrupts, 1u);
  // What is there already wins over a token that is.
  f.run(wait_readable(f, time::seconds(1), source.token(), how));
  CHECK(how == wait_outcome::ready);
}

TEST_CASE("a host waiting for room in its ring is told when a read makes it") {
  open_channel f;
  int wanted = 40, refused = 0;
  const std::vector<std::byte> payload(1000);
  const auto fill = [&](model::vmbus_host& host, model::host_channel& channel) {
    while (wanted > 0) {
      if (!host.send(channel, 6, 0, 0, {}, payload)) {
        ++refused;
        return;
      }
      --wanted;
    }
  };
  f.echo.on_space = fill;
  fill(f.host, f.peer());
  CHECK(wanted > 0);
  std::vector<std::byte> into(2048);
  int received = 0;
  while (f.channel.try_receive(into))
    ++received;
  CHECK_EQ(received, 40);
  CHECK(refused > 1);
}

TEST_CASE("a host waiting for room is told by a wait to read, after a user that took one packet") {
  open_channel f;
  const std::vector<std::byte> small(2000), large(10'500);
  int large_sent = 0;
  f.echo.on_space = [&](model::vmbus_host& host, model::host_channel& channel) {
    large_sent += host.send(channel, 6, 0, 0, {}, large) ? 1 : 0;
  };
  CHECK(f.host.send(f.peer(), 6, 0, 0, {}, small));
  CHECK(!f.host.send(f.peer(), 6, 0, 0, {}, large)); // it waits until the first one is read
  std::vector<std::byte> into(12'000);
  CHECK(f.channel.try_receive(into).has_value());
  CHECK_EQ(large_sent, 0); // too little was read to be given back at once
  wait_outcome how{};
  f.run(wait_readable(f, time::seconds(1), {}, how));
  CHECK(how == wait_outcome::ready);
  CHECK_EQ(large_sent, 1);
  CHECK(f.channel.try_receive(into).has_value());
}

TEST_CASE("a descriptor goes with its packet both ways") {
  open_channel f;
  std::vector<std::byte> descriptor(24, std::byte{0x5a}), seen;
  f.echo.on_packet = [&](model::vmbus_host& host, model::host_channel& channel,
                         const model::host_packet& packet) {
    seen = packet.descriptor;
    CHECK_EQ(unsigned{packet.type}, 9u);
    (void)host.send(channel, 7, 0, 5, packet.descriptor, packet.payload);
  };
  const std::uint64_t value = 77;
  CHECK(f.channel.try_send(
      {.type = packet_type::gpa_direct, .descriptor = descriptor, .payload = bytes_of(value)}));
  CHECK(seen == descriptor);
  std::array<std::byte, 256> into;
  const auto got = f.channel.try_receive(into);
  REQUIRE(got.has_value());
  CHECK(got->type == packet_type::transfer_pages);
  CHECK(std::ranges::equal(got->descriptor, descriptor));
  CHECK_EQ(number_in(got->payload), 77u);
}

// --- requests and completions -----------------------------------------------------------

TEST_CASE("a completion nobody asked for is dropped and counted") {
  open_channel f;
  std::array<std::byte, 256> into;
  const std::uint64_t value = 5;
  CHECK(f.host.send(f.peer(), 11, 0, 9, {}, bytes_of(value)));
  CHECK(!f.channel.try_receive(into).has_value());
  CHECK_EQ(f.channel.stray_completions(), 1u);
  // One request allows one completion.
  CHECK(f.channel.try_send(
      {.completion_requested = true, .transaction = 9, .payload = bytes_of(value)}));
  CHECK(f.host.send(f.peer(), 11, 0, 9, {}, bytes_of(value)));
  CHECK(f.host.send(f.peer(), 6, 0, 0, {}, bytes_of(value)));
  auto got = f.channel.try_receive(into);
  REQUIRE(got.has_value());
  CHECK(got->type == packet_type::completion);
  CHECK_EQ(got->transaction, 9u);
  got = f.channel.try_receive(into);
  REQUIRE(got.has_value());
  CHECK(got->type == packet_type::in_band);
  CHECK_EQ(f.channel.stray_completions(), 2u);
  // However many there are, nothing received means that the next packet interrupts.
  for (int i = 0; i < 200; ++i)
    CHECK(f.host.send(f.peer(), 11, 0, 9, {}, {}));
  CHECK(!f.channel.try_receive(into).has_value());
  CHECK_EQ(f.channel.stray_completions(), 202u);
  const std::uint64_t interrupts = f.peer().interrupts;
  CHECK(f.host.send(f.peer(), 6, 0, 0, {}, bytes_of(value)));
  CHECK_EQ(f.peer().interrupts - interrupts, 1u);
}

TEST_CASE("a packet of nothing but its header fits into no memory at all") {
  open_channel f;
  CHECK(f.host.send(f.peer(), 6, 0, 3, {}, {}));
  const auto got = f.channel.try_receive({});
  REQUIRE(got.has_value());
  CHECK_EQ(got->transaction, 3u);
  CHECK(got->payload.empty());
}

// As a block device keeps its requests: the transaction id is an op_table's id.
TEST_CASE("a table of requests refuses the transaction ids the host makes up") {
  open_channel f;
  f.peer().paused = true;
  struct nothing {};
  io::op_table<nothing, 4> table;
  auto* const first = table.allocate();
  auto* const second = table.allocate();
  REQUIRE(first != nullptr && second != nullptr);
  first->state = second->state = io::slot_state::pending;
  const auto id_of = [&](const auto* slot) {
    std::uint32_t index = 0;
    while (table.lookup({index, slot->generation}) != slot)
      ++index;
    return io::op_id{index, slot->generation}.pack();
  };
  const std::uint64_t ids[2] = {id_of(first), id_of(second)};
  for (const std::uint64_t id : ids)
    CHECK(f.channel.try_send({.completion_requested = true, .transaction = id}));
  CHECK(f.channel.try_send({.completion_requested = true, .transaction = 0}));
  // Out of order, one of them twice, and one that never was.
  CHECK(f.host.send(f.peer(), 11, 0, ids[1], {}, {}));
  CHECK(f.host.send(f.peer(), 11, 0, ids[1], {}, {}));
  CHECK(f.host.send(f.peer(), 11, 0, 0xffff'ffff'ffff'ffff, {}, {}));
  std::array<std::byte, 64> into;
  int known = 0, unknown = 0;
  while (const auto got = f.channel.try_receive(into)) {
    auto* const slot = table.lookup(io::op_id::unpack(got->transaction));
    if (slot == nullptr) {
      ++unknown;
      continue;
    }
    CHECK(slot == second);
    ++known;
    table.release(*slot);
  }
  CHECK_EQ(known, 1);
  CHECK_EQ(unknown, 2);
  table.release(*first);
}

// --- the simulated host's time ----------------------------------------------------------

TEST_CASE("virtual time follows a simulation's clock, and says when it next has an event") {
  model::virtual_loop loop{time::instant{5'000'000}};
  CHECK((loop.now() == time::instant{5'000'000}));
  CHECK((loop.next_event() == time::instant::max()));
  int ran = 0;
  loop.after(time::milliseconds(2), [&] { ++ran; });
  CHECK((loop.next_event() == time::instant{7'000'000}));
  loop.follow(time::instant{6'999'999});
  loop.poll();
  CHECK_EQ(ran, 0);
  loop.follow(time::instant{7'000'000});
  loop.follow(time::instant{6'000'000}); // never back
  CHECK((loop.now() == time::instant{7'000'000}));
  loop.poll();
  CHECK_EQ(ran, 1);
  CHECK((loop.next_event() == time::instant::max()));
}

// --- the end of a channel ---------------------------------------------------------------

TEST_CASE("a channel that is not open refuses its users") {
  model::virtual_loop loop;
  exec::executor ex{time::clock_ref(loop)};
  hyperv::vmbus_channel channel(ex);
  std::array<std::byte, 64> into;
  CHECK_EQ(open_channel::outcome([&] { (void)channel.try_send({}); }), said(error::channel_ended));
  CHECK_EQ(open_channel::outcome([&] { (void)channel.try_receive(into); }),
           said(error::channel_ended));
  CHECK(channel.request_space(100));
  CHECK_EQ(channel.packet_max(), 0u);
}

TEST_CASE("a rescind wakes who waits on the channel, and what they do next throws") {
  open_channel f;
  f.peer().paused = true;
  const std::vector<std::byte> payload(1000);
  while (f.channel.try_send({.payload = payload}))
    ;
  wait_outcome how{};
  time::instant when{};
  f.loop.after(time::milliseconds(1), [&] { f.host.rescind(f.echo); });
  const time::instant start = f.loop.now();
  f.run(wait_writable(f, 1024, time::seconds(1), how, when));
  CHECK(how == wait_outcome::ready);
  CHECK((when - start).count_ms() == 1);
  CHECK_EQ(f.receive(), said(error::channel_ended));
  CHECK_EQ(open_channel::outcome([&] { (void)f.channel.try_send({}); }),
           said(error::channel_ended));
  f.run(wait_readable(f, time::seconds(1), {}, how));
  CHECK(how == wait_outcome::ready);
}

namespace {
struct doorbell {
  int rings = 0;
  static void ring(void* self) noexcept { ++static_cast<doorbell*>(self)->rings; }
};
} // namespace

TEST_CASE("the end of another core's channel rings that core") {
  model::host_device echo = model::echo_device();
  bus_fixture f;
  f.host.add(echo);
  hyperv::vmbus_channel channel(f.ex);
  CHECK_EQ(f.open(channel, f.offered()), ok);
  f.interrupts.detach(channel);
  // The other core: a SynIC, and a poll, of its own.
  model::hypervisor other;
  const auto pages = std::make_unique<std::array<hyperv::page, 2>>();
  hyperv::basic_synic synic(model::every_feature, (*pages)[0], (*pages)[1], model::access{&other});
  doorbell bell;
  hyperv::vmbus_interrupts theirs(synic, &doorbell::ring, &bell);
  theirs.attach(channel);
  CHECK(!theirs.poll());
  other.set_event(hyperv::vmbus_source, channel.relid());
  CHECK(theirs.poll());
  CHECK_EQ(theirs.strays(), 0u);
  CHECK_EQ(bell.rings, 0);
  f.host.rescind(echo);
  f.pass(time::milliseconds(1));
  CHECK_EQ(bell.rings, 1);
  CHECK(theirs.poll());
  CHECK(!theirs.poll()); // once
  theirs.detach(channel);
  // Attached after it ended, it is still told.
  theirs.attach(channel);
  CHECK(theirs.poll());
  theirs.detach(channel);
}

TEST_CASE("interrupts go to their own channel, and those of no channel are counted") {
  // 33 devices, so that two channels' ids share a place in the interrupts' table.
  std::vector<model::host_device> devices;
  for (std::uint8_t i = 0; i < 33; ++i)
    devices.push_back(model::echo_device(i));
  bus_fixture<40> f;
  for (auto& device : devices)
    f.host.add(device);
  CHECK_EQ(f.connect(), ok);
  hyperv::vmbus_channel first(f.ex), last(f.ex);
  CHECK_EQ(f.open(first, *f.bus->find_offer(model::echo_class, 0)), ok);
  CHECK_EQ(f.open(last, *f.bus->find_offer(model::echo_class, 32)), ok);
  CHECK_EQ(last.relid() - first.relid(), 32u);
  std::array<std::byte, 64> into;
  const std::uint64_t value = 3;
  CHECK(last.try_send({.payload = bytes_of(value)}));
  CHECK(!first.try_receive(into).has_value());
  CHECK(last.try_receive(into).has_value());
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.interrupts.strays(), 0u);
  f.hyper.set_event(hyperv::vmbus_source, first.relid() + 64); // in the same place again
  f.hyper.set_event(hyperv::vmbus_source, 0);
  f.pass(time::milliseconds(1));
  CHECK_EQ(f.interrupts.strays(), 2u);
  CHECK_EQ(f.close(first), ok);
  CHECK_EQ(f.close(last), ok);
}

TEST_CASE("a channel is not detached under a coroutine that waits on it") {
  CHECK(vtr::testing::panics([] {
    open_channel f;
    f.loop.after(time::milliseconds(1), [&] { f.interrupts.detach(f.channel); });
    wait_outcome how{};
    f.run(wait_readable(f, time::seconds(1), {}, how));
    vtr::testing::exit_child(0);
  }));
}

// --- a host that writes nonsense --------------------------------------------------------

TEST_CASE("a corrupt ring wakes who waits, and throws from then on") {
  {
    open_channel f;
    wait_outcome how{};
    f.loop.after(time::milliseconds(1), [&] {
      f.host.set_index(f.peer(), true, 0, 0xfffffff0);
      f.host.interrupt(f.peer());
    });
    f.run(wait_readable(f, time::seconds(1), {}, how));
    CHECK(how == wait_outcome::ready);
    CHECK_EQ(f.receive(), said(error::ring_corrupt));
    CHECK_EQ(f.receive(), said(error::ring_corrupt));
  }
  {
    open_channel f;
    f.host.set_index(f.peer(), false, 1, 3);
    CHECK_EQ(open_channel::outcome([&] { (void)f.channel.try_send({}); }),
             said(error::ring_corrupt));
    CHECK(f.channel.request_space(1000));
    CHECK_EQ(f.close(f.channel), ok); // the bus is none the worse
    f.interrupts.attach(f.channel);   // as the fixture's end expects
  }
}

TEST_CASE("a packet too long for the ring is refused, and for the caller dropped") {
  open_channel f;
  const std::vector<std::byte> payload(f.channel.packet_max());
  CHECK_EQ(open_channel::outcome([&] { (void)f.channel.try_send({.payload = payload}); }),
           said(error::packet_too_long));
  CHECK(f.host.send(f.peer(), 6, 0, 0, {}, std::span(payload).first(500)));
  std::array<std::byte, 100> into;
  CHECK(!f.channel.try_receive(into).has_value());
  CHECK_EQ(f.channel.oversized(), 1u);
}

TEST_CASE("a host that cannot be signaled is a failure, with the packet in the ring") {
  open_channel f;
  f.peer().connection += 1; // so that it no longer knows the one it offered
  CHECK_EQ(open_channel::outcome([&] { (void)f.channel.try_send({}); }),
           said(error::invalid_connection_id));
  CHECK(f.host.receive(f.peer()).has_value());
}

TEST_CASE("a refused signal loses no packet that was received, and is made up for") {
  open_channel f;
  const std::vector<std::byte> payload(1000);
  int sent = 0;
  while (f.host.send(f.peer(), 6, 0, 1, {}, payload)) // until the host waits for space
    ++sent;
  REQUIRE(sent > 4);
  // The first is enough space for the host, and it does not hear of it.
  f.host.refuse_signals = 2;
  std::array<std::byte, 4096> into;
  const std::uint64_t before = f.peer().signals;
  for (int i = 0; i < sent; ++i)
    CHECK(f.channel.try_receive(into).has_value());
  CHECK_EQ(f.host.refuse_signals, 0);
  CHECK(f.peer().signals > before);
  CHECK(!f.channel.try_receive(into).has_value());

  // Refused to the end, it is said when no packet is left.
  while (f.host.send(f.peer(), 6, 0, 1, {}, payload)) {
  }
  f.host.refuse_signals = 1000;
  for (int i = 0; i < sent; ++i)
    CHECK(f.channel.try_receive(into).has_value());
  CHECK_EQ(open_channel::outcome([&] { (void)f.channel.try_receive(into); }),
           said(error::invalid_connection_id));
}

TEST_CASE("a reader does not sleep while the host waits for a signal that was refused") {
  open_channel f;
  const std::vector<std::byte> payload(1000);
  int sent = 0;
  while (f.host.send(f.peer(), 6, 0, 1, {}, payload)) // until the host waits for space
    ++sent;
  std::array<std::byte, 4096> into;
  f.host.refuse_signals = 1000;
  for (int i = 0; i < sent; ++i)
    CHECK(f.channel.try_receive(into).has_value());
  f.host.refuse_signals = 0;
  CHECK(f.channel.owes_signal());
  const std::uint64_t before = f.peer().signals;
  wait_outcome out = wait_outcome::canceled;
  f.run(wait_readable(f, time::seconds(1), {}, out));
  CHECK(out == wait_outcome::ready);
  CHECK(!f.channel.try_receive(into).has_value()); // which signals again
  CHECK_EQ(f.peer().signals, before + 1);
  CHECK(!f.channel.owes_signal());
  f.run(wait_readable(f, time::seconds(1), {}, out));
  CHECK(out == wait_outcome::timed_out);
}

TEST_CASE("a signal that was refused for a packet sent is owed until one gets through") {
  open_channel f;
  f.host.refuse_signals = 2;
  CHECK_EQ(open_channel::outcome([&] { (void)f.channel.try_send({}); }),
           said(error::invalid_connection_id));
  CHECK(f.channel.owes_signal());
  CHECK(!f.channel.signal_again());
  const std::uint64_t before = f.peer().signals;
  CHECK(f.channel.signal_again());
  CHECK(f.channel.signal_again()); // nothing is owed, and nobody is signaled
  CHECK_EQ(f.peer().signals, before + 1);
  // One that is owed when the channel is closed is not the next one's.
  f.host.refuse_signals = 1;
  CHECK(open_channel::outcome([&] { (void)f.channel.try_send({}); }) != ok);
  CHECK_EQ(f.close(f.channel), ok);
  CHECK_EQ(f.open(f.channel, f.offered()), ok);
  CHECK(!f.channel.owes_signal());
}
