// Whole frames (frame.hpp: padding, overlaps, tags) and the resolver (resolver.hpp: where each kind
// of address goes, what each kind of ARP packet does, the questions, and N places under load).
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/ethernet/frame.hpp>
#include <vtr/ethernet/resolver.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using ethernet::answer;
using ethernet::arp_op;
using ethernet::heard;
using io::ipv4_address;
using io::mac_address;
using time::instant;
using time::milliseconds;
using time::seconds;

namespace {
constexpr mac_address mine{{2, 0, 0, 0, 0, 0x20}}, router_mac{{2, 0, 0, 0, 0, 1}},
    other_mac{{2, 0, 0, 0, 0, 7}};
constexpr ipv4_address me{0xc0a8'0114}, router{0xc0a8'0101}, other{0xc0a8'0107};
constexpr ip::interface_config net{.address = me, .prefix_length = 24, .gateway = router};
constexpr ipv4_address far_away{0x0808'0808};

std::vector<std::byte> numbered(std::size_t size) {
  std::vector<std::byte> out(size);
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<std::byte>(i + 1);
  return out;
}
bool same(std::span<const std::byte> a, std::span<const std::byte> b) {
  return std::ranges::equal(a, b);
}
bool zeros(std::span<const std::byte> bytes) {
  return std::ranges::all_of(bytes, [](std::byte b) { return b == std::byte{0}; });
}

// All that a resolver has to say at `now`.
template <std::size_t N>
struct said {
  std::vector<ipv4_address> asked, unanswered;
  said(ethernet::resolver<N>& who, instant now) {
    std::byte room[ethernet::min_frame];
    while (const auto out = who.next_output(room, now)) {
      (out->unanswered() ? unanswered : asked).push_back(out->who);
      if (asked.size() + unanswered.size() > 100)
        break; // it does not end: the checks on the lists fail
      if (out->unanswered())
        continue;
      const auto outer = ethernet::parse(out->question);
      REQUIRE(outer.has_value());
      CHECK(outer->destination == mac_address::broadcast());
      CHECK(outer->source == mine);
      const auto arp = ethernet::parse_arp(out->question.subspan(ethernet::header_size));
      REQUIRE(arp.has_value());
      CHECK(arp->op == arp_op::request);
      CHECK(arp->sender_mac == mine);
      CHECK(arp->sender_ip == me);
      CHECK(arp->target_ip == out->who);
    }
  }
};
ethernet::arp_packet reply_from(ipv4_address address, const mac_address& mac) {
  return {arp_op::reply, mac, address, mine, me};
}
} // namespace

TEST_CASE("ethernet: a frame shorter than 60 bytes is filled up with zeros") {
  for (const std::size_t size : {0u, 1u, 45u}) {
    std::vector<std::byte> room(200, std::byte{0xee});
    const auto data = numbered(size);
    const auto frame = ethernet::write_frame(room, {other_mac, mine, ethernet::type_ipv4}, data);
    REQUIRE(frame.has_value());
    CHECK_EQ(frame->size(), 60u);
    CHECK(same(frame->subspan(14, size), data));
    CHECK(zeros(frame->subspan(14 + size)));
    CHECK(room[60] == std::byte{0xee});
  }
  std::vector<std::byte> room(200, std::byte{0xee});
  const auto data = numbered(47);
  const auto frame = ethernet::write_frame(room, {other_mac, mine, ethernet::type_ipv4}, data);
  REQUIRE(frame.has_value());
  CHECK_EQ(frame->size(), 61u);
  const auto outer = ethernet::parse(*frame);
  REQUIRE(outer.has_value());
  CHECK(outer->destination == other_mac);
  CHECK(outer->source == mine);
  CHECK_EQ(outer->type, ethernet::type_ipv4);
}

TEST_CASE("ethernet: a frame that does not fit is refused and leaves its room alone") {
  const ethernet::header head{other_mac, mine, ethernet::type_ipv4};
  const auto data = numbered(100);
  std::vector<std::byte> room(113, std::byte{0xee});
  const auto untouched = room;
  const auto frame = ethernet::write_frame(room, head, data);
  REQUIRE(!frame.has_value());
  CHECK(frame.error() == ip::error::no_room);
  CHECK(room == untouched);
  room.push_back({});
  CHECK(ethernet::write_frame(room, head, data).has_value());
  // A tag needs four bytes more, and the shortest frame its 60.
  CHECK(!ethernet::write_frame(room, head, ethernet::vlan_tag{.id = 1}, data));
  std::byte small[59];
  CHECK(!ethernet::write_frame(small, head, std::span(data).first(1)));
  CHECK(!ethernet::write_arp_reply(small, reply_from(other, other_mac), mine));
}

TEST_CASE("ethernet: the data of a frame may lie in its room, wherever") {
  for (const std::size_t at : {0u, 5u, 13u, 14u, 15u, 60u, 150u}) {
    const auto data = numbered(100);
    // Exactly the room, so that ASan sees a byte too far.
    const auto memory = std::make_unique<std::byte[]>(250);
    const std::span room(memory.get(), 250);
    std::memcpy(room.data() + at, data.data(), data.size());
    const auto frame =
        ethernet::write_frame(room, {other_mac, mine, ethernet::type_ipv4}, room.subspan(at, 100));
    REQUIRE(frame.has_value());
    CHECK_EQ(frame->size(), 114u);
    CHECK(same(frame->subspan(14), data));
  }
}

TEST_CASE("ethernet: a tag is written and read back, and a frame without one has none") {
  std::byte room[200];
  const auto data = numbered(80);
  const ethernet::vlan_tag tag{.id = 4094, .priority = 5, .drop_eligible = true};
  const auto frame = ethernet::write_frame(room, {other_mac, mine, ethernet::type_ipv6}, tag, data);
  REQUIRE(frame.has_value());
  CHECK_EQ(frame->size(), 98u);
  const auto outer = ethernet::parse(*frame);
  REQUIRE(outer.has_value());
  CHECK_EQ(outer->type, ethernet::type_vlan);
  const auto inside = ethernet::parse_tag(*frame);
  REQUIRE(inside.has_value());
  CHECK(inside->tag == tag);
  CHECK_EQ(inside->type, ethernet::type_ipv6);
  CHECK(same(inside->payload, data));
  // The bits by hand (IEEE 802.1Q 9.6): priority 5, the drop bit, 0xffe.
  CHECK_EQ(load_be16(frame->data() + 14), 0xbffe);
  CHECK(!ethernet::parse_tag(frame->first(17)));
  const auto plain = ethernet::write_frame(room, {other_mac, mine, ethernet::type_ipv4}, data);
  REQUIRE(plain.has_value());
  CHECK(!ethernet::parse_tag(*plain));
}

TEST_CASE("ethernet: a tag out of range is a broken contract") {
  std::byte room[200];
  const ethernet::header head{other_mac, mine, ethernet::type_ipv4};
  CHECK(vtr::testing::panics(
      [&] { (void)ethernet::write_frame(room, head, ethernet::vlan_tag{.id = 4095}, "x"); }));
  CHECK(vtr::testing::panics(
      [&] { (void)ethernet::write_frame(room, head, ethernet::vlan_tag{.priority = 8}, "x"); }));
}

TEST_CASE("ethernet: an ARP question is answered in its own frame") {
  std::vector<std::byte> room(60, std::byte{0xee});
  const auto question = ethernet::write_arp_frame(room, mac_address::broadcast(),
                                                  {arp_op::request, other_mac, other, {}, me});
  REQUIRE(question.has_value());
  CHECK(zeros(question->subspan(42)));
  const auto asked = ethernet::parse_arp(question->subspan(14));
  REQUIRE(asked.has_value());
  const auto reply = ethernet::write_arp_reply(room, *asked, mine);
  REQUIRE(reply.has_value());
  CHECK_EQ(reply->size(), 60u);
  const auto outer = ethernet::parse(*reply);
  REQUIRE(outer.has_value());
  CHECK(outer->destination == other_mac);
  CHECK(outer->source == mine);
  const auto says = ethernet::parse_arp(reply->subspan(14));
  REQUIRE(says.has_value());
  CHECK(says->op == arp_op::reply);
  CHECK(says->sender_mac == mine);
  CHECK(says->sender_ip == me);
  CHECK(says->target_mac == other_mac);
  CHECK(says->target_ip == other);
}

TEST_CASE("ethernet: broadcasts and groups need no question") {
  ethernet::resolver<4> who(mine, net);
  for (const ipv4_address all : {ipv4_address::broadcast(), ipv4_address{0xc0a8'01ff}}) {
    const auto way = who.find(all, {});
    CHECK(way.answer == answer::send);
    CHECK(way.mac == mac_address::broadcast());
  }
  const ipv4_address group{0xe000'00fb};
  const auto way = who.find(group, {});
  CHECK(way.answer == answer::send);
  CHECK(way.mac == mac_address::for_ipv4_multicast(group));
  CHECK(who.next_deadline() == instant::max());
}

TEST_CASE("ethernet: a packet for elsewhere goes to the router, one for here to its receiver") {
  ethernet::resolver<4> who(mine, net);
  CHECK(who.find(far_away, {}).answer == answer::wait);
  CHECK(who.find(other, {}).answer == answer::wait);
  CHECK(who.next_deadline() == instant{});
  const said<4> first(who, {});
  CHECK((first.asked == std::vector{router, other}));
  const instant soon = instant{} + milliseconds(1);
  CHECK(who.learn(reply_from(router, router_mac), soon) == heard::nothing);
  const auto way = who.find(far_away, soon);
  CHECK(way.answer == answer::send);
  CHECK(way.mac == router_mac);
  CHECK(who.find(other, soon).answer == answer::wait);
}

TEST_CASE("ethernet: without a router, or to our own address, there is no way") {
  ethernet::resolver<4> who(mine, {.address = me, .prefix_length = 24});
  CHECK(who.find(far_away, {}).answer == answer::no_router);
  CHECK(who.find(me, {}).answer == answer::no_router);
  CHECK(who.next_deadline() == instant::max());
}

TEST_CASE("ethernet: a neighbor is asked for four times, a second apart, and then reported") {
  ethernet::resolver<4> who(mine, net);
  CHECK(who.find(other, {}).answer == answer::wait);
  for (int question = 0; question < 4; ++question) {
    const instant now = instant{} + seconds(question);
    CHECK(who.next_deadline() == now);
    const said<4> all(who, now);
    CHECK((all.asked == std::vector{other}));
    CHECK(all.unanswered.empty());
    CHECK(who.find(other, now).answer == answer::wait); // which asks no sooner for it
    CHECK(said<4>(who, now + milliseconds(999)).asked.empty());
  }
  const instant end = instant{} + seconds(4);
  CHECK(who.next_deadline() == end);
  const said<4> last(who, end);
  CHECK(last.asked.empty());
  CHECK((last.unanswered == std::vector{other}));
  CHECK(who.next_deadline() == instant::max());
}

TEST_CASE("ethernet: half of the places can be asked for, and then more is refused") {
  ethernet::resolver<4> who(mine, net);
  constexpr ipv4_address first{0xc0a8'0132}, second{0xc0a8'0133}, third{0xc0a8'0134};
  CHECK(who.find(first, {}).answer == answer::wait);
  CHECK(who.find(second, {}).answer == answer::wait);
  CHECK(who.find(third, {}).answer == answer::too_many);
  CHECK(who.find(first, {}).answer == answer::wait); // this one has its place
  for (int s = 0; s <= 4; ++s)
    said<4>(who, instant{} + seconds(s));
  CHECK(who.find(third, instant{} + seconds(4)).answer == answer::wait);
}

TEST_CASE("ethernet: only an ARP packet for us adds a neighbor") {
  ethernet::resolver<4> who(mine, net);
  CHECK(who.learn({arp_op::request, other_mac, other, {}, router}, {}) == heard::nothing);
  CHECK(who.find(other, {}).answer == answer::wait);
  ethernet::resolver<4> asked(mine, net);
  CHECK(asked.learn({arp_op::request, other_mac, other, {}, me}, {}) == heard::question);
  const auto way = asked.find(other, {});
  CHECK(way.answer == answer::send);
  CHECK(way.mac == other_mac);
  // One that is known may move, whoever its packet is for.
  CHECK(asked.learn({arp_op::reply, router_mac, other, {}, other}, {}) == heard::nothing);
  CHECK(asked.find(other, {}).mac == router_mac);
}

TEST_CASE("ethernet: who asks whether our address is free is answered") {
  ethernet::resolver<2> who(mine, net);
  CHECK(who.learn({arp_op::request, other_mac, {}, {}, me}, {}) == heard::question);
  CHECK(who.learn({arp_op::request, other_mac, {}, {}, other}, {}) == heard::nothing);
}

TEST_CASE("ethernet: another machine with our address is a conflict, our own frame is not") {
  ethernet::resolver<2> who(mine, net);
  CHECK(who.learn({arp_op::reply, other_mac, me, mine, me}, {}) == heard::conflict);
  CHECK(who.learn({arp_op::request, other_mac, me, {}, router}, {}) == heard::conflict);
  CHECK(who.learn({arp_op::request, mine, me, {}, me}, {}) == heard::nothing);
}

TEST_CASE("ethernet: ARP packets with impossible senders are ignored") {
  ethernet::resolver<4> who(mine, net);
  const mac_address group{{0x01, 0, 0x5e, 0, 0, 1}};
  CHECK(who.learn({arp_op::request, group, other, {}, me}, {}) == heard::nothing);
  CHECK(who.find(other, {}).answer == answer::wait);
  for (const ipv4_address liar : {ipv4_address{0xc0a8'01ff}, ipv4_address{0x0a00'0001},
                                  ipv4_address{0xc0a8'0201}, ipv4_address::broadcast()})
    CHECK(who.learn({arp_op::request, other_mac, liar, {}, me}, {}) == heard::nothing);
  ethernet::resolver<4> unconfigured(mine, {});
  CHECK(unconfigured.learn({arp_op::request, other_mac, {}, {}, {}}, {}) == heard::nothing);
}

TEST_CASE("ethernet: a router that is not in our subnet is a neighbor all the same") {
  const ipv4_address outside{0x0a00'0001};
  ethernet::resolver<4> who(mine, {.address = me, .prefix_length = 32, .gateway = outside});
  CHECK(who.find(other, {}).answer == answer::wait);
  CHECK(who.learn(reply_from(outside, router_mac), {}) == heard::nothing);
  CHECK(who.find(other, {}).mac == router_mac);
}

TEST_CASE("ethernet: a neighbor not heard of for a minute is asked again, and used meanwhile") {
  ethernet::resolver<4> who(mine, net);
  who.learn(reply_from(router, router_mac), {});
  const instant later = instant{} + seconds(60);
  CHECK(who.find(far_away, later).answer == answer::send);
  CHECK((said<4>(who, later).asked == std::vector{router}));
  CHECK(who.find(far_away, later + seconds(3)).answer == answer::send);
  for (int s = 1; s < 4; ++s)
    CHECK_EQ(said<4>(who, later + seconds(s)).asked.size(), 1u);
  // Nobody answered: it is not used any more, and reported.
  CHECK(who.find(far_away, later + seconds(4)).answer == answer::wait);
  CHECK((said<4>(who, later + seconds(4)).unanswered == std::vector{router}));
}

TEST_CASE("ethernet: advice against a neighbor, and a new address of ours") {
  ethernet::resolver<4> who(mine, net);
  who.learn(reply_from(router, router_mac), {});
  who.suspect(router, {});
  CHECK(who.find(far_away, {}).answer == answer::send);
  CHECK((said<4>(who, {}).asked == std::vector{router}));
  who.readdress({.address = {0x0a00'0005}, .prefix_length = 24});
  CHECK(who.next_deadline() == instant::max());
  CHECK(who.find(router, {}).answer == answer::no_router);
  CHECK(who.find({0x0a00'0006}, {}).answer == answer::wait);
}

TEST_CASE("ethernet: a room too small for a question is a broken contract") {
  ethernet::resolver<4> who(mine, net);
  std::byte small[59];
  CHECK(vtr::testing::panics([&] { (void)who.next_output(small, {}); }));
}
