// The desk's network card on a real TAP device: the contract of packet devices, the troubles of its
// device at the start and later, and who may go before whom. Runs in a network namespace with the
// TAP device desk0 (tools/netns/run_in_netns.py).
#include "desk_lab.hpp"

#include <algorithm>
#include <cerrno>
#include <memory>
#include <netinet/in.h>
#include <optional>
#include <sys/resource.h>
#include <vtr/desk/detail/trouble.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace desk_lab;

namespace {

bool begins(std::string_view line, std::string_view with) { return line.starts_with(with); }

// --- the contract ------------------------------------------------------------------------------

struct contract : desk_card {
  using device_type = desk::network_card;
  // Its device may fail, and the card waits for the next one: that has cases of its own.
  static constexpr bool no_fault_switch = true;
  far_end linux_side;

  device_type& device() { return card; }
  task<void> inject(std::span<const std::byte> frame) {
    linux_side.send(frame);
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    co_return linux_side.next(out, card.mac());
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const { return pool.available(); }
  bool run(task<void> work) {
    struct done_hook : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
    start_detached(std::move(work), &hook);
    return until([&] { return hook.done; }, time::seconds(10));
  }
};

// The code with which making a card fails; what it tells goes to `said`.
std::optional<desk::error> refusal(std::string_view name, listener& said) {
  uring::ring ring;
  VTR_ASSERT(ring.init().has_value());
  try {
    const desk::network_card card(ring, name, said.options());
  } catch (const failure& e) {
    for (int code = 1; code <= static_cast<int>(desk::error::no_ring); ++code)
      if (e.is(static_cast<desk::error>(code)))
        return static_cast<desk::error>(code);
  }
  return std::nullopt;
}

} // namespace

TEST_CASE("desk card: the contract of packet devices holds, case by case") {
  for (const char* name : io::testing::packet_case_names) {
    contract on;
    const io::testing::report seen = io::testing::run_packet_case(on, name);
    if (!seen.ok())
      std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", name, seen.expr,
                   seen.line);
    CHECK(seen.ok());
  }
}

// --- at the start -----------------------------------------------------------------------------

TEST_CASE("desk card: a name that Linux cannot have is refused") {
  listener said;
  CHECK(refusal("", said) == desk::error::bad_name);
  CHECK(refusal("sixteen-letters-", said) == desk::error::bad_name);
  CHECK(refusal(std::string_view("a\0b", 3), said) == desk::error::bad_name);
  CHECK(said.lines.empty());
}

TEST_CASE("desk card: a device that is not there is refused, and not made") {
  listener said;
  CHECK(refusal("fifteen-letters", said) == desk::error::no_device);
  CHECK_EQ(::if_nametoindex("fifteen-letters"), 0u);
  REQUIRE(said.lines.size() == 1);
  CHECK_EQ(said.lines[0], "there is no fifteen-letters. Make it: ip tuntap add dev "
                          "fifteen-letters mode tap; ip link set fifteen-letters up");
}

TEST_CASE("desk card: a device that is down is refused, with the command that turns it on") {
  shell("ip link set desk0 down");
  listener said;
  CHECK(refusal(device, said) == desk::error::down);
  shell("ip link set desk0 up");
  REQUIRE(said.lines.size() == 1);
  CHECK_EQ(said.lines[0], "desk0 is down. Turn it on: ip link set desk0 up");
}

TEST_CASE("desk card: a device that somebody has is refused, and named is who has it") {
  const other_program first;
  listener said;
  CHECK(refusal(device, said) == desk::error::taken);
  REQUIRE(said.lines.size() == 1);
  CHECK_EQ(said.lines[0],
           "this program has desk0 already: a second card needs a device of its own");

  const pid_t parent = ::getpid();
  CHECK(testing::holds_in_child([&] {
    listener heard;
    const bool refused = refusal(device, heard) == desk::error::taken;
    const std::string wanted = ". End it: kill " + std::to_string(parent);
    // The child has the first one's descriptor too, but the search meets the parent first.
    return refused && heard.lines.size() == 1 &&
           begins(heard.lines[0], "another program has desk0: desk_board_card") &&
           heard.lines[0].ends_with(wanted);
  }));
}

TEST_CASE("desk card: a network device that is no TAP device is refused") {
  listener said;
  CHECK(refusal("lo", said) == desk::error::not_a_tap);
  REQUIRE(said.lines.size() == 1);
  CHECK(begins(said.lines[0], "lo is no TAP device"));
}

TEST_CASE("desk card: each refusal of Linux has its meaning, and a sentence for root and others") {
  using desk::detail::describe;
  using desk::detail::trouble_of;
  using desk::detail::trouble_of_device;
  CHECK(trouble_of_device(EBUSY) == desk::error::taken);
  CHECK(trouble_of_device(EPERM) == desk::error::not_allowed);
  CHECK(trouble_of_device(EINVAL) == desk::error::not_a_tap);
  CHECK(trouble_of_device(E2BIG) == desk::error::not_a_tap);
  CHECK(trouble_of_device(ENOMEM) == desk::error::no_room);
  CHECK(trouble_of(EPERM) == desk::error::not_allowed);
  CHECK(trouble_of(EACCES) == desk::error::not_allowed);
  CHECK(trouble_of(EMFILE) == desk::error::no_room);
  CHECK(trouble_of(ENFILE) == desk::error::no_room);
  CHECK(trouble_of(ENOMEM) == desk::error::no_room);
  CHECK(trouble_of(ENOENT) == desk::error::no_tap);
  CHECK(trouble_of(ENODEV) == desk::error::no_tap);
  CHECK(trouble_of(ENOTTY) == desk::error::no_tap);
  const auto say = [](desk::error why, const desk::detail::holder& by = {}) {
    return std::string(std::string_view(describe(why, "tap0", {.process = 7}, by)));
  };
  CHECK_EQ(say(desk::error::no_device),
           "there is no tap0. Make it: sudo ip tuntap add dev tap0 mode tap user $USER; "
           "sudo ip link set tap0 up");
  CHECK_EQ(say(desk::error::down), "tap0 is down. Turn it on: sudo ip link set tap0 up");
  CHECK_EQ(say(desk::error::taken),
           "another program has tap0. See which: sudo fuser -v /dev/net/tun");
  CHECK_EQ(say(desk::error::taken, {.process = 12, .program = {'d', 'o', 'o', 'r'}}),
           "another program has tap0: door. End it: kill 12");
  CHECK_EQ(
      say(desk::error::taken, {.process = 12, .program = {'d', 'o', 'o', 'r'}, .stopped = true}),
      "another program has tap0: door, which is stopped. End it: kill 12; kill -CONT 12");
  CHECK_EQ(say(desk::error::not_allowed),
           "tap0 is another user's. Take one of your own, desk0: sudo ip tuntap add dev desk0 "
           "mode tap user $USER; sudo ip link set desk0 up");
  CHECK_EQ(say(desk::error::no_tap), "this Linux has no TAP devices. Load them: sudo modprobe tun");
}

TEST_CASE("desk card: a process without a descriptor left is told so") {
  CHECK(testing::holds_in_child([] {
    uring::ring ring;
    if (!ring.init())
      return false;
    listener said;
    // Room for the socket that asks, and none for the device; then not even for that one.
    const int next = ::dup(0);
    ::close(next);
    for (const int room : {1, 0}) {
      const ::rlimit most{static_cast<rlim_t>(next + room), static_cast<rlim_t>(next + room)};
      ::setrlimit(RLIMIT_NOFILE, &most);
      try {
        const desk::network_card card(ring, device, said.options());
        return false;
      } catch (const io_failure& e) {
        if (!e.is(desk::error::no_room))
          return false;
      }
    }
    return said.lines.size() == 1 && begins(said.lines[0], "desk0 cannot be opened");
  }));
}

TEST_CASE("desk card: its address comes from the device's name, or from the program") {
  desk_card one;
  const io::mac_address by_name = one.card.mac();
  CHECK(!by_name.is_multicast());
  CHECK_EQ(by_name.bytes[0], 0x02);
  shell("ip tuntap add dev desk1 mode tap; ip link set desk1 up");
  {
    const desk::network_card other(one.ring, "desk1");
    CHECK(other.mac() != by_name);
    CHECK(other.link_up());
  }
  turn(one.ring, time::milliseconds(10));
  {
    const desk::network_card given(one.ring, "desk1", {.mac = {{0x02, 1, 2, 3, 4, 5}}});
    CHECK(given.mac() == (io::mac_address{{0x02, 1, 2, 3, 4, 5}}));
  }
  shell("ip link del desk1");
}

// --- the cable ----------------------------------------------------------------------------------

TEST_CASE("desk card: its cable is in after the start, and each change of it is told once") {
  desk_card on;
  const far_end linux_side;
  CHECK(on.card.link_up());
  CHECK(on.card.link_changed() == true);
  CHECK(!on.card.link_changed());
  shell("ip link set desk0 carrier off");
  CHECK(on.card.link_changed() == false);
  CHECK(!on.card.link_changed());
  CHECK(on.send(1).has_value()); // it is lost, and not sent later
  CHECK_EQ(on.card.stats().lost, 1u);
  shell("ip link set desk0 carrier on");
  CHECK(on.until([&] { return on.card.link_changed() == true; }));
  CHECK(on.send(2).has_value());
  std::array<std::byte, 2048> got{};
  CHECK_EQ(linux_side.next(got, on.card.mac()), 74u);
  CHECK(got[14] == std::byte{2});
  CHECK_EQ(on.card.stats().sent, 1u);
  CHECK(on.said.lines.empty()); // a cable is nobody's fault
  CHECK(!on.card.trouble());
}

TEST_CASE("desk card: a device that was down for a moment sends and receives again") {
  desk_card on;
  one_receive waits(on.card);
  CHECK(on.card.link_changed() == true);
  shell("ip link set desk0 down");
  CHECK(on.send(1).has_value());
  CHECK_EQ(on.card.stats().lost, 1u);
  CHECK(on.card.link_changed() == false);
  CHECK(on.card.trouble() == desk::error::down);
  turn(on.ring, time::milliseconds(20));
  CHECK(!waits.over);
  shell("ip link set desk0 up");
  CHECK(on.until([&] { return on.card.link_changed() == true; }));
  CHECK(!on.card.trouble());
  const far_end linux_side; // a packet socket hears nothing of a device that was down since
  CHECK(on.send(2).has_value());
  std::array<std::byte, 2048> got{};
  CHECK_EQ(linux_side.next(got, on.card.mac()), 74u);
  linux_side.send(3);
  CHECK(on.until([&] { return waits.over; }));
  CHECK_EQ(waits.mark, 3);
  CHECK_EQ(on.card.stats().opened, 1u);
  REQUIRE(on.said.lines.size() == 2);
  CHECK_EQ(on.said.lines[0], "desk0 is down. Turn it on: ip link set desk0 up");
  CHECK_EQ(on.said.lines[1], "desk0 is back");
}

TEST_CASE("desk card: a receive goes on with the next device when its own is deleted") {
  desk_card on;
  one_receive waits(on.card);
  CHECK(on.card.link_changed() == true);
  delete_device();
  turn(on.ring, time::milliseconds(20));
  CHECK(!waits.over);
  CHECK(on.card.link_changed() == false);
  CHECK(on.card.trouble() == desk::error::no_device);
  CHECK(on.send(1).has_value());
  CHECK_EQ(on.card.stats().lost, 1u);
  make_device(); // Linux tells of it: nobody looks from here on
  CHECK(on.until([&] { return on.card.stats().opened == 2; }));
  const far_end linux_side;
  turn(on.ring, time::milliseconds(20));
  linux_side.send(5);
  // Linux sends to a new device within a second or so.
  CHECK(on.until([&] {
    if (!waits.over)
      linux_side.send(5);
    return waits.over;
  }));
  CHECK_EQ(waits.mark, 5);
  CHECK(on.send(2).has_value());
  CHECK_EQ(on.card.stats().sent, 1u);
  REQUIRE(on.said.lines.size() >= 2);
  CHECK(begins(on.said.lines.front(), "there is no desk0"));
  CHECK_EQ(on.said.lines.back(), "desk0 is back");
}

TEST_CASE("desk card: a device that was deleted and made again between two looks was a cable out") {
  desk_card on;
  const one_receive waits(on.card);
  CHECK(on.card.link_changed() == true);
  delete_device();
  turn(on.ring, time::milliseconds(20));
  make_device();
  CHECK(on.until([&] { return on.card.stats().opened == 2; }));
  CHECK(on.card.link_changed() == false);
  CHECK(on.until([&] { return on.card.link_changed() == true; }));
  CHECK(!on.card.link_changed());
}

TEST_CASE("desk card: without a receive, the next one finds that the device is another") {
  desk_card on;
  delete_device();
  make_device();
  one_receive waits(on.card);
  CHECK(on.until([&] { return on.card.stats().opened == 2; }));
  CHECK(!waits.over);
}

TEST_CASE("desk card: a program that only looks or sends gets the next device, too") {
  for (const bool by_sending : {false, true}) {
    desk_card on;
    CHECK(on.card.link_changed() == true);
    if (by_sending) { // a receive that was abandoned has left its read in the ring
      const one_receive abandoned(on.card);
    }
    const auto look = [&] {
      if (by_sending)
        (void)on.send(1);
      else
        (void)on.card.link_changed();
    };
    delete_device();
    look();
    CHECK(on.card.trouble() == desk::error::no_device);
    make_device();
    CHECK(on.until([&] {
      look();
      return on.card.link_up();
    }));
    CHECK_EQ(on.card.stats().opened, 2u);
    CHECK(!on.card.trouble());
    CHECK_EQ(on.said.lines.back(), "desk0 is back");
    one_receive waits(on.card);
    const far_end linux_side;
    linux_side.send(6);
    CHECK(on.until([&] { return waits.over; }));
    CHECK_EQ(waits.mark, 6);
  }
}

TEST_CASE(
    "desk card: the next device may have a smaller MTU, and takes frames of the first one's") {
  desk_card on;
  delete_device();
  make_device();
  shell("ip link set desk0 mtu 1400");
  CHECK(on.until([&] {
    (void)on.card.link_changed();
    return on.card.link_up();
  }));
  CHECK_EQ(on.card.capabilities().mtu, 1500);
  const far_end linux_side;
  CHECK(on.send(3, 1500).has_value());
  std::array<std::byte, 2048> got{};
  CHECK_EQ(linux_side.next(got, on.card.mac()), 1514u);
  shell("ip link set desk0 mtu 1500");
}

TEST_CASE("desk card: when its device got another name, it goes on with the next of the old one") {
  desk_card on;
  const one_receive waits(on.card);
  CHECK(on.card.link_changed() == true);
  shell("ip link set desk0 down; ip link set desk0 name desk9");
  CHECK(on.card.link_changed() == false);
  make_device();
  CHECK(on.until([&] {
    (void)on.card.link_changed(); // Linux tells nobody whose device is there and well
    return on.card.stats().opened == 2;
  }));
  CHECK(on.until([&] { return on.card.link_up() || on.card.link_changed() == true; }));
  shell("ip link del desk9");
}

TEST_CASE("desk card: a device that was called something else for a moment stays open") {
  desk_card on;
  CHECK(on.card.link_changed() == true);
  one_receive waits(on.card);
  shell("ip link set desk0 down; ip link set desk0 name desk9; ip tuntap add dev desk0 mode tap; "
        "ip link set desk0 up");
  (void)on.card.link_changed(); // sees the other one
  shell("ip link del desk0; ip link set desk9 name desk0; ip link set desk0 up");
  (void)on.card.link_changed(); // before the ring's next turn
  CHECK(on.until([&] { return on.card.link_changed() == true || on.card.link_up(); }));
  waits.stop.request_cancel();
  CHECK(on.until([&] { return waits.over; }));
  (void)on.card.link_changed(); // which would open one, had the card let go of its own
  CHECK_EQ(on.card.stats().opened, 1u);
}

// --- somebody else takes the device
// ---------------------------------------------------------------

TEST_CASE("desk card: somebody who takes the new device first is told of once, and waited for") {
  desk_card on;
  const one_receive waits(on.card);
  delete_device();
  turn(on.ring, time::milliseconds(20));
  shell("ip tuntap add dev desk0 mode tap");
  {
    const other_program first;
    shell("ip link set desk0 up");
    turn(on.ring, time::milliseconds(50));
    for (int looks = 0; looks < 20; ++looks) { // which tries again each time
      CHECK(!on.card.link_changed().value_or(false));
      turn(on.ring, time::milliseconds(5));
    }
    CHECK(on.card.trouble() == desk::error::taken);
    CHECK_EQ(std::ranges::count_if(
                 on.said.lines,
                 [](const std::string& line) { return line.contains("has desk0 already"); }),
             1);
  } // its cable comes out then, which Linux tells
  CHECK(on.until([&] { return on.card.stats().opened == 2; }));
  CHECK(!on.card.trouble());
  shell("echo 1 > /proc/sys/net/ipv6/conf/desk0/disable_ipv6");
}

TEST_CASE("desk card: who lets go of a device whose cable is out is heard, too") {
  desk_card on;
  const one_receive waits(on.card);
  delete_device();
  turn(on.ring, time::milliseconds(20));
  shell("ip tuntap add dev desk0 mode tap");
  {
    const other_program first;
    shell("ip link set desk0 up; ip link set desk0 carrier off");
    turn(on.ring, time::milliseconds(1200)); // Linux tells of the cable for a second
    CHECK(on.card.trouble() == desk::error::taken);
    CHECK_EQ(on.card.stats().opened, 1u);
  } // nobody looks from here on
  CHECK(on.until([&] { return on.card.stats().opened == 2; }));
  shell("echo 1 > /proc/sys/net/ipv6/conf/desk0/disable_ipv6");
}

TEST_CASE("desk card: a trouble that ends without a word from Linux ends at the next look") {
  desk_card on;
  const one_receive waits(on.card);
  delete_device();
  turn(on.ring, time::milliseconds(20));
  ::rlimit before{};
  REQUIRE(::getrlimit(RLIMIT_NOFILE, &before) == 0);
  make_device();
  const int next = ::dup(0);
  ::close(next);
  const ::rlimit none_left{static_cast<rlim_t>(next), before.rlim_max};
  REQUIRE(::setrlimit(RLIMIT_NOFILE, &none_left) == 0);
  turn(on.ring, time::milliseconds(1200)); // all news of the device is over then
  CHECK(on.card.trouble() == desk::error::no_room);
  REQUIRE(::setrlimit(RLIMIT_NOFILE, &before) == 0);
  turn(on.ring, time::milliseconds(50));
  CHECK_EQ(on.card.stats().opened, 1u);
  (void)on.card.link_changed();
  CHECK(on.until([&] { return on.card.stats().opened == 2; }));
}

TEST_CASE("desk card: when Linux had to drop news, the card looks for itself") {
  desk_card on;
  one_receive waits(on.card);
  delete_device();
  turn(on.ring, time::milliseconds(20));
  // More changes than the socket has room for, and the last ones are the device's.
  shell("ip link add noise type dummy; i=0; while [ $i -lt 400 ]; do "
        "echo $((1400 + i)); i=$((i+1)); done | sed 's/^/link set noise mtu /' | ip -batch -; "
        "ip link del noise");
  make_device();
  CHECK(on.until([&] { return on.card.stats().opened == 2; }));
  CHECK(!waits.over);
}

// --- frames --------------------------------------------------------------------------------------

TEST_CASE("desk card: frames have their checksums, whatever the device's last program could do") {
  {
    const other_program virtual_machine; // which computes them itself when it has to
    REQUIRE(::ioctl(virtual_machine.tun(), TUNSETOFFLOAD, TUN_F_CSUM | TUN_F_TSO4) == 0);
  }
  shell("ip address add 10.9.8.1/24 dev desk0; "
        "ip neigh replace 10.9.8.2 lladdr 02:00:00:00:00:07 dev desk0");
  desk_card on;
  std::vector<std::byte> datagram;
  const task<void> work = [](desk::network_card& card, buffer_pool& pool,
                             std::vector<std::byte>& out) -> task<void> {
    for (;;) {
      const auto got = co_await card.receive(pool.try_acquire());
      const std::span<const std::byte> frame = got.buffer.bytes();
      constexpr std::size_t udp_at = 14 + 20;
      if (frame.size() > udp_at && frame[12] == std::byte{8} && frame[13] == std::byte{0} &&
          frame[23] == std::byte{17}) {
        out.assign(frame.begin() + 14, frame.end());
        co_return;
      }
    }
  }(on.card, on.pool, datagram);
  work.handle().resume();
  const int out = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  ::sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(9);
  to.sin_addr.s_addr = htonl(0x0a090802);
  REQUIRE(::sendto(out, "warm", 4, 0, reinterpret_cast<::sockaddr*>(&to), sizeof to) == 4);
  ::close(out);
  REQUIRE(on.until([&] { return !datagram.empty(); }));
  REQUIRE(datagram.size() == 20 + 8 + 4);
  // The sum over the addresses, the protocol, the length and the datagram is all ones.
  std::uint32_t sum = 17 + 12;
  for (std::size_t i = 12; i < datagram.size(); i += 2)
    sum += (std::to_integer<std::uint32_t>(datagram[i]) << 8) |
           std::to_integer<std::uint32_t>(datagram[i + 1]);
  while (sum > 0xffff)
    sum = (sum & 0xffff) + (sum >> 16);
  CHECK_EQ(sum, 0xffffu);
  shell("ip address flush dev desk0");
}

TEST_CASE("desk card: a frame that has no room is told and dropped, and the next one comes") {
  desk_card on;
  shell("ip link set desk0 mtu 9000");
  const far_end linux_side;
  one_receive first(on.card);
  linux_side.send(1, 4000);
  CHECK(on.until([&] { return first.over; }));
  CHECK(first.status == std::unexpected(io::error::message_too_long));
  one_receive second(on.card);
  linux_side.send(2);
  CHECK(on.until([&] { return second.over; }));
  CHECK_EQ(second.mark, 2);
  CHECK_EQ(on.card.capabilities().mtu, 1500);
  shell("ip link set desk0 mtu 1500");
}

TEST_CASE("desk card: a frame without a whole header is refused") {
  desk_card on;
  lease out = on.pool.try_acquire();
  out.append(13);
  const io::testing::caught refused{io::testing::thrown::invalid_argument,
                                    io::error::invalid_argument};
  CHECK(io::testing::caught_from([&] { (void)on.card.try_transmit(std::move(out)); }) == refused);
  CHECK_EQ(on.pool.available(), on.pool.count());
}

TEST_CASE("desk card: a frame that came for an abandoned receive is the next one's") {
  desk_card on;
  const far_end linux_side;
  {
    const one_receive abandoned(on.card);
  }
  linux_side.send(7);
  turn(on.ring, time::milliseconds(30));
  one_receive next(on.card);
  CHECK(next.over);
  CHECK_EQ(next.mark, 7);
}

TEST_CASE("desk card: a ring without room makes a receive say so, and a later one works") {
  struct pages {
    bool refuse = true;
    static void* take(void* self, std::size_t bytes) noexcept {
      return static_cast<pages*>(self)->refuse ? nullptr : std::calloc(1, bytes);
    }
    static void give(void*, void* memory, std::size_t) noexcept { std::free(memory); }
  } source;
  uring::ring ring({&source, &pages::take, &pages::give});
  REQUIRE(ring.init().has_value());
  desk::network_card card(ring, device);
  one_receive first(card);
  CHECK(first.over);
  CHECK(first.status == std::unexpected(io::error::no_buffer_space));
  source.refuse = false;
  one_receive second(card);
  CHECK(!second.over);
  const far_end linux_side;
  linux_side.send(4);
  CHECK(turn_until(ring, [&] { return second.over; }));
  CHECK_EQ(second.mark, 4);
}

// --- the ends
// -------------------------------------------------------------------------------------

TEST_CASE("desk card: a receive ends when it is stopped, with a device, without, and abandoned") {
  desk_card on;
  for (const char* change : {"true", "ip link set desk0 down", "ip link del desk0"}) {
    shell(change);
    turn(on.ring, time::milliseconds(10));
    one_receive waits(on.card);
    turn(on.ring, time::milliseconds(10));
    CHECK(!waits.over);
    waits.stop.request_cancel();
    CHECK(!waits.over); // not within the request
    CHECK(on.until([&] { return waits.over; }, time::milliseconds(500)));
    CHECK(waits.status == std::unexpected(io::error::canceled));
    CHECK_EQ(waits.pool.available(), waits.pool.count());
    { // stopped, and gone before the ring's next turn
      one_receive gone(on.card);
      gone.stop.request_cancel();
    }
    one_receive after(on.card);
    turn(on.ring, time::milliseconds(20));
    CHECK(!after.over);
    CHECK_EQ(on.card.stats().opened, 1u); // its device was not let go for that
  }
  make_device();
}

TEST_CASE("desk card: its end resumes nobody and waits for nothing, whatever its device does") {
  for (const char* change : {"true", "ip link set desk0 down", "ip link del desk0"}) {
    uring::ring ring;
    REQUIRE(ring.init().has_value());
    listener said;
    auto card = std::make_unique<desk::network_card>(ring, device, said.options());
    one_receive waits(*card);
    // Somebody else's receive on the same ring, whose datagram is there.
    int pair[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, pair) == 0);
    std::array<std::byte, 16> room;
    bool other_resumed = false;
    const task<void> other = [](uring::ring& on, int from, std::span<std::byte> into,
                                bool& resumed) -> task<void> {
      (void)co_await io::slot_awaiter<uring::read_ops>(on, lease::borrow(into), from,
                                                       io::cancel_token{});
      resumed = true;
    }(ring, pair[0], room, other_resumed);
    other.handle().resume();
    turn(ring, time::milliseconds(5));
    shell(change);
    turn(ring, time::milliseconds(5));
    REQUIRE(::write(pair[1], "x", 1) == 1);
    CHECK(!other_resumed);

    const time::instant before = now();
    card.reset();
    CHECK(now() - before < time::milliseconds(50));
    CHECK(!other_resumed);
    CHECK(!waits.over);
    CHECK(turn_until(ring, [&] { return other_resumed; }));
    CHECK(!waits.over);
    waits.stop.request_cancel(); // of a card that is gone
    turn(ring, time::milliseconds(5));
    CHECK(!waits.over);
    ::close(pair[0]);
    ::close(pair[1]);
    if (std::string_view(change) == "ip link del desk0")
      make_device();
    shell("ip link set desk0 up");
  }
}

TEST_CASE("desk card: the coroutine that a frame resumes may destroy the card") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  auto card = std::make_unique<desk::network_card>(ring, device);
  fixed_buffer_pool<2048, 2> pool;
  bool over = false;
  const task<void> work = [](std::unique_ptr<desk::network_card>& its, buffer_pool& buffers,
                             bool& done) -> task<void> {
    (void)co_await its->receive(buffers.try_acquire());
    its.reset();
    done = true;
  }(card, pool, over);
  work.handle().resume();
  const far_end linux_side;
  linux_side.send(1);
  CHECK(turn_until(ring, [&] { return over; }));
  CHECK(card == nullptr);
  turn(ring, time::milliseconds(5));
  const desk::network_card next(ring, device); // the device is free
  CHECK(next.link_up());
}

TEST_CASE("desk card: its ring may end in the turn after it, with what the card had there") {
  for (int turns = 0; turns < 2; ++turns) {
    uring::ring ring;
    REQUIRE(ring.init().has_value());
    {
      desk::network_card card(ring, device);
      const one_receive waits(card);
      if (turns == 1)
        turn(ring, time::milliseconds(5));
    }
  }
  const desk_card next; // nobody has the device any more
  CHECK(next.card.link_up());
}

TEST_CASE("desk card: a second receive beside a first one is a panic that says so") {
  desk_card on;
  const auto [panicked, text] = testing::panics_with([&] {
    const one_receive first(on.card);
    const one_receive second(on.card);
  });
  CHECK(panicked);
  CHECK(text.contains("a receive while another one waits"));
}
