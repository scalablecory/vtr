// The HTTP/3 server connection's pulled bodies (connection.hpp, "Pulled bodies";
// config::offer_heads) over quic's in-memory harness, against a scripted client: a request
// offered at its head, its body read in pieces as asked and QUIC's credit with it, the
// framing the head says, trailers, the Content-Length check, the rest refused once answered,
// a peer's reset, and gather() turning a request back to gathering.
#include <string>
#include <vector>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

h3::config pulled() {
  h3::config c;
  c.offer_heads = true;
  return c;
}

// A POST's HEADERS frame on `id`, with `extra` fields.
std::vector<std::byte>
post_head(fixture& fx, stream_id id,
          std::initializer_list<std::pair<std::string_view, std::string_view>> extra = {}) {
  if (extra.size() == 0)
    return fx.headers(
        id, {{":method", "POST"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/up"}});
  const auto [name, value] = *extra.begin();
  return fx.headers(id, {{":method", "POST"},
                         {":scheme", "https"},
                         {":authority", "x"},
                         {":path", "/up"},
                         {name, value}});
}

// Reads the pulled body on `id` in pieces of at most `piece` octets until a read gives
// nothing; `out_ended` and `out_failed` say how the last read ended.
std::string drain(fixture& fx, stream_id id, std::size_t piece, bool& out_ended, bool& out_failed,
                  std::size_t* out_reads = nullptr) {
  std::string got;
  std::vector<std::byte> buf(piece); // exactly `piece` octets: ASan sees a write past it
  out_ended = out_failed = false;
  for (int i = 0; i < 10'000; ++i) {
    const h3::body_piece p = fx.server->read_body(id, buf);
    if (out_reads != nullptr)
      ++*out_reads;
    got += as_text(std::span(buf).first(p.size));
    out_ended = p.ended;
    out_failed = p.failed;
    if (p.ended || p.failed || p.size == 0)
      return got;
  }
  const bool bounded = false; // read_body gave octets 10'000 times
  REQUIRE(bounded);
  return got;
}

} // namespace

TEST_CASE("http3 pulled: a request is offered at its head and its body read as asked") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, post_head(fx, id));
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  CHECK(fx.server->body_pulled(id));
  CHECK(fx.server->request_body(id).empty());
  bool ended = false, failed = false;
  CHECK_EQ(drain(fx, id, 64, ended, failed), std::string());
  CHECK(!ended);
  CHECK(!failed);
  const std::string body(5000, 'b');
  fx.send(id,
          cat({frame(h3::frame_type::data, text(body.substr(0, 3000))),
               frame(0x21, text("grease")), // a reserved type: skipped (7.2.8)
               frame(h3::frame_type::data, text(body.substr(3000)))}),
          true);
  std::string got;
  REQUIRE(fx.run([&] {
    if (fx.bodies.empty())
      return false;
    fx.bodies.clear();
    got += drain(fx, id, 700, ended, failed);
    return ended || failed;
  }));
  CHECK(ended);
  CHECK(got == body);
  CHECK_EQ(fx.server->request_head(id)->body, vtr::http::framing::chunked);
  CHECK(fx.server->respond(id, 200, {}, text("ok")));
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK_EQ(fx.read_response(id).status, std::string("200"));
  CHECK_EQ(fx.server->statistics().requests, 1u);
  CHECK(fx.stop_code.count(id) == 0); // read to its end: nothing refused
}

TEST_CASE("http3 pulled: the read takes from QUIC what its buffer holds, so credit follows it") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const std::string body(40000, 'c');
  REQUIRE(body.size() > 4 * 8192); // past the stream's window (the harness's ring)
  fx.send(id, post_head(fx, id));
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  bool ended = false, failed = false;
  CHECK_EQ(drain(fx, id, 1000, ended, failed), std::string()); // QUIC has nothing yet
  // The body arrives while no read is made: QUIC keeps it, and the client the rest.
  fx.send(id, frame(h3::frame_type::data, text(body)), true);
  fx.settle();
  CHECK(!fx.pending[id].empty()); // held back: nothing read past the head
  CHECK(!fx.bodies.empty());      // reported, for the reader to read
  std::size_t reads = 0;
  std::string got;
  REQUIRE(fx.run([&] {
    got += drain(fx, id, 1000, ended, failed, &reads);
    return ended || failed;
  }));
  CHECK(ended);
  CHECK(got == body);
  CHECK(reads > body.size() / 1000); // each read at most its buffer
}

TEST_CASE("http3 pulled: a read that finds only frame octets goes on to the payload") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, post_head(fx, id));
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  const std::vector<std::byte> grease = frame(0x21, text(std::string(40, 'g')));
  REQUIRE(grease.size() > 8); // more than one read's buffer: reads with no payload
  fx.send(id, cat({grease, frame(h3::frame_type::data, text("payload"))}), true);
  fx.settle(); // all of it in QUIC: no more input will be reported
  bool ended = false, failed = false;
  CHECK_EQ(drain(fx, id, 8, ended, failed), std::string("payload"));
  CHECK(ended);
}

TEST_CASE("http3 pulled: the head says the body's framing: none, length or chunked") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id none = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(none, post_head(fx, none), true);
  const stream_id length = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(length, post_head(fx, length, {{"content-length", "4"}}));
  const stream_id chunked = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(chunked, post_head(fx, chunked));
  REQUIRE(fx.run([&] { return fx.offered.size() == 3; }));
  CHECK_EQ(fx.server->request_head(none)->body, vtr::http::framing::none);
  CHECK_EQ(fx.server->request_head(length)->body, vtr::http::framing::length);
  CHECK_EQ(fx.server->request_head(length)->content_length, 4u);
  CHECK_EQ(fx.server->request_head(chunked)->body, vtr::http::framing::chunked);
  bool ended = false, failed = false;
  CHECK_EQ(drain(fx, none, 16, ended, failed), std::string());
  CHECK(ended);
}

TEST_CASE("http3 pulled: trailers are read into the head, a frame after them closes") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          cat({post_head(fx, id), frame(h3::frame_type::data, text("body")),
               fx.headers(id, {{"x-trailer", "t"}})}),
          true);
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  CHECK(fx.server->request_head(id)->trailers().empty()); // not yet read
  bool ended = false, failed = false;
  std::string got;
  REQUIRE(fx.run([&] {
    got += drain(fx, id, 64, ended, failed);
    return ended || failed;
  }));
  CHECK(ended);
  CHECK_EQ(got, std::string("body"));
  const auto trailers = fx.server->request_head(id)->trailers();
  CHECK_EQ(trailers.size(), 1u);
  REQUIRE(trailers.size() == 1);
  CHECK_EQ(trailers[0].name, std::string_view("x-trailer"));
  CHECK_EQ(trailers[0].value, std::string_view("t"));

  fixture after(pulled());
  REQUIRE(after.start());
  const stream_id bad = after.open(vtr::quic::stream_kind::bidi);
  after.send(bad,
             cat({post_head(after, bad), after.headers(bad, {{"x-trailer", "t"}}),
                  frame(h3::frame_type::data, text("late"))}),
             true);
  REQUIRE(after.run([&] { return !after.offered.empty(); }));
  (void)drain(after, bad, 64, ended, failed);
  CHECK(failed);
  CHECK(after.server->closed());
  CHECK_EQ(after.server->close_code(), h3::error_code::frame_unexpected);
}

TEST_CASE("http3 pulled: DATA past the Content-Length fails the read, the request kept") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          cat({post_head(fx, id, {{"content-length", "4"}}),
               frame(h3::frame_type::data, text("longer than four"))}),
          true);
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  bool ended = false, failed = false;
  (void)drain(fx, id, 64, ended, failed);
  CHECK(failed);
  REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
  CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::message_error));
  CHECK(fx.server->request_head(id) != nullptr); // the caller's until release
  CHECK(!fx.server->respond(id, 200, {}, {}));
  fx.server->release(id);
  CHECK(fx.server->request_head(id) == nullptr);
  CHECK_EQ(fx.server->statistics().stream_errors, 1u);
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 pulled: an answer before the body's end refuses the rest with H3_NO_ERROR") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, post_head(fx, id));
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  CHECK(fx.server->respond(id, 200, {}, text("early")));
  REQUIRE(fx.run([&] { return fx.stop_code.count(id) != 0 && fx.fin[id]; }));
  CHECK_EQ(fx.stop_code[id], h3::code(h3::error_code::no_error));
  CHECK_EQ(fx.read_response(id).status, std::string("200"));
  CHECK(fx.reset_code.count(id) == 0); // the response went whole
}

TEST_CASE("http3 pulled: the peer's reset is reported and fails the read") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, post_head(fx, id));
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  (void)fx.net.client.reset_stream(id, h3::code(h3::error_code::request_cancelled));
  REQUIRE(fx.run([&] { return !fx.resets.empty(); }));
  CHECK_EQ(fx.resets[0], id);
  CHECK(fx.bodies.empty()); // reported as a reset, not as input
  bool ended = false, failed = false;
  (void)drain(fx, id, 64, ended, failed);
  CHECK(failed);
  fx.server->release(id);
  CHECK(fx.server->request_head(id) == nullptr);
}

TEST_CASE("http3 pulled: gather makes a request offered again at its end, its body whole") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id, cat({post_head(fx, id), frame(h3::frame_type::data, text("first "))}));
  REQUIRE(fx.run([&] { return fx.offered.size() == 1; }));
  fx.server->gather(id);
  CHECK(!fx.server->body_pulled(id));
  fx.send(id, frame(h3::frame_type::data, text("second")), true);
  REQUIRE(fx.run([&] { return fx.offered.size() == 2; }));
  CHECK_EQ(fx.offered[1], id);
  CHECK_EQ(as_text(fx.server->request_body(id)), std::string("first second"));
  CHECK_EQ(fx.server->statistics().requests, 1u); // offered twice, counted once
  bool ended = false, failed = false;
  (void)drain(fx, id, 16, ended, failed);
  CHECK(failed); // gathered: nothing to pull
}

TEST_CASE("http3 pulled: trailers that wait on the encoder stream hold the rest in order") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const auto head = post_head(fx, id); // static references only: the table is not set up
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
  std::vector<std::byte> ins;
  const auto trailers = fx.section(id, {{"x-trailer", "inserted"}}, &ins);
  REQUIRE(!ins.empty()); // the section references an entry the server has not received
  // After the trailers, a reserved frame the reads cut, so its two halves must stay in
  // order across the wait.
  const std::vector<std::byte> grease = frame(0x21, text(std::string(40, 'g')));
  fx.send(id,
          cat({head, frame(h3::frame_type::data, text("body")),
               frame(h3::frame_type::headers, trailers), grease}),
          true);
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  fx.settle();
  bool ended = false, failed = false;
  std::string got;
  for (int i = 0; i < 64 && !ended && !failed; ++i) // pieces of 8: the trailers block
    got += drain(fx, id, 8, ended, failed);
  CHECK_EQ(got, std::string("body"));
  CHECK(!ended);
  CHECK(!failed);
  fx.send(fx.encoder_stream, ins);
  REQUIRE(fx.run([&] {
    if (!fx.bodies.empty())
      got += drain(fx, id, 8, ended, failed);
    fx.bodies.clear();
    return ended || failed;
  }));
  CHECK(ended);
  CHECK(!fx.server->closed());
  CHECK_EQ(fx.server->statistics().blocked, 1u);
}

// A request answered while its trailers' section waits on the encoder stream abandons that
// section: a Stream Cancellation (RFC 9204 2.2.2.2) tells the client's encoder, which
// otherwise holds it unacknowledged, its entries pinned, for the connection's life.
TEST_CASE("http3 pulled: a request answered while its trailers wait on QPACK cancels their "
          "section") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const auto head = post_head(fx, id); // static references only: the table is not set up
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
  std::vector<std::byte> ins;
  const auto trailers = fx.section(id, {{"x-trailer", "inserted"}}, &ins);
  REQUIRE(!ins.empty());
  REQUIRE(fx.enc->unacknowledged() == 1u); // the trailers' section
  fx.send(id,
          cat({head, frame(h3::frame_type::data, text("body")),
               frame(h3::frame_type::headers, trailers)}),
          true);
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  fx.settle();
  bool ended = false, failed = false;
  std::string got;
  for (int i = 0; i < 64 && !ended && !failed; ++i)
    got += drain(fx, id, 8, ended, failed);
  REQUIRE(got == "body");
  REQUIRE(!ended); // the trailers wait
  REQUIRE(fx.server->statistics().blocked == 1u);
  CHECK(fx.server->respond(id, 200, {}, text("early")));
  fx.send(fx.encoder_stream, ins); // the inserts come; the section is never decoded
  fx.settle();
  const auto d = fx.server_stream(h3::stream_type::qpack_decoder);
  REQUIRE(d.has_value());
  const auto& bytes = fx.received[*d];
  const auto used = fx.enc->on_decoder_stream(std::span<const std::byte>(bytes).subspan(1));
  REQUIRE(used.has_value());
  CHECK_EQ(fx.enc->unacknowledged(), 0u); // cancelled, or acknowledged
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 pulled: trailers that waited for QPACK and are malformed are told to who waits "
          "for the body") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const auto head = post_head(fx, id);
  std::byte setup[16];
  const std::size_t n = fx.enc->configure(setup, 4096, 16);
  fx.send(fx.encoder_stream, std::vector<std::byte>(setup, setup + n));
  std::vector<std::byte> ins;
  const auto trailers = fx.section(id, {{"x-trailer", "in"}, {":path", "/"}}, &ins);
  REQUIRE(!ins.empty());
  fx.send(id, cat({head, frame(h3::frame_type::headers, trailers)}), true);
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  fx.settle();
  bool ended = false, failed = false;
  CHECK(drain(fx, id, 64, ended, failed).empty());
  REQUIRE(!ended);
  REQUIRE(!failed);
  fx.bodies.clear();
  fx.send(fx.encoder_stream, ins);
  REQUIRE(fx.run([&] { return !fx.bodies.empty(); }));
  CHECK(drain(fx, id, 64, ended, failed).empty());
  CHECK(failed);
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 pulled: trailers past the section limit reset the stream, the request kept") {
  fixture fx(pulled());
  REQUIRE(fx.start());
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  const std::vector<std::byte> huge(4 * h3::config{}.max_field_section_size + 1);
  fx.send(id, cat({post_head(fx, id), frame(h3::frame_type::headers, huge)}), true);
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  bool ended = false, failed = false;
  REQUIRE(fx.run([&] {
    (void)drain(fx, id, 4096, ended, failed);
    return ended || failed;
  }));
  CHECK(failed);
  REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
  CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::excessive_load));
  CHECK(fx.server->request_head(id) != nullptr);
  CHECK_EQ(fx.server->statistics().answered_here, 0u); // the response is the caller's
}
