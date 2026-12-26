// net::machine on the office's cable: the contract of net::network, addresses that come late or
// never, a cable that is pulled out, and the end.
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <vtr/core/endian.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/network_contract.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::manner;

namespace {

struct office_machine {
  net::testing::office office;
  net::testing::office_board board{office};
  net::machine<net::testing::pluggable_card> net;
  explicit office_machine(const net::machine_config& config = {}, std::uint64_t seed = 1)
      : office(seed), net(board, config) {}
};

// The contract's fixture: the machine has its address before each case.
struct contract : office_machine {
  auto& network() noexcept { return net; }
  io::ipv6_address own_address() noexcept { return *net.own_address(); }
  std::uint16_t closed_port() noexcept { return 7; }
  bool run(task<void> work) {
    net::run(net, [&](auto& on) { return after_address(on, std::move(work)); });
    return true;
  }
  static task<void> after_address(auto& on, task<void> work) {
    while (!on.own_address() || on.tcp_ip().ipv6_link_local().is_any())
      (void)co_await on.loop().sleep_for(100_ms);
    co_await std::move(work);
  }
};

} // namespace

TEST_CASE("machine: keeps the contract of a network") {
  for (const char* name : net::testing::network_case_names) {
    contract fixture;
    const auto report = net::testing::run_network_case(fixture, name);
    if (!report.ok())
      std::printf("%s: line %d: %s\n", name, report.line, report.expr);
    CHECK(report.ok());
  }
}

namespace {

constexpr std::uint16_t lab_port = 7001;
const io::ipv6_endpoint lab(io::ipv4_endpoint(net::testing::addr(77), lab_port));

// A lease of the first `size` bytes of `room`, as they are.
lease got_again(std::span<std::byte> room, std::size_t size) {
  lease made = lease::borrow(room);
  made.commit(size);
  return made;
}

// Answers each byte with the same one, until the guest goes, or is gone without a word.
task<void> echo_to(net::tcp6_stream guest, io::cancel_token stop) {
  std::array<std::byte, 64> room;
  try {
    while (true) {
      const auto got = co_await guest.read(lease::borrow(room), stop);
      if (!got.status || *got.status == 0)
        co_return;
      const auto sent =
          co_await guest.write(got_again(room, *got.status), stop, io::write_option::flush);
      if (!sent.status)
        co_return;
    }
  } catch (const failure&) {
  }
}
// Takes connections, as many at once as come.
task<void> echo(net::stack& at, exec::executor& loop, io::cancel_token stop) {
  auto door = at.tcp6_listen(lab_port);
  while (true) {
    auto guest = co_await door.accept(stop);
    if (!guest)
      co_return;
    loop.spawn(echo_to(std::move(*guest), stop));
  }
}

// An office with that server in it, called lab.example.
struct office_with_lab : office_machine {
  io::cancel_source close;
  net::stack* lab_machine = nullptr;
  explicit office_with_lab(const net::machine_config& config = {}, std::uint64_t seed = 1)
      : office_machine(config, seed) {
    office.name_server.hosts[1] = {.name = "lab.example", .address = net::testing::addr(77)};
    lab_machine = &office.add_machine(77);
    office.loop.spawn(echo(*lab_machine, office.loop, close.token()));
  }
  ~office_with_lab() { office.finish(close); }
};

using machine_type = net::machine<net::testing::pluggable_card>;

// One byte there and back.
task<bool> asks(net::machine_stream& lab_at, char what) {
  std::array<std::byte, 1> room{std::byte(what)};
  const auto sent = co_await lab_at.write(got_again(room, 1), {}, io::write_option::flush);
  if (!sent.status)
    co_return false;
  room[0] = {};
  const auto got = co_await lab_at.read(lease::borrow(room));
  co_return got.status && *got.status == 1 && room[0] == std::byte(what);
}

// How a connect to `name` ends, and when.
struct ending {
  std::optional<net::connect_error> error;
  double seconds = 0;
};
task<ending> try_name(machine_type& net, const char* name, std::uint16_t port = lab_port) {
  const time::instant before = net.loop().now();
  ending made;
  try {
    auto names = net.resolver();
    auto stream = co_await net::connect(net, names, name, port);
    CHECK(stream.valid());
  } catch (const failure& failed) {
    using enum net::connect_error;
    for (const net::connect_error each :
         {no_memory, no_such_name, local_name, names_silent, names_failed, nobody_answers, no_cable,
          no_address, no_name_server})
      if (failed.is(each))
        made.error = each;
    CHECK(made.error.has_value());
  }
  made.seconds = static_cast<double>((net.loop().now() - before).ns) / 1e9;
  co_return made;
}

} // namespace

TEST_CASE("machine: a connect before the first address waits for it") {
  office_with_lab in;
  const ending by_name = net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); });
  CHECK(!by_name.error);
  CHECK(by_name.seconds < 5);
  CHECK(by_name.seconds > 0.1); // it had to be asked for
  CHECK_EQ(in.office.dhcp.releases, 1u);
  CHECK(!in.net.own_address()); // it is given back
}

TEST_CASE("machine: a connect that cannot be says what is missing") {
  {
    office_with_lab in;
    in.net.card().unplug();
    const ending no = net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); });
    CHECK(no.error == net::connect_error::no_cable);
    CHECK(no.seconds > 9 && no.seconds < 11);
  }
  {
    office_with_lab in;
    in.office.dhcp.now = manner::silent;
    const ending no = net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); });
    CHECK(no.error == net::connect_error::no_address);
    CHECK(no.seconds > 29 && no.seconds < 31);
  }
  {
    office_with_lab in;
    in.office.dhcp.tells_name_server = false;
    const ending no = net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); });
    CHECK(no.error == net::connect_error::no_name_server);
    CHECK(no.seconds < 20); // ten after its address
  }
  {
    office_with_lab in;
    const ending no = net::run(in.net, [](auto& on) { return try_name(on, "nobody.example"); });
    CHECK(no.error == net::connect_error::no_such_name);
    const ending gone =
        net::run(in.net, [](auto& on) { return try_name(on, "lab.example", 7002); });
    CHECK(gone.error.has_value());
    CHECK(gone.error != net::connect_error::no_address);
  }
}

namespace {
struct cable_story {
  bool before = false, after = false;
  std::optional<errc> ended;
  double ended_after = 0;
};
// A connection that is open while the cable is out for `span`, and is asked again then.
task<cable_story> through_the_gap(machine_type& net, time::duration span) {
  cable_story told;
  auto open = co_await net.connect(lab);
  told.before = co_await asks(*open, 'a');
  net.card().unplug();
  (void)co_await net.loop().sleep_for(span);
  net.card().plug_in();
  try {
    told.after = co_await asks(*open, 'b');
  } catch (const failure& failed) {
    told.ended = failed.code();
  }
  co_return told;
}
// A read that waits while the cable goes: how it ends, and when.
task<cable_story> read_when_it_goes(machine_type& net) {
  cable_story told;
  auto open = co_await net.connect(lab);
  told.before = co_await asks(*open, 'a');
  net.card().unplug();
  const time::instant out = net.loop().now();
  std::array<std::byte, 1> room;
  try {
    const auto got = co_await open->read(lease::borrow(room));
    told.after = got.status.has_value();
  } catch (const failure& failed) {
    told.ended = failed.code();
  }
  told.ended_after = static_cast<double>((net.loop().now() - out).ns) / 1e9;
  const ending no = co_await try_name(net, "lab.example");
  CHECK(no.error == net::connect_error::no_cable);
  CHECK(no.seconds < 0.1); // nobody waits for a cable that has been out for so long
  net.card().plug_in();
  (void)co_await net.loop().sleep_for(300_ms); // it looks four times a second
  const ending yes = co_await try_name(net, "lab.example");
  CHECK(!yes.error);
  CHECK(yes.seconds < 10);
  co_return told;
}
} // namespace

TEST_CASE("machine: a cable that is out for two seconds ends nothing") {
  office_with_lab in;
  const cable_story told = net::run(in.net, [](auto& on) { return through_the_gap(on, 2_s); });
  CHECK(told.before);
  CHECK(told.after);
  CHECK(!told.ended);
  CHECK_EQ(in.office.dhcp.discovers, 1u); // the server was asked whether the address holds
  CHECK_EQ(in.office.dhcp.requests, 2u);
}

TEST_CASE("machine: a cable that stays out ends what waits, and is asked for again") {
  office_with_lab in;
  const cable_story told = net::run(in.net, [](auto& on) { return read_when_it_goes(on); });
  CHECK(told.before);
  CHECK(told.ended == errc::connection_aborted);
  CHECK(told.ended_after > 9.5 && told.ended_after < 11);
  CHECK_EQ(in.office.dhcp.discovers, 2u);
}

namespace {
// The cable is out for two seconds, and the DHCP server is another one then: `there`.
task<cable_story> into_another_network(office_with_lab& in, manner there) {
  while (!in.net.own_address())
    (void)co_await in.net.loop().sleep_for(100_ms);
  auto open = co_await in.net.connect(lab);
  cable_story told;
  told.before = co_await asks(*open, 'a');
  in.office.dhcp.now = there;
  in.net.card().unplug();
  (void)co_await in.net.loop().sleep_for(2_s);
  in.net.card().plug_in();
  const time::instant back = in.net.loop().now();
  std::array<std::byte, 1> room;
  try {
    (void)co_await open->read(lease::borrow(room));
  } catch (const failure& failed) {
    told.ended = failed.code();
  }
  told.ended_after = static_cast<double>((in.net.loop().now() - back).ns) / 1e9;
  CHECK(in.net.trouble() == net::connect_error::no_address);
  in.office.dhcp.now = manner::honest;
  while (!in.net.own_address())
    (void)co_await in.net.loop().sleep_for(100_ms);
  const ending again = co_await try_name(in.net, "lab.example");
  told.after = !again.error;
  co_return told;
}
} // namespace

TEST_CASE("machine: after a short time without the cable, an address that holds no more goes") {
  for (const manner there : {manner::refuses, manner::silent}) {
    office_with_lab in;
    const cable_story told =
        net::run(in.net, [&](auto&) { return into_another_network(in, there); });
    CHECK(told.before);
    CHECK(told.ended == errc::connection_aborted);
    CHECK(told.ended_after < 12);
    CHECK(told.after);
  }
}

namespace {
// Has both addresses, and then no server answers any more.
task<time::instant> ends_badly(office_with_lab& in, bool cable) {
  while (in.net.ipv6().now().address.is_any() || in.net.ipv4().now().address.is_any())
    (void)co_await in.net.loop().sleep_for(100_ms);
  in.office.dhcp.now = in.office.dhcp6.now = manner::silent;
  if (!cable)
    in.net.card().unplug();
  co_return in.net.loop().now();
}
} // namespace

TEST_CASE("machine: a network that was left can be run again, and leaves in a bounded time") {
  office_with_lab in;
  CHECK(!net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); }).error);
  CHECK(!net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); }).error);
  CHECK_EQ(in.office.dhcp.releases, 2u);

  // The servers fall silent, or the cable is out, when it leaves.
  for (const bool cable : {true, false}) {
    office_with_lab bad;
    bad.office.router6 = net::testing::office::router::managed;
    const time::instant ended = net::run(bad.net, [&](auto&) { return ends_badly(bad, cable); });
    CHECK(bad.net.loop().now() - ended < 10_s);
  }
}

namespace {
// Many questions on one connection; how many had the right answer.
task<int> asks_often(machine_type& net) {
  auto names = net.resolver();
  auto open = co_await net::connect(net, names, "lab.example", lab_port);
  int right = 0;
  for (int i = 0; i < 50; ++i) {
    const bool good = co_await asks(open, static_cast<char>('!' + i));
    right += good ? 1 : 0;
  }
  co_return right;
}

// More bytes to itself than any buffer on the way holds, read slowly.
constexpr std::size_t much = 300'000;
std::byte byte_at(std::size_t i) { return static_cast<std::byte>(i * 7 + i / 251); }
task<void> pours(net::machine_stream& into) {
  std::array<std::byte, 4096> room;
  for (std::size_t sent = 0; sent != much;) {
    const std::size_t now = std::min(room.size(), much - sent);
    for (std::size_t i = 0; i < now; ++i)
      room[i] = byte_at(sent + i);
    const auto done = co_await into.write(got_again(room, now), {}, io::write_option::flush);
    if (!done.status)
      co_return;
    sent += *done.status; // it takes what it has room for
  }
  into.shutdown_write();
}
task<std::size_t> drinks(net::machine_stream& from) {
  std::array<std::byte, 1500> room;
  std::size_t right = 0;
  while (true) {
    const auto got = co_await from.read(lease::borrow(room));
    if (!got.status || *got.status == 0)
      co_return right;
    for (std::size_t i = 0; i < *got.status; ++i, ++right)
      if (room[i] != byte_at(right))
        co_return right;
  }
}
task<std::size_t> pours_to_itself(machine_type& net) {
  auto door = net.listen({{}, 9000});
  auto here = co_await net.connect({io::ipv6_address::loopback(), 9000});
  auto there = co_await door.accept();
  const std::uint64_t on_cable = net.card().stats().tx_frames;
  auto ended = co_await when_all(drinks(*there), pours(*here));
  CHECK(net.card().stats().tx_frames - on_cable < 10); // DHCP's and IPv6's alone
  co_return std::get<0>(ended);
}
} // namespace

TEST_CASE("machine: a cable that loses every tenth frame costs time and nothing else") {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    office_with_lab in({}, seed);
    in.office.network.seg.config().loss = 0.1;
    CHECK_EQ(net::run(in.net, [](auto& on) { return asks_often(on); }), 50);
  }
}

TEST_CASE("machine: what it sends to itself arrives, and is not on the cable") {
  office_with_lab in;
  CHECK_EQ(net::run(in.net, [](auto& on) { return pours_to_itself(on); }), much);
}

namespace {
// Somebody on the cable who sends IPv6 frames that he makes himself, each to the machine.
struct forger {
  static constexpr io::mac_address mac{{0x02, 0, 0, 0, 0, 0x66}};
  sim::packet_port port;
  machine_type& net;
  paged_buffer_pool<> buffers{2048};
  forger(office_with_lab& in) : port(in.office.network.seg, mac), net(in.net) {}

  // The address that stands for the machine itself inside it (detail/self_reach.hpp).
  [[nodiscard]] io::ipv6_address inside() const {
    io::ipv6_address at = net.tcp_ip().ipv6_link_local();
    at.bytes[15] ^= 1;
    return at;
  }
  void send(const io::ipv6_address& from, std::uint8_t kind, std::span<const std::byte> message) {
    lease packet = buffers.try_acquire();
    const auto frame = packet.append(
        static_cast<std::uint32_t>(ethernet::header_size + ip::v6::header_size + message.size()));
    ethernet::write(frame, {net.card().mac(), mac, ethernet::type_ipv6});
    ip::v6::header header;
    header.payload_length = static_cast<std::uint16_t>(message.size());
    header.next_header = kind;
    header.hop_limit = 255;
    header.source = from;
    header.destination = net.tcp_ip().ipv6_link_local();
    ip::v6::write(frame.subspan(ethernet::header_size), header);
    std::ranges::copy(message, frame.subspan(ethernet::header_size + ip::v6::header_size).begin());
    (void)port.try_transmit(std::move(packet));
  }
  // One byte to a UDP port.
  void datagram(const io::ipv6_address& from, std::uint16_t to) {
    std::array<std::byte, 9> message{};
    store_be16(&message[0], 5000);
    store_be16(&message[2], to);
    store_be16(&message[4], message.size());
    message[8] = std::byte{'!'};
    store_be16(&message[6], ip::checksum_fold(ip::checksum_add(
                                ip::v6::pseudo_header_sum(from, net.tcp_ip().ipv6_link_local(),
                                                          ip::v6::next::udp, message.size()),
                                message)));
    send(from, ip::v6::next::udp, message);
  }
  // "The machine inside is at my card", RFC 4861 4.4.
  void claims_inside(const io::ipv6_address& from) {
    std::array<std::byte, 32> room{};
    const std::size_t size = ip::icmp6::nd::write_na(room, inside(), false, true, mac);
    const auto message = std::span(room).first(size);
    ip::icmp6::seal(from, net.tcp_ip().ipv6_link_local(), message);
    send(from, ip::v6::next::icmp6, message);
  }
};

// Whether a datagram from there arrives.
task<bool> arrives_from(forger& bad, const io::ipv6_address& from) {
  auto socket = bad.net.bind({{}, 6000});
  bad.datagram(from, 6000);
  std::array<std::byte, 4> room;
  io::cancel_source late;
  const exec::executor::deadline limit(bad.net.loop(), late, bad.net.loop().now() + 1_s);
  const auto got = co_await socket.receive_from(lease::borrow(room), late.token());
  co_return got.status.has_value();
}
struct forged_story {
  bool from_stranger = false, from_inside = true;
  std::uint64_t on_cable = 0;
  std::size_t right = 0;
};
task<forged_story> forged(forger& bad) {
  machine_type& net = bad.net;
  while (!net.own_address())
    (void)co_await net.loop().sleep_for(100_ms);
  const auto stranger = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x66);
  forged_story told;
  told.from_stranger = co_await arrives_from(bad, stranger);
  told.from_inside = co_await arrives_from(bad, bad.inside());
  auto door = net.listen({{}, 9000});
  auto here = co_await net.connect({io::ipv6_address::loopback(), 9000});
  auto there = co_await door.accept();
  bad.claims_inside(stranger);
  (void)co_await net.loop().sleep_for(100_ms);
  const std::uint64_t before = net.card().stats().tx_frames;
  auto ended = co_await when_all(drinks(*there), pours(*here));
  told.right = std::get<0>(ended);
  told.on_cable = net.card().stats().tx_frames - before;
  co_return told;
}
} // namespace

TEST_CASE("machine: nobody on the cable gets between the machine and itself") {
  office_with_lab in;
  forger bad(in);
  const forged_story told = net::run(in.net, [&](auto&) { return forged(bad); });
  CHECK(told.from_stranger);
  CHECK(!told.from_inside);
  CHECK_EQ(told.right, much);
  CHECK(told.on_cable < 10);
}

namespace {
// In a network with IPv6 alone: what a connect to an IPv4 machine and one to a name say.
struct six_only {
  ending four, again, six;
  std::optional<net::connect_error> trouble;
};
task<six_only> on_ipv6_alone(machine_type& net) {
  six_only told;
  while (!net.own_address())
    (void)co_await net.loop().sleep_for(100_ms);
  told.four = co_await try_name(net, "10.0.0.77");
  told.again = co_await try_name(net, "10.0.0.77");
  told.six = co_await try_name(net, "lab.example");
  (void)co_await net.loop().sleep_for(2_s);
  told.trouble = net.trouble();
  co_return told;
}
} // namespace

namespace {
// The DHCP server answers only when the machine has an IPv6 address.
task<ending> after_the_router(office_with_lab& in) {
  while (!in.net.own_address())
    (void)co_await in.net.loop().sleep_for(100_ms);
  CHECK(!in.net.own_address()->is_v4_mapped());
  in.office.dhcp.now = manner::honest; // it hears one of the next questions
  co_return co_await try_name(in.net, "lab.example");
}
// A connect to an IPv6 machine when the IPv4 address has just come, and one a while later.
task<std::pair<ending, ending>> twice_six(machine_type& net) {
  while (!net.own_address())
    (void)co_await net.loop().sleep_for(100_ms);
  const ending first = co_await try_name(net, "2001:db8:0:1::77");
  (void)co_await net.loop().sleep_for(15_s);
  const ending later = co_await try_name(net, "2001:db8:0:1::77");
  co_return std::pair(first, later);
}
} // namespace

TEST_CASE("machine: a DHCP server that is slower than the router is waited for") {
  // The IPv6 address comes first, with a name server or without, and the server has IPv4 alone.
  for (const std::uint8_t router_names : {std::uint8_t{0}, std::uint8_t{1}}) {
    office_with_lab in;
    in.office.dhcp.now = manner::silent;
    in.office.router6 = net::testing::office::router::prefix;
    in.office.router_name_servers = router_names;
    const ending yes = net::run(in.net, [&](auto&) { return after_the_router(in); });
    CHECK(!yes.error);
    CHECK(yes.seconds > 5); // more than net::connect has for one address
  }
}

TEST_CASE("machine: with IPv4 alone, IPv6 machines are refused at once") {
  office_with_lab in;
  const auto [first, later] = net::run(in.net, [](auto& on) { return twice_six(on); });
  CHECK(first.error.has_value());
  CHECK(first.seconds < 15);
  CHECK(later.error.has_value());
  CHECK(later.seconds < 0.1);
}

TEST_CASE("machine: with IPv6 alone it reaches IPv6 machines, and says what others need") {
  office_with_lab in;
  in.office.dhcp.now = manner::silent;
  in.office.router6 = net::testing::office::router::prefix;
  in.office.router_name_servers = 1;
  const auto lab6 = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0, 0x77);
  in.office.name_server.hosts[1].address6 = lab6;
  (void)in.lab_machine->add_ipv6_address(lab6);
  const six_only told = net::run(in.net, [](auto& on) { return on_ipv6_alone(on); });
  CHECK(told.four.error == net::connect_error::no_address);
  CHECK(told.four.seconds > 9 && told.four.seconds < 15); // the first question may be lost
  CHECK(told.again.error == net::connect_error::no_address);
  CHECK(told.again.seconds < 0.1); // nobody answers here
  CHECK(!told.six.error);
  CHECK(told.six.seconds < 1);
  CHECK(!told.trouble); // it is about the last connect to IPv4 only for a moment
  CHECK(!in.net.own_address());
}

namespace {
task<ending> after_the_card_broke(machine_type& net) {
  const ending before = co_await try_name(net, "lab.example");
  CHECK(!before.error);
  net.card().fail();
  co_return co_await try_name(net, "lab.example");
}
} // namespace

TEST_CASE("machine: a card that breaks is a cable that is out") {
  office_with_lab in;
  const ending no = net::run(in.net, [](auto& on) { return after_the_card_broke(on); });
  CHECK(no.error == net::connect_error::no_cable);
}

TEST_CASE("machine: a server listens for everybody, or not at all") {
  office_with_lab in;
  const auto thrown = [&](const io::ipv6_endpoint& at) -> std::optional<errc> {
    try {
      (void)in.net.listen(at);
    } catch (const invalid_argument& refused) {
      return refused.code();
    }
    return std::nullopt;
  };
  const auto four = [](std::uint8_t first, std::uint8_t last) {
    return io::ipv6_endpoint(
        io::ipv4_endpoint(io::ipv4_address::from_octets(first, 0, 0, last), 80));
  };
  CHECK(thrown(four(127, 1)) == errc::unsupported);
  CHECK(thrown({io::ipv6_address::loopback(), 80}) == errc::unsupported);
  CHECK(thrown(lab) == errc::address_unavailable);
  CHECK(!thrown({{}, 80}));
  CHECK(!thrown(four(0, 0)));
}
