// EDNS(0) over UDP (RFC 6891): which questions have an OPT record, and what a lookup does with
// servers that know it, that say they do not, that say nothing, or that say so late. Each case
// runs with a port for each question (with_edns) and over shared ports (machine_resolver).
#include "crowd.hpp"

#include <vtr/dns/edns.hpp>

using namespace crowds;

namespace {

// How the server of a case replies to one packet.
struct says {
  enum class what : std::uint8_t {
    silence,
    answer,      // with an OPT record if it was asked with one, and whole if that has room
    old_error,   // a format error, as a server without EDNS says it
    known_error, // one with an OPT record: the question itself is not liked
    bare_error,  // one without the question
    unimplemented,
    refusal,
    loop,        // a CNAME from the name to itself
    bad_version, // "no error" in the header, and BADVERS with the OPT record
  } kind;
  duration after = milliseconds(1);
};
using enum says::what;

struct packet {
  std::uint16_t id, port, room; // the size in its OPT record, 0 without one
  duration at;
};

using own_resolver = dns::resolver<dns::with_edns<scripted_sockets>, exec::executor, 0>;

struct lab {
  // `react` gets each packet that comes, and its number from 0.
  lab(bool shared, std::function<says(const packet&, std::size_t)> how, std::uint32_t buffer = 2048)
      : over_shared(shared), react(std::move(how)), answers(buffer) {
    world.names.take_servers(std::span(&nobody, 1));
    own.set_servers(std::span(&nobody, 1));
    world.bench.start("edns server", serve(*this));
  }
  static task<void> serve(lab& in) {
    auto socket = sim::legacy::datagram_socket::bind(in.world.bench.network(), nobody);
    REQUIRE(socket);
    const auto closing = in.world.bench.closing();
    while (!closing.requested()) {
      const auto got = co_await socket->receive_from(in.world.buffers.try_acquire(), closing);
      if (!got.status)
        continue;
      dns::reader read(got.buffer.bytes());
      const auto header = read.read_header();
      dns::reader::question of;
      REQUIRE(header && read.read_question(of));
      dns::reader::record opt;
      REQUIRE(header->arcount <= 1);
      if (header->arcount == 1)
        REQUIRE(read.read_record(opt) && opt.type == dns::type_opt);
      REQUIRE(read.offset() == got.buffer.bytes().size());
      in.packets.push_back({header->id, got.status->source.port(), opt.rclass,
                            in.world.bench.loop.now() - in.began});
      const says how = in.react(in.packets.back(), in.packets.size() - 1);
      if (how.kind != silence)
        in.world.bench.loop.spawn(
            reply(in, *socket, how, in.packets.back(), of, got.status->source));
    }
  }
  static task<void> reply(lab& in, sim::legacy::datagram_socket& socket, says how, packet to,
                          dns::reader::question of, io::ipv4_endpoint back) {
    co_await io::pause_until(in.world.bench.loop, in.world.bench.loop.now() + how.after,
                             in.world.bench.closing());
    if (in.world.bench.closing().requested())
      co_return;
    auto out = in.world.buffers.try_acquire();
    dns::writer w(out.spare());
    // An answer of 600 bytes and more: beside the address, a record that fills it up.
    const bool fits = to.room >= 700, whole = how.kind == answer && fits;
    const bool with_opt =
        how.kind == known_error || how.kind == bad_version || (how.kind == answer && to.room != 0);
    const bool bare = how.kind == bare_error;
    const bool is_loop = how.kind == loop;
    const std::uint16_t code = how.kind == answer || how.kind == bad_version || is_loop ? 0
                               : how.kind == unimplemented                              ? 4
                               : how.kind == refusal                                    ? 5
                                                                                        : 1;
    const std::uint16_t cut = how.kind == answer && !fits ? dns::flag_tc : 0;
    w.write_header({to.id, static_cast<std::uint16_t>(0x8180 | cut | code),
                    static_cast<std::uint16_t>(bare ? 0 : 1),
                    static_cast<std::uint16_t>(whole     ? 2
                                               : is_loop ? 1
                                                         : 0),
                    0, static_cast<std::uint16_t>(with_opt ? 1 : 0)});
    if (!bare)
      w.write_question(of.qname, of.type, of.qclass);
    if (is_loop)
      w.write_record(of.qname, dns::type_cname, dns::class_in, 60,
                     std::as_bytes(std::span(of.qname.bytes).first(of.qname.size)));
    if (whole) {
      w.write_record(of.qname, dns::type_a, dns::class_in, 60,
                     std::array{std::byte{192}, std::byte{0}, std::byte{2}, std::byte{7}});
      w.write_record(of.qname, dns::type_txt, dns::class_in, 60, std::array<std::byte, 600>{});
    }
    dns::name root;
    root.size = 1;
    if (with_opt)
      w.write_record(root, dns::type_opt, 4096,
                     how.kind == bad_version ? std::uint32_t{1} << 24 : 0, {});
    REQUIRE(w.ok());
    out.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await socket.send_to(std::move(out), back);
  }

  static task<void> look(lab& in, dns::result& found) {
    in.began = in.world.bench.loop.now();
    if (in.over_shared)
      found = co_await in.world.names.resolve("a.example", dns::family::ipv4);
    else
      found = co_await in.own.resolve("a.example", dns::family::ipv4);
    in.took = in.world.bench.loop.now() - in.began;
  }
  dns::result ask() {
    dns::result found;
    world.run(look(*this, found));
    return found;
  }

  bool over_shared;
  std::function<says(const packet&, std::size_t)> react;
  std::vector<packet> packets;
  instant began{};
  duration took{};
  crowd world;
  paged_buffer_pool<> answers;
  dns::with_edns<scripted_sockets> sockets{{&world.bench.network(), &world.sockets}};
  own_resolver own{sockets, world.bench.loop, answers, {.seed = {5, 6}}};
};

// A question with an OPT record, and any other.
says to_first(const packet& to, says one, says other) { return to.room != 0 ? one : other; }

bool about(duration found, duration at) { return found >= at && found < at + milliseconds(20); }

} // namespace

TEST_CASE("dns edns: an answer of more than 512 bytes comes in one packet") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet&, std::size_t) { return says{answer}; });
    const auto found = in.ask();
    CHECK(found.code == status::ok);
    CHECK(found.v4(0) == address);
    REQUIRE(in.packets.size() == 1);
    CHECK_EQ(in.packets[0].room, 1232);
    CHECK_EQ(in.world.tcp.connects, 0u);
  }
}

TEST_CASE("dns edns: no larger answer is asked for than the buffer holds") {
  for (const auto& [buffer, room] :
       {std::pair{512u, 512}, {900u, 900}, {1232u, 1232}, {1300u, 1232}}) {
    lab in(false, [](const packet&, std::size_t) { return says{answer}; }, buffer);
    (void)in.ask();
    REQUIRE(!in.packets.empty());
    CHECK(in.packets[0].room >= room); // the pool may have rounded it up
    CHECK(in.packets[0].room <= 1232);
    CHECK(in.packets[0].room <= in.answers.try_acquire().capacity());
  }
}

TEST_CASE("dns edns: a server that says it does not know the record is asked at once without") {
  for (const bool shared : {false, true}) {
    for (const auto kind : {old_error, unimplemented}) {
      // Its answer is then over 512 bytes, cut short, and fetched over TCP by the shared one.
      lab in(shared, [&](const packet& to, std::size_t) { return to_first(to, {kind}, {answer}); });
      const auto found = in.ask();
      CHECK(found.code == (shared ? status::ok : status::server_failure));
      REQUIRE(in.packets.size() == 2);
      CHECK_EQ(in.packets[0].room, 1232);
      CHECK_EQ(in.packets[1].room, 0);
      CHECK(in.packets[1].at < milliseconds(20));
      CHECK(in.packets[1].id != in.packets[0].id); // the first was answered
    }
  }
}

TEST_CASE("dns edns: a server that never gives another word than that is asked twice") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet&, std::size_t) { return says{old_error}; });
    CHECK(in.ask().code == status::server_failure);
    CHECK_EQ(in.packets.size(), 2u);
    CHECK(in.took < milliseconds(50));
  }
}

TEST_CASE("dns edns: a server that says nothing to the record is asked again without, by the same "
          "ID and port") {
  for (const bool shared : {false, true}) {
    lab in(shared,
           [](const packet& to, std::size_t) { return to_first(to, {silence}, {refusal}); });
    CHECK(in.ask().code == status::server_failure);
    REQUIRE(in.packets.size() == 2);
    CHECK_EQ(in.packets[1].room, 0);
    CHECK_EQ(in.packets[1].id, in.packets[0].id);
    CHECK_EQ(in.packets[1].port, in.packets[0].port);
    CHECK(about(in.packets[1].at, seconds(2)));
  }
}

TEST_CASE("dns edns: an answer to the first packet counts after the second has left") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet& to, std::size_t) {
      return to_first(to, {answer, seconds(3)}, {silence});
    });
    CHECK(in.ask().code == status::ok);
    CHECK_EQ(in.packets.size(), 2u);
    CHECK(about(in.took, seconds(3)));
  }
}

TEST_CASE("dns edns: a late word that the first packet was not understood does not end the wait "
          "for the answer to the second") {
  for (const bool shared : {false, true}) {
    for (const auto kind : {old_error, unimplemented}) {
      lab in(shared, [&](const packet& to, std::size_t) {
        return to_first(to, {kind, milliseconds(2500)}, {refusal, seconds(3)});
      });
      CHECK(in.ask().code == status::server_failure);
      CHECK_EQ(in.packets.size(), 2u);
      CHECK(about(in.took, seconds(5))); // when the second was answered
    }
  }
}

TEST_CASE("dns edns: a format error from a server that knows the record is a failure, and is not "
          "asked about again") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet&, std::size_t) { return says{known_error}; });
    CHECK(in.ask().code == status::server_failure);
    CHECK_EQ(in.packets.size(), 1u);
  }
}

TEST_CASE("dns edns: an answer that is a loop of CNAMEs fails the lookup at once") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet&, std::size_t) { return says{loop}; });
    CHECK(in.ask().code == status::server_failure);
    CHECK_EQ(in.packets.size(), 1u);
    CHECK(in.took < milliseconds(50));
  }
}

TEST_CASE("dns edns: BADVERS is a failure, and not the word that there is no address") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet&, std::size_t) { return says{bad_version}; });
    CHECK(in.ask().code == status::server_failure);
    CHECK_EQ(in.packets.size(), 1u);
  }
}

TEST_CASE("dns edns: an error without the question in it is not believed over UDP") {
  for (const bool shared : {false, true}) {
    lab in(shared,
           [](const packet& to, std::size_t) { return to_first(to, {bare_error}, {refusal}); });
    CHECK(in.ask().code == status::server_failure);
    CHECK_EQ(in.packets.size(), 2u);
    CHECK(about(in.took, seconds(2))); // as if it had been silent
  }
}

TEST_CASE("dns edns: a server is sent three packets at most, one of them with the record") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet&, std::size_t) { return says{silence}; });
    CHECK(in.ask().code == status::timed_out);
    REQUIRE(in.packets.size() == 3);
    CHECK_EQ(in.packets[0].room, 1232);
    CHECK_EQ(in.packets[1].room, 0);
    CHECK_EQ(in.packets[2].room, 0);
    CHECK(about(in.took, seconds(10)));
  }
}

TEST_CASE("dns edns: a server that does not know the record and then says nothing is sent three "
          "packets too") {
  for (const bool shared : {false, true}) {
    lab in(shared,
           [](const packet& to, std::size_t) { return to_first(to, {old_error}, {silence}); });
    (void)in.ask();
    CHECK_EQ(in.packets.size(), 3u);
  }
}

TEST_CASE("dns edns: beside another silent server only a server's first question has the record, "
          "in later rounds too") {
  for (const bool shared : {false, true}) {
    lab in(shared, [](const packet&, std::size_t) { return says{silence}; });
    in.world.script.mode = dns::testing::server_script::reply::silent;
    const std::array both{nobody, server};
    in.world.names.take_servers(both);
    in.own.set_servers(both);
    CHECK(in.ask().code == status::timed_out);
    REQUIRE(in.packets.size() == 3);
    CHECK_EQ(in.packets[0].room, 1232);
    CHECK_EQ(in.packets[1].room, 0);
    CHECK_EQ(in.packets[2].room, 0);
    CHECK(in.packets[1].id != in.packets[0].id); // a question of its own
  }
}
