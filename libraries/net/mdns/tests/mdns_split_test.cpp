// More services than one packet holds (RFC 6762 17: no message of several records is larger than
// the MTU). The neighbour here does not reassemble, so a fragmented message is one that it never
// hears. Over an IPv4 socket and a dual-stack one, on the native stack and a simulated segment.
#include <vtr/net/testing/sim_network.hpp>

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <vtr/dns/message.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
using network = net::testing::basic_sim_network<net::testing::with_ipv6>;
using stack_type = std::remove_reference_t<decltype(std::declval<network::host_type&>().net)>;
using io::ipv4_endpoint;
using io::ipv6_endpoint;

constexpr std::size_t services = 8, types = 2;

// Eight services of two types, with long titles and 200 bytes of remarks: some 3500 bytes.
struct offers {
  explicit offers(std::size_t remark = 200, std::size_t count = services) {
    for (std::size_t i = 0; i < count; ++i) {
      titles.push_back("Number " + std::to_string(i) + " " + std::string(30, 'x'));
      texts.emplace_back(1, static_cast<char>(remark - 1));
      texts.back() += std::string(remark - 1, static_cast<char>('a' + i));
    }
    for (std::size_t i = 0; i < count; ++i)
      list.push_back({titles[i].c_str(), i % types == 0 ? "_http._tcp" : "_ipp._tcp",
                      static_cast<std::uint16_t>(80 + i), std::as_bytes(std::span(texts[i]))});
  }
  std::vector<std::string> titles, texts;
  std::vector<mdns::service> list;
};

dns::name named(const std::string& text) {
  dns::name out;
  REQUIRE(out.assign(text.c_str()));
  return out;
}
std::string text_of(const dns::name& n) { return {reinterpret_cast<const char*>(n.bytes), n.size}; }

// A message as it was heard. A record is its name, type and data as one string.
struct heard {
  dns::header header{};
  std::size_t size = 0;
  bool v4 = false; // sent over IPv4
  std::vector<std::string> questions, answers, proposed, additional;
  std::vector<std::string> proposed_names;
  bool withdraws = false; // it holds a record with TTL 0
};

task<void> listen(net::legacy::udp6_socket& socket, buffer_pool& pool, std::vector<heard>& out,
                  io::cancel_token stop) {
  while (!stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), stop);
    if (!got.status)
      continue;
    heard one;
    one.size = got.buffer.size();
    one.v4 = got.status->source.address().is_v4_mapped();
    dns::reader r(got.buffer.bytes());
    const auto h = r.read_header();
    REQUIRE(h.has_value());
    one.header = *h;
    for (unsigned i = 0; i < h->qdcount; ++i) {
      dns::reader::question q;
      REQUIRE(r.read_question(q));
      one.questions.push_back(text_of(q.qname));
    }
    const auto take = [&](unsigned count, std::vector<std::string>& into) {
      for (unsigned i = 0; i < count; ++i) {
        dns::reader::record rr;
        REQUIRE(r.read_record(rr)); // as many as the header says, each of them whole
        into.push_back(
            text_of(rr.rname) + static_cast<char>(rr.type) +
            std::string(reinterpret_cast<const char*>(rr.rdata.data()), rr.rdata.size()));
        if (&into == &one.proposed)
          one.proposed_names.push_back(text_of(rr.rname));
        one.withdraws = one.withdraws || rr.ttl == 0;
      }
    };
    take(h->ancount, one.answers);
    take(h->nscount, one.proposed);
    take(h->arcount, one.additional);
    CHECK_EQ(r.offset(), one.size); // and nothing after them
    out.push_back(std::move(one));
  }
}

// The responder's socket: a legacy one of which one send fails, as it has nowhere to go.
template <class Socket>
struct faulty : Socket {
  int good = -1; // sends that go out before one fails; negative: none fails
  faulty() = default;
  explicit faulty(Socket&& s) : Socket(std::move(s)) {}
  auto send_to(vtr::lease buffer, typename Socket::endpoint_type to, io::cancel_token token = {}) {
    if (good >= 0 && good-- == 0)
      to = {};
    return Socket::send_to(std::move(buffer), to, token);
  }
};

template <bool V6>
struct crowd {
  using plain_socket = std::conditional_t<V6, net::legacy::udp6_socket, net::legacy::udp_socket>;
  using socket_type = faulty<plain_socket>;
  using responder = mdns::responder<socket_type, exec::executor, mdns::no_observer,
                                    alloc::default_pool, services>;
  // What a packet of 1500 bytes holds after the IP and UDP headers.
  static constexpr std::size_t payload = V6 ? 1500 - 40 - 8 : 1500 - 20 - 8;

  explicit crowd(std::span<const mdns::service> list, std::uint32_t buffer = 2048,
                 std::uint16_t mtu = 1500)
      : buffers(buffer) {
    REQUIRE(machine.join_group(mdns::group));
    REQUIRE(machine.join_group6(mdns::group6));
    // The neighbour hears one family: its socket queues 8 datagrams, and both are told all.
    REQUIRE(V6 ? neighbour.join_group6(mdns::group6) : neighbour.join_group(mdns::group));
    REQUIRE(net.run_until(
        [&] {
          return !machine.ipv6_link_local().is_any() && !neighbour.ipv6_link_local().is_any();
        },
        seconds(10)));
    ear = std::move(*net::legacy::udp6_bind(neighbour, mdns::port));
    stranger = std::move(*net::legacy::udp6_bind(neighbour, 0));
    const mdns::config how{.seed = random::key{0x7e, 9}, .hostname = "box", .mtu = mtu};
    if constexpr (V6) {
      socket.emplace(std::move(*net::legacy::udp6_bind(machine, mdns::port)));
      names.emplace(*socket, net.ex, buffers, &net::interface_address,
                    mdns::ipv6_options{.addresses = &net::interface_ipv6_addresses,
                                       .on_link = &net::interface_on_link6},
                    static_cast<net::stack*>(&machine), how);
    } else {
      socket.emplace(std::move(*net::legacy::udp_bind(machine, mdns::port)));
      names.emplace(*socket, net.ex, buffers, &net::interface_address,
                    static_cast<net::stack*>(&machine), how);
    }
    fits = names->set_services(list);
    net.ex.spawn(listen(ear, ear_buffers, group, end.token()));
    net.ex.spawn(listen(stranger, ear_buffers, replies, end.token()));
    if (fits)
      net.ex.spawn(run(*names, stop.token()));
  }
  ~crowd() {
    stop.request_cancel();
    wait(milliseconds(100));
    end.request_cancel();
    wait(milliseconds(100));
  }
  static task<void> run(responder& r, io::cancel_token stop) { co_await r.run(stop); }
  void wait(duration d) {
    const instant until = net.w.now() + d;
    net.w.at(until, [] {}); // or the clock would jump on to the next event
    (void)net.run_until([&] { return net.w.now() >= until; }, d + seconds(1));
  }
  void serve() {
    REQUIRE(net.run_until([&] { return names->current() == mdns::state::serving; }, seconds(20)));
    wait(seconds(2)); // past the announcements' own rate limit
  }
  // The messages heard over the responder's own family, of one kind; and none too large.
  std::vector<heard> heard_of(auto&& kind) {
    std::vector<heard> out;
    for (const heard& one : group) {
      CHECK(one.size <= payload);
      if (one.v4 != V6 && kind(one))
        out.push_back(one);
    }
    return out;
  }
  void ask(net::legacy::udp6_socket& from, std::vector<dns::reader::question> questions) {
    net.ex.spawn(send(from, std::move(questions)));
    wait(milliseconds(500));
  }
  static task<void> send(net::legacy::udp6_socket& from,
                         std::vector<dns::reader::question> questions) {
    fixed_buffer_pool<2048, 1> pool;
    vtr::lease message = pool.try_acquire();
    dns::writer w(message.spare());
    w.write_header({.id = 9, .qdcount = static_cast<std::uint16_t>(questions.size())});
    for (const auto& q : questions)
      w.write_question(q.qname, q.type, q.qclass);
    REQUIRE(w.ok());
    message.commit(static_cast<std::uint32_t>(w.size()));
    const auto group = V6 ? mdns::group6 : io::ipv6_address::mapped(mdns::group);
    (void)co_await from.send_to(std::move(message), {group, mdns::port});
  }

  network net{1};
  stack_type& machine = net.add_host(1).net;
  stack_type& neighbour = net.add_host(2).net;
  std::optional<socket_type> socket;
  paged_buffer_pool<> buffers;
  net::legacy::udp6_socket ear, stranger;
  fixed_buffer_pool<2048, 32> ear_buffers;
  std::vector<heard> group, replies;
  io::cancel_source stop, end;
  std::optional<responder> names;
  bool fits = false;
};

const auto is_probe = [](const heard& one) { return !one.proposed.empty(); };
const auto is_answer = [](const heard& one) { return one.header.is_response(); };

std::size_t distinct(const std::vector<heard>& messages) {
  std::set<std::string> all;
  for (const heard& one : messages) {
    all.insert(one.answers.begin(), one.answers.end());
    all.insert(one.additional.begin(), one.additional.end());
  }
  return all.size();
}
std::size_t answers_in(const std::vector<heard>& messages) {
  std::size_t n = 0;
  for (const heard& one : messages)
    n += one.answers.size();
  return n;
}

template <bool V6>
void check_probes() {
  offers eight;
  crowd<V6> s(eight.list);
  REQUIRE(s.fits);
  s.serve();
  const auto probes = s.heard_of(is_probe);
  CHECK_EQ(s.names->stats().probes, 3u);
  CHECK(probes.size() >= 3u * 3u);
  std::size_t asked = 0, proposed = 0;
  for (const heard& one : probes) {
    asked += one.questions.size();
    proposed += one.proposed.size();
    CHECK(one.answers.empty() && one.additional.empty());
    // Whoever hears this message alone can judge the names that it asks about: every record
    // proposed for them is in it. The host's first record comes with the first name.
    for (const std::string& name : one.questions) {
      const auto its = std::count(one.proposed_names.begin(), one.proposed_names.end(), name);
      CHECK(name == text_of(named("box.local")) ? its >= 1 : its == 2);
    }
    for (const std::string& name : one.proposed_names)
      CHECK(std::count(one.questions.begin(), one.questions.end(), name) == 1);
  }
  CHECK_EQ(asked, 3u * (1 + services));
  const std::size_t addresses = V6 ? 2 : 1;
  CHECK_EQ(proposed, 3u * (addresses + 2 * services));
}

template <bool V6>
void check_announcements_and_goodbye() {
  offers eight;
  crowd<V6> s(eight.list);
  s.serve();
  const std::size_t all = (V6 ? 2 : 1) + 3 * services + types;
  const auto told = s.heard_of(is_answer);
  CHECK_EQ(s.names->stats().announcements, 2u);
  CHECK(told.size() >= 2u * 3u);
  CHECK_EQ(answers_in(told), 2 * all);
  CHECK_EQ(distinct(told), all);
  s.group.clear();
  s.stop.request_cancel();
  s.wait(milliseconds(100));
  const auto gone = s.heard_of(is_answer);
  CHECK_EQ(answers_in(gone), all);
  CHECK_EQ(distinct(gone), all);
  for (const heard& one : gone)
    CHECK(one.withdraws);
  CHECK_EQ(s.names->stats().goodbyes, 1u);
  CHECK_EQ(s.names->stats().send_failures, 0u);
}

template <bool V6>
void check_browse() {
  offers eight;
  crowd<V6> s(eight.list);
  s.serve();
  s.group.clear();
  const std::vector<dns::reader::question> both{
      {named("_http._tcp.local"), dns::type_ptr, dns::class_in},
      {named("_ipp._tcp.local"), dns::type_ptr, dns::class_in}};
  s.ask(s.ear, both);
  const auto told = s.heard_of(is_answer);
  CHECK(told.size() >= 3u);
  // Each service's PTR, SRV and TXT, and the addresses.
  CHECK_EQ(distinct(told), 3 * services + (V6 ? 2 : 1));
  for (const heard& one : told) {
    CHECK(!one.answers.empty()); // none is of additional records alone
    CHECK_EQ(one.header.flags, dns::flag_qr | dns::flag_aa);
  }
  CHECK_EQ(s.names->stats().answered_multicast, 1u);
  // A second ago it was all heard: whoever wants a unicast answer gets one, in as many parts.
  s.group.clear();
  s.wait(seconds(1));
  auto directly = both;
  for (auto& q : directly)
    q.qclass |= mdns::unicast_response;
  s.ask(s.ear, directly);
  CHECK_EQ(s.names->stats().answered_unicast, 1u);
  CHECK_EQ(distinct(s.heard_of(is_answer)), 3 * services + (V6 ? 2 : 1));
}

template <bool V6>
void check_conventional_asker() {
  offers eight;
  crowd<V6> s(eight.list);
  s.serve();
  // The PTRs fit, and what accompanies them does not: nothing that was asked for is missing.
  s.ask(s.stranger, {{named("_http._tcp.local"), dns::type_ptr, dns::class_in}});
  REQUIRE(s.replies.size() == 1u);
  CHECK(s.replies[0].size <= crowd<V6>::payload);
  CHECK_EQ(s.replies[0].header.id, 9u);
  CHECK_EQ(s.replies[0].header.flags, dns::flag_qr | dns::flag_aa);
  CHECK_EQ(s.replies[0].answers.size(), services / types);
  CHECK(!s.replies[0].additional.empty());
  s.replies.clear();
  // Every record of every name does not fit. One message comes, which says so.
  std::vector<dns::reader::question> all;
  for (const std::string& title : eight.titles) {
    dns::name instance;
    instance.bytes[0] = static_cast<std::uint8_t>(title.size());
    std::memcpy(instance.bytes + 1, title.data(), title.size());
    const auto index = static_cast<std::size_t>(&title - eight.titles.data());
    const dns::name suffix = named(index % types == 0 ? "_http._tcp.local" : "_ipp._tcp.local");
    std::memcpy(instance.bytes + 1 + title.size(), suffix.bytes, suffix.size);
    instance.size = 1 + title.size() + suffix.size;
    all.push_back({instance, dns::type_any, dns::class_in});
  }
  s.ask(s.stranger, all);
  REQUIRE(s.replies.size() == 1u);
  CHECK(s.replies[0].size <= crowd<V6>::payload);
  CHECK_EQ(s.replies[0].header.flags, dns::flag_qr | dns::flag_aa | 0x0200); // TC
  CHECK(s.replies[0].answers.size() >= 4u);
  CHECK(s.replies[0].answers.size() < 2 * services);
}

// The longest TXT data that set_services() takes for one service.
template <bool V6>
std::size_t longest_remark(std::uint32_t buffer, std::uint16_t mtu) {
  std::size_t longest = 0;
  for (std::size_t strings = 1; strings <= 8; ++strings)
    for (std::size_t last = 1; last <= 256; ++last) {
      std::string text;
      for (std::size_t i = 1; i < strings; ++i)
        text += '\xff' + std::string(255, 'x');
      text += static_cast<char>(last - 1) + std::string(last - 1, 'y');
      const mdns::service one[] = {
          {"Long", "_http._tcp", 80, std::as_bytes(std::span(std::as_const(text)))}};
      static network net{1};
      static net::stack& stack = net.add_host(1).net;
      typename crowd<V6>::socket_type socket;
      paged_buffer_pool<> buffers(buffer);
      const mdns::config how{.seed = random::key{1, 2}, .hostname = "box", .mtu = mtu};
      std::optional<typename crowd<V6>::responder> names;
      if constexpr (V6)
        names.emplace(socket, net.ex, buffers, &net::interface_address, mdns::ipv6_options{},
                      &stack, how);
      else
        names.emplace(socket, net.ex, buffers, &net::interface_address, &stack, how);
      CHECK_EQ(names->message_room(), std::min<std::size_t>(buffer, mtu - (V6 ? 48u : 28u)));
      const bool taken = names->set_services(one);
      CHECK_EQ(taken, names->message_size(one) <= names->message_room());
      if (!taken)
        return longest;
      longest = text.size();
    }
  return longest;
}

template <bool V6>
void check_largest_probe() {
  const std::size_t longest = longest_remark<V6>(2048, 1500);
  // The question, the SRV and the TXT have its name three times: "Long" and room for the
  // number of a rename, 13 bytes. The host's has room for one, 8 bytes.
  const std::size_t instance = 1 + 4 + 13 + 18, host = 11 + 8;
  CHECK_EQ(longest,
           crowd<V6>::payload - 12 - (instance + 4) - (instance + 16 + host) - (instance + 10));
  // It is smaller by as much as the packet is, and a small buffer counts as one.
  CHECK_EQ(longest_remark<V6>(2048, 1280), longest - 220);
  CHECK_EQ(longest_remark<V6>(1024, 1500), longest - (crowd<V6>::payload - 1024));

  std::string text;
  while (text.size() + 256 <= longest)
    text += '\xff' + std::string(255, 'x');
  if (text.size() < longest)
    text +=
        static_cast<char>(longest - text.size() - 1) + std::string(longest - text.size() - 1, 'y');
  REQUIRE(text.size() == longest);
  offers list(200, services - 1);
  list.list.push_back({"Long", "_http._tcp", 80, std::as_bytes(std::span(std::as_const(text)))});
  crowd<V6> s(list.list);
  REQUIRE(s.fits);
  s.serve();
  CHECK_EQ(s.names->stats().probes, 3u);
  // It stands last, alone in its message, and is asked for as often as the others.
  std::size_t alone = 0;
  for (const heard& one : s.heard_of(is_probe))
    alone += one.questions.size() == 1 && one.questions[0].starts_with("\4Long") ? 1 : 0;
  CHECK_EQ(alone, 3u);
  CHECK_EQ(distinct(s.heard_of(is_answer)), (V6 ? 2 : 1) + 3 * services + types);
}

template <bool V6>
void check_small_room() {
  offers eight;
  for (const bool by_buffer : {false, true}) {
    crowd<V6> s(eight.list, by_buffer ? 700 : 2048, by_buffer ? 1500 : 748);
    REQUIRE(s.fits);
    s.serve();
    CHECK_EQ(distinct(s.heard_of(is_answer)), (V6 ? 2 : 1) + 3 * services + types);
    for (const heard& one : s.group)
      CHECK(one.size <= (by_buffer || V6 ? 700u : 720u));
  }
}

template <bool V6>
void check_failed_part(int good, bool probing) {
  offers eight;
  crowd<V6> s(eight.list);
  if (!probing) {
    REQUIRE(s.net.run_until([&] { return s.names->stats().probes == 3u; }, seconds(5)));
    s.group.clear();
  }
  s.socket->good = good;
  s.serve();
  CHECK_EQ(s.names->stats().send_failures, 1u);
  // The round of which a part was lost is not counted, and said again as a whole.
  CHECK_EQ(s.names->stats().probes, 3u);
  CHECK_EQ(s.names->stats().announcements, 2u);
  std::size_t asked = 0;
  for (const heard& one : s.heard_of(is_probe))
    asked += one.questions.size();
  const std::size_t all = (V6 ? 2 : 1) + 3 * services + types;
  if (probing)
    CHECK(asked > 3 * (1 + services));
  else
    CHECK(answers_in(s.heard_of(is_answer)) > 2 * all);
}
} // namespace

TEST_CASE("mdns-sd: probes for more names than a packet holds are several messages, each with all "
          "that it proposes for its names (RFC 6762 8.2, 17)") {
  check_probes<false>();
  check_probes<true>();
}

TEST_CASE("mdns-sd: announcements and goodbyes of more records than a packet holds are several "
          "messages with every record once (RFC 6762 17)") {
  check_announcements_and_goodbye<false>();
  check_announcements_and_goodbye<true>();
}

TEST_CASE("mdns-sd: an answer of more records than a packet holds is several messages, to the "
          "group and by unicast (RFC 6762 17)") {
  check_browse<false>();
  check_browse<true>();
}

TEST_CASE("mdns-sd: an asker on another port gets one message, with TC set when answers are "
          "missing from it (RFC 6762 18.5)") {
  check_conventional_asker<false>();
  check_conventional_asker<true>();
}

TEST_CASE("mdns-sd: a service is refused when the probe for it alone is larger than a packet or "
          "a buffer, and taken with one byte less") {
  check_largest_probe<false>();
  check_largest_probe<true>();
}

TEST_CASE("mdns-sd: a smaller MTU, or a smaller buffer, makes more and smaller messages") {
  check_small_room<false>();
  check_small_room<true>();
}

TEST_CASE("mdns-sd: with one part of a probe or an announcement not sent, all of it is sent "
          "again") {
  check_failed_part<false>(1, true);
  check_failed_part<true>(3, true);
  check_failed_part<false>(1, false);
  check_failed_part<true>(1, false);
}
