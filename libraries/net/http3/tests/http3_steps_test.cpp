// A response in steps (connection.hpp: respond_head, respond_data, pending_output, release)
// over quic's in-memory harness, against the scripted client of http3_fixture.hpp: the head
// and DATA in pieces, names lowercased, a declared length, HEAD, a step the heap refuses
// changing nothing, a peer's reset of a claimed request, and release before the end.
#include <string>
#include <vector>
#include <vtr/testing/panics.hpp>

#include "http3_fixture.hpp"

using namespace http3_fixture;

namespace {

// A heap that refuses every take while `refusing`.
struct switch_heap {
  bool refusing = false;
};
void* switch_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  if (static_cast<switch_heap*>(ctx)->refusing)
    return nullptr;
  return vtr::alloc::default_take(nullptr, bytes, align);
}
void switch_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  (void)ctx;
  vtr::alloc::default_give(nullptr, block, bytes, align);
}

std::size_t data_frames(const fixture& fx, stream_id id) {
  std::size_t n = 0;
  for (const auto& f : fx.frames(id))
    n += f.type == h3::frame_type::data ? 1 : 0;
  return n;
}

} // namespace

TEST_CASE("http3 steps: a head, DATA in pieces and the end, field names sent lowercased") {
  fixture fx;
  REQUIRE(fx.start());
  bool head_ok = false, first_ok = false, last_ok = false;
  fx.handler = [&](stream_id id) {
    const vtr::http::field fields[] = {{"Content-Type", "text/plain"}, {"X-Up", "1"}};
    head_ok = fx.server->respond_head(id, 200, fields);
    first_ok = fx.server->respond_data(id, text("ab"), false);
    last_ok = fx.server->respond_data(id, text("cd"), true);
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK(head_ok);
  CHECK(first_ok);
  CHECK(last_ok);
  auto r = fx.read_response(id);
  CHECK_EQ(r.status, std::string("200"));
  CHECK_EQ(r.body, std::string("abcd"));
  CHECK_EQ(r.fields["content-type"], std::string("text/plain"));
  CHECK_EQ(r.fields["x-up"], std::string("1"));
  CHECK(r.fields.count("Content-Type") == 0);
  CHECK(r.fields.count("content-length") == 0); // no length declared
  CHECK_EQ(data_frames(fx, id), 2u);
}

TEST_CASE("http3 steps: a declared length goes as content-length, HTTP/1.1's framing never") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) {
    const vtr::http::field fields[] = {
        {"Content-Length", "99"}, {"Transfer-Encoding", "chunked"}, {"Connection", "close"}};
    CHECK(fx.server->respond_head(id, 200, fields, 4));
    CHECK(fx.server->respond_data(id, text("body"), true));
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  auto r = fx.read_response(id);
  CHECK_EQ(r.fields["content-length"], std::string("4"));
  CHECK(r.fields.count("transfer-encoding") == 0);
  CHECK(r.fields.count("connection") == 0);
  CHECK_EQ(r.body, std::string("body"));
}

TEST_CASE("http3 steps: a caller's Content-Length is never sent, with no length declared") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) {
    const vtr::http::field fields[] = {{"Content-Length", "99"}};
    CHECK(fx.server->respond_head(id, 200, fields));
    CHECK(fx.server->respond_data(id, text("body"), true));
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  auto r = fx.read_response(id);
  CHECK(r.fields.count("content-length") == 0);
  CHECK_EQ(r.body, std::string("body"));
}

TEST_CASE("http3 steps: a HEAD's head ends the stream and its DATA is dropped") {
  fixture fx;
  REQUIRE(fx.start());
  bool data_ok = false;
  fx.handler = [&](stream_id id) {
    CHECK(fx.server->respond_head(id, 200, {}, 4));
    data_ok = fx.server->respond_data(id, text("body"), true);
    fx.server->release(id);
  };
  const stream_id id = fx.open(vtr::quic::stream_kind::bidi);
  fx.send(id,
          fx.headers(
              id, {{":method", "HEAD"}, {":scheme", "https"}, {":authority", "x"}, {":path", "/"}}),
          true);
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK(!data_ok); // the stream already ended with the head
  CHECK_EQ(fx.read_response(id).fields["content-length"], std::string("4"));
  CHECK_EQ(data_frames(fx, id), 0u);
}

TEST_CASE("http3 steps: out of order, a step is refused and the response is unchanged") {
  fixture fx;
  REQUIRE(fx.start());
  bool data_first = true, second_head = true, after_end = true;
  fx.handler = [&](stream_id id) {
    data_first = fx.server->respond_data(id, text("x"), false);
    CHECK(fx.server->respond_head(id, 200, {}));
    second_head = fx.server->respond_head(id, 500, {});
    CHECK(fx.server->respond_data(id, text("ok"), true));
    after_end = fx.server->respond_data(id, text("late"), false);
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK(!data_first);
  CHECK(!second_head);
  CHECK(!after_end);
  auto r = fx.read_response(id);
  CHECK_EQ(r.status, std::string("200"));
  CHECK_EQ(r.body, std::string("ok"));
}

TEST_CASE("http3 steps: a step the heap refuses changes nothing, and the next one goes") {
  fixture fx;
  switch_heap heap;
  fx.memory.take = switch_take;
  fx.memory.give = switch_give;
  fx.memory.ctx = &heap;
  fx.memory.keep_spare = false;
  REQUIRE(fx.start());
  bool head_refused = false, data_refused = false;
  std::uint64_t inserts_before = 0, inserts_after = 0;
  fx.handler = [&](stream_id id) {
    const vtr::http::field fields[] = {{"x-long", std::string_view("a-value-for-the-table")}};
    inserts_before = fx.server->qpack_encoder().stats().inserts;
    heap.refusing = true;
    head_refused = !fx.server->respond_head(id, 200, fields);
    inserts_after = fx.server->qpack_encoder().stats().inserts;
    CHECK_EQ(fx.server->pending_output(id), 0u);
    heap.refusing = false;
    CHECK(fx.server->respond_head(id, 200, fields));
    heap.refusing = true;
    data_refused = !fx.server->respond_data(id, std::vector<std::byte>(70000), false);
    heap.refusing = false;
    CHECK(fx.server->respond_data(id, text("ok"), true));
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK(head_refused);
  CHECK(data_refused);
  CHECK_EQ(inserts_after, inserts_before); // QPACK's table untouched by the refusal
  auto r = fx.read_response(id);
  CHECK_EQ(r.status, std::string("200"));
  CHECK_EQ(r.fields["x-long"], std::string("a-value-for-the-table"));
  CHECK_EQ(r.body, std::string("ok"));
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 steps: pending_output holds what QUIC has not taken, until it drains") {
  fixture fx;
  REQUIRE(fx.start());
  std::size_t pending = 0;
  stream_id served = 0;
  fx.handler = [&](stream_id id) {
    served = id;
    CHECK(fx.server->respond_head(id, 200, {}, 40000));
    CHECK(fx.server->respond_data(id, std::vector<std::byte>(40000, std::byte{7}), true));
    pending = fx.server->pending_output(id);
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK(pending > 8192u); // past the stream's send ring
  CHECK_EQ(fx.server->pending_output(served), 0u);
  CHECK_EQ(fx.read_response(id).body.size(), 40000u);
}

TEST_CASE("http3 steps: a claimed request the peer resets is reported, kept until released") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) { CHECK(fx.server->respond_head(id, 200, {})); };
  const stream_id id = fx.get("/kept");
  REQUIRE(fx.run([&] { return !fx.offered.empty(); }));
  (void)fx.net.client.stop_sending(id, h3::code(h3::error_code::request_cancelled));
  REQUIRE(fx.run([&] { return !fx.resets.empty(); }));
  CHECK_EQ(fx.resets[0], id);
  const auto* head = fx.server->request_head(id);
  REQUIRE(head != nullptr); // the head lives until release
  CHECK_EQ(std::string(head->target), std::string("/kept"));
  CHECK(!fx.server->respond_data(id, text("late"), true));
  fx.server->release(id);
  CHECK(fx.server->request_head(id) == nullptr);
  CHECK(!fx.server->closed());
}

TEST_CASE("http3 steps: release before the response's end resets with H3_REQUEST_CANCELLED") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) {
    CHECK(fx.server->respond_head(id, 200, {}));
    CHECK(fx.server->respond_data(id, text("part"), false));
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.reset_code.count(id) != 0; }));
  CHECK_EQ(fx.reset_code[id], h3::code(h3::error_code::request_cancelled));
  CHECK(fx.server->request_head(id) == nullptr);
}

TEST_CASE("http3 steps: trailers go as a HEADERS frame after the DATA, ending the stream") {
  fixture fx;
  REQUIRE(fx.start());
  bool early = true, ended = false, after = true;
  fx.handler = [&](stream_id id) {
    const vtr::http::field trailers[] = {{"X-Checksum", "abc"},
                                         {":status", "500"},
                                         {"content-length", "9"},
                                         {"connection", "close"}};
    early = fx.server->respond_trailers(id, trailers); // no head yet
    CHECK(fx.server->respond_head(id, 200, {}));
    CHECK(fx.server->respond_data(id, text("body"), false));
    ended = fx.server->respond_trailers(id, trailers);
    CHECK(fx.server->response_ended(id));
    after = fx.server->respond_data(id, text("late"), true);
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK(!early);
  CHECK(ended);
  CHECK(!after);
  auto r = fx.read_response(id);
  CHECK_EQ(r.status, std::string("200"));
  CHECK_EQ(r.body, std::string("body"));
  CHECK_EQ(r.trailer_sections, 1u);
  CHECK_EQ(r.trailers["x-checksum"], std::string("abc"));
  CHECK_EQ(r.trailers.size(), 1u); // pseudo, framing and connection fields dropped
  const auto frames = fx.frames(id);
  REQUIRE(!frames.empty());
  CHECK(frames.back().type == h3::frame_type::headers);
  CHECK(fx.reset_code.count(id) == 0);
}

TEST_CASE("http3 steps: no trailers, or no content, end the stream without a HEADERS frame") {
  fixture fx;
  REQUIRE(fx.start());
  fx.handler = [&](stream_id id) {
    const vtr::http::field trailers[] = {{"x-t", "1"}};
    const auto* head = fx.server->request_head(id);
    if (head->target == "/none") {
      CHECK(fx.server->respond_head(id, 200, {}));
      CHECK(fx.server->respond_trailers(id, {}));
    } else {
      CHECK(fx.server->respond_head(id, 204, {}, 0, false)); // ends the stream
      CHECK(!fx.server->respond_trailers(id, trailers));
    }
    fx.server->release(id);
  };
  const stream_id a = fx.get("/none");
  const stream_id b = fx.get("/empty");
  REQUIRE(fx.run([&] { return fx.fin[a] && fx.fin[b]; }));
  CHECK_EQ(fx.read_response(a).trailer_sections, 0u);
  CHECK_EQ(fx.read_response(b).trailer_sections, 0u);
  CHECK_EQ(fx.read_response(b).status, std::string("204"));
}

TEST_CASE("http3 steps: trailers the heap refuses change nothing, and the next try goes") {
  fixture fx;
  switch_heap heap;
  fx.memory.take = switch_take;
  fx.memory.give = switch_give;
  fx.memory.ctx = &heap;
  fx.memory.keep_spare = false;
  REQUIRE(fx.start());
  bool refused = false, ended_refused = true;
  fx.handler = [&](stream_id id) {
    const vtr::http::field trailers[] = {{"x-checksum", "a-value-for-the-table"}};
    CHECK(fx.server->respond_head(id, 200, {}));
    heap.refusing = true;
    refused = !fx.server->respond_trailers(id, trailers);
    ended_refused = fx.server->response_ended(id);
    heap.refusing = false;
    CHECK(fx.server->respond_trailers(id, trailers));
    fx.server->release(id);
  };
  const stream_id id = fx.get("/");
  REQUIRE(fx.run([&] { return fx.fin[id]; }));
  CHECK(refused);
  CHECK(!ended_refused);
  auto r = fx.read_response(id);
  CHECK_EQ(r.trailers["x-checksum"], std::string("a-value-for-the-table"));
  CHECK_EQ(r.trailer_sections, 1u);
}

namespace {

// Answers one request with `status`, through respond_head (`head`) or respond, and returns
// the status the client read ("" when none came).
std::string answer_with(std::uint16_t status, bool head) {
  fixture fx;
  if (!fx.start())
    return "";
  fx.handler = [&](stream_id id) {
    if (head) {
      (void)fx.server->respond_head(id, status, {}, h3::server_connection::unknown_length, true);
      fx.server->release(id);
    } else {
      (void)fx.server->respond(id, status, {}, text("x"));
    }
  };
  const stream_id id = fx.get("/");
  if (!fx.run([&] { return fx.fin[id]; }))
    return "";
  return fx.read_response(id).status;
}

// Whether answering with `status` panics on the final-status contract, and nothing else.
bool refuses(std::uint16_t status, bool head) {
  const auto [aborted, said] = vtr::testing::panics_with([&] { (void)answer_with(status, head); });
  return aborted && said.find("final_status") != std::string::npos;
}

} // namespace

TEST_CASE("http3 steps: respond and respond_head panic on a status outside 200 to 599, a 1xx "
          "included, and answer 200 and 599") {
  CHECK_EQ(answer_with(200, true), std::string("200"));
  CHECK_EQ(answer_with(599, true), std::string("599"));
  CHECK_EQ(answer_with(200, false), std::string("200"));
  CHECK_EQ(answer_with(599, false), std::string("599"));
  CHECK(refuses(199, true));  // the last below: an interim response
  CHECK(refuses(103, true));  // Early Hints
  CHECK(refuses(600, true));  // the first above
  CHECK(refuses(1200, true)); // once written as 200
  CHECK(refuses(199, false));
  CHECK(refuses(100, false));
  CHECK(refuses(600, false));
  CHECK(refuses(1200, false));
}
