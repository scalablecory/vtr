// The host's wish that the machine goes off or starts again (shutdown.hpp): the messages alone, and
// the wait on the simulated service.
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/shutdown_model.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace hv = vtr::hyperv;
namespace sim = vtr::hyperv::testing;
using hv::power_wish;
using hv::shutdown_heard;
using sim::shutdown_service;
using vtr::time::seconds;

using bytes = std::vector<std::byte>;

// answer_shutdown on a copy of exactly the message's size, so that a sanitizer sees a read past it.
struct answered {
  shutdown_heard heard{};
  bytes message;
  power_wish wish{};
  [[nodiscard]] std::uint32_t status() const { return vtr::load_le32(&message[20]); }
};
answered ask(const bytes& message, bool& agreed) {
  const std::unique_ptr<std::byte[]> copy(new std::byte[message.size()]);
  std::ranges::copy(message, copy.get());
  answered out;
  out.heard = hv::answer_shutdown({copy.get(), message.size()}, agreed, out.wish);
  out.message.assign(copy.get(), copy.get() + message.size());
  return out;
}

struct pc {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host{hypervisor, clock};
  shutdown_service power{host};
  sim::machine vm{host};
  vtr::time::instant start = clock.now();

  explicit pc(bool offered = true) {
    if (offered)
      host.add(power.device);
  }
  ~pc() {
    for (const std::string& each : host.violations)
      CHECK_EQ(each, std::string("no violation"));
  }
  template <class What>
  void at(int when, What what) {
    clock.after(seconds(when), what);
  }
  [[nodiscard]] double now() const { return static_cast<double>((clock.now() - start).ns) / 1e9; }
};

vtr::task<void> sleep(hv::guest& vm, vtr::time::duration span) {
  (void)co_await vm.loop().sleep_for(span);
}
vtr::task<power_wish> go(hv::guest& vm) { co_return co_await hv::shutdown_requested(vm); }
vtr::task<std::optional<power_wish>> go_within(hv::guest& vm, vtr::time::duration span) {
  vtr::io::cancel_source stop;
  const vtr::exec::executor::deadline end(vm.loop(), stop, vm.loop().now() + span);
  co_return co_await hv::shutdown_requested(vm, stop.token());
}

} // namespace

TEST_CASE("shutdown message: the newest version that we want is agreed") {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host(hypervisor, clock);
  shutdown_service service(host);
  bool agreed = false;
  const answered got = ask(service.negotiation(), agreed);
  CHECK(got.heard == shutdown_heard::versions);
  CHECK(agreed);
  CHECK_EQ(got.status(), 0u);
  CHECK(got.message[25] == std::byte{5});               // a transaction's response
  CHECK_EQ(vtr::load_le16(&got.message[18]), 16);       // the body's length
  CHECK_EQ(vtr::load_le16(&got.message[28]), 1);        // one framework
  CHECK_EQ(vtr::load_le16(&got.message[30]), 1);        // and one version,
  CHECK_EQ(vtr::load_le32(&got.message[36]), 3u);       // 3.0
  CHECK_EQ(vtr::load_le32(&got.message[40]), 0x10003u); // and 3.1, though 3.2 was there

  service.kinds = {{1, 0}, {3, 0}};
  CHECK_EQ(vtr::load_le32(&ask(service.negotiation(), agreed).message[40]), 3u);
}

TEST_CASE("shutdown message: no version in common is said, and ends an agreement") {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host(hypervisor, clock);
  shutdown_service service(host);
  service.kinds = {{1, 0}, {3, 2}, {4, 1}};
  bool agreed = true;
  const answered got = ask(service.negotiation(), agreed);
  CHECK(got.heard == shutdown_heard::refused);
  CHECK(!agreed);
  CHECK_EQ(vtr::load_le32(&got.message[28]), 0u);
  service.kinds = {{3, 1}};
  service.frameworks = {{1, 0}};
  CHECK(ask(service.negotiation(), agreed).heard == shutdown_heard::refused);
}

TEST_CASE("shutdown message: what each wish is, and its answer") {
  struct row {
    std::uint32_t flags;
    shutdown_heard heard;
    power_wish wish;
  };
  const row rows[] = {{0, shutdown_heard::wish, power_wish::off},
                      {1, shutdown_heard::wish, power_wish::off}, // forced
                      {2, shutdown_heard::wish, power_wish::restart},
                      {3, shutdown_heard::wish, power_wish::restart},
                      {4, shutdown_heard::declined, {}}, // to hibernate
                      {6, shutdown_heard::declined, {}},
                      {8, shutdown_heard::declined, {}},
                      {0x80000000, shutdown_heard::declined, {}}};
  for (const row& each : rows) {
    bool agreed = true;
    const answered got = ask(shutdown_service::wish(each.flags), agreed);
    CHECK(got.heard == each.heard);
    CHECK(got.wish == each.wish);
    CHECK_EQ(got.status(), each.heard == shutdown_heard::wish ? 0u : 0x80004005u);
    CHECK(got.message[25] == std::byte{5});
    CHECK(agreed);
  }
}

TEST_CASE("shutdown message: what makes no sense gets no answer") {
  bool agreed = false;
  const bytes wish = shutdown_service::wish(0);
  CHECK(ask(wish, agreed).heard == shutdown_heard::malformed); // no version is agreed
  agreed = true;
  bytes cut(wish.begin(), wish.begin() + 40); // the flags are its last four bytes
  vtr::store_le32(&cut[4], 32);
  CHECK(ask(cut, agreed).heard == shutdown_heard::wish);
  for (std::size_t size = 0; size < cut.size(); ++size) {
    bytes shorter(cut.begin(), cut.begin() + static_cast<std::ptrdiff_t>(size));
    if (size >= 8)
      vtr::store_le32(&shorter[4], static_cast<std::uint32_t>(size - 8));
    const answered got = ask(shorter, agreed);
    CHECK(got.heard == shutdown_heard::malformed);
    CHECK(got.message == shorter); // left as it was
  }
  bytes longer = cut; // it says that it is longer than it is
  vtr::store_le32(&longer[4], 33);
  CHECK(ask(longer, agreed).heard == shutdown_heard::malformed);
}

TEST_CASE("shutdown message: lengths and counts that cannot be are not believed") {
  bool agreed = true;
  bytes brief = shutdown_service::message(4, bytes(24)); // its length leaves its header out
  vtr::store_le32(&brief[4], 19);
  const answered got = ask(brief, agreed);
  CHECK(got.heard == shutdown_heard::malformed);
  CHECK(got.message == brief);

  bytes body(16); // room for two versions: one framework, and more kinds than are there
  vtr::store_le16(&body[0], 1);
  vtr::store_le32(&body[8], 3);
  vtr::store_le32(&body[12], 0x10003);
  constexpr std::uint16_t counts[] = {1, 2, 0xffff};
  for (const std::uint16_t kinds : counts) {
    vtr::store_le16(&body[2], kinds);
    CHECK(ask(shutdown_service::message(0, body), agreed).heard ==
          (kinds == 1 ? shutdown_heard::versions : shutdown_heard::malformed));
  }
}

TEST_CASE("shutdown message: another kind is declined") {
  bool agreed = true;
  const answered got = ask(shutdown_service::message(4, bytes(24)), agreed);
  CHECK(got.heard == shutdown_heard::declined);
  CHECK_EQ(got.status(), 0x80004005u);
}

TEST_CASE("shutdown: a wish ends the wait, after the host has its yes") {
  for (const std::uint32_t flags : {0u, 1u, 2u, 3u}) {
    pc pc;
    pc.at(7, [&] { pc.power.ask(flags); });
    const power_wish got = pc.vm.run(go(pc.vm));
    CHECK(got == ((flags & 2) != 0 ? power_wish::restart : power_wish::off));
    CHECK(pc.power.status == std::vector<std::uint32_t>{0});
    CHECK(pc.now() >= 7);
    CHECK(pc.now() < 7.1);
    CHECK_EQ(pc.vm.pages_out(), 0);
  }
}

TEST_CASE("shutdown: a wish from before the program listened is heard") {
  pc pc;
  pc.power.ask();
  CHECK(pc.vm.run(go(pc.vm)) == power_wish::off);
}

TEST_CASE("shutdown: hibernation is refused, and the next wish is heard") {
  pc pc;
  pc.at(3, [&] { pc.power.ask(shutdown_service::hibernate); });
  pc.at(5, [&] { pc.power.ask(); });
  CHECK(pc.vm.run(go(pc.vm)) == power_wish::off);
  CHECK(pc.power.status == std::vector<std::uint32_t>({0x80004005, 0}));
  CHECK_EQ(pc.power.opened, 1);
}

TEST_CASE("shutdown: a service that is switched on later, off and on again") {
  pc pc(false);
  pc.at(50, [&] { pc.host.add(pc.power.device); });
  pc.at(60, [&] { pc.host.rescind(pc.power.device); });
  pc.at(90, [&] { pc.host.add(pc.power.device); });
  pc.at(100, [&] { pc.power.ask(); });
  CHECK(pc.vm.run(go(pc.vm)) == power_wish::off);
  CHECK(pc.now() < 100.1);
  CHECK_EQ(pc.power.opened, 2);
}

TEST_CASE("shutdown: it ends without a wish when it is asked to") {
  for (const bool offered : {true, false}) {
    pc pc(offered);
    CHECK(!pc.vm.run(go_within(pc.vm, seconds(4))).has_value());
    CHECK(pc.now() >= 4);
    CHECK(pc.now() < 4.2);
    CHECK(pc.power.status.empty());
    CHECK_EQ(pc.vm.pages_out(), 0);
  }
}

TEST_CASE("shutdown: a service that does not work is met again and again, not faster and faster") {
  pc refusing;
  refusing.power.device.refuse_open = true;
  int opens = 0;
  CHECK(!refusing.vm.run(go_within(refusing.vm, seconds(300))).has_value());
  opens = static_cast<int>(refusing.host.count(hv::channel_message_type::open));
  CHECK(opens >= 6); // after 1, 2, 4, 8, 16, 32, 60, 60 s
  CHECK(opens <= 12);
  CHECK_EQ(refusing.vm.pages_out(), 0);

  pc old;
  old.power.kinds = {{1, 0}};
  CHECK(!old.vm.run(go_within(old.vm, seconds(300))).has_value());
  CHECK(old.power.opened >= 6);
  CHECK(old.power.opened <= 12);
}

TEST_CASE("shutdown: a service that writes nonsense into its ring is met again") {
  pc pc;
  pc.at(2, [&] {
    sim::host_channel& channel = *pc.host.channel_of(pc.power.device);
    pc.host.set_index(channel, true, 0, 0xfffffff0);
    pc.host.interrupt(channel);
  });
  pc.at(10, [&] { pc.power.ask(); });
  CHECK(pc.vm.run(go_within(pc.vm, seconds(60))) == power_wish::off);
  CHECK_EQ(pc.power.opened, 2);
}

TEST_CASE("shutdown: after a service that worked the next is met soon") {
  pc pc;
  pc.power.device.refuse_open = true;
  pc.at(20, [&] { pc.power.device.refuse_open = false; }); // the pauses are 32 s long by then
  pc.at(150, [&] {
    pc.host.rescind(pc.power.device);
    pc.host.add(pc.power.device);
    pc.power.ask();
  });
  CHECK(pc.vm.run(go_within(pc.vm, seconds(300))) == power_wish::off);
  CHECK(pc.now() < 152);
}

TEST_CASE("shutdown: a wish that the host has our yes to is never lost") {
  // The wait is given up in the instant in which the host reads the yes.
  pc pc;
  pc.at(2, [&] {
    pc.host.channel_of(pc.power.device)->paused = true;
    pc.power.ask(shutdown_service::restart);
  });
  const auto race = [](hv::guest& vm) -> vtr::task<std::size_t> {
    const auto first =
        co_await vtr::exec::when_any([&](auto) { return sleep(vm, vtr::time::milliseconds(2500)); },
                                     [&](auto stop) { return hv::shutdown_requested(vm, stop); });
    co_return first.index;
  };
  CHECK_EQ(pc.vm.run(race(pc.vm)), std::size_t{0});
  CHECK(pc.vm.run(go(pc.vm)) == power_wish::restart); // at once, though nobody asks again
  CHECK(pc.now() < 3);
  CHECK(pc.vm.run(go_within(pc.vm, seconds(1))) == power_wish::restart);
}

TEST_CASE("shutdown: a yes that could not be signaled counts, and ends the wait") {
  pc pc;
  pc.at(2, [&] {
    pc.host.refuse_signals = 1;
    pc.power.ask();
  });
  CHECK(pc.vm.run(go(pc.vm)) == power_wish::off);
  CHECK(pc.now() < 2.3); // it was signaled again
  CHECK_EQ(pc.power.opened, 1);
  CHECK_EQ(pc.power.status.size(), std::size_t{1});
}

TEST_CASE("shutdown: an answer whose signal is refused is signaled again, so that a wish comes") {
  for (const int refused : {1, 5}) {
    pc pc;
    const auto usual = pc.power.device.on_open;
    pc.power.device.on_open = [usual, refused](sim::vmbus_host& host, sim::host_channel& channel) {
      usual(host, channel);
      host.refuse_signals = refused;
    };
    pc.at(100, [&] { pc.power.ask(shutdown_service::restart); });
    CHECK(pc.vm.run(go_within(pc.vm, seconds(200))) == power_wish::restart);
    CHECK(pc.now() < 101);
    CHECK_EQ(pc.power.opened, 1);
  }
}

TEST_CASE("shutdown: signals that are always refused are not repeated without a pause") {
  pc pc;
  pc.at(2, [&] {
    pc.host.refuse_signals = 1'000'000;
    pc.power.ask(shutdown_service::hibernate);
  });
  CHECK(!pc.vm.run(go_within(pc.vm, seconds(60))).has_value());
  const int tries = 1'000'000 - pc.host.refuse_signals;
  CHECK(tries >= 100); // ten a second, for ten seconds of each time that it is open
  CHECK(tries <= 600);
  CHECK(pc.power.opened >= 2);
}

TEST_CASE("shutdown: a wish that was granted wins over a failure of the program") {
  // The network failed while the program waited, and it hears so only after the wish.
  const auto fail_after = [](hv::guest& vm, bool ours) -> vtr::task<power_wish> {
    (void)co_await hv::shutdown_requested(vm);
    if (ours)
      vtr::raise<vtr::io_failure>(hv::guest_error::adapter_kept);
    throw std::runtime_error("the program's own");
  };
  for (const bool ours : {true, false}) {
    pc pc;
    pc.at(2, [&] { pc.power.ask(shutdown_service::restart); });
    CHECK(pc.vm.run(fail_after(pc.vm, ours)) == power_wish::restart);
    REQUIRE(pc.vm.trouble() != nullptr);
    CHECK_EQ(std::string(pc.vm.trouble()),
             std::string(hv::describe(ours ? hv::guest_error::adapter_kept
                                           : hv::guest_error::program_failed)));
    CHECK(!pc.vm.bus().connected());
  }
  // Without a wish it is thrown, and so from a program that gives something else.
  const auto fail = [](hv::guest& vm, bool wait) -> vtr::task<int> {
    if (wait)
      (void)co_await hv::shutdown_requested(vm);
    throw std::runtime_error("the program's own");
  };
  const auto fail_early = [](hv::guest&) -> vtr::task<std::optional<power_wish>> {
    throw std::runtime_error("the program's own");
    co_return std::nullopt;
  };
  pc pc;
  pc.at(2, [&] { pc.power.ask(); });
  int thrown = 0;
  const auto count = [&](auto call) {
    try {
      call();
    } catch (const std::runtime_error&) {
      ++thrown;
    }
  };
  count([&] { (void)pc.vm.run(fail_early(pc.vm)); });
  CHECK_EQ(thrown, 1);
  count([&] { (void)pc.vm.run(fail(pc.vm, true)); });
  CHECK_EQ(thrown, 2);
  CHECK(pc.vm.run(fail_early(pc.vm)) == power_wish::off); // it is still owed
}

TEST_CASE("shutdown: an answer waits for room while the host reads no answers") {
  pc pc;
  pc.at(2, [&] {
    pc.host.channel_of(pc.power.device)->paused = true;
    pc.power.ask(shutdown_service::hibernate);
  });
  pc.at(3, [&] { pc.power.ask(); });
  pc.at(8, [&] { pc.host.resume(*pc.host.channel_of(pc.power.device)); });
  CHECK(pc.vm.run(go(pc.vm)) == power_wish::off);
  CHECK(pc.power.status == std::vector<std::uint32_t>({0x80004005, 0}));
  CHECK_EQ(pc.power.opened, 1);
  CHECK(pc.now() < 8.1);
}

TEST_CASE("shutdown: a host that reads no answers any more is met again, and a wish stays one") {
  for (const bool wished : {false, true}) {
    pc pc;
    pc.at(2, [&] {
      pc.host.channel_of(pc.power.device)->paused = true;
      pc.power.ask(shutdown_service::hibernate);
    });
    pc.at(3, [&] { pc.power.ask(wished ? 0 : shutdown_service::hibernate); });
    const auto got = pc.vm.run(go_within(pc.vm, seconds(60)));
    CHECK_EQ(got.has_value(), wished);
    CHECK(pc.power.status.empty()); // there was no way to say yes, and it is a wish all the same
    if (!wished)
      CHECK_EQ(pc.power.opened, 2);
    CHECK(pc.now() < (wished ? 13.5 : 60.5));
  }
}

TEST_CASE("shutdown: a host that writes as fast as it is read does not stop the loop") {
  pc pc;
  constexpr int most = 100'000;
  int sent = 0;
  const bytes nonsense(1000);
  const auto refill = [&](sim::vmbus_host& host, sim::host_channel& channel) {
    while (sent < most && host.send(channel, 6, 0, 1, {}, nonsense))
      ++sent;
  };
  pc.power.device.on_space = refill;
  std::uint64_t rounds = 0;
  pc.at(2, [&] {
    rounds = pc.vm.loop().stats().loop_iterations;
    refill(pc.host, *pc.host.channel_of(pc.power.device));
  });
  pc.at(3, [&] { rounds = pc.vm.loop().stats().loop_iterations - rounds; });
  CHECK(!pc.vm.run(go_within(pc.vm, seconds(4))).has_value());
  CHECK_EQ(sent, most);
  CHECK(rounds > most / 20);
}

TEST_CASE("shutdown: no memory is said at once") {
  pc pc;
  pc.vm.no_memory = true;
  bool said = false;
  try {
    (void)pc.vm.run(go(pc.vm));
  } catch (const vtr::out_of_space& failed) {
    said = failed.is(hv::guest_error::no_memory);
  }
  CHECK(said);
}
