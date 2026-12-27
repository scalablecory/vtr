// The HTTP/3 server connection against what other implementations' suites send it
// (research/protocols/compliance/surveys/rfc9114.md): frames and stream types cut at every
// octet, empty and over-long frames, untyped streams, request streams with empty DATA and
// trailers, blocked sections with data or an end behind them, and a second shutdown.
#include <string>
#include <vector>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

using fields = std::initializer_list<std::pair<std::string_view, std::string_view>>;

// The server's decoder stream after its type octet.
template <class F>
std::vector<std::byte> decoder_instructions(F& fx) {
  const auto d = fx.server_stream(h3::stream_type::qpack_decoder);
  if (!d)
    return {};
  const auto& bytes = fx.received[*d];
  return {bytes.begin() + 1, bytes.end()};
}

// The client's encoder takes the server's dynamic table (4096 octets, 16 blocked streams).
void use_dynamic_table(fixture& fx) {
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
}

std::size_t goaways_sent(fixture& fx) {
  std::size_t n = 0;
  if (const auto c = fx.server_stream(h3::stream_type::control))
    for (const got_frame& f : fx.frames(*c, 1))
      n += f.type == h3::frame_type::goaway ? 1 : 0;
  return n;
}

} // namespace

TEST_CASE("http3 server: a SETTINGS read an octet at a time applies as if whole") {
  fixture fx;
  REQUIRE(fx.start(false));
  const stream_id control = fx.open(vtr::quic::stream_kind::uni);
  // A two-octet capacity and an unknown pair, so a cut falls inside a pair and a varint.
  const auto bytes = cat(
      {varint(h3::stream_type::control),
       frame(h3::frame_type::settings,
             cat({varint(0x01), varint(300), varint(0x21), varint(7), varint(0x07), varint(9)}))});
  fx.trickle(control, bytes);
  REQUIRE(fx.run([&] { return fx.server->peer_settings_received(); }));
  CHECK(!fx.server->closed());
  CHECK_EQ(fx.server->peer_settings().qpack_max_table_capacity, 300u);
  CHECK_EQ(fx.server->peer_settings().qpack_blocked_streams, 9u);
}

TEST_CASE("http3 server: an over-long SETTINGS of unknown pairs is read pair by pair") {
  fixture fx;
  REQUIRE(fx.start(false));
  const stream_id control = fx.open(vtr::quic::stream_kind::uni);
  std::vector<std::byte> pairs;
  for (std::uint64_t i = 0; i < 2000; ++i) { // reserved identifiers 0x1f * N + 0x21
    const auto pair = cat({varint(0x1f * i + 0x21), varint(i)});
    pairs.insert(pairs.end(), pair.begin(), pair.end());
  }
  pairs = cat({pairs, varint(0x01), varint(512)});
  REQUIRE(pairs.size() > 8192); // past the connection's stream buffer: never held whole
  fx.send(control, cat({varint(h3::stream_type::control), frame(h3::frame_type::settings, pairs)}));
  REQUIRE(fx.run([&] { return fx.server->peer_settings_received() || fx.server->closed(); }));
  CHECK(!fx.server->closed());
  CHECK_EQ(fx.server->peer_settings().qpack_max_table_capacity, 512u);
}

TEST_CASE("http3 server: GOAWAY and MAX_PUSH_ID read an octet at a time are applied once") {
  // Each is applied: the frame after it, with a larger identifier, is H3_ID_ERROR.
  const std::uint64_t types[] = {h3::frame_type::goaway, h3::frame_type::max_push_id};
  for (const std::uint64_t type : types) {
    const bool goaway = type == h3::frame_type::goaway;
    for (const bool after : {false, true}) {
      fixture fx;
      REQUIRE(fx.start(false));
      const stream_id control = fx.open(vtr::quic::stream_kind::uni);
      fx.send(control,
              cat({varint(h3::stream_type::control), frame(h3::frame_type::settings, {})}));
      fx.trickle(control, frame(type, varint(goaway ? 400 : 4000))); // two-octet varints
      fx.settle();
      CHECK(!fx.server->closed());
      if (!after)
        continue; // the twin: the trickled frame alone passes
      // A GOAWAY may not grow; a MAX_PUSH_ID may not shrink (RFC 9114 7.2.6, 7.2.7).
      fx.send(control, frame(type, varint(goaway ? 404 : 3999)));
      CHECK(closed_with(fx, h3::error_code::id_error));
    }
  }
}

TEST_CASE("http3 server: GOAWAY, MAX_PUSH_ID and CANCEL_PUSH with no payload are "
          "H3_FRAME_ERROR") {
  const std::uint64_t types[] = {h3::frame_type::goaway, h3::frame_type::max_push_id,
                                 h3::frame_type::cancel_push};
  for (const std::uint64_t type : types) {
    fixture fx;
    REQUIRE(fx.start(false));
    const stream_id control = fx.open(vtr::quic::stream_kind::uni);
    fx.send(control, cat({varint(h3::stream_type::control), frame(h3::frame_type::settings, {}),
                          frame(type, {})}));
    CHECK(closed_with(fx, h3::error_code::frame_error));
  }
}

TEST_CASE("http3 server: a stream type cut across reads is assembled") {
  // A control stream's type in two octets (0x40 0x00: zero, not minimally encoded, 6.2 does
  // not ask for the shortest form), then its SETTINGS.
  {
    fixture fx;
    REQUIRE(fx.start(false));
    const stream_id control = fx.open(vtr::quic::stream_kind::uni);
    fx.trickle(control, {std::byte{0x40}, std::byte{0x00}});
    fx.send(control, frame(h3::frame_type::settings, cat({varint(0x01), varint(64)})));
    REQUIRE(fx.run([&] { return fx.server->peer_settings_received(); }));
    CHECK_EQ(fx.server->peer_settings().qpack_max_table_capacity, 64u);
  }
  // A reserved type in two octets (0x1f * 2 + 0x21 = 0x5f), refused once whole.
  {
    fixture fx;
    REQUIRE(fx.start());
    const stream_id odd = fx.open(vtr::quic::stream_kind::uni);
    fx.trickle(odd, varint(0x5f));
    REQUIRE(fx.run([&] { return fx.stop_code.count(odd) != 0; }));
    CHECK_EQ(fx.stop_code[odd], h3::code(h3::error_code::stream_creation_error));
    CHECK_EQ(fx.server->statistics().refused_streams, 1u);
    CHECK(!fx.server->closed());
  }
}

TEST_CASE("http3 server: a unidirectional stream that ends or is reset before its type is "
          "tolerated") {
  for (const bool reset : {false, true}) {
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    for (int round = 0; round < 6; ++round) { // more than max_streams_uni's 8 less the three
      const auto opened = fx.net.client.open_stream(vtr::quic::stream_kind::uni);
      CHECK_EQ(opened.has_value() ? -1 : round + (reset ? 100 : 0), -1);
      if (!opened)
        break;
      const stream_id id = *opened;
      if (reset)
        (void)fx.net.client.reset_stream(id, 0x101);
      else
        fx.send(id, {}, true);
      fx.settle();
      CHECK(!fx.server->closed());
    }
    const stream_id id = fx.get("/after");
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(fx.read_response(id).body, std::string("/after"));
  }
}

TEST_CASE("http3 server: refused unidirectional streams give their credit back") {
  // An unknown type, refused with STOP_SENDING; the peer ends the stream after it (with
  // FIN, or a reset as RFC 9000 3.5 asks), more rounds than the uni stream limit leaves.
  for (const bool reset : {false, true}) {
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    for (int round = 0; round < 8; ++round) {
      const auto opened = fx.net.client.open_stream(vtr::quic::stream_kind::uni);
      CHECK_EQ(opened.has_value() ? -1 : round + (reset ? 100 : 0), -1);
      if (!opened)
        break;
      const stream_id id = *opened;
      fx.send(id, cat({varint(0x21), text("ignored")}));
      REQUIRE(fx.run([&] { return fx.stop_code.count(id) != 0; }));
      if (reset)
        (void)fx.net.client.reset_stream(id, h3::code(h3::error_code::stream_creation_error));
      else
        fx.send(id, text("more"), true);
      fx.settle();
    }
    CHECK_EQ(fx.server->statistics().refused_streams, 8u);
    const stream_id id = fx.get("/after");
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(fx.read_response(id).body, std::string("/after"));
  }
}

TEST_CASE("http3 server: request streams the peer resets give their credit back") {
  // More rounds than max_streams_bidi (12): each reset stream must be freed for the next.
  for (const bool head : {false, true}) { // reset with nothing sent, or after a cut HEADERS
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    for (int round = 0; round < 16; ++round) {
      const auto opened = fx.net.client.open_stream(vtr::quic::stream_kind::bidi);
      CHECK_EQ(opened.has_value() ? -1 : round + (head ? 100 : 0), -1);
      if (!opened)
        break;
      const stream_id id = *opened;
      if (head) {
        auto part = fx.headers(
            id, {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}});
        part.resize(part.size() / 2);
        fx.send(id, part);
        fx.settle(vtr::time::milliseconds(20));
      }
      (void)fx.net.client.reset_stream(id, h3::code(h3::error_code::request_cancelled));
      fx.settle();
      CHECK(!fx.server->closed());
    }
    const stream_id id = fx.get("/after");
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(fx.read_response(id).body, std::string("/after"));
  }
}

TEST_CASE("http3 server: the peer's QPACK stream reset is H3_CLOSED_CRITICAL_STREAM") {
  for (const bool encoder : {true, false}) {
    for (const bool data : {false, true}) { // reset right after the type, or after data
      fixture fx;
      REQUIRE(fx.start());
      const stream_id id = encoder ? fx.encoder_stream : fx.decoder_stream;
      if (data && encoder) {
        use_dynamic_table(fx);
        fx.settle();
      }
      if (data && !encoder) {
        fx.send(id, {std::byte{0x41}}); // a Stream Cancellation for stream 1: no state to clear
        fx.settle();
      }
      REQUIRE(!fx.server->closed());
      (void)fx.net.client.reset_stream(id, 0x101);
      CHECK(closed_with(fx, h3::error_code::closed_critical_stream));
    }
  }
}

TEST_CASE("http3 server: MAX_PUSH_ID on a request stream is H3_FRAME_UNEXPECTED") {
  fixture fx;
  REQUIRE(fx.start());
  echo_path(fx);
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(
      id,
      cat({fx.headers(
               id, {{":method", "GET"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}}),
           frame(h3::frame_type::max_push_id, varint(4))}),
      true);
  CHECK(closed_with(fx, h3::error_code::frame_unexpected));
}

TEST_CASE("http3 server: two Content-Length values are malformed though the body matches one") {
  for (const bool first : {false, true}) { // the body as long as the second value, or the first
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id,
            cat({fx.headers(id, {{":method", "POST"},
                                 {":scheme", "https"},
                                 {":authority", "x"},
                                 {":path", "/"},
                                 {"content-length", first ? "3" : "2"},
                                 {"content-length", first ? "2" : "3"}}),
                 frame(h3::frame_type::data, text("abc"))}),
            true);
    REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0 || fx.fin[id]; }));
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
    CHECK(fx.offered.empty());
  }
}

TEST_CASE("http3 server: Content-Length or Host given twice with one value is one field") {
  // The refusing side, values that differ, is in http3_connection_test's 4.2 and 4.3.1 table.
  fixture fx;
  REQUIRE(fx.start());
  std::string body, host;
  std::uint64_t length = 0;
  fx.handler = [&](stream_id id) {
    const auto* head = fx.server->request_head(id);
    REQUIRE(head != nullptr);
    body = as_text(fx.server->request_body(id));
    length = head->content_length;
    host = std::string(head->host);
    CHECK(fx.server->respond(id, 204, {}, {}));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          cat({fx.headers(id, {{":method", "POST"},
                               {":scheme", "https"},
                               {":path", "/"},
                               {"host", "h"},
                               {"host", "h"},
                               {"content-length", "2"},
                               {"content-length", "2"}}),
               frame(h3::frame_type::data, text("ab"))}),
          true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(body, std::string("ab"));
  CHECK_EQ(length, 2u);
  CHECK_EQ(host, std::string("h"));
  CHECK_EQ(fx.server->statistics().stream_errors, 0u);
}

TEST_CASE("http3 server: a zero-length DATA frame is accepted and adds nothing") {
  fixture fx;
  REQUIRE(fx.start());
  std::string body = "unset";
  fx.handler = [&](stream_id id) {
    body = as_text(fx.server->request_body(id));
    CHECK(fx.server->respond(id, 204, {}, {}));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          cat({fx.headers(id, {{":method", "POST"},
                               {":scheme", "https"},
                               {":authority", "x"},
                               {":path", "/"},
                               {"content-length", "2"}}),
               frame(h3::frame_type::data, {}), frame(h3::frame_type::data, text("ab")),
               frame(h3::frame_type::data, {})}),
          true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(body, std::string("ab"));
  CHECK_EQ(fx.server->statistics().stream_errors, 0u);
}

TEST_CASE("http3 server: trailers straight after the head, or an empty trailer section, end "
          "the request") {
  for (const bool empty : {false, true}) {
    fixture fx;
    REQUIRE(fx.start());
    std::size_t trailers = 99;
    std::string checksum;
    fx.handler = [&](stream_id id) {
      const auto* head = fx.server->request_head(id);
      REQUIRE(head != nullptr);
      trailers = head->trailers().size();
      for (const vtr::http::field& f : head->trailers())
        if (f.name == "x-checksum")
          checksum = std::string(f.value);
      CHECK(fx.server->respond(id, 204, {}, {}));
    };
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    const auto head = fx.headers(
        id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}});
    // An empty section is its prefix alone: Required Insert Count 0, Delta Base 0.
    const auto tail = empty ? frame(h3::frame_type::headers, {std::byte{0}, std::byte{0}})
                            : fx.headers(id, {{"x-checksum", "abc"}});
    fx.send(id, cat({head, tail}), true);
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    CHECK_EQ(trailers, empty ? 0u : 1u);
    CHECK_EQ(checksum, std::string(empty ? "" : "abc"));
    CHECK_EQ(fx.read_response(id).status, std::string("204"));
  }
}

TEST_CASE("http3 server: DATA short of the Content-Length, then trailers, is H3_MESSAGE_ERROR") {
  for (const char* sent : {"abc", "abcde"}) { // short, and the twin that matches
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id,
            cat({fx.headers(id, {{":method", "POST"},
                                 {":scheme", "https"},
                                 {":authority", "x"},
                                 {":path", "/"},
                                 {"content-length", "5"}}),
                 frame(h3::frame_type::data, text(sent)), fx.headers(id, {{"x-t", "1"}})}),
            true);
    REQUIRE(fx.run([&] { return fx.fin[id] || fx.reset_code.count(id) != 0; }));
    if (std::string_view(sent).size() == 5) {
      CHECK_EQ(fx.read_response(id).status, std::string("200"));
      continue;
    }
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
    CHECK(fx.offered.empty());
  }
}

TEST_CASE("http3 server: a Content-Length in the trailers does not frame the body") {
  fixture fx;
  REQUIRE(fx.start());
  std::string body, trailer;
  fx.handler = [&](stream_id id) {
    const auto* head = fx.server->request_head(id);
    REQUIRE(head != nullptr);
    body = as_text(fx.server->request_body(id));
    for (const vtr::http::field& f : head->trailers())
      if (f.name == "content-length")
        trailer = std::string(f.value);
    CHECK(fx.server->respond(id, 204, {}, {}));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(
      id,
      cat({fx.headers(
               id,
               {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}}),
           frame(h3::frame_type::data, text("abc")), fx.headers(id, {{"content-length", "10"}})}),
      true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(body, std::string("abc"));
  CHECK_EQ(trailer, std::string("10")); // kept as an ordinary trailer field
  CHECK_EQ(fx.server->statistics().stream_errors, 0u);
  CHECK_EQ(fx.read_response(id).status, std::string("204"));
}

TEST_CASE("http3 server: a head blocked on QPACK holds the DATA behind it, in order") {
  fixture fx;
  REQUIRE(fx.start());
  use_dynamic_table(fx);
  std::string body;
  fx.handler = [&](stream_id id) {
    body = as_text(fx.server->request_body(id));
    CHECK(fx.server->respond(id, 204, {}, {}));
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  std::vector<std::byte> ins;
  const auto sec = fx.section(id,
                              {{":method", "POST"},
                               {":scheme", "https"},
                               {":authority", "blocked.example"},
                               {":path", "/b"},
                               {"content-length", "9"}},
                              &ins);
  REQUIRE(!ins.empty());
  fx.send(id, cat({frame(h3::frame_type::headers, sec), frame(h3::frame_type::data, text("one")),
                   frame(h3::frame_type::data, text("two"))}));
  fx.settle();
  fx.send(id, frame(h3::frame_type::data, text("333")), true);
  fx.settle();
  REQUIRE(fx.server->statistics().blocked == 1u);
  CHECK(fx.offered.empty());
  fx.send(fx.encoder_stream, ins);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(body, std::string("onetwo333"));
  CHECK_EQ(fx.read_response(id).status, std::string("204"));
}

TEST_CASE("http3 server: a blocked request whose stream ended has its Content-Length checked "
          "once decoded") {
  for (const char* length : {"4", "3"}) { // wrong, and the twin that matches "abc"
    fixture fx;
    REQUIRE(fx.start());
    use_dynamic_table(fx);
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    std::vector<std::byte> ins;
    const auto sec = fx.section(id,
                                {{":method", "POST"},
                                 {":scheme", "https"},
                                 {":authority", "ended.example"},
                                 {":path", "/e"},
                                 {"content-length", length}},
                                &ins);
    REQUIRE(!ins.empty());
    fx.send(id,
            cat({frame(h3::frame_type::headers, sec), frame(h3::frame_type::data, text("abc"))}),
            true);
    fx.settle();
    REQUIRE(fx.server->statistics().blocked == 1u);
    fx.send(fx.encoder_stream, ins);
    REQUIRE(fx.run([&] { return fx.fin[id] || fx.reset_code.count(id) != 0; }));
    if (std::string_view(length) == "3") {
      CHECK_EQ(fx.read_response(id).body, std::string("/e"));
      continue;
    }
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
    CHECK(fx.offered.empty());
  }
}

TEST_CASE("http3 server: one insert unblocks several streams, each decoded and acknowledged") {
  fixture fx;
  REQUIRE(fx.start());
  use_dynamic_table(fx);
  echo_path(fx);
  // Three sections referencing the same new entry: only the first writes instructions.
  std::vector<std::byte> ins;
  std::vector<stream_id> ids;
  for (const char* path : {"/1", "/2", "/3"}) {
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    std::vector<std::byte> more;
    const auto sec = fx.section(
        id,
        {{":method", "GET"}, {":scheme", "https"}, {":authority", "many.example"}, {":path", path}},
        &more);
    ins.insert(ins.end(), more.begin(), more.end());
    fx.send(id, frame(h3::frame_type::headers, sec), true);
    ids.push_back(id);
  }
  fx.settle();
  REQUIRE(fx.server->statistics().blocked == 3u);
  CHECK(fx.offered.empty());
  fx.send(fx.encoder_stream, ins);
  REQUIRE(fx.run([&] { return fx.fin[ids[0]] && fx.fin[ids[1]] && fx.fin[ids[2]]; }));
  CHECK_EQ(fx.read_response(ids[1]).body, std::string("/2"));
  // Each section is acknowledged: the client's encoder has none left outstanding.
  REQUIRE(fx.run([&] {
    const auto d = decoder_instructions(fx);
    const auto used = fx.enc->on_decoder_stream(d);
    return used && *used == d.size() && fx.enc->unacknowledged() == 0;
  }));
}

TEST_CASE("http3 server: a cancelled section gets no Section Acknowledgment once its inserts "
          "arrive") {
  fixture fx;
  REQUIRE(fx.start());
  use_dynamic_table(fx);
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  std::vector<std::byte> ins;
  const auto sec = fx.section(
      id,
      {{":method", "GET"}, {":scheme", "https"}, {":authority", "gone.example"}, {":path", "/"}},
      &ins);
  fx.send(id, frame(h3::frame_type::headers, sec));
  fx.settle();
  REQUIRE(fx.server->statistics().blocked == 1u);
  (void)fx.net.client.reset_stream(id, h3::code(h3::error_code::request_cancelled));
  fx.settle();
  fx.send(fx.encoder_stream, ins);
  fx.settle();
  // Stream Cancellation (01, the stream ID), then Insert Count Increment (00) for the
  // inserts no section acknowledges; never a Section Acknowledgment (1, RFC 9204 4.4.1).
  std::byte cancel[10];
  const std::size_t len = qp::decoder::stream_cancellation(cancel, id);
  const auto d = decoder_instructions(fx);
  REQUIRE(d.size() > len);
  CHECK(std::vector<std::byte>(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(len)) ==
        std::vector<std::byte>(cancel, cancel + len));
  CHECK_EQ(static_cast<unsigned>(d[len]) & 0xc0u, 0x00u);
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 server: a response section past the peer's SETTINGS_MAX_FIELD_SECTION_SIZE is "
          "not sent") {
  // The section's size as RFC 9114 4.2.2 counts it: :status 200 (42), content-length 0
  // (47) and x with `n` octets (33 + n), 122 + n against the client's 200.
  for (const std::size_t n : {std::size_t{78}, std::size_t{79}}) {
    fixture fx;
    REQUIRE(fx.start(false));
    const stream_id control = fx.open(vtr::quic::stream_kind::uni);
    fx.send(control, cat({varint(h3::stream_type::control),
                          frame(h3::frame_type::settings, cat({varint(0x06), varint(200)}))}));
    REQUIRE(fx.run([&] { return fx.server->peer_settings_received(); }));
    const std::string value(n, 'v');
    bool responded = false;
    fx.handler = [&](stream_id id) {
      const vtr::http::field extra[] = {{"x", value}};
      responded = fx.server->respond(id, 200, extra, {});
    };
    const stream_id id = fx.get("/");
    REQUIRE(fx.run([&] { return fx.fin[id] || fx.reset_code.count(id) != 0; }));
    CHECK(!fx.server->closed());
    if (n == 78) {
      CHECK(responded);
      CHECK_EQ(fx.read_response(id).fields["x"], value);
      CHECK_EQ(fx.server->statistics().oversized_sections, 0u);
      continue;
    }
    CHECK(!responded);
    CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::internal_error));
    CHECK_EQ(fx.server->statistics().oversized_sections, 1u);
  }
}

namespace {

// QUIC connections whose streams take 256 octets of credit and queue: a client that stops
// reading one of the server's streams holds the server's output on it at once.
using small_windows = vtr::quic::connection_storage<32, 256, 4096, 64>;

// The client's unread octets of `id`, read now (the stream given credit again).
template <class F>
void drain(F& fx, stream_id id) {
  fx.unread.erase(id);
  for (;;) {
    std::byte buf[512];
    bool fin = false;
    const auto r = fx.net.client.read(id, buf, fin);
    if (!r || *r == 0)
      return;
    auto& into = fx.received[id];
    into.insert(into.end(), buf, buf + *r);
  }
}

} // namespace

TEST_CASE("http3 server: a decoder stream the peer gives no credit is H3_EXCESSIVE_LOAD past "
          "its backlog") {
  // Each round: ten requests whose sections wait on inserts never sent (Required Insert
  // Count 1), reset, so the server writes ten Stream Cancellations. The twin reads them.
  std::size_t rounds_to_close = 0;
  for (const bool reading : {false, true}) {
    basic_fixture<small_windows> fx(h3::config{.decoder_backlog = 64});
    REQUIRE(fx.start());
    const auto decoder = fx.server_stream(h3::stream_type::qpack_decoder);
    REQUIRE(decoder.has_value());
    if (!reading)
      fx.unread.insert(*decoder);
    const std::size_t rounds = reading ? rounds_to_close + 10 : 400;
    std::size_t round = 0;
    for (; round < rounds && !fx.server->closed(); ++round) {
      std::vector<stream_id> ids;
      for (int i = 0; i < 10; ++i) {
        const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
        fx.send(id, frame(h3::frame_type::headers, {std::byte{0x02}, std::byte{0x00}}));
        ids.push_back(id);
      }
      fx.settle();
      for (const stream_id id : ids)
        (void)fx.net.client.reset_stream(id, h3::code(h3::error_code::request_cancelled));
      fx.settle();
      for (const stream_id id : ids) { // the server's reset in turn, read: the client's slot
        std::byte none[1];
        bool fin = false;
        (void)fx.net.client.read(id, none, fin);
      }
      fx.settle();
    }
    if (reading) {
      CHECK(!fx.server->closed());
      CHECK(decoder_instructions(fx).size() > 256 + 256 + 64); // past what the other held
      continue;
    }
    REQUIRE(fx.server->closed());
    CHECK(fx.server->close_code() == h3::error_code::excessive_load);
    rounds_to_close = round;
    // The credit and QUIC's queue (256 octets each) took the first rounds, the backlog's 64
    // octets a few more: at about 25 octets a round, 22 rounds here.
    CHECK(round > 2);
    CHECK(round <= 30);
  }
}

TEST_CASE("http3 server: no insert while the encoder stream lacks credit; inserts resume "
          "with it") {
  basic_fixture<small_windows> fx;
  REQUIRE(fx.start());
  const auto encoder = fx.server_stream(h3::stream_type::qpack_encoder);
  REQUIRE(encoder.has_value());
  fx.unread.insert(*encoder);
  std::size_t n = 0;
  fx.handler = [&](stream_id id) {
    const std::string value = "a value no other response has, number " + std::to_string(n++);
    const vtr::http::field extra[] = {{"x-n", value}};
    CHECK(fx.server->respond(id, 204, extra, {}));
  };
  const auto inserts = [&] { return fx.server->qpack_encoder().stats().inserts; };
  std::uint64_t before = 0;
  for (int i = 0; i < 30; ++i) {
    before = inserts();
    const stream_id id = fx.get("/");
    REQUIRE(fx.run([&] { return fx.fin[id]; })); // answered, literal or by reference
  }
  // The last requests found the stream full: they inserted nothing.
  CHECK_EQ(inserts(), before);
  CHECK(inserts() < 30u);
  drain(fx, *encoder);
  fx.settle();
  const stream_id id = fx.get("/after");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(inserts(), before + 1);
}

TEST_CASE("http3 server: a 100-continue expectation is answered 100 before the body comes") {
  // RFC 9110 10.1.1: the head alone first, then the body; the twins: no expectation, and
  // the whole request at once (its content already here: no 100).
  struct expectation {
    std::string_view value;
    bool whole;
    std::size_t heads; // HEADERS frames the client gets
  };
  const expectation cases[] = {
      {"100-Continue", false, 2}, {"", false, 1}, {"100-continue", true, 1}};
  for (const expectation& c : cases) {
    fixture fx;
    REQUIRE(fx.start());
    echo_path(fx);
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    const auto head = c.value.empty() ? fx.headers(id, {{":method", "POST"},
                                                        {":scheme", "https"},
                                                        {":authority", "x"},
                                                        {":path", "/up"},
                                                        {"content-length", "3"}})
                                      : fx.headers(id, {{":method", "POST"},
                                                        {":scheme", "https"},
                                                        {":authority", "x"},
                                                        {":path", "/up"},
                                                        {"content-length", "3"},
                                                        {"expect", c.value}});
    const auto body = frame(h3::frame_type::data, text("abc"));
    if (c.whole) {
      fx.send(id, cat({head, body}), true);
    } else {
      fx.send(id, head);
      fx.settle();
      CHECK_EQ(fx.frames(id).size(), c.heads - 1); // the 100, or nothing yet
      CHECK(fx.offered.empty());
      fx.send(id, body, true);
    }
    REQUIRE(fx.run([&] { return fx.fin[id]; }));
    std::size_t heads = 0;
    for (const got_frame& f : fx.frames(id))
      heads += f.type == h3::frame_type::headers ? 1 : 0;
    CHECK_EQ(heads, c.heads);
    auto got = fx.read_response(id); // a 100 first reads as the head, the rest after
    CHECK_EQ(got.status, std::string(c.heads == 2 ? "100" : "200"));
    if (c.heads == 2)
      CHECK_EQ(got.trailers[":status"], std::string("200"));
    CHECK_EQ(got.body, std::string("/up"));
  }
}

// A request whose response the peer stopped before it was offered is never offered, also
// when its trailers' section was waiting on the encoder stream at the stop.
TEST_CASE("http3 server: a request the peer stopped while its trailers waited on QPACK is "
          "never offered") {
  for (const bool stopped : {false, true}) { // the twin without STOP_SENDING is offered
    fixture fx;
    REQUIRE(fx.start());
    fx.handler = [&](stream_id id) { (void)fx.server->respond(id, 204, {}, {}); };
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
    if (stopped) {
      REQUIRE(fx.net.client.stop_sending(id, h3::code(h3::error_code::request_cancelled)));
      fx.settle();
    }
    fx.send(fx.encoder_stream, ins);
    fx.send(id, {}, true);
    fx.settle();
    const std::size_t expected = stopped ? 0u : 1u;
    CHECK_EQ(fx.offered.size(), expected);
    CHECK(!fx.server->closed());
  }
}

TEST_CASE("http3 server: a second shutdown sends no second GOAWAY") {
  fixture fx;
  REQUIRE(fx.start());
  fx.server->shutdown();
  REQUIRE(fx.run([&] { return goaways_sent(fx) == 1; }));
  fx.server->shutdown();
  fx.settle();
  CHECK_EQ(goaways_sent(fx), 1u);
}

TEST_CASE("http3 server: Host and :authority are compared after RFC 3986 6.2's normalization "
          "(4.3.1)") {
  // The twin of http2_edges_test's table: mirrored in `detail/fields.hpp` of both.
  struct row {
    std::string_view scheme, authority, host; // host "": none
    bool accepted;
  };
  const row rows[] = {
      {"https", "a.example", "A.Example", true},
      {"https", "a.example", "a.example:443", true},
      {"https", "a.example:", "a.example", true},
      {"https", "a.example:0443", "a.example", true},
      {"https", "a.example", "%61.example", true},
      {"https", "a%2Cb", "a%2cb", true},
      {"https", "[2001:db8::1]", "[2001:DB8::1]:443", true},
      {"http", "a.example:80", "a.example", true},
      {"https", "a.example", "b.example", false},
      {"https", "a.example", "a.example:80", false},
      {"http", "a.example", "a.example:443", false},
      {"https", "a.example:8443", "a.example", false},
      {"https", "a,b", "a%2Cb", false},
      {"https", "[2001:db8::1]", "[2001:db8::2]", false},
      {"x", "U@h", "u@h", false},
      {"x", "u@h", "h", false},
      {"x", "@h", "h", false},
      {"https", "a.example", "a.example.org", false},
  };
  for (const row& w : rows) {
    fixture fx;
    REQUIRE(fx.start());
    fx.handler = [&](stream_id id) { CHECK(fx.server->respond(id, 204, {}, text(""))); };
    const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
    fx.send(id,
            fx.headers(id, {{":method", "GET"},
                            {":scheme", w.scheme},
                            {":authority", w.authority},
                            {":path", "/"},
                            {"host", w.host}}),
            true);
    REQUIRE(fx.run([&] { return fx.fin[id] || fx.reset_code.count(id) != 0; }));
    CHECK_EQ(fx.reset_code.count(id) == 0, w.accepted);
    CHECK_EQ(fx.offered.size(), w.accepted ? 1u : 0u);
    if (!w.accepted)
      CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
  }
}

TEST_CASE("http3 server: answers_acknowledged is false before the GOAWAY, and true only once "
          "the client has every response and every control and encoder octet") {
  // Under loss both ways, responses whose fields go into the dynamic table: at the first
  // step answers_acknowledged is true, the client has already read all it will ever get
  // of the control and encoder streams and of every response. Each insert is near a
  // packet's size, so the encoder stream's octets travel in packets of their own, and
  // some runs see every response acknowledged while an insert is not yet.
  std::size_t lossy_runs = 0, inserts_behind = 0;
  for (std::uint64_t seed = 1; seed <= 16; ++seed) {
    // A table for every insert, on both sides.
    fixture fx({.encoder_table_capacity = 65536}, seed, {}, 65536);
    REQUIRE(fx.start());         // the client's SETTINGS give the server's encoder a table
    fx.net.opts.link.loss = 0.3; // after the handshake, which this much loss may outlast
    std::size_t n = 0;
    fx.handler = [&](stream_id id) {
      const std::string value = std::to_string(n++) + std::string(900, 'v');
      const vtr::http::field extra[] = {{"x-n", value}};
      CHECK(fx.server->respond(id, 200, extra, text("b")));
    };
    std::vector<stream_id> ids;
    for (int i = 0; i < 4; ++i)
      ids.push_back(fx.get("/"));
    const bool answered = fx.run(
        [&] {
          for (const stream_id id : ids)
            if (!fx.fin[id])
              return false;
          return true;
        },
        vtr::time::seconds(30));
    CHECK(!fx.net.stalled);
    CHECK_EQ(fx.offered.size(), 4u);
    CHECK(!fx.server->closed());
    REQUIRE(answered);
    fx.settle(vtr::time::seconds(1));          // every answer acknowledged
    CHECK(!fx.server->answers_acknowledged()); // no GOAWAY yet
    const auto control = fx.server_stream(h3::stream_type::control);
    const auto encoder = fx.server_stream(h3::stream_type::qpack_encoder);
    REQUIRE(control.has_value());
    REQUIRE(encoder.has_value());
    // Another round, then the GOAWAY at once: what it said and inserted may be lost.
    for (int i = 0; i < 4; ++i)
      ids.push_back(fx.get("/"));
    REQUIRE(fx.run([&] { return fx.offered.size() == ids.size(); }));
    fx.server->shutdown();
    std::size_t control_then = 0, encoder_then = 0;
    bool behind = false;
    REQUIRE(fx.run([&] {
      bool all = true;
      for (const stream_id id : ids)
        all = all && fx.net.server.send_acknowledged(id);
      behind = behind || (all && fx.net.server.unacknowledged(*encoder) > 0);
      if (!fx.server->answers_acknowledged())
        return false;
      control_then = fx.received[*control].size();
      encoder_then = fx.received[*encoder].size();
      for (const stream_id id : ids)
        CHECK(fx.fin[id]);
      return true;
    }));
    lossy_runs += fx.net.server.statistics().lost_packets > 0;
    inserts_behind += behind;
    fx.settle(vtr::time::seconds(2));
    CHECK_EQ(fx.received[*control].size(), control_then); // nothing came after
    CHECK_EQ(fx.received[*encoder].size(), encoder_then);
    CHECK(fx.server->qpack_encoder().stats().inserts >= 8u); // each response's x-n
  }
  CHECK(lossy_runs > 0u);     // the loss came
  CHECK(inserts_behind > 0u); // and once left an insert behind every response
}
