// Questions and answers over one stream (vtr/dns/question_stream.hpp), and the OPT record of
// both (vtr/dns/edns.hpp), byte for byte.
#include <array>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <vector>
#include <vtr/random/siphash.hpp>

#include "stream_messages.hpp"

using namespace vtr;
using namespace stream_messages;
using dns::carrier;
using dns::question_stream;
using dns::stream_question;

namespace {

// A line whose first ID is the generator's first, and what its user holds.
struct bench {
  explicit bench(carrier who_reads = carrier::encrypted, std::size_t room = 2048,
                 std::uint64_t seed = 1)
      : incoming(room), random(random::key{seed, 2}), line(incoming, who_reads, random) {}
  std::vector<asked> sent() {
    std::vector<asked> out;
    for (auto part = line.to_send(outgoing); !part.empty(); part = line.to_send(outgoing))
      for (asked& each : questions_in(part))
        out.push_back(std::move(each));
    return out;
  }
  bytes incoming, outgoing = bytes(1024);
  random::generator random;
  question_stream line;
};

bytes together(std::initializer_list<bytes> parts) {
  bytes out;
  for (const bytes& each : parts)
    out.insert(out.end(), each.begin(), each.end());
  return out;
}

} // namespace

TEST_CASE("dns stream: each question leaves with its length before it, and the answers come in "
          "any order and in any pieces") {
  for (const std::size_t piece : {1u, 2u, 3u, 13u, 100u, 5000u}) {
    bench b;
    stream_question a("a.example", dns::type_a), c("c.example", dns::type_aaaa),
        d("d.example", dns::type_a);
    b.line.ask(a);
    b.line.ask(c);
    b.line.ask(d);
    CHECK(b.line.has_open());
    const auto sent = b.sent();
    REQUIRE(sent.size() == 3);
    CHECK(sent[0].head.flags == dns::flag_rd);
    CHECK(sent[0].what.type == dns::type_a);
    CHECK(sent[1].what.type == dns::type_aaaa);
    CHECK(feed(b.line,
               together({answer(sent[2], {.address = 3}), answer(sent[0], {.address = 1}),
                         answer(sent[1], {.address = 2})}),
               piece));
    CHECK_EQ(address_in(a), 1u);
    CHECK_EQ(address_in(c), 2u);
    CHECK_EQ(address_in(d), 3u);
    CHECK(!b.line.has_open());
    CHECK(b.line.space().size() == b.incoming.size()); // nothing is left of them
  }
}

TEST_CASE("dns stream: a question in private is padded to 128 bytes, and tells the server to tell "
          "nobody whose it is") {
  std::set<std::size_t> sizes;
  for (const bool ipv6 : {false, true}) {
    for (std::size_t length = 1; length <= 63; ++length) {
      bench b(carrier::encrypted, 2048);
      if (ipv6)
        b.line.goes_over_ipv6();
      stream_question q(std::string(length, 'x') + ".example", dns::type_a);
      b.line.ask(q);
      const auto sent = b.sent();
      REQUIRE(sent.size() == 1);
      const bytes& whole = sent[0].whole;
      CHECK_EQ(whole.size() % 128, 0u);
      sizes.insert(whole.size());
      CHECK_EQ(sent[0].head.arcount, 1);
      dns::reader r(whole);
      r.seek(12 + sent[0].what.qname.size + 4);
      dns::reader::record opt;
      REQUIRE(r.read_record(opt));
      CHECK_EQ(r.offset(), whole.size()); // the last record
      CHECK_EQ(opt.type, dns::type_opt);
      CHECK_EQ(opt.rname.size, 1u);
      CHECK_EQ(opt.rclass, 2046); // all that the room holds: a padded answer may be as long
      CHECK_EQ(opt.ttl, 0u);      // version 0, no flags
      const auto option = opt.rdata;
      REQUIRE(option.size() >= 12);
      CHECK_EQ(load_be16(option.data()), dns::option_client_subnet);
      CHECK_EQ(load_be16(option.data() + 2), 4);
      CHECK_EQ(load_be16(option.data() + 4), ipv6 ? 2 : 1);
      CHECK_EQ(load_be16(option.data() + 6), 0); // no bit of our address, for no bit
      CHECK_EQ(load_be16(option.data() + 8), dns::option_padding); // the last one
      CHECK_EQ(load_be16(option.data() + 10), option.size() - 12);
      for (const std::byte each : option.subspan(12))
        CHECK(each == std::byte{0});
    }
  }
  CHECK_EQ(sizes.size(), 1u); // names of 9 to 71 letters look alike
}

TEST_CASE("dns stream: the longest name fits into the packet that to_send asks for") {
  const std::string label(63, 'x');
  const std::string longest = label + "." + label + "." + label + "." + std::string(61, 'y');
  bench b;
  b.outgoing.resize(2 + dns::largest_question);
  stream_question a(longest, dns::type_aaaa), c("c", dns::type_a);
  b.line.ask(a);
  b.line.ask(c);
  const auto first = questions_in(b.line.to_send(b.outgoing));
  REQUIRE(first.size() == 1);
  CHECK_EQ(first[0].what.qname.size, 255u);
  CHECK_EQ(first[0].whole.size(), dns::largest_question);
  const auto second = questions_in(b.line.to_send(b.outgoing));
  REQUIRE(second.size() == 1);
  CHECK_EQ(second[0].what.qname.size, 3u);
  CHECK(b.line.to_send(b.outgoing).empty());
}

TEST_CASE("dns stream: in the clear a question has no OPT record, so no padding") {
  bench b(carrier::in_the_clear);
  stream_question q("www.example", dns::type_a);
  b.line.ask(q);
  const auto sent = b.sent();
  REQUIRE(sent.size() == 1);
  CHECK_EQ(sent[0].head.arcount, 0);
  CHECK_EQ(sent[0].whole.size(), 12u + 13 + 4);
  CHECK(feed(b.line, answer(sent[0], {.address = 7, .opt_records = 0})));
  CHECK_EQ(address_in(q), 7u);
}

TEST_CASE("dns stream: what does not fit into the packet leaves with the next ones") {
  bench b;
  std::vector<std::unique_ptr<stream_question>> all;
  for (int i = 0; i < 20; ++i) {
    all.push_back(std::make_unique<stream_question>("n" + std::to_string(i), dns::type_a));
    b.line.ask(*all.back());
  }
  std::vector<std::size_t> in_each;
  std::set<std::uint16_t> ids;
  for (auto part = b.line.to_send(b.outgoing); !part.empty(); part = b.line.to_send(b.outgoing)) {
    CHECK(part.size() <= b.outgoing.size());
    const auto asked = questions_in(part);
    in_each.push_back(asked.size());
    for (const auto& each : asked)
      ids.insert(each.head.id);
  }
  CHECK(in_each.size() > 1);
  CHECK_EQ(ids.size(), 20u);
}

TEST_CASE("dns stream: an answer to an ID never used, with another question, or that is no DNS "
          "ends the stream") {
  const auto ends_with = [](auto spoil) {
    bench b;
    stream_question q("www.example", dns::type_a), other("other.example", dns::type_a);
    b.line.ask(q);
    const auto sent = b.sent();
    const bytes good = answer(sent.at(0));
    const bytes bad = spoil(sent[0], good);
    const bool survived = feed(b.line, bad);
    if (!survived) {
      CHECK(!q.answer().has_value());
      CHECK(!b.line.received(0)); // and it stays so
    }
    return !survived;
  };
  using in = const asked&;
  CHECK(!ends_with([](in, bytes good) { return good; }));
  CHECK(ends_with([](in to, const bytes&) {
    return answer(static_cast<std::uint16_t>(to.head.id + 1), to.what.qname, to.what.type);
  }));
  CHECK(ends_with([](in to, const bytes&) {
    return answer(static_cast<std::uint16_t>(to.head.id - 1), to.what.qname, to.what.type);
  }));
  CHECK(ends_with([](in to, const bytes&) {
    dns::name other;
    CHECK(other.assign("other.example"));
    return answer(to.head.id, other, to.what.type);
  }));
  CHECK(ends_with(
      [](in to, const bytes&) { return answer(to.head.id, to.what.qname, dns::type_aaaa); }));
  CHECK(ends_with([](in, bytes good) { // a question, not an answer
    good[4] &= std::byte{0x7f};
    return good;
  }));
  CHECK(ends_with([](in to, const bytes&) { // the same, with nothing in it
    bytes bare = answer(to, {.opt_records = 0, .with_question = false});
    bare[4] &= std::byte{0x7f};
    return bare;
  }));
  CHECK(ends_with([](in, bytes good) { // its records run over its end
    good.pop_back();
    store_be16(good.data(), static_cast<std::uint16_t>(good.size() - 2));
    return good;
  }));
  CHECK(ends_with([](in, const bytes&) { return bytes{std::byte{0}, std::byte{11}}; }));
  CHECK(ends_with([](in, const bytes&) { return bytes(2); }));
  CHECK(ends_with([](in to, const bytes&) { return answer(to, {.opt_records = 2}); }));
  CHECK(ends_with([](in, const bytes&) { // what a web server says
    bytes text;
    for (const char c : std::string_view("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n"))
      text.push_back(static_cast<std::byte>(c));
    text.resize(2000, std::byte{'x'});
    text.resize(20'000, std::byte{'x'});
    return text;
  }));
}

TEST_CASE("dns stream: a late answer to a question that was given up is dropped, and one that is "
          "given up before it left is not sent") {
  bench b;
  stream_question stays("stays.example", dns::type_a);
  std::optional<stream_question> unsent(std::in_place, "unsent.example", dns::type_a);
  std::optional<stream_question> gone(std::in_place, "gone.example", dns::type_a);
  b.line.ask(*unsent);
  b.line.ask(*gone);
  b.line.ask(stays);
  unsent.reset();
  const auto sent = b.sent();
  REQUIRE(sent.size() == 2);
  gone.reset();
  CHECK(feed(b.line, answer(sent[0])));
  CHECK(!stays.answer().has_value());
  CHECK(feed(b.line, answer(sent[1], {.address = 9})));
  CHECK_EQ(address_in(stays), 9u);
  CHECK(feed(b.line, answer(sent[1], {.address = 10}))); // said twice: the first counts
  CHECK_EQ(address_in(stays), 9u);
}

TEST_CASE("dns stream: an answer that is longer than the room is skipped, its question gets a "
          "truncated one, and the next is read") {
  for (const std::size_t piece : {1u, 7u, 512u, 5000u}) {
    for (const std::size_t padding : {439u, 440u, 441u, 442u, 3000u}) {
      bench b(carrier::encrypted, question_stream::least_room);
      stream_question large("large.example", dns::type_a), next("next.example", dns::type_a);
      b.line.ask(large);
      b.line.ask(next);
      const auto sent = b.sent();
      const bytes first = answer(sent.at(0), {.address = 5, .padding = padding});
      CHECK(feed(b.line, together({first, answer(sent.at(1), {.address = 6})}), piece));
      REQUIRE(large.answer().has_value());
      CHECK_EQ(large.answer()->truncated, first.size() > b.incoming.size());
      CHECK_EQ(large.answer()->count, large.answer()->truncated ? 0 : 1);
      CHECK_EQ(address_in(next), 6u);
    }
  }
}

TEST_CASE("dns stream: an answer that is longer than the room ends the stream too when its ID or "
          "its question is another one") {
  const std::string label(63, 'x');
  const std::string longest = label + "." + label + "." + label + "." + std::string(61, 'y');
  for (const std::string& host : {std::string("a.example"), longest}) {
    for (const std::size_t piece : {1u, 5000u}) {
      const auto goes_on = [&](unsigned later, bool other_host, std::uint16_t type) {
        bench b(carrier::encrypted, question_stream::least_room);
        stream_question q(host, dns::type_a);
        b.line.ask(q);
        const auto sent = b.sent();
        dns::name of = sent.at(0).what.qname;
        if (other_host)
          of.bytes[of.size - 2] ^= 1; // its last letter
        const bool good = feed(b.line,
                               answer(static_cast<std::uint16_t>(sent[0].head.id + later), of, type,
                                      {.padding = 3000}),
                               piece);
        CHECK_EQ(q.answer().has_value(), good);
        return good;
      };
      CHECK(goes_on(0, false, dns::type_a));
      CHECK(!goes_on(1, false, dns::type_a));
      CHECK(!goes_on(0, true, dns::type_a));
      CHECK(!goes_on(0, false, dns::type_aaaa));
    }
  }
}

TEST_CASE("dns stream: an answer with too many CNAMEs, or a loop of them, fails its own question, "
          "and the stream goes on") {
  for (const auto& [links, in_a_loop, followed] : {std::tuple{11u, false, true},
                                                   {16u, false, true},
                                                   {17u, false, false},
                                                   {40u, false, false},
                                                   {1u, true, false},
                                                   {2u, true, false},
                                                   {17u, true, false}}) {
    bench b;
    stream_question q("a.example", dns::type_a), next("next.example", dns::type_a);
    b.line.ask(q);
    b.line.ask(next);
    const auto sent = b.sent();
    CHECK(feed(b.line,
               together({answer(sent.at(0), {.address = 5, .links = links, .in_a_loop = in_a_loop}),
                         answer(sent.at(1), {.address = 6})})));
    REQUIRE(q.answer().has_value());
    CHECK(q.answer()->code == (followed ? dns::rcode::no_error : dns::rcode::server_failure));
    CHECK_EQ(q.answer()->count, followed ? 1 : 0);
    CHECK_EQ(address_in(next), 6u);
  }
}

TEST_CASE("dns stream: an answer's padding may be of any bytes") {
  for (const unsigned value : {0u, 1u, 0x0cu, 0xffu}) {
    bench b;
    stream_question q("a.example", dns::type_a);
    b.line.ask(q);
    CHECK(feed(b.line, answer(b.sent().at(0), {.address = 5,
                                               .padding = 400,
                                               .padded_with = static_cast<std::byte>(value)})));
    CHECK_EQ(address_in(q), 5u);
  }
}

TEST_CASE("dns stream: the server's own word that it was cut short is told") {
  bench b;
  stream_question q("a.example", dns::type_a);
  b.line.ask(q);
  CHECK(feed(b.line, answer(b.sent().at(0), {.truncated = true})));
  REQUIRE(q.answer().has_value());
  CHECK(q.answer()->truncated);
}

TEST_CASE("dns stream: an answer without the question in it is matched by its ID, for its code "
          "alone") {
  bench b;
  stream_question a("a.example", dns::type_a), c("c.example", dns::type_a);
  b.line.ask(a);
  b.line.ask(c);
  const auto sent = b.sent();
  CHECK(feed(b.line, answer(sent.at(0), {.code = 1, .opt_records = 0, .with_question = false})));
  REQUIRE(a.answer().has_value());
  CHECK(a.answer()->code == dns::rcode::format_error);
  CHECK(feed(b.line, answer(sent.at(1), {.with_question = false})));
  REQUIRE(c.answer().has_value());
  CHECK(c.answer()->code == dns::rcode::server_failure); // "no error" of what?
  b.line.ask(c);
  CHECK(feed(b.line, answer(b.sent().at(0), {.code = 3, .with_question = false})));
  REQUIRE(c.answer().has_value());
  CHECK(c.answer()->code == dns::rcode::server_failure); // nor "no such name": which one?
}

TEST_CASE("dns stream: the upper half of the code in the OPT record counts") {
  for (const auto& [sent_code, told] :
       {std::pair{0x000, 0}, {0x003, 3}, {0x010, 16}, {0x013, 19}, {0x0ff, 255}, {0xff0, 255}}) {
    bench b;
    stream_question q("a.example", dns::type_a);
    b.line.ask(q);
    CHECK(feed(b.line, answer(b.sent().at(0), {.code = static_cast<std::uint16_t>(sent_code)})));
    REQUIRE(q.answer().has_value());
    CHECK_EQ(static_cast<int>(q.answer()->code), told);
  }
}

TEST_CASE("dns stream: no two open questions have one ID, also when the IDs begin anew") {
  bench b;
  stream_question slow("slow.example", dns::type_a);
  b.line.ask(slow);
  const auto first = b.sent();
  const std::uint16_t taken = first.at(0).head.id;
  stream_question q("q.example", dns::type_a);
  for (unsigned i = 1; i <= 65'537; ++i) {
    b.line.ask(q);
    const auto sent = b.sent();
    REQUIRE(sent.at(0).head.id != taken);
    if (i == 65'536)
      REQUIRE(sent[0].head.id == static_cast<std::uint16_t>(taken + 1)); // past the open one
    REQUIRE(feed(b.line, answer(sent[0], {.address = i})));
    REQUIRE(address_in(q) == i);
  }
  CHECK(feed(b.line, answer(first[0], {.address = 1})));
  CHECK_EQ(address_in(slow), 1u);
}

TEST_CASE("dns stream: the questions of a stream that ended are asked on the next") {
  stream_question a("a.example", dns::type_a), c("c.example", dns::type_a);
  {
    bench b;
    b.line.ask(a);
    CHECK(b.sent().size() == 1);
    b.line.ask(c);
    CHECK(a.is_open() && c.is_open());
  }
  CHECK(!a.is_open() && !c.is_open());
  bench b(carrier::encrypted, 2048, 7);
  b.line.ask(a);
  b.line.ask(c);
  const auto sent = b.sent();
  REQUIRE(sent.size() == 2);
  CHECK(feed(b.line, together({answer(sent[0], {.address = 1}), answer(sent[1], {.address = 2})})));
  CHECK_EQ(address_in(a), 1u);
  CHECK_EQ(address_in(c), 2u);
  b.line.ask(a);
  CHECK(!a.answer().has_value()); // asked again, it has no answer until there is a new one
}

TEST_CASE("dns stream: a text that is no name, and a type without addresses, are refused") {
  const auto refused = [](const auto& host, std::uint16_t type) {
    try {
      const stream_question q(host, type);
      return false;
    } catch (const invalid_argument& e) {
      return e.is(errc::invalid_argument);
    }
  };
  using text = std::string_view;
  CHECK(!refused(text("a.example"), dns::type_aaaa));
  CHECK(refused(text(""), dns::type_a));
  CHECK(refused(text("two..dots"), dns::type_a));
  CHECK(refused(text("0123456789012345678901234567890123456789012345678901234567890123"),
                dns::type_a));
  CHECK(refused(text("a.example"), dns::type_txt));
  dns::name host;
  CHECK(refused(host, dns::type_a)); // nobody has filled it
  CHECK(host.assign("a.example"));
  CHECK(!refused(host, dns::type_a));
  CHECK(refused(host, dns::type_txt));
}

TEST_CASE("dns edns: an OPT record with a name of its own, or one that is not whole, is no "
          "answer") {
  dns::name host, root;
  CHECK(host.assign("a.example"));
  root.size = 1;
  const auto told = [&](const dns::name& of_opt, std::size_t left_out) {
    std::array<std::byte, 200> room{};
    dns::writer w(room);
    w.write_header({7, dns::flag_qr, 1, 0, 0, 1});
    w.write_question(host, dns::type_a, dns::class_in);
    w.write_record(of_opt, dns::type_opt, 1232, 0, bytes(5, std::byte{0xff}));
    // As a heap block of its own size, so that ASan sees a read past it.
    const bytes exact(room.begin(),
                      room.begin() + static_cast<std::ptrdiff_t>(w.size() - left_out));
    return dns::parse_edns_response(exact, 7, host, dns::type_a).has_value();
  };
  CHECK(told(root, 0));
  CHECK(!told(host, 0));
  CHECK(!told(root, 1));
  CHECK(!told(root, 10));
}

TEST_CASE("dns edns: a question over UDP says how long an answer may be, and no option") {
  dns::name host;
  CHECK(host.assign("a.example"));
  std::array<std::byte, dns::largest_question> out;
  const std::size_t size = dns::build_question(out, 7, host, dns::type_a, {});
  REQUIRE(size == 12 + 11 + 4 + 11);
  const auto message = std::span<const std::byte>(out).first(size);
  CHECK_EQ(load_be16(message.data() + 10), 1); // one additional record
  CHECK_EQ(load_be16(message.data() + 28), dns::type_opt);
  CHECK_EQ(load_be16(message.data() + 30), 1232);
  CHECK_EQ(load_be32(message.data() + 32), 0u);
  CHECK_EQ(load_be16(message.data() + 36), 0);
  CHECK_EQ(dns::build_question(std::span(out).first(size - 1), 7, host, dns::type_a, {}), 0u);
  // Less than 512 means 512 (RFC 6891 6.2.3), so it is said so.
  CHECK(dns::build_question(out, 7, host, dns::type_a, {.answer_size = 100}) == size);
  CHECK_EQ(load_be16(message.data() + 30), 512);
}
