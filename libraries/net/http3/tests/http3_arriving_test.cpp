// The time that an HTTP/3 server connection gives a request to arrive (expire_arriving), over
// quic's in-memory harness against a scripted client: what is timed and from when, and that a late
// request is answered once and holds nothing.
#include <string>
#include <vector>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

constexpr h3::arrival_limits limits{.head = vtr::time::seconds(10), .body = vtr::time::seconds(30)};
const vtr::time::instant start = vtr::time::instant{} + vtr::time::seconds(1000);
vtr::time::instant after(int seconds) { return start + vtr::time::seconds(seconds); }

std::vector<std::byte> post(fixture& fx, stream_id id) {
  return fx.headers(
      id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/up"}});
}

} // namespace

TEST_CASE("http3 arriving: the head has its time, and then the body has its own") {
  fixture fx;
  REQUIRE(fx.start());
  CHECK(fx.server->expire_arriving(start, limits).next == vtr::time::instant::max());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const auto head = post(fx, id);
  fx.send(id, std::vector<std::byte>(head.begin(), head.begin() + 5));
  fx.settle();
  CHECK(fx.server->expire_arriving(start, limits).next == after(10));
  CHECK(fx.server->expire_arriving(after(9), limits).next == after(10)); // it does not move
  fx.send(id, std::vector<std::byte>(head.begin() + 5, head.end()));
  fx.settle();
  CHECK(fx.server->expire_arriving(after(9), limits).next == after(39));
  fx.send(id, frame(h3::frame_type::data, text("a part"))); // nor does an octet move it
  fx.settle();
  const h3::late_sweep before = fx.server->expire_arriving(after(38), limits);
  CHECK_EQ(before.expired, 0u);
  CHECK(before.next == after(39));
  const h3::late_sweep late = fx.server->expire_arriving(after(39), limits);
  CHECK_EQ(late.expired, 1u);
  CHECK(late.next == vtr::time::instant::max());
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).status, std::string("408"));
  CHECK_EQ(fx.server->expire_arriving(after(99), limits).expired, 0u); // once
  CHECK(fx.offered.empty());
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 arriving: a request that is whole, and a body that its handler reads, have no "
          "deadline") {
  for (const bool pulled : {false, true}) {
    h3::config cfg;
    cfg.offer_heads = pulled;
    fixture fx(cfg);
    REQUIRE(fx.start());
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, cat({post(fx, id), frame(h3::frame_type::data, text("a part"))}), !pulled);
    REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
    const h3::late_sweep sweep = fx.server->expire_arriving(start, limits);
    CHECK(sweep.next == vtr::time::instant::max());
    CHECK_EQ(fx.server->expire_arriving(after(99), limits).expired, 0u);
    CHECK(fx.server->respond(id, 200, {}, {}));
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(fx.read_response(id).status, std::string("200"));
  }
}

TEST_CASE("http3 arriving: a client that waits for 100 (Continue) has a body's whole time once it "
          "has that, beside a stall deadline too") {
  constexpr vtr::time::duration stall = vtr::time::seconds(5);
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) { (void)fx.server->respond(id, 200, {}, {}); };
  const auto sweep = [&](vtr::time::instant now) {
    (void)fx.server->expire_stalled(now, stall);
    return fx.server->expire_arriving(now, limits);
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  std::vector<h3::late_sweep> seen;
  fx.send(id, fx.headers(id, {{":method", "POST"},
                              {":scheme", "https"},
                              {":authority", "x"},
                              {":path", "/up"},
                              {"expect", "100-continue"}}));
  // Each turn of the server in which its 100 is not acknowledged yet, and those after it.
  REQUIRE(fx.run([&] {
    seen.push_back(sweep(start));
    return fx.net.server.unacknowledged(id) != 0;
  }));
  fx.settle();
  for (const h3::late_sweep& one : seen)
    CHECK_EQ(one.expired, 0u);
  CHECK(sweep(after(1)).next == after(31));
  CHECK_EQ(sweep(after(30)).expired, 0u);
  fx.send(id, frame(h3::frame_type::data, text("a body")), true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.offered.size(), 1u);
}

TEST_CASE("http3 arriving: a request whose trailers came and whose end did not is late with its "
          "body") {
  fixture fx;
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, cat({post(fx, id), frame(h3::frame_type::data, text("a body"))}));
  fx.settle();
  CHECK(fx.server->expire_arriving(start, limits).next == after(30));
  fx.send(id, fx.headers(id, {{"x-trailer", "came"}}));
  fx.settle();
  REQUIRE(fx.offered.empty());
  CHECK(fx.server->expire_arriving(after(20), limits).next == after(30));
  CHECK_EQ(fx.server->expire_arriving(after(30), limits).expired, 1u);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).status, std::string("408"));
}

TEST_CASE("http3 arriving: the earliest deadline of several is told, and the others go on") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) { (void)fx.server->respond(id, 200, {}, {}); };
  const stream_id first = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(first, post(fx, first));
  fx.settle();
  CHECK(fx.server->expire_arriving(start, limits).next == after(30));
  const stream_id second = fx.open(vtr::quic::stream_kind::bidi);
  const auto head = post(fx, second);
  fx.send(second, std::vector<std::byte>(head.begin(), head.begin() + 5));
  fx.settle();
  CHECK(fx.server->expire_arriving(after(5), limits).next == after(15));
  const h3::late_sweep late = fx.server->expire_arriving(after(16), limits);
  CHECK_EQ(late.expired, 1u);
  CHECK(late.next == after(30));
  fx.send(first, {}, true);
  REQUIRE(fx.run([&] { return fx.fin[first] && fx.fin[second]; }));
  CHECK_EQ(fx.read_response(first).status, std::string("200"));
  CHECK_EQ(fx.read_response(second).status, std::string("408"));
}

TEST_CASE("http3 arriving: a head that waits for QPACK's encoder stream is late too, and gives its "
          "blocked place back") {
  // One blocked stream at most: a second one would close the connection were the place kept.
  fixture fx(h3::config{.qpack_blocked_streams = 1});
  REQUIRE(fx.start());
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
  // With a stall deadline an answered request's record stays until its client has all of it.
  (void)fx.server->expire_stalled(start, vtr::time::minutes(5));
  for (int i = 0; i < 2; ++i) {
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    const std::string value = "inserted " + std::to_string(i);
    std::vector<std::byte> ins;
    fx.send(id, frame(h3::frame_type::headers, fx.section(id,
                                                          {{":method", "GET"},
                                                           {":scheme", "https"},
                                                           {":authority", "x"},
                                                           {":path", "/"},
                                                           {"x-inserted", value}},
                                                          &ins)));
    fx.settle();
    REQUIRE(fx.server->statistics().blocked == static_cast<std::uint64_t>(i) + 1);
    CHECK(fx.server->expire_arriving(after(i * 20), limits).next == after(i * 20 + 10));
    CHECK_EQ(fx.server->expire_arriving(after(i * 20 + 10), limits).expired, 1u);
    fx.send(fx.encoder_stream, ins); // on its way already, and too late: nothing is decoded
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(fx.read_response(id).status, std::string("408"));
  }
  fx.settle();
  CHECK(fx.offered.empty());
  CHECK(!fx.server->closed());
}
