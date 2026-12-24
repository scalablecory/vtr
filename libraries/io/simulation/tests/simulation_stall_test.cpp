// A simulated world in which nothing can happen any more: the executor's loop over it panics
// and says what waits, on which device and since when. And world::run and sim_network::run
// without memory to start their task.
#include <cstring>
#include <string>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/exchange_stream.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::instant;
using time::milliseconds;

namespace {

const io::ipv4_endpoint shop(io::ipv4_address::from_octets(10, 0, 0, 7), 53);

struct env {
  sim::world world{7};
  sim::io_backend devices{world};
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<256, 8> pool;
};

bool holds(const std::string& text, const char* part) {
  if (text.find(part) != std::string::npos)
    return true;
  std::fprintf(stderr, "no \"%s\" in:\n%s\n", part, text.c_str());
  return false;
}

task<void> receive(sim::datagram_socket& socket, lease buffer, io::cancel_token stop = {}) {
  (void)co_await socket.receive_from(std::move(buffer), stop);
}
task<void> answer_twice(env& e, sim::datagram_socket& socket) {
  (void)co_await socket.receive_from(e.pool.try_acquire()); // the one datagram that comes
  (void)co_await socket.receive_from(e.pool.try_acquire());
}
// One datagram at 2 ms, and nothing after it.
task<void> visit(env& e) {
  sim::datagram_network net(e.devices, {.latency = milliseconds(1)});
  auto serving = sim::datagram_socket::bind(net, shop);
  auto customer = sim::datagram_socket::bind(net, {io::ipv4_address::from_octets(10, 0, 0, 1), 0});
  e.ex.spawn(answer_twice(e, serving));
  co_await e.ex.sleep_for(milliseconds(1));
  lease order = e.pool.try_acquire();
  std::memcpy(order.append(1).data(), "?", 1);
  (void)co_await customer.send_to(std::move(order), shop);
  co_await receive(customer, e.pool.try_acquire());
}

task<void> read_one(sim::stream& s, lease buffer) { (void)co_await s.read(std::move(buffer)); }
task<void> read_exchange(sim::exchange_stream& s) { (void)co_await s.read(); }
task<void> write_exchange(sim::exchange_stream& s, std::span<const std::byte> bytes) {
  (void)co_await s.write(bytes);
}
task<void> receive_frame(sim::packet_port& port, lease buffer) {
  (void)co_await port.receive(std::move(buffer));
}
// Starts `t`, which ends in a failure when its device is closed.
void start(task<void> t) {
  static detached_hook ignores{nullptr, [](detached_hook*, std::exception_ptr) noexcept {}};
  start_detached(std::move(t), &ignores);
}

// Nobody resumes it but the test.
struct parked {
  exec::schedule_node& node;
  static bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { node.handle = h; }
  static void await_resume() noexcept {}
};
task<void> park(exec::schedule_node& node) { co_await parked{node}; }

// Wakes a parked task at its 1000th poll, as a device does that the loop cannot foresee.
struct late_device {
  exec::executor& ex;
  exec::schedule_node& node;
  int polls = 0;
  bool poll() noexcept {
    if (++polls != 1000)
      return false;
    ex.post(node);
    return true;
  }
};
struct stack_with_no_plans {
  static bool poll() noexcept { return false; }
  static instant next_deadline() noexcept { return instant::max(); }
};

template <class F>
bool out_of_memory(F call) {
  const refused_frames::emptied_pool none;
  try {
    call();
  } catch (const out_of_space& refused) {
    return refused.code() == errc::no_space;
  }
  return false;
}

} // namespace

TEST_CASE("sim: a loop panics once nothing can happen, and says what waits and since when") {
  const auto [died, text] = testing::panics_with([] {
    testing::limit_child(5);
    env e;
    exec::run(e.ex, visit(e), e.world);
  });
  CHECK(died);
  CHECK(holds(text, "nothing can happen any more in the simulated world of seed 7:"));
  CHECK(holds(text, "no timer is armed at 0.002000 s"));
  CHECK(holds(text, "Spawned tasks still alive: 1."));
  CHECK(holds(text, "receive_from on the socket at 10.0.0.7:53, since 0.002000 s"));
  CHECK(holds(text, "receive_from on the socket at 10.0.0.1:49152, since 0.001000 s"));
  CHECK(holds(text, "The last trace record: udp.send at 0.001000 s."));
}

TEST_CASE("sim: a loop whose tasks wait for no device says so, beside a stack that has no "
          "deadline either") {
  const auto [died, text] = testing::panics_with([] {
    testing::limit_child(5);
    env e;
    exec::schedule_node node;
    stack_with_no_plans stack;
    exec::run(e.ex, park(node), e.world, stack);
  });
  CHECK(died);
  CHECK(holds(text, "Spawned tasks still alive: 0."));
  CHECK(holds(text, "No task waits for a simulated device."));
  CHECK(text.find("trace record") == std::string::npos);
}

TEST_CASE("sim: a loop beside a polled source that tells no deadline goes on") {
  env e;
  exec::schedule_node node;
  late_device device{e.ex, node};
  exec::run(e.ex, park(node), e.world, device);
  CHECK(device.polls >= 1000);
}

TEST_CASE("sim: who_waits lists the operations that wait on each kind of device, until they end") {
  env all;
  sim::world& world = all.world;
  fixed_buffer_pool<256, 8> other;
  CHECK_EQ(world.who_waits(), std::string());
  {
    sim::datagram_network net(all.devices);
    auto socket = sim::datagram_socket::bind(net, shop);
    auto [a, b] = sim::make_stream_pair(all.devices);
    sim::ethernet_segment segment(all.devices);
    sim::packet_port port(segment, io::mac_address{{2, 0, 0, 0, 0, 0x1f}});
    auto [near, far] =
        sim::make_exchange_pair(all.devices, all.pool, other, {.receive_buffers = 1});
    io::cancel_source stop;
    std::byte bytes[1024]{};

    start(receive(socket, all.pool.try_acquire(), stop.token()));
    world.wait(instant{milliseconds(3).ns});
    start(read_one(b, all.pool.try_acquire()));
    start(receive_frame(port, all.pool.try_acquire()));
    start(read_exchange(near));
    start(write_exchange(near, bytes));
    CHECK(!world.who_waits().contains("write on")); // on its way
    while (world.pending_events() != 0)
      world.wait(instant::max());
    CHECK_EQ(world.who_waits(),
             std::string("  receive_from on the socket at 10.0.0.7:53, since 0.000000 s\n"
                         "  read on stream 2, since 0.003000 s\n"
                         "  receive on the port 02:00:00:00:00:1f, since 0.003000 s\n"
                         "  read on exchange stream 3, since 0.003000 s\n"
                         "  write on exchange stream 3, which the peer does not read, since "
                         "0.003050 s\n"));
    stop.request_cancel();
    CHECK(!world.who_waits().contains("receive_from"));
    port.fail();
  }
  while (world.pending_events() != 0)
    world.wait(instant::max());
  CHECK_EQ(world.who_waits(), std::string());
}

TEST_CASE("sim: who_waits lists each backend of a world while it lives") {
  sim::world world;
  sim::io_backend first(world);
  fixed_buffer_pool<256, 8> pool;
  auto [a, b] = sim::make_stream_pair(first);
  start(read_one(a, pool.try_acquire()));
  {
    sim::io_backend second(world);
    auto [c, d] = sim::make_stream_pair(second);
    start(read_one(d, pool.try_acquire()));
    CHECK_EQ(world.who_waits(), std::string("  read on stream 2, since 0.000000 s\n"
                                            "  read on stream 1, since 0.000000 s\n"));
    c.close();
    d.close(); // and their events run before the backend goes
    while (world.pending_events() != 0)
      world.wait(instant::max());
  }
  CHECK_EQ(world.who_waits(), std::string("  read on stream 1, since 0.000000 s\n"));
  a.close();
  while (world.pending_events() != 0)
    world.wait(instant::max());
}

TEST_CASE("sim: world::run and sim_network::run throw out_of_space without memory for a starter") {
  sim::world world;
  net::testing::sim_network net;
  exec::schedule_node node;
  auto first = park(node);
  auto second = park(node);
  bool (sim::world::* volatile run)(task<void>, time::duration) = &sim::world::run;
  CHECK(out_of_memory([&] { (world.*run)(std::move(first), time::seconds(1)); }));
  CHECK(out_of_memory([&] { net.run(std::move(second)); }));
  CHECK(!node.handle); // neither began
}
