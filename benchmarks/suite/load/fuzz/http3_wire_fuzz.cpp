// Fuzzes a connection of HTTP/3 as a worker drives it: a server that says whatever the input has,
// on its own streams and on those of requests, ends and resets them in any order, over vtr's QUIC
// with a stand-in for TLS. All of it happens at one moment, so no timer runs.
//
// Each request ends at most once, and with what its stream has, judged a second time from all of
// its bytes in one piece. A connection that ends though the server did not end it has the name of
// the rule that the server broke.
//
// Input: steps of one byte, whose lowest three bits say what is done and the others are a number n,
// and where bytes are said, one with their count and so many. The steps:
//   0  the server says the bytes on its own stream n % 4, and ends it when n has 16
//   1  the server says the bytes on the stream of request n % 8, and ends it when n has 16
//   2  the server resets the stream of request n % 8, with the code n % 4 of `codes`
//   3  the server says a whole right answer on the stream of request n % 8
//   4  the server resets its own stream n % 4
//   5  the program sends another request, if it has under three
//   6  all datagrams arrive: before that both sides only collect what they say
//   7  the server ends the connection, with the code n % 4 of `codes`
// Three requests are sent at the start, and all datagrams arrive at the end.
#include "../http3.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/quic/testing/harness.hpp>

namespace {

using bytes = std::span<const std::byte>;
using harness =
    vtr::quic::testing::basic_harness<vtr::quic::connection_storage<24, 8192, 4096, 64>>;
using vtr::quic::testing::dir;

constexpr std::size_t at_once = 3;
constexpr std::array<std::uint64_t, 4> codes{0x100, 0x102, 0x10b, 0x12345};

enum class fate {
  under_way,
  right,
  wrong_status,
  wrong_content,
  changed,
  malformed,
  cut_off,
  again
};

const load::right_answer hello{.status = 200, .content = "hello"};

// What the bytes of a request's stream are worth. None: they break a rule of the connection.
std::optional<fate> judge(const std::string& says, bool ended) {
  static load::http3_fields fields;
  load::http3_answer one;
  const auto wrong = one.feed(std::as_bytes(std::span(says)), hello, nullptr, fields);
  if (wrong != load::http3_error::no_error)
    return std::nullopt;
  if (one.bad())
    return fate::malformed;
  if (!ended)
    return fate::under_way;
  if (one.in_frame())
    return std::nullopt;
  if (!one.begun())
    return fate::cut_off;
  if (!one.whole())
    return fate::malformed;
  constexpr std::array all{fate::right, fate::wrong_status, fate::wrong_content, fate::changed};
  return all[static_cast<std::size_t>(one.judge(hello))];
}

// The requests, as a carrier has them for the wire (http1.hpp).
struct requests {
  std::vector<load::http3::mark> sent{};
  std::vector<fate> told{}; // of each that ever was sent, whose stream is four times its number

  std::size_t count() const { return sent.size(); }
  load::http3::mark& mark_of(std::size_t i) { return sent[i]; }
  void end(std::size_t i, fate how) {
    if (i >= sent.size() || told[sent[i].stream / 4] != fate::under_way)
      __builtin_trap();
    told[sent[i].stream / 4] = how;
    sent.erase(sent.begin() + static_cast<std::ptrdiff_t>(i));
  }
  void ended(std::size_t i, load::verdict what, std::uint16_t) {
    constexpr std::array all{fate::right, fate::wrong_status, fate::wrong_content, fate::changed};
    end(i, all[static_cast<std::size_t>(what)]);
  }
  void malformed(std::size_t i) { end(i, fate::malformed); }
  void refused(std::size_t i) { end(i, fate::again); }
  void cut_off(std::size_t i, std::string_view) { end(i, fate::cut_off); }
};

// What the server has said on one stream.
struct said {
  std::string bytes{};
  bool ended = false, reset = false;
};

class world {
public:
  world()
      : link({.link = {.latency = {}}}), shared(page(), hello, at_once), wire(shared),
        end{.connection = &link.client,
            .loop = &net.loop(),
            .from = link.server_addr,
            .requests_held = at_once + 2} {
    link.now = net.loop().now();
    if (!link.handshake() || link.now != net.loop().now())
      __builtin_trap();
    wire.begin(end);
    own[0] = link.server.open_stream(vtr::quic::stream_kind::uni).value();
  }

  void say(std::uint64_t stream, said& on, std::string_view what, bool last) {
    if (on.ended || on.reset)
      return;
    using how = vtr::io::write_option;
    const auto took = link.server.write(stream, std::as_bytes(std::span(what)),
                                        last ? how::flush_and_shutdown_write : how::flush);
    if (!took)
      return;
    on.bytes += what.substr(0, *took);
    on.ended = last && *took == what.size();
  }
  // Both sides, until neither has anything to say.
  void arrive() {
    for (bool any = true; any;) {
      any = false;
      const std::size_t before = asked.count();
      asked.sent.resize(before + wants);
      const auto next = wire.fill(
          wants, [&](std::size_t i) -> load::http3::mark& { return asked.sent[before + i]; },
          before);
      asked.sent.resize(before + next.requests);
      asked.told.resize(asked.told.size() + next.requests, fate::under_way);
      wants -= next.requests;
      if (!next.bytes.empty()) {
        any = true;
        link.inject(dir::to_server, next.bytes);
      }
      hear();
      const auto back = link.server.send(room, link.now);
      if (back.size != 0) {
        any = true;
        const auto piece = std::make_unique<std::byte[]>(back.size);
        std::copy_n(room.begin(), back.size, piece.get());
        (void)wire.feed(std::span(piece.get(), back.size), false, asked);
      }
      if (++turns > 5000)
        __builtin_trap();
    }
  }
  void check() const {
    if (wire.over()) {
      if (!server_ended && wire.broke().empty())
        __builtin_trap();
      return;
    }
    for (std::size_t i = 0; i < asked.told.size() && i < answers.size(); ++i) {
      if (answers[i].reset) // what came before may or may not have been read
        continue;
      const auto wanted = judge(answers[i].bytes, answers[i].ended);
      if (!wanted || *wanted != asked.told[i])
        __builtin_trap();
    }
  }

  vtr::net::testing::made_up_network net{};
  harness link;
  load::http3::common shared;
  load::http3 wire;
  load::quic_end end;
  requests asked{};
  std::size_t wants = at_once;
  std::array<std::optional<std::uint64_t>, 4> own{};
  std::array<said, 4> own_said{};
  std::array<said, 8> answers{};
  bool server_ended = false;

private:
  static load::target page() {
    load::target out;
    out.secure = true;
    out.host = out.authority = "localhost";
    return out;
  }
  // The server reads the requests, so that it can grant other streams.
  void hear() {
    std::array<std::byte, 2048> into;
    vtr::quic::event what;
    while (link.server.poll_event(what)) {
      bool last = false;
      while (what.kind == vtr::quic::event_kind::readable && !last) {
        const auto got = link.server.read(what.stream, into, last);
        if (!got || *got == 0)
          break;
      }
    }
  }

  std::array<std::byte, 1500> room{};
  int turns = 0;
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0 || size > 8192)
    return 0;
  static const std::string answer("\x01\x03\x00\x00\xd9\x00\x05hello", 12);
  const auto all = std::make_unique<world>();
  world& one = *all;
  one.arrive();
  std::span left(data, size);
  while (!left.empty()) {
    const unsigned what = left[0] % 8;
    const unsigned n = left[0] / 8;
    left = left.subspan(1);
    std::string_view says;
    if (what < 2 && !left.empty()) {
      const std::size_t length = std::min<std::size_t>(left[0], left.size() - 1);
      says = {reinterpret_cast<const char*>(left.data()) + 1, length};
      left = left.subspan(1 + length);
    }
    auto& own = one.own[n % 4];
    if (what == 0) {
      if (!own)
        if (const auto stream = one.link.server.open_stream(vtr::quic::stream_kind::uni))
          own = *stream;
      if (own)
        one.say(*own, one.own_said[n % 4], says, (n & 16) != 0);
    } else if (what == 1) {
      one.say(n % 8 * 4, one.answers[n % 8], says, (n & 16) != 0);
    } else if (what == 2) {
      if (one.link.server.reset_stream(n % 8 * 4, codes[n % 4]))
        one.answers[n % 8].reset = true;
    } else if (what == 3) {
      one.say(n % 8 * 4, one.answers[n % 8], answer, true);
    } else if (what == 4) {
      if (own && one.link.server.reset_stream(*own, codes[n % 4]))
        one.own_said[n % 4].reset = true;
    } else if (what == 5) {
      one.wants += one.asked.count() + one.wants < at_once ? 1 : 0;
    } else if (what == 6) {
      one.arrive();
    } else {
      one.link.server.close(codes[n % 4]);
      one.server_ended = true;
    }
  }
  one.arrive();
  one.check();
  return 0;
}
