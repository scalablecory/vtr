// The server that plays steps, and what the network says of a program that waits for ever.
#include "small_programs.hpp"

#include <optional>
#include <vtr/exec/with_scope.hpp>

namespace {

// Sends `size` bytes to lab.example for `most` at the longest, and says how many went.
task<std::size_t> upload(auto& net, std::size_t size, time::duration most) {
  auto names = net.resolver();
  auto stream = co_await net::connect(net, names, "lab.example", 7000);
  std::vector<std::byte> bytes(size);
  std::size_t sent = 0;
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + most);
  while (sent != size) {
    auto out = lease::borrow(std::span(bytes).subspan(sent));
    out.set_region(0, static_cast<std::uint32_t>(size - sent));
    const auto done = co_await stream.write(std::move(out), late.token());
    if (!done.status)
      break;
    sent += *done.status;
  }
  co_return sent;
}

// The text of the panic with which `launch` ends on a network with a silent server, which has
// heard "?\n" of one that asks it. Empty when it ends well.
std::string stuck(auto launch) {
  const auto [panicked, text] = testing::panics_with([&] {
    made_up_network net;
    server lab(net, "lab.example", 7000, {step::hears("!")});
    (void)net::run(net, [&](auto& on) { return launch(on, net); });
  });
  return panicked ? text : "";
}
constexpr std::string_view never = "the program waits for something that never comes";

// Whether a wait for a caller ended as stopped.
task<bool> accept_until(auto& net, io::cancel_token stop) {
  auto door = net.listen({{}, 80});
  const auto caller = co_await door.accept(stop);
  co_return !caller && caller.error() == io::error::canceled;
}

// Asks lab.example every minute.
task<void> watch(auto& net, io::cancel_token stop) {
  while (!stop.requested()) {
    (void)co_await ask(net, "lab.example", stop);
    (void)co_await net.loop().sleep_for(1_min, stop);
  }
}
task<void> watch_for_an_hour(auto& net) {
  (void)co_await io::within(net.loop(), 1_h, [&](auto stop) { return watch(net, stop); });
}

} // namespace

TEST_CASE("network-testing: a server plays its steps to each connection") {
  made_up_network net;
  server lab(net, "lab.example", 7000,
             {step::hears("\n"), step::says("21."), step::waits(2_s), step::says("5\n"),
              step::hangs_up()});
  CHECK_EQ(lab.connections(), 0u);
  CHECK_EQ(lab.heard(), "");
  const auto before = net.loop().now();
  CHECK_EQ(net::run(net, ask_lab), "21.5\n");
  CHECK(net.loop().now() - before > 2_s);
  CHECK(net.loop().now() - before < 3_s);
  CHECK_EQ(net::run(net, ask_lab), "21.5\n");
  CHECK_EQ(lab.connections(), 2u);
  CHECK_EQ(lab.heard(), "?\n");
  lab.plays({step::says("closed\n"), step::hangs_up()});
  CHECK_EQ(net::run(net, ask_lab), "closed\n");
  CHECK_EQ(lab.connections(), 3u);
  CHECK_EQ(lab.heard(1), "?\n");
  CHECK_EQ(lab.heard(7), "");
  lab.plays({step::says("a")}); // and after its last step it is silent
  CHECK_EQ(net::run(net, [](auto& on) { return ask_for(on, 5_s); }), "a (late)");
}

TEST_CASE("network-testing: a step that hears waits behind what an earlier one took") {
  made_up_network net;
  server lab(net, "lab.example", 7000,
             {step::hears("?"), step::says("a"), step::hears("?"), step::says("b")});
  CHECK_EQ(net::run(net, [](auto& on) { return ask_for(on, 5_s); }), "a (late)");
}

TEST_CASE("network-testing: a server that drips sends a byte at a time") {
  made_up_network net;
  server lab(net, "lab.example", 7000, {step::drips("21.5"), step::hangs_up()});
  const auto before = net.loop().now();
  CHECK(net::run(net, [](auto& on) { return reads(on); }) == std::vector<std::size_t>(4, 1));
  CHECK(net.loop().now() - before > 4_s);
  CHECK_EQ(net::run(net, [](auto& on) { return ask_for(on, 2500_ms); }), "21. (late)");
}

TEST_CASE("network-testing: a server resets a connection") {
  made_up_network net;
  server lab(net, "lab.example", 7000, {step::says("21."), step::resets()});
  expect_failure(net, ask_lab, errc::connection_reset);
}

TEST_CASE("network-testing: a server that does not read holds up who sends much") {
  made_up_network net;
  server lab(net, "lab.example", 7000, {step::waits(1_h)});
  const auto sends = [](auto& on) { return upload(on, 200'000, 5_s); };
  CHECK_EQ(net::run(net, sends), 65536u);
  CHECK_EQ(lab.heard(), "");
  lab.plays({});
  CHECK_EQ(net::run(net, sends), 200'000u);
  CHECK_EQ(lab.heard().size(), 200'000u);
}

TEST_CASE("network-testing: a server pulls the cable, and puts it in again") {
  made_up_network net;
  server lab(net, "lab.example", 7000,
             {step::says("21."), step::unplugs(), step::says("5"), step::waits(30_s),
              step::plugs_in(), step::hangs_up()});
  CHECK_EQ(net::run(net, ask_lab), "21.5");
  net.plug_in();
  const auto before = net.loop().now();
  CHECK_EQ(net::run(net, [](auto& on) { return ask_for(on, 10_s); }), " (late)");
  CHECK(net.loop().now() - before == 10_s);
}

TEST_CASE("network-testing: two servers have one machine, and not one port") {
  made_up_network net;
  server lab(net, "lab.example", 7000, {step::says("a"), step::hangs_up()});
  server other(net, "lab.example", 7001, {});
  bool taken = false;
  try {
    server again(net, "lab.example", 7000, {});
  } catch (const state_conflict& e) {
    taken = e.is(errc::address_in_use);
  }
  CHECK(taken);
  CHECK_EQ(net::run(net, ask_lab), "a");
  CHECK_EQ(other.connections(), 0u);
}

TEST_CASE("network-testing: a server ends in the middle of its steps, and takes no time") {
  made_up_network net;
  std::optional<server> lab;
  lab.emplace(net, "lab.example", 7000, std::initializer_list<step>{step::waits(1_h)});
  CHECK_EQ(net::run(net, [](auto& on) { return ask_for(on, 5_s); }), " (late)");
  const auto before = net.loop().now();
  lab.reset();
  CHECK(net.loop().now() == before);
  expect_failure(net, ask_lab, net::connect_error::nobody_answers);
  lab.emplace(net, "lab.example", 7000,
              std::initializer_list<step>{step::says("a"), step::hangs_up()});
  CHECK_EQ(net::run(net, ask_lab), "a");
}

TEST_CASE("network-testing: a program that waits for what never comes is told for what") {
  CHECK(stuck([](auto& on, auto&) { return ask(on, "lab.example"); })
            .contains("made_up_network: the program waits for something that never comes: "
                      "lab.example:7000 has a connection, heard 2 bytes, and waits for \"!\". "
                      "Give the call a time limit"));
}

TEST_CASE("network-testing: a stuck program with a second task, a timer and two connections") {
  const std::string text = stuck([](auto& on, auto&) -> task<void> {
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start([](auto& there) -> task<void> { (void)co_await ask(there, "lab.example"); }(on));
      scope.start([](auto& there) -> task<void> { (void)co_await ask(there, "lab.example"); }(on));
      scope.start(rest(on, 3_s));
    });
  });
  CHECK(text.contains(never));
  CHECK(text.contains(": lab.example:7000 has a connection, heard 2 bytes, and waits for \"!\"; "
                      "lab.example:7000 has a connection, heard 2 bytes, and waits for \"!\". "));
}

TEST_CASE("network-testing: a program that waits for a stop alone is stuck") {
  const std::string text = stuck([](auto& on, auto&) -> task<void> {
    io::cancel_source stop;
    auto door = on.listen({{}, 80});
    const auto caller = co_await door.accept(stop.token());
  });
  CHECK(text.contains(never));
  CHECK(text.contains("; nobody connects to [::]:80. "));
}

TEST_CASE("network-testing: a program behind a cable that is out is told of that") {
  const std::string text = stuck([](auto& on, auto& net) -> task<void> {
    auto names = on.resolver();
    auto stream = co_await net::connect(on, names, "lab.example", 7000);
    net.unplug();
    (void)co_await read_all(stream);
  });
  CHECK(text.contains("; the cable is out. "));
}

TEST_CASE("network-testing: a program that waits for a time is not stuck") {
  made_up_network net;
  server lab(net, "lab.example", 7000, {step::waits(50_h), step::says("late"), step::hangs_up()});
  // For its own timers, for a server's step, and for something that the test does.
  net::run(net, [](auto& on) -> task<void> {
    for (int day = 0; day < 3; ++day)
      co_await on.loop().sleep_for(24_h);
  });
  CHECK_EQ(net::run(net, ask_lab), "late");
  io::cancel_source stop;
  net.after(100_h, [&] { stop.request_cancel(); });
  CHECK(net::run(net, [&](auto& on) { return accept_until(on, stop.token()); }));
}

TEST_CASE("network-testing: a program that watches for ever is stopped after an hour") {
  made_up_network net;
  server lab(net, "lab.example", 7000, {step::hears("\n"), step::says("4.5"), step::hangs_up()});
  net::run(net, [](auto& on) { return watch_for_an_hour(on); });
  CHECK_EQ(lab.connections(), 60u);
}

TEST_CASE("network-testing: a program that goes round without waiting is told so") {
  const auto [panicked, text] = testing::panics_with([] {
    made_up_network net;
    net::run(net, [](auto& on) -> task<void> {
      while (true)
        co_await on.loop().yield();
    });
  });
  CHECK(panicked);
  CHECK(text.contains("the program goes round without waiting, so the time stands still"));
}
