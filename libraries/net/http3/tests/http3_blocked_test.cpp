// The HTTP/3 server connection's field sections that wait on QPACK's encoder stream (RFC
// 9204 2.1.2) and the Stream Cancellation of a request whose reading is abandoned (2.2.2.2),
// over quic's in-memory harness against a scripted client: a request answered before its
// end cancels its stream, one read whole does not; a blocked head refused its decode
// scratch is answered without keeping its blocked slot; a blocked section takes no scratch
// until its inserts arrived.
#include <algorithm>
#include <string>
#include <vector>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

void use_dynamic_table(fixture& fx) {
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
}

// The Stream Cancellations for `id` on the server's decoder stream.
std::size_t cancellations(const fixture& fx, stream_id id) {
  const auto d = fx.server_stream(h3::stream_type::qpack_decoder);
  if (!d)
    return 0;
  std::byte want[qp::decoder::max_instruction_size];
  const std::size_t n = qp::decoder::stream_cancellation(want, id);
  const auto& got = fx.received.at(*d);
  std::size_t count = 0;
  for (auto at = got.begin() + 1;; at += static_cast<std::ptrdiff_t>(n), ++count) {
    at = std::search(at, got.end(), want, want + n);
    if (at == got.end())
      return count;
  }
}

// A heap that counts its takes and refuses the one numbered `refuse` (counted from 0
// after `armed`).
struct counted_heap {
  bool armed = false;
  std::size_t refuse = ~std::size_t{0};
  std::size_t takes = 0;
};
void* counted_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  auto& h = *static_cast<counted_heap*>(ctx);
  if (h.armed && h.takes++ == h.refuse)
    return nullptr;
  return vtr::alloc::default_take(nullptr, bytes, align);
}
void counted_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  (void)ctx;
  vtr::alloc::default_give(nullptr, block, bytes, align);
}

std::vector<std::byte> post(fixture& fx, stream_id id, std::vector<std::byte>* out_ins) {
  return frame(h3::frame_type::headers, fx.section(id,
                                                   {{":method", "POST"},
                                                    {":scheme", "https"},
                                                    {":authority", "x"},
                                                    {":path", "/up"},
                                                    {"x-inserted", "a value the encoder inserts"}},
                                                   out_ins));
}

} // namespace

TEST_CASE("http3 server: a request answered before its end was read cancels its stream; one "
          "read whole does not") {
  for (const bool early : {false, true}) {
    fixture fx(h3::config{.max_body = 10});
    REQUIRE(fx.start());
    fx.handler = [&](stream_id id) { (void)fx.server->respond(id, 200, {}, text("ok")); };
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id, fx.headers(id, {{":method", "POST"},
                                {":scheme", "https"},
                                {":authority", "x"},
                                {":path", "/up"}}));
    // Past max_body, unended: answered 413 before its trailers, which may reference the
    // table; else a body that fits, ended.
    fx.send(id, frame(h3::frame_type::data, text(early ? "0123456789abc" : "0123")), !early);
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(fx.read_response(id).status, std::string(early ? "413" : "200"));
    if (early)
      fx.send(id, frame(h3::frame_type::data, text("more")), true); // the record then goes
    fx.settle();
    CHECK_EQ(cancellations(fx, id), early ? 1u : 0u); // once
    CHECK(!fx.server->closed());
  }
}

TEST_CASE("http3 server: a request stopped while its trailers wait on QPACK cancels them at "
          "once, and once") {
  // The peer's STOP_SENDING of a request not yet offered: its input is still read to its
  // end, its blocked section dropped and cancelled at the stop, not again when it goes.
  fixture fx;
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const auto head = fx.headers( // static references only: the table is not set up yet
      id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}});
  use_dynamic_table(fx);
  std::vector<std::byte> ins;
  const auto trailers = fx.section(id, {{"x-trailer", "inserted"}}, &ins);
  REQUIRE(!ins.empty());
  fx.send(id, cat({head, frame(h3::frame_type::data, text("body")),
                   frame(h3::frame_type::headers, trailers)}));
  fx.settle();
  REQUIRE(fx.server->statistics().blocked == 1u);
  REQUIRE(fx.net.client.stop_sending(id, h3::code(h3::error_code::request_cancelled)));
  fx.settle();
  CHECK_EQ(cancellations(fx, id), 1u);
  fx.send(fx.encoder_stream, ins);
  fx.send(id, {}, true);
  fx.settle();
  CHECK_EQ(cancellations(fx, id), 1u);
  CHECK(fx.offered.empty());
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 server: a pulled request reset while its trailers wait on QPACK cancels them "
          "at once, kept for its caller, and once") {
  // The peer's RESET_STREAM, then the caller's own reset(): the record stays the caller's
  // until release(), its blocked section dropped and cancelled at the reset, not again at
  // the release.
  for (const bool by_peer : {true, false}) {
    h3::config cfg;
    cfg.offer_heads = true;
    fixture fx(cfg);
    REQUIRE(fx.start());
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    const auto head = fx.headers( // static references only: the table is not set up yet
        id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/up"}});
    use_dynamic_table(fx);
    std::vector<std::byte> ins;
    const auto trailers = fx.section(id, {{"x-trailer", "inserted"}}, &ins);
    REQUIRE(!ins.empty());
    fx.send(id, cat({head, frame(h3::frame_type::data, text("body")),
                     frame(h3::frame_type::headers, trailers)}));
    REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
    fx.settle();
    std::byte piece[64];
    for (int i = 0; i < 8 && fx.server->statistics().blocked == 0; ++i) {
      (void)fx.server->read_body(id, piece); // up to the trailers, which block
      fx.settle();
    }
    REQUIRE(fx.server->statistics().blocked == 1u);
    if (by_peer)
      REQUIRE(fx.net.client.reset_stream(id, h3::code(h3::error_code::request_cancelled)));
    else
      fx.server->reset(id, h3::error_code::request_cancelled);
    fx.settle();
    CHECK(fx.server->request_head(id) != nullptr); // still the caller's
    CHECK_EQ(cancellations(fx, id), 1u);
    fx.send(fx.encoder_stream, ins); // the inserts: nothing left to decode
    fx.settle();
    fx.server->release(id);
    fx.settle();
    CHECK_EQ(cancellations(fx, id), 1u);
    CHECK(!fx.server->closed());
  }
}

TEST_CASE("http3 server: a blocked head refused its decode scratch is answered, its blocked "
          "slot given back") {
  // SETTINGS_QPACK_BLOCKED_STREAMS of 1: a second blocked stream would close the connection
  // were the first's slot kept. Each take after the inserts arrive is refused in turn, once.
  bool unavailable = false;
  for (std::size_t refuse = 0;; ++refuse) {
    REQUIRE(refuse < 32);
    counted_heap heap{.refuse = refuse};
    fixture fx(h3::config{.qpack_blocked_streams = 1});
    fx.memory.take = counted_take;
    fx.memory.give = counted_give;
    fx.memory.ctx = &heap;
    fx.memory.keep_spare = false;
    REQUIRE(fx.start());
    fx.handler = [&](stream_id id) { (void)fx.server->respond(id, 200, {}, {}); };
    use_dynamic_table(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    std::vector<std::byte> ins;
    const auto head = post(fx, id, &ins);
    REQUIRE(!ins.empty());
    fx.send(id, head, true);
    fx.settle();
    REQUIRE(fx.server->statistics().blocked == 1u);
    heap.armed = true;
    fx.send(fx.encoder_stream, ins);
    fx.settle();
    const std::size_t taken = heap.takes;
    heap.armed = false;
    REQUIRE(!fx.server->closed());
    const std::string status = fx.read_response(id).status;
    unavailable = unavailable || status == "503";
    // A second blocked stream, then more inserts: the first's slot was given back, and a
    // retry finds no record left blocked on an emptied section.
    const stream_id second = fx.open(vtr::quic::stream_kind::bidi);
    std::vector<std::byte> more;
    const auto again =
        frame(h3::frame_type::headers, fx.section(second,
                                                  {{":method", "GET"},
                                                   {":scheme", "https"},
                                                   {":authority", "x"},
                                                   {":path", "/again"},
                                                   {"x-second", "another inserted value"}},
                                                  &more));
    REQUIRE(!more.empty());
    fx.send(second, again, true);
    fx.settle();
    CHECK(!fx.server->closed());
    fx.send(fx.encoder_stream, more);
    REQUIRE(fx.run([&] { return fx.fin[second] || fx.server->closed(); }));
    CHECK(!fx.server->closed());
    CHECK_EQ(fx.read_response(second).status, std::string("200"));
    if (taken <= refuse)
      break; // nothing was refused: every take has had its turn
  }
  CHECK(unavailable);
}

TEST_CASE("http3 server: a body kept behind a blocked head, or offered with its head, and refused "
          "its memory costs its request alone, and no octet goes in silence") {
  for (const bool pulled : {false, true}) {
    std::size_t rejected = 0;
    for (std::size_t refuse = 0;; ++refuse) {
      REQUIRE(refuse < 64);
      counted_heap heap{.refuse = refuse};
      h3::config cfg;
      cfg.offer_heads = pulled;
      fixture fx(cfg);
      fx.memory.take = counted_take;
      fx.memory.give = counted_give;
      fx.memory.ctx = &heap;
      fx.memory.keep_spare = false;
      REQUIRE(fx.start());
      std::string body;
      stream_id asked = 0;
      fx.handler = [&](stream_id id) { asked = id; };
      use_dynamic_table(fx);
      const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
      std::vector<std::byte> ins;
      const auto head = post(fx, id, &ins);
      heap.armed = true;
      fx.send(id, cat({head, frame(h3::frame_type::data, text("the whole body"))}), true);
      fx.settle();
      fx.send(fx.encoder_stream, ins);
      fx.settle();
      if (asked == id && fx.server->request_head(id) != nullptr) {
        const auto whole = fx.server->request_body(id);
        body.assign(reinterpret_cast<const char*>(whole.data()), whole.size());
        std::byte piece[5];
        for (int i = 0; pulled && i < 20; ++i) {
          const h3::body_piece got = fx.server->read_body(id, piece);
          body.append(reinterpret_cast<const char*>(piece), got.size);
          if (got.ended || got.failed)
            break;
        }
        CHECK_EQ(body, std::string("the whole body"));
        (void)fx.server->respond(id, 200, {}, {});
      }
      fx.settle();
      const std::size_t taken = heap.takes;
      heap.armed = false;
      REQUIRE(!fx.server->closed());
      CHECK(fx.fin[id] || fx.reset_code.count(id) != 0);
      if (fx.reset_code.count(id) != 0 &&
          fx.reset_code[id] == h3::code(h3::error_code::request_rejected))
        ++rejected;
      if (taken <= refuse)
        break;
    }
    CHECK(rejected >= 2u); // while it was blocked, and once it was not
  }
}

TEST_CASE(
    "http3 server: what came behind blocked trailers and finds no memory ends the read of its "
    "own body, and no other request") {
  std::size_t failed = 0;
  for (std::size_t refuse = 0;; ++refuse) {
    REQUIRE(refuse < 32);
    counted_heap heap{.refuse = refuse};
    h3::config cfg;
    cfg.offer_heads = true;
    fixture fx(cfg);
    fx.memory.take = counted_take;
    fx.memory.give = counted_give;
    fx.memory.ctx = &heap;
    fx.memory.keep_spare = false;
    REQUIRE(fx.start());
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    const auto head = fx.headers( // static references only: the table is not set up yet
        id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/up"}});
    use_dynamic_table(fx);
    std::vector<std::byte> ins;
    const auto trailers = fx.section(id, {{"x-trailer", "inserted"}}, &ins);
    fx.send(id, head);
    REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
    fx.send(id, cat({frame(h3::frame_type::data, text("body")),
                     frame(h3::frame_type::headers, trailers), frame(0x21, text("behind them"))}));
    fx.settle();
    heap.armed = true;
    std::byte piece[256];
    bool gone = false;
    for (int i = 0; i < 4 && !gone; ++i)
      gone = fx.server->read_body(id, piece).failed;
    const std::size_t taken = heap.takes;
    heap.armed = false;
    failed += gone ? 1 : 0;
    REQUIRE(!fx.server->closed());
    fx.server->release(id);
    fx.send(fx.encoder_stream, ins);
    fx.handler = [&](stream_id other) { (void)fx.server->respond(other, 200, {}, {}); };
    const stream_id later = fx.open(vtr::quic::stream_kind::bidi);
    const auto next = post(fx, later, &ins);
    fx.send(fx.encoder_stream, ins);
    fx.send(later, next, true);
    REQUIRE(fx.run([&] { return fx.fin[later]; }));
    CHECK_EQ(fx.read_response(later).status, std::string("200"));
    if (taken <= refuse)
      break;
  }
  CHECK(failed >= 1u);
}

TEST_CASE("http3 server: a blocked section takes no decode scratch until its inserts arrived") {
  // The inserts an octet at a time, each in a STREAM frame of its own: the server takes no
  // more of the heap than a twin with nothing blocked, until the last octet.
  std::size_t takes[2] = {};
  for (const bool blocked : {false, true}) {
    counted_heap heap;
    fixture fx;
    fx.memory.take = counted_take;
    fx.memory.give = counted_give;
    fx.memory.ctx = &heap;
    fx.memory.keep_spare = false;
    REQUIRE(fx.start());
    use_dynamic_table(fx);
    fx.settle();
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    std::vector<std::byte> ins;
    const auto head = post(fx, id, &ins);
    REQUIRE(ins.size() > 4);
    if (blocked) {
      fx.send(id, head, true);
      fx.settle();
      REQUIRE(fx.server->statistics().blocked == 1u);
    }
    heap.armed = true;
    for (std::size_t i = 0; i + 1 < ins.size(); ++i) {
      fx.send(fx.encoder_stream, {ins[i]});
      fx.settle();
    }
    takes[blocked ? 1 : 0] = heap.takes;
    REQUIRE(!fx.server->closed());
  }
  CHECK_EQ(takes[1], takes[0]);
}
